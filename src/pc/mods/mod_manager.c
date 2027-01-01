#include "mod_manager.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include "mod_installer.h"
#include "mod_manager_html.h"
#include "pc/fs/fs.h"
#include "pc/platform.h"
#include "pc/platform_http.h"

#define MOD_MANAGER_BASE_URL "https://mods.sm64coopdx.com"

typedef enum {
    MOD_MANAGER_JOB_CATALOG = 0,
    MOD_MANAGER_JOB_FILES,
    MOD_MANAGER_JOB_DOWNLOAD,
} ModManagerJobType;

typedef struct {
    ModManagerJobType type;
    char url[MOD_MANAGER_URL_SIZE];
    char query[256];
    char fileName[MOD_MANAGER_NAME_SIZE];
    char installName[MOD_MANAGER_NAME_SIZE];
    int page;
    ModManagerSnapshot result;
} ModManagerJob;

static pthread_mutex_t sModManagerMutex = PTHREAD_MUTEX_INITIALIZER;
static ModManagerSnapshot sModManagerSnapshot = { 0 };
static ModManagerJob *sModManagerJob = NULL;
static pthread_t sModManagerThread;
static bool sModManagerThreadActive = false;
static bool sModManagerInitialized = false;

static bool mod_manager_url_encode(const char *input, char *output, size_t outputSize);

static void mod_manager_copy_error(char *error, size_t errorSize, const char *message) {
    if (error != NULL && errorSize > 0) {
        snprintf(error, errorSize, "%s", message);
    }
}

static bool mod_manager_copy_text(char *destination, size_t destinationSize, const char *source) {
    if (source == NULL || strlen(source) >= destinationSize) {
        return false;
    }
    snprintf(destination, destinationSize, "%s", source);
    return true;
}

void mod_manager_init(void) {
    pthread_mutex_lock(&sModManagerMutex);
    if (!sModManagerInitialized) {
        memset(&sModManagerSnapshot, 0, sizeof(sModManagerSnapshot));
        sModManagerSnapshot.status = MOD_MANAGER_STATUS_IDLE;
        sModManagerSnapshot.view = MOD_MANAGER_VIEW_CATALOG;
        sModManagerSnapshot.page = 1;
        sModManagerInitialized = true;
    }
    pthread_mutex_unlock(&sModManagerMutex);
}

static bool mod_manager_status_is_busy(ModManagerStatus status) {
    return status == MOD_MANAGER_STATUS_LOADING || status == MOD_MANAGER_STATUS_DOWNLOADING ||
           status == MOD_MANAGER_STATUS_INSTALLING;
}

bool mod_manager_is_busy(void) {
    pthread_mutex_lock(&sModManagerMutex);
    bool busy = mod_manager_status_is_busy(sModManagerSnapshot.status);
    pthread_mutex_unlock(&sModManagerMutex);
    return busy;
}

void mod_manager_poll(void) {
    pthread_mutex_lock(&sModManagerMutex);
    bool active = sModManagerThreadActive;
    bool busy = mod_manager_status_is_busy(sModManagerSnapshot.status);
    pthread_t thread = sModManagerThread;
    ModManagerJob *job = sModManagerJob;
    pthread_mutex_unlock(&sModManagerMutex);

    if (active && !busy && job != NULL) {
        pthread_join(thread, NULL);
        pthread_mutex_lock(&sModManagerMutex);
        if (sModManagerJob == job) {
            sModManagerJob = NULL;
            sModManagerThreadActive = false;
        }
        pthread_mutex_unlock(&sModManagerMutex);
        free(job);
    }
}

void mod_manager_get_snapshot(ModManagerSnapshot *snapshot) {
    if (snapshot == NULL) {
        return;
    }
    pthread_mutex_lock(&sModManagerMutex);
    *snapshot = sModManagerSnapshot;
    pthread_mutex_unlock(&sModManagerMutex);
}

static void mod_manager_finish_job(ModManagerJob *job, ModManagerStatus status, const char *error) {
    job->result.status = status;
    if (status == MOD_MANAGER_STATUS_ERROR) {
        const char *message = error != NULL && error[0] != '\0' ? error : "Mod Manager request failed";
        snprintf(job->result.error, sizeof(job->result.error), "%s", message);
        snprintf(job->result.statusText, sizeof(job->result.statusText), "Mod Manager error");
    }
    pthread_mutex_lock(&sModManagerMutex);
    if (sModManagerJob == job) {
        sModManagerSnapshot = job->result;
    }
    pthread_mutex_unlock(&sModManagerMutex);
}

