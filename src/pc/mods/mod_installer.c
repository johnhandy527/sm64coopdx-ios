#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "mod_installer.h"

#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#include <process.h>
#include <unistd.h>
#else
#include <unistd.h>
#endif

#include "pc/fs/fs.h"
#include "pc/platform.h"
#include "pc/utils/miniz/miniz.h"

#define INSTALLER_MAX_ENTRIES 4096
#define INSTALLER_MAX_TOTAL_SIZE (512ULL * 1024ULL * 1024ULL)

static void installer_error(char *error, size_t errorSize, const char *format, ...) {
    if (error == NULL || errorSize == 0) {
        return;
    }
    va_list args;
    va_start(args, format);
    vsnprintf(error, errorSize, format, args);
    va_end(args);
}

static bool installer_ends_case(const char *text, const char *suffix) {
    size_t textLength = strlen(text);
    size_t suffixLength = strlen(suffix);
    if (textLength < suffixLength) {
        return false;
    }
    const char *a = text + textLength - suffixLength;
    const char *b = suffix;
    while (*b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return true;
}

static bool installer_path_is_lua(const char *path) {
    return installer_ends_case(path, ".lua") || installer_ends_case(path, ".luac");
}

static bool installer_is_metadata_path(const char *path) {
    const char *base = strrchr(path, '/');
    base = base != NULL ? base + 1 : path;
    if (base[0] == '.' && base[1] == '_') {
        return true;
    }
    const char *component = path;
    while (*component != '\0') {
        const char *slash = strchr(component, '/');
        size_t length = slash != NULL ? (size_t)(slash - component) : strlen(component);
        if (length == sizeof("__MACOSX") - 1 && strncmp(component, "__MACOSX", length) == 0) {
            return true;
        }
        if (slash == NULL) {
            break;
        }
        component = slash + 1;
    }
    return false;
}

static bool installer_normalize_entry(const char *input, char *output, size_t outputSize) {
    if (input == NULL || input[0] == '\0' || input[0] == '/' || input[0] == '\\' || outputSize == 0) {
        return false;
    }

    /* Normalize separators and harmless '.' components, but never allow traversal. */
    char temporary[SYS_MAX_PATH] = { 0 };
    size_t length = 0;
    for (const unsigned char *p = (const unsigned char *)input; *p != '\0'; p++) {
        unsigned char c = *p;
        if (c == '\\') {
            c = '/';
        }
        if (c == ':' || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*' ||
            c < 32 || c == 127) {
            return false;
        }
        if (length + 1 >= sizeof(temporary) || length + 1 >= outputSize) {
            return false;
        }
        temporary[length++] = (char)c;
    }
    temporary[length] = '\0';

    size_t used = 0;
    const char *component = temporary;
    while (*component != '\0') {
        while (*component == '/') {
            component++;
        }
        if (*component == '\0') {
            break;
        }
        const char *slash = strchr(component, '/');
        size_t componentLength = slash != NULL ? (size_t)(slash - component) : strlen(component);
        if (componentLength == 2 && component[0] == '.' && component[1] == '.') {
            return false;
        }
        if (!(componentLength == 1 && component[0] == '.')) {
            if (used > 0) {
                if (used + 1 >= outputSize) {
                    return false;
                }
                output[used++] = '/';
            }
            if (used + componentLength >= outputSize) {
                return false;
            }
            memcpy(output + used, component, componentLength);
            used += componentLength;
        }
        if (slash == NULL) {
            break;
        }
        component = slash + 1;
    }
    if (used == 0) {
        return false;
    }
    output[used] = '\0';
    return true;
}

static bool installer_join(char *output, size_t outputSize, const char *root, const char *relative) {
    int written = snprintf(output, outputSize, "%s/%s", root, relative);
    return written >= 0 && (size_t)written < outputSize;
}

static bool installer_make_directories(const char *path) {
    if (path == NULL || path[0] == '\0' || strlen(path) >= SYS_MAX_PATH) {
        return false;
    }
    char temporary[SYS_MAX_PATH];
    snprintf(temporary, sizeof(temporary), "%s", path);
    char *p = temporary;
    while ((p = strpbrk(p, "/\\")) != NULL) {
        if (p == temporary || (p == temporary + 2 && temporary[1] == ':')) {
            p++;
            continue;
        }
        char saved = *p;
        *p = '\0';
        if (temporary[0] != '\0' && !fs_sys_dir_exists(temporary) && !fs_sys_mkdir(temporary)) {
            *p = saved;
            return false;
        }
        *p = saved;
        p++;
    }
    return fs_sys_dir_exists(temporary) || fs_sys_mkdir(temporary);
}

static bool installer_make_parent_directories(const char *path) {
    char parent[SYS_MAX_PATH];
    snprintf(parent, sizeof(parent), "%s", path);
    char *slash = strrchr(parent, '/');
    if (slash == NULL) {
        slash = strrchr(parent, '\\');
    }
    if (slash == NULL) {
        return true;
    }
    *slash = '\0';
    return parent[0] == '\0' || installer_make_directories(parent);
}

static void installer_remove_tree(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return;
    }
#if defined(_WIN32)
    DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        DIR *directory = opendir(path);
        if (directory != NULL) {
            struct dirent *entry;
            while ((entry = readdir(directory)) != NULL) {
                if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                    continue;
                }
                char child[SYS_MAX_PATH];
                if (installer_join(child, sizeof(child), path, entry->d_name)) {
                    installer_remove_tree(child);
                }
            }
            closedir(directory);
        }
        RemoveDirectoryA(path);
    } else {
        DeleteFileA(path);
    }
