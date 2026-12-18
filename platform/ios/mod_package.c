#include "mod_package.h"
#include "pc/utils/miniz/miniz.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_ENTRIES 4096
#define MAX_EXPANDED_BYTES (128 * 1024 * 1024)
#define ENTRY_PATH_SIZE 1024
#define OUTPUT_PATH_SIZE 4096

static bool read_entry(mz_zip_archive *zip, mz_uint index, char *name, mz_zip_archive_file_stat *stat) {
    mz_uint len = mz_zip_reader_get_filename(zip, index, name, ENTRY_PATH_SIZE);
    if (len < 2 || len > ENTRY_PATH_SIZE || strlen(name) + 1 != len ||
        !mz_zip_reader_file_stat(zip, index, stat) || !stat->m_is_supported) {
        return false;
    }

    // Only create regular files/directories. Reject Unix links and special files.
    unsigned int mode = (stat->m_external_attr >> 16) & S_IFMT;
    if (mode && mode != (stat->m_is_directory ? S_IFDIR : S_IFREG)) {
        return false;
    }

    const char *start = name;
    for (const char *p = name; ; ++p) {
        if (*p == '/' || *p == '\0') {
            size_t size = p - start;
            if (!size || size > 255 || (size == 1 && start[0] == '.') ||
                (size == 2 && start[0] == '.' && start[1] == '.')) {
                return false;
            }
            if (!*p || (stat->m_is_directory && !p[1])) { return true; }
            start = p + 1;
        } else if (*p == '\\' || *p == ':' || (unsigned char)*p < 32 || *p == 127) {
            return false;
        }
    }
}

static bool make_directory(const char *path) {
    struct stat st;
    return mkdir(path, 0700) == 0 ||
           (errno == EEXIST && lstat(path, &st) == 0 && S_ISDIR(st.st_mode));
}

static bool extract_entry(mz_zip_archive *zip, mz_uint index, const char *staging,
                          const char *name, bool directory) {
    char path[OUTPUT_PATH_SIZE];
    int size = snprintf(path, sizeof(path), "%s/%s", staging, name);
    if (size < 0 || (size_t)size >= sizeof(path)) { return false; }
    for (char *p = path + strlen(staging) + 1; *p; ++p) {
        if (*p != '/') { continue; }
        *p = '\0';
        if (!make_directory(path)) { return false; }
        *p = '/';
    }
    if (directory) { return make_directory(path); }

    // Exclusive create also rejects case-insensitive collisions on iOS.
    FILE *file = fopen(path, "wbx");
    if (!file) { return false; }
    bool ok = mz_zip_reader_extract_to_cfile(zip, index, file, 0);
    return fclose(file) == 0 && ok;
}

static bool is_metadata(const char *path) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    return !strncmp(path, "__MACOSX/", 10) || !strcmp(base, ".DS_Store");
}

bool ios_mod_extract_zip(const char *archive, const char *staging) {
    mz_zip_archive zip = { 0 };
    if (!mz_zip_reader_init_file(&zip, archive, 0)) { return false; }

    bool ok = false;
    mz_uint count = mz_zip_reader_get_num_files(&zip);
    if (!count || count > MAX_ENTRIES) { goto done; }

    char name[ENTRY_PATH_SIZE];
    char root[ENTRY_PATH_SIZE] = { 0 };
    size_t root_len = sizeof(root);
    mz_uint single_lua = 0;
    unsigned int lua_count = 0;
    bool ambiguous = false;
    mz_uint64 total = 0;
    mz_zip_archive_file_stat stat;

    for (mz_uint i = 0; i < count; ++i) {
        if (!read_entry(&zip, i, name, &stat) || stat.m_uncomp_size > MAX_EXPANDED_BYTES - total) {
            goto done;
        }
        total += stat.m_uncomp_size;
        if (stat.m_is_directory || is_metadata(name)) { continue; }

        const char *base = strrchr(name, '/');
        base = base ? base + 1 : name;
        const char *ext = strrchr(base, '.');
        if (!ext || strcmp(ext, ".lua")) { continue; }
        lua_count++;
        single_lua = i;
        if (strcmp(base, "main.lua")) { continue; }

        size_t len = base - name;
        if (len < root_len) {
            memcpy(root, name, len);
            root[len] = '\0';
            root_len = len;
            ambiguous = false;
        } else if (len == root_len && strncmp(root, name, len)) {
            ambiguous = true;
        }
    }

    if (ambiguous || (root_len == sizeof(root) && lua_count != 1)) { goto done; }
    // A ZIP that contains just one Lua script may omit main.lua.
    bool rename_lua = root_len == sizeof(root);
    if (rename_lua) {
        if (!read_entry(&zip, single_lua, name, &stat)) { goto done; }
        const char *separator = strrchr(name, '/');
        root_len = separator ? (size_t)(separator + 1 - name) : 0;
        memcpy(root, name, root_len);
        root[root_len] = '\0';
    }

    for (mz_uint i = 0; i < count; ++i) {
        if (!read_entry(&zip, i, name, &stat)) { goto done; }
        if (is_metadata(name)) { continue; }
        if (strncmp(name, root, root_len)) {
            const char *base = strrchr(name, '/');
            if (!stat.m_is_directory && !strcmp(base ? base + 1 : name, "main.lua")) {
                goto done;
            }
            continue;
        }
        if (!name[root_len]) { continue; }
        const char *relative = rename_lua && i == single_lua ? "main.lua" : name + root_len;
        if (!extract_entry(&zip, i, staging, relative, stat.m_is_directory)) { goto done; }
    }
    ok = true;

done:
    mz_zip_reader_end(&zip);
    return ok;
}