static void mod_manager_download_progress(void *userdata, uint64_t downloaded, uint64_t total) {
    ModManagerJob *job = (ModManagerJob *)userdata;
    float progress = total > 0 ? (float)downloaded / (float)total : 0.0f;
    if (progress > 1.0f) {
        progress = 1.0f;
    }
    pthread_mutex_lock(&sModManagerMutex);
    if (sModManagerJob == job && sModManagerSnapshot.status == MOD_MANAGER_STATUS_DOWNLOADING) {
        sModManagerSnapshot.progress = progress;
        if (total > 0) {
            snprintf(sModManagerSnapshot.statusText, sizeof(sModManagerSnapshot.statusText),
                     "Downloading %s: %d%%", job->fileName, (int)(progress * 100.0f));
        } else {
            snprintf(sModManagerSnapshot.statusText, sizeof(sModManagerSnapshot.statusText),
                     "Downloading %s", job->fileName);
        }
    }
    pthread_mutex_unlock(&sModManagerMutex);
}

static void mod_manager_set_installing(ModManagerJob *job) {
    pthread_mutex_lock(&sModManagerMutex);
    if (sModManagerJob == job) {
        sModManagerSnapshot.status = MOD_MANAGER_STATUS_INSTALLING;
        sModManagerSnapshot.progress = 0.95f;
        snprintf(sModManagerSnapshot.statusText, sizeof(sModManagerSnapshot.statusText),
                 "Installing %s", job->fileName);
    }
    pthread_mutex_unlock(&sModManagerMutex);
}

static bool mod_manager_find_search_id(const char *html, char *id, size_t idSize) {
    const char *p = html;
    while ((p = strstr(p, "/search/")) != NULL) {
        const char *start = p + 8;
        if (isdigit((unsigned char)*start)) {
            const char *end = start;
            while (isdigit((unsigned char)*end)) {
                end++;
            }
            if (end > start && (*end == '/' || *end == '?' || *end == '#' || *end == '"' || *end == '\'')) {
                size_t length = (size_t)(end - start);
                if (length > 0 && length < idSize) {
                    memcpy(id, start, length);
                    id[length] = '\0';
                    return true;
                }
            }
        }
        p = start;
    }
    return false;
}

static void mod_manager_run_catalog(ModManagerJob *job) {
    char *html = NULL;
    size_t size = 0;
    char error[256] = { 0 };
    if (!platform_http_get(job->url, &html, &size, error, sizeof(error))) {
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, error);
        return;
    }

    /* XenForo drops page on the initial search-form redirect. Discover its
       search ID, then request the paginated result URL explicitly. */
    if (job->page > 1 && job->query[0] != '\0') {
        char searchId[32] = { 0 };
        if (mod_manager_find_search_id(html, searchId, sizeof(searchId))) {
            char encoded[1024] = { 0 };
            char pageUrl[MOD_MANAGER_URL_SIZE] = { 0 };
            int written = mod_manager_url_encode(job->query, encoded, sizeof(encoded)) ?
                snprintf(pageUrl, sizeof(pageUrl),
                         "%s/search/%s/?q=%s&t=resource&o=date&page=%d",
                         MOD_MANAGER_BASE_URL, searchId, encoded, job->page) : -1;
            if (written < 0 || written >= (int)sizeof(pageUrl)) {
                free(html);
                mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, "The search URL is too long");
                return;
            }
            char *pageHtml = NULL;
            size_t pageSize = 0;
            if (!platform_http_get(pageUrl, &pageHtml, &pageSize, error, sizeof(error))) {
                free(html);
                mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, error);
                return;
            }
            free(html);
            html = pageHtml;
        }
    }

    int count = 0;
    if (!mod_manager_html_parse_catalog(html, job->result.mods, MOD_MANAGER_MAX_MODS,
                                        &count, error, sizeof(error))) {
        free(html);
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, error);
        return;
    }
    free(html);
    job->result.modCount = count;
    job->result.fileCount = 0;
    job->result.page = job->page;
    job->result.progress = 1.0f;
    snprintf(job->result.statusText, sizeof(job->result.statusText),
             count > 0 ? "Mod catalog loaded" : "No mods found");
    mod_manager_finish_job(job, MOD_MANAGER_STATUS_CATALOG_READY, NULL);
}