#else
    struct stat status;
    if (lstat(path, &status) != 0) {
        return;
    }
    if (S_ISDIR(status.st_mode)) {
        DIR *directory = opendir(path);
        if (directory != NULL) {
            struct dirent *entry;
            while ((entry = readdir(directory)) != NULL) {
                if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                    continue;
                }
                char child[SYS_MAX_PATH];
                if (installer_join(child, sizeof(child), path, entry->d_name)) {
                    installer_remove_tree(child);
                }
            }
            closedir(directory);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
#endif
}

static bool installer_move_contents(const char *source, const char *destination, char *error, size_t errorSize) {
    if (!installer_make_directories(destination)) {
        installer_error(error, errorSize, "Could not create the installation staging folder");
        return false;
    }
    DIR *directory = opendir(source);
    if (directory == NULL) {
        installer_error(error, errorSize, "Could not read the extracted archive");
        return false;
    }
    bool success = true;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char from[SYS_MAX_PATH];
        char to[SYS_MAX_PATH];
        if (!installer_join(from, sizeof(from), source, entry->d_name) ||
            !installer_join(to, sizeof(to), destination, entry->d_name)) {
            success = false;
            break;
        }
        if (rename(from, to) != 0) {
            installer_error(error, errorSize, "Could not stage archive entry '%s'", entry->d_name);
            success = false;
            break;
        }
    }
    closedir(directory);
    return success;
}

static void installer_sanitize_name(const char *modName, char *output, size_t outputSize) {
    const char *source = modName != NULL && modName[0] != '\0' ? modName : "Downloaded Mod";
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)source; *p != '\0' && used + 1 < outputSize; p++) {
        unsigned char c = *p;
        if (c == '/' || c == '\\' || c == ':' || c == '<' || c == '>' || c == '"' ||
            c == '|' || c == '?' || c == '*' || c < 32 || c == 127) {
            c = '_';
        }
        output[used++] = (char)c;
    }
    output[used] = '\0';
    while (used > 0 && (output[used - 1] == ' ' || output[used - 1] == '.')) {
        output[--used] = '\0';
    }
    size_t start = 0;
    while (output[start] == ' ' || output[start] == '.') {
        start++;
    }
    if (start > 0) {
        memmove(output, output + start, strlen(output + start) + 1);
    }
    if (output[0] == '\0' || strcmp(output, ".") == 0 || strcmp(output, "..") == 0) {
        snprintf(output, outputSize, "Downloaded Mod");
    }
}

static bool installer_swap_directory(const char *source, const char *destination, const char *backup,
                                     char *error, size_t errorSize, bool *keepBackup) {
    *keepBackup = false;
    bool hadDestination = fs_sys_path_exists(destination);
    if (hadDestination) {
        installer_remove_tree(backup);
        if (rename(destination, backup) != 0) {
            installer_error(error, errorSize, "Could not back up the existing mod folder");
            return false;
        }
    }
    if (rename(source, destination) != 0) {
        if (hadDestination && rename(backup, destination) != 0) {
            *keepBackup = true;
            installer_error(error, errorSize,
                            "Could not install the mod or restore the previous folder; previous files are in the temporary backup");
        } else {
            installer_error(error, errorSize, "Could not move the extracted mod into place");
        }
        return false;
    }
    if (hadDestination) {
        installer_remove_tree(backup);
    }
    return true;
}