static void mod_manager_run_files(ModManagerJob *job) {
    char *html = NULL;
    size_t size = 0;
    char error[256] = { 0 };
    if (!platform_http_get(job->url, &html, &size, error, sizeof(error))) {
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, error);
        return;
    }
    int count = 0;
    if (!mod_manager_html_parse_files(html, job->result.files, MOD_MANAGER_MAX_FILES,
                                      &count, error, sizeof(error))) {
        free(html);
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, error);
        return;
    }
    free(html);
    job->result.fileCount = count;
    job->result.progress = 1.0f;
    snprintf(job->result.statusText, sizeof(job->result.statusText), "Choose a file to download");
    mod_manager_finish_job(job, MOD_MANAGER_STATUS_FILES_READY, NULL);
}

static void mod_manager_run_download(ModManagerJob *job) {
    char root[SYS_MAX_PATH] = { 0 };
    char partPath[SYS_MAX_PATH] = { 0 };
    const char *writeRoot = fs_get_write_path("/.mod_manager");
    static unsigned long sDownloadCounter = 0;
#if defined(_WIN32)
    unsigned long processId = (unsigned long)_getpid();
#else
    unsigned long processId = (unsigned long)getpid();
#endif
    unsigned long id = (unsigned long)time(NULL) ^ (processId << 8) ^ (sDownloadCounter++);
    if (writeRoot == NULL || snprintf(root, sizeof(root), "%s", writeRoot) >= (int)sizeof(root)) {
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, "Could not locate the temporary download folder");
        return;
    }
    if (!fs_sys_dir_exists(root) && !fs_sys_mkdir(root)) {
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, "Could not create the temporary download folder");
        return;
    }
    if (snprintf(partPath, sizeof(partPath), "%s/download_%lu.part", root, id) >= (int)sizeof(partPath)) {
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, "The temporary download path is too long");
        return;
    }

    char error[256] = { 0 };
    if (!platform_http_download(job->url, partPath, mod_manager_download_progress, job, error, sizeof(error))) {
        remove(partPath);
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, error);
        return;
    }

    mod_manager_set_installing(job);
    ModManagerInstallType installType = MOD_MANAGER_INSTALL_NONE;
    if (!mod_installer_install(partPath, job->installName, &installType, error, sizeof(error))) {
        remove(partPath);
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR, error);
        return;
    }
    job->result.installType = installType;
    job->result.progress = 1.0f;
    if (remove(partPath) != 0 && errno != ENOENT) {
        mod_manager_finish_job(job, MOD_MANAGER_STATUS_ERROR,
                               "Installed, but the temporary ZIP could not be removed");
        return;
    }
    snprintf(job->result.statusText, sizeof(job->result.statusText), "%s installed", job->fileName);
    mod_manager_finish_job(job, MOD_MANAGER_STATUS_COMPLETE, NULL);
}

static void *mod_manager_thread_main(void *userdata) {
    ModManagerJob *job = (ModManagerJob *)userdata;
    switch (job->type) {
        case MOD_MANAGER_JOB_CATALOG:
            mod_manager_run_catalog(job);
            break;
        case MOD_MANAGER_JOB_FILES:
            mod_manager_run_files(job);
            break;
        case MOD_MANAGER_JOB_DOWNLOAD:
            mod_manager_run_download(job);
            break;
    }
    return NULL;
}

static bool mod_manager_start_job(ModManagerJobType type, const char *url, const char *query,
                                  const char *fileName, const char *modName, int page,
                                  char *error, size_t errorSize) {
    mod_manager_poll();
    pthread_mutex_lock(&sModManagerMutex);
    if (sModManagerThreadActive || mod_manager_status_is_busy(sModManagerSnapshot.status)) {
        pthread_mutex_unlock(&sModManagerMutex);
        mod_manager_copy_error(error, errorSize, "Another Mod Manager task is already running");
        return false;
    }
    pthread_mutex_unlock(&sModManagerMutex);

    ModManagerJob *job = (ModManagerJob *)calloc(1, sizeof(ModManagerJob));
    if (job == NULL) {
        mod_manager_copy_error(error, errorSize, "Out of memory");
        return false;
    }
    job->type = type;
    job->page = page;
    if (!mod_manager_copy_text(job->url, sizeof(job->url), url) ||
        (query != NULL && !mod_manager_copy_text(job->query, sizeof(job->query), query)) ||
        (fileName != NULL && !mod_manager_copy_text(job->fileName, sizeof(job->fileName), fileName)) ||
        (modName != NULL && !mod_manager_copy_text(job->installName, sizeof(job->installName), modName))) {
        free(job);
        mod_manager_copy_error(error, errorSize, "The Mod Manager request is too long");
        return false;
    }

    job->result.view = type == MOD_MANAGER_JOB_CATALOG ? MOD_MANAGER_VIEW_CATALOG :
                       (type == MOD_MANAGER_JOB_FILES ? MOD_MANAGER_VIEW_FILES : MOD_MANAGER_VIEW_DOWNLOAD);
    job->result.page = page;
    job->result.status = type == MOD_MANAGER_JOB_DOWNLOAD ? MOD_MANAGER_STATUS_DOWNLOADING : MOD_MANAGER_STATUS_LOADING;
    if (fileName != NULL) {
        snprintf(job->result.downloadedFile, sizeof(job->result.downloadedFile), "%s", fileName);
    }
    if (type == MOD_MANAGER_JOB_FILES && modName != NULL) {
        snprintf(job->result.selectedMod, sizeof(job->result.selectedMod), "%s", modName);
    }
    if (type == MOD_MANAGER_JOB_CATALOG) {
        snprintf(job->result.statusText, sizeof(job->result.statusText), "Loading mod catalog");
    } else if (type == MOD_MANAGER_JOB_FILES) {
        snprintf(job->result.statusText, sizeof(job->result.statusText), "Loading download options");
    } else {
        snprintf(job->result.statusText, sizeof(job->result.statusText), "Downloading %s", fileName);
    }

    pthread_mutex_lock(&sModManagerMutex);
    if (type != MOD_MANAGER_JOB_CATALOG) {
        job->result.modCount = sModManagerSnapshot.modCount;
        memcpy(job->result.mods, sModManagerSnapshot.mods, sizeof(job->result.mods));
        if (type == MOD_MANAGER_JOB_FILES && modName != NULL) {
            snprintf(job->result.selectedMod, sizeof(job->result.selectedMod), "%s", modName);
        } else {
            snprintf(job->result.selectedMod, sizeof(job->result.selectedMod), "%s", sModManagerSnapshot.selectedMod);
        }
    }
    if (type == MOD_MANAGER_JOB_DOWNLOAD) {
        job->result.fileCount = sModManagerSnapshot.fileCount;
        memcpy(job->result.files, sModManagerSnapshot.files, sizeof(job->result.files));
    }
    sModManagerJob = job;
    sModManagerThreadActive = true;
    sModManagerSnapshot = job->result;
    /* Keep polling from observing the job before its thread handle is valid. */
    int result = pthread_create(&sModManagerThread, NULL, mod_manager_thread_main, job);
    if (result != 0) {
        sModManagerThreadActive = false;
        sModManagerJob = NULL;
        sModManagerSnapshot.status = MOD_MANAGER_STATUS_ERROR;
        snprintf(sModManagerSnapshot.error, sizeof(sModManagerSnapshot.error), "Could not start the download thread");
    }
    pthread_mutex_unlock(&sModManagerMutex);
    if (result != 0) {
        free(job);
        mod_manager_copy_error(error, errorSize, "Could not start the download thread");
        return false;
    }
    return true;
}

static bool mod_manager_url_encode(const char *input, char *output, size_t outputSize) {
    static const char hex[] = "0123456789ABCDEF";
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)input; *p != '\0'; p++) {
        unsigned char c = *p;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            if (used + 1 >= outputSize) {
                return false;
            }
            output[used++] = (char)c;
        } else {
            if (used + 3 >= outputSize) {
                return false;
            }
            output[used++] = '%';
            output[used++] = hex[c >> 4];
            output[used++] = hex[c & 15];
        }
    }
    output[used] = '\0';
    return true;
}

static bool mod_manager_valid_mod_url(const char *url) {
    size_t baseLength = strlen(MOD_MANAGER_BASE_URL);
    if (url == NULL || strncmp(url, MOD_MANAGER_BASE_URL, baseLength) != 0 ||
        strncmp(url + baseLength, "/mods/", 6) != 0 || strstr(url, "..") != NULL ||
        strchr(url, '?') != NULL || strchr(url, '#') != NULL) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)url; *p != '\0'; p++) {
        if (*p < 32 || *p == 127 || isspace(*p)) {
            return false;
        }
    }
    return true;
}