bool mod_installer_install(const char *zipPath, const char *modName,
                           ModManagerInstallType *installType,
                           char *error, size_t errorSize) {
    if (error != NULL && errorSize > 0) {
        error[0] = '\0';
    }
    if (zipPath == NULL || installType == NULL) {
        installer_error(error, errorSize, "Invalid archive installation request");
        return false;
    }
    *installType = MOD_MANAGER_INSTALL_NONE;

    mz_zip_archive archive = { 0 };
    if (!mz_zip_reader_init_file(&archive, zipPath, 0)) {
        installer_error(error, errorSize, "The downloaded file is not a valid ZIP archive");
        return false;
    }

    char workRoot[SYS_MAX_PATH] = { 0 };
    char work[SYS_MAX_PATH] = { 0 };
    char generated[SYS_MAX_PATH] = { 0 };
    char backup[SYS_MAX_PATH] = { 0 };
    char targetRoot[SYS_MAX_PATH] = { 0 };
    char source[SYS_MAX_PATH] = { 0 };
    char destination[SYS_MAX_PATH] = { 0 };
    bool archiveOpen = true;
    bool keepBackup = false;
    static unsigned long sInstallCounter = 0;
#if defined(_WIN32)
    unsigned long processId = (unsigned long)_getpid();
#else
    unsigned long processId = (unsigned long)getpid();
#endif
    unsigned long id = (unsigned long)time(NULL) ^ (processId << 8) ^ (sInstallCounter++);

    const char *writeRoot = fs_get_write_path("/.mod_manager");
    if (writeRoot == NULL || snprintf(workRoot, sizeof(workRoot), "%s", writeRoot) >= (int)sizeof(workRoot) ||
        !installer_make_directories(workRoot) ||
        snprintf(work, sizeof(work), "%s/work_%lu", workRoot, id) >= (int)sizeof(work) ||
        snprintf(generated, sizeof(generated), "%s/generated_%lu", workRoot, id) >= (int)sizeof(generated) ||
        snprintf(backup, sizeof(backup), "%s/backup_%lu", workRoot, id) >= (int)sizeof(backup) ||
        !installer_make_directories(work)) {
        installer_error(error, errorSize, "Could not create the mod installation workspace");
        goto fail;
    }

    int entryCount = (int)mz_zip_reader_get_num_files(&archive);
    if (entryCount <= 0 || entryCount > INSTALLER_MAX_ENTRIES) {
        installer_error(error, errorSize, "The ZIP archive has an unsupported number of entries");
        goto fail;
    }

    bool hasLua = false;
    bool hasDynos = false;
    bool hasFiles = false;
    bool hasSlash = false;
    bool rootFile = false;
    bool multipleTop = false;
    bool hasRootMainLua = false;
    int fileEntries = 0;
    int mainLuaCount = 0;
    char standaloneLua[SYS_MAX_PATH] = { 0 };
    char mainLuaPath[SYS_MAX_PATH] = { 0 };
    char contentRoot[SYS_MAX_PATH] = { 0 };
    char contentSource[SYS_MAX_PATH] = { 0 };
    uint64_t totalSize = 0;
    char topFolder[SYS_MAX_PATH] = { 0 };

    /* Validate the complete archive before creating any destination files. */
    for (int i = 0; i < entryCount; i++) {
        mz_zip_archive_file_stat fileStat;
        if (!mz_zip_reader_file_stat(&archive, i, &fileStat)) {
            installer_error(error, errorSize, "Could not read ZIP entry %d", i);
            goto fail;
        }
        char normalized[SYS_MAX_PATH] = { 0 };
        if (!installer_normalize_entry(fileStat.m_filename, normalized, sizeof(normalized))) {
            installer_error(error, errorSize, "The ZIP contains an unsafe file path");
            goto fail;
        }
        if (installer_is_metadata_path(normalized)) {
            continue;
        }
        bool directory = mz_zip_reader_is_file_a_directory(&archive, i) != 0;
        const char *slash = strchr(normalized, '/');
        if (slash != NULL) {
            hasSlash = true;
        }
        size_t topLength = slash != NULL ? (size_t)(slash - normalized) : strlen(normalized);
        if (topLength == 0) {
            installer_error(error, errorSize, "The ZIP contains an empty folder name");
            goto fail;
        }
        if (topFolder[0] == '\0') {
            if (topLength >= sizeof(topFolder)) {
                installer_error(error, errorSize, "The ZIP folder name is too long");
                goto fail;
            }
            memcpy(topFolder, normalized, topLength);
            topFolder[topLength] = '\0';
        } else if (strlen(topFolder) != topLength || strncmp(topFolder, normalized, topLength) != 0) {
            multipleTop = true;
        }
        if (directory) {
            continue;
        }
        hasFiles = true;
        fileEntries++;
        if (slash == NULL) {
            rootFile = true;
            if (strcmp(normalized, "main.lua") == 0) {
                hasRootMainLua = true;
            }
            if (installer_path_is_lua(normalized)) {
                snprintf(standaloneLua, sizeof(standaloneLua), "%s", normalized);
            }
        }
        const char *baseName = strrchr(normalized, '/');
        baseName = baseName != NULL ? baseName + 1 : normalized;
        if (strcmp(baseName, "main.lua") == 0) {
            mainLuaCount++;
            if (mainLuaPath[0] == '\0') {
                snprintf(mainLuaPath, sizeof(mainLuaPath), "%s", normalized);
            }
        }
        if ((uint64_t)fileStat.m_uncomp_size > INSTALLER_MAX_TOTAL_SIZE - totalSize) {
            installer_error(error, errorSize, "The extracted mod would be too large");
            goto fail;
        }
        totalSize += (uint64_t)fileStat.m_uncomp_size;
        if (totalSize > INSTALLER_MAX_TOTAL_SIZE) {
            installer_error(error, errorSize, "The extracted mod would be too large");
            goto fail;
        }
        if (installer_path_is_lua(normalized)) {
            hasLua = true;
        } else if (installer_ends_case(normalized, ".tex") || installer_ends_case(normalized, ".png") ||
                   installer_ends_case(normalized, ".bin")) {
            hasDynos = true;
        }
    }

    if (!hasFiles || (!hasLua && !hasDynos)) {
        installer_error(error, errorSize, "The ZIP does not contain a supported Lua mod or DynOS pack");
        goto fail;
    }
    ModManagerInstallType type = hasLua ? MOD_MANAGER_INSTALL_LUA : MOD_MANAGER_INSTALL_DYNOS;

    bool singleFolder = hasSlash && !rootFile && !multipleTop && topFolder[0] != '\0';
    bool isStandaloneLua = type == MOD_MANAGER_INSTALL_LUA && fileEntries == 1 &&
                           standaloneLua[0] != '\0' && !hasRootMainLua;
    if (type == MOD_MANAGER_INSTALL_LUA && !isStandaloneLua) {
        if (mainLuaCount == 0) {
            installer_error(error, errorSize, "The Lua mod must contain main.lua");
            goto fail;
        }
        if (mainLuaCount > 1) {
            installer_error(error, errorSize, "The ZIP contains multiple main.lua files; choose a single mod archive");
            goto fail;
        }
        const char *mainSlash = strrchr(mainLuaPath, '/');
        if (mainSlash != NULL) {
            size_t rootLength = (size_t)(mainSlash - mainLuaPath);
            if (rootLength >= sizeof(contentRoot)) {
                installer_error(error, errorSize, "The mod content path is too long");
                goto fail;
            }
            memcpy(contentRoot, mainLuaPath, rootLength);
            contentRoot[rootLength] = '\0';
        }

        /* Do not silently discard another Lua mod next to the selected one. */
        if (contentRoot[0] != '\0') {
            size_t rootLength = strlen(contentRoot);
            for (int i = 0; i < entryCount; i++) {
                mz_zip_archive_file_stat fileStat;
                char normalized[SYS_MAX_PATH] = { 0 };
                if (!mz_zip_reader_file_stat(&archive, i, &fileStat) ||
                    !installer_normalize_entry(fileStat.m_filename, normalized, sizeof(normalized))) {
                    installer_error(error, errorSize, "Could not read ZIP entry %d", i);
                    goto fail;
                }
                if (installer_is_metadata_path(normalized) || mz_zip_reader_is_file_a_directory(&archive, i)) {
                    continue;
                }
                bool insideContentRoot = strncmp(normalized, contentRoot, rootLength) == 0 &&
                                         normalized[rootLength] == '/';
                if (installer_path_is_lua(normalized) && !insideContentRoot) {
                    installer_error(error, errorSize, "The ZIP contains Lua files outside the selected mod folder");
                    goto fail;
                }
            }
        }
    }

    const char *targetVirtualPath = type == MOD_MANAGER_INSTALL_LUA ? "/mods" : "/dynos/packs";
    const char *target = fs_get_write_path(targetVirtualPath);
    if (target == NULL || snprintf(targetRoot, sizeof(targetRoot), "%s", target) >= (int)sizeof(targetRoot) ||
        !installer_make_directories(targetRoot)) {
        installer_error(error, errorSize, "Could not create the mods destination folder");
        goto fail;
    }

    bool moveExtracted = false;
    if (isStandaloneLua) {
        if (!installer_join(source, sizeof(source), work, standaloneLua) ||
            !installer_join(destination, sizeof(destination), targetRoot, standaloneLua)) {
            installer_error(error, errorSize, "The mod path is too long");
            goto fail;
        }
    } else if (type == MOD_MANAGER_INSTALL_LUA) {
        const char *folderSource = modName;
        if (contentRoot[0] != '\0') {
            const char *rootSlash = strrchr(contentRoot, '/');
            folderSource = rootSlash != NULL ? rootSlash + 1 : contentRoot;
            if (!installer_join(contentSource, sizeof(contentSource), work, contentRoot)) {
                installer_error(error, errorSize, "The mod content path is too long");
                goto fail;
            }
        } else if (snprintf(contentSource, sizeof(contentSource), "%s", work) >= (int)sizeof(contentSource)) {
            installer_error(error, errorSize, "The mod content path is too long");
            goto fail;
        }
        char folderName[96] = { 0 };
        installer_sanitize_name(folderSource, folderName, sizeof(folderName));
        if (snprintf(source, sizeof(source), "%s", generated) >= (int)sizeof(source) ||
            !installer_join(destination, sizeof(destination), targetRoot, folderName)) {
            installer_error(error, errorSize, "The mod path is too long");
            goto fail;
        }
        moveExtracted = true;
    } else if (singleFolder) {
        if (!installer_join(source, sizeof(source), work, topFolder) ||
            !installer_join(destination, sizeof(destination), targetRoot, topFolder)) {
            installer_error(error, errorSize, "The mod path is too long");
            goto fail;
        }
    } else {
        char folderName[96] = { 0 };
        installer_sanitize_name(modName, folderName, sizeof(folderName));
        if (snprintf(source, sizeof(source), "%s", generated) >= (int)sizeof(source) ||
            snprintf(contentSource, sizeof(contentSource), "%s", work) >= (int)sizeof(contentSource) ||
            !installer_join(destination, sizeof(destination), targetRoot, folderName)) {
            installer_error(error, errorSize, "The mod path is too long");
            goto fail;
        }
        moveExtracted = true;
    }

    /* Extract only after every entry and the destination layout have been validated. */
    for (int i = 0; i < entryCount; i++) {
        mz_zip_archive_file_stat fileStat;
        char normalized[SYS_MAX_PATH] = { 0 };
        char outputPath[SYS_MAX_PATH] = { 0 };
        if (!mz_zip_reader_file_stat(&archive, i, &fileStat) ||
            !installer_normalize_entry(fileStat.m_filename, normalized, sizeof(normalized))) {
            installer_error(error, errorSize, "Could not prepare ZIP entry %d", i);
            goto fail;
        }
        if (installer_is_metadata_path(normalized)) {
            continue;
        }
        if (!installer_join(outputPath, sizeof(outputPath), work, normalized)) {
            installer_error(error, errorSize, "Could not prepare ZIP entry %d", i);
            goto fail;
        }
        if (mz_zip_reader_is_file_a_directory(&archive, i)) {
            if (!installer_make_directories(outputPath)) {
                installer_error(error, errorSize, "Could not create an extracted folder");
                goto fail;
            }
            continue;
        }
        if (!installer_make_parent_directories(outputPath) ||
            !mz_zip_reader_extract_to_file(&archive, (mz_uint)i, outputPath, 0)) {
            installer_error(error, errorSize, "Could not extract '%s'", normalized);
            goto fail;
        }
        struct stat outputStat;
        if (stat(outputPath, &outputStat) != 0 || (uint64_t)outputStat.st_size != (uint64_t)fileStat.m_uncomp_size) {
            installer_error(error, errorSize, "Extracted file '%s' has an unexpected size", normalized);
            goto fail;
        }
    }
    mz_zip_reader_end(&archive);
    archiveOpen = false;

    /* The layout is moved only after extraction, so extraction failures leave existing mods untouched. */
    if (moveExtracted) {
        const char *moveSource = contentSource[0] != '\0' ? contentSource : work;
        if (!installer_move_contents(moveSource, source, error, errorSize)) {
            goto fail;
        }
    }
    if (!installer_swap_directory(source, destination, backup, error, errorSize, &keepBackup)) {
        goto fail;
    }

    installer_remove_tree(work);
    installer_remove_tree(generated);
    if (!keepBackup) {
        installer_remove_tree(backup);
    }
    *installType = type;
    return true;

fail:
    if (archiveOpen) {
        mz_zip_reader_end(&archive);
    }
    installer_remove_tree(work);
    installer_remove_tree(generated);
    if (!keepBackup) {
        installer_remove_tree(backup);
    }
    return false;
}