static bool mod_manager_has_zip_extension(const char *name) {
    size_t length = strlen(name);
    return length >= 4 && name[length - 4] == '.' &&
           tolower((unsigned char)name[length - 3]) == 'z' &&
           tolower((unsigned char)name[length - 2]) == 'i' &&
           tolower((unsigned char)name[length - 1]) == 'p';
}

static bool mod_manager_valid_download_url(const char *url) {
    size_t baseLength = strlen(MOD_MANAGER_BASE_URL);
    if (url == NULL || strncmp(url, MOD_MANAGER_BASE_URL, baseLength) != 0 ||
        strncmp(url + baseLength, "/mods/", 6) != 0 || strstr(url, "..") != NULL ||
        strstr(url, "/download") == NULL || strstr(url, "file=") == NULL) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)url; *p != '\0'; p++) {
        if (*p < 32 || *p == 127 || isspace(*p)) {
            return false;
        }
    }
    return true;
}

bool mod_manager_request_catalog(const char *query, int page, char *error, size_t errorSize) {
    if (error != NULL && errorSize > 0) {
        error[0] = '\0';
    }
    if (query == NULL || page < 1 || strlen(query) >= 256) {
        mod_manager_copy_error(error, errorSize, "Invalid catalog search");
        return false;
    }
    char encoded[1024] = { 0 };
    char url[MOD_MANAGER_URL_SIZE] = { 0 };
    if (!mod_manager_url_encode(query, encoded, sizeof(encoded))) {
        mod_manager_copy_error(error, errorSize, "The search text is too long");
        return false;
    }
    int written;
    if (query[0] == '\0') {
        written = snprintf(url, sizeof(url), "%s/mods/?page=%d", MOD_MANAGER_BASE_URL, page);
    } else {
        written = snprintf(url, sizeof(url),
                           "%s/search/search?keywords=%s&constraints=%%7B%%22search_type%%22%%3A%%22resource%%22%%7D",
                           MOD_MANAGER_BASE_URL, encoded);
    }
    if (written < 0 || written >= (int)sizeof(url)) {
        mod_manager_copy_error(error, errorSize, "The catalog URL is too long");
        return false;
    }
    return mod_manager_start_job(MOD_MANAGER_JOB_CATALOG, url, query, NULL, NULL, page, error, errorSize);
}

bool mod_manager_request_files(const char *modUrl, const char *modName, char *error, size_t errorSize) {
    if (error != NULL && errorSize > 0) {
        error[0] = '\0';
    }
    if (!mod_manager_valid_mod_url(modUrl) || modName == NULL || modName[0] == '\0') {
        mod_manager_copy_error(error, errorSize, "Invalid mod URL");
        return false;
    }
    char url[MOD_MANAGER_URL_SIZE] = { 0 };
    int written = snprintf(url, sizeof(url), "%s%sdownload", modUrl,
                           modUrl[strlen(modUrl) - 1] == '/' ? "" : "/");
    if (written < 0 || written >= (int)sizeof(url)) {
        mod_manager_copy_error(error, errorSize, "The mod URL is too long");
        return false;
    }
    return mod_manager_start_job(MOD_MANAGER_JOB_FILES, url, NULL, NULL, modName, 0, error, errorSize);
}

bool mod_manager_request_download(const char *fileUrl, const char *fileName, char *error, size_t errorSize) {
    if (error != NULL && errorSize > 0) {
        error[0] = '\0';
    }
    if (!mod_manager_valid_download_url(fileUrl) || fileName == NULL || fileName[0] == '\0') {
        mod_manager_copy_error(error, errorSize, "Invalid download URL");
        return false;
    }
    if (!mod_manager_has_zip_extension(fileName)) {
        mod_manager_copy_error(error, errorSize, "Only ZIP downloads are supported");
        return false;
    }
    char installName[MOD_MANAGER_NAME_SIZE] = { 0 };
    snprintf(installName, sizeof(installName), "%s", fileName);
    char *extension = strrchr(installName, '.');
    if (extension != NULL) {
        *extension = '\0';
    }
    return mod_manager_start_job(MOD_MANAGER_JOB_DOWNLOAD, fileUrl, NULL, fileName, installName, 0,
                                 error, errorSize);
}
