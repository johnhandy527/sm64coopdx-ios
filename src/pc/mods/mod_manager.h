#ifndef SM64_MOD_MANAGER_H
#define SM64_MOD_MANAGER_H

#include <stdbool.h>
#include <stddef.h>

#define MOD_MANAGER_MAX_MODS 32
#define MOD_MANAGER_MAX_FILES 16
#define MOD_MANAGER_URL_SIZE 1024
#define MOD_MANAGER_NAME_SIZE 192
#define MOD_MANAGER_VERSION_SIZE 64
#define MOD_MANAGER_AUTHOR_SIZE 128
#define MOD_MANAGER_DESCRIPTION_SIZE 512

typedef enum {
    MOD_MANAGER_STATUS_IDLE = 0,
    MOD_MANAGER_STATUS_LOADING,
    MOD_MANAGER_STATUS_CATALOG_READY,
    MOD_MANAGER_STATUS_FILES_READY,
    MOD_MANAGER_STATUS_DOWNLOADING,
    MOD_MANAGER_STATUS_INSTALLING,
    MOD_MANAGER_STATUS_COMPLETE,
    MOD_MANAGER_STATUS_ERROR,
} ModManagerStatus;

typedef enum {
    MOD_MANAGER_VIEW_CATALOG = 0,
    MOD_MANAGER_VIEW_FILES,
    MOD_MANAGER_VIEW_DOWNLOAD,
} ModManagerView;

typedef enum {
    MOD_MANAGER_INSTALL_NONE = 0,
    MOD_MANAGER_INSTALL_LUA,
    MOD_MANAGER_INSTALL_DYNOS,
} ModManagerInstallType;

typedef struct {
    char name[MOD_MANAGER_NAME_SIZE];
    char url[MOD_MANAGER_URL_SIZE];
    char version[MOD_MANAGER_VERSION_SIZE];
    char author[MOD_MANAGER_AUTHOR_SIZE];
    char description[MOD_MANAGER_DESCRIPTION_SIZE];
} ModManagerMod;

typedef struct {
    char name[MOD_MANAGER_NAME_SIZE];
    char url[MOD_MANAGER_URL_SIZE];
    char size[32];
} ModManagerFile;

typedef struct {
    ModManagerStatus status;
    ModManagerView view;
    int page;
    int modCount;
    ModManagerMod mods[MOD_MANAGER_MAX_MODS];
    int fileCount;
    ModManagerFile files[MOD_MANAGER_MAX_FILES];
    float progress;
    char statusText[256];
    char error[256];
    char selectedMod[MOD_MANAGER_NAME_SIZE];
    char downloadedFile[MOD_MANAGER_NAME_SIZE];
    ModManagerInstallType installType;
} ModManagerSnapshot;

void mod_manager_init(void);
void mod_manager_poll(void);
bool mod_manager_is_busy(void);
void mod_manager_get_snapshot(ModManagerSnapshot *snapshot);

bool mod_manager_request_catalog(const char *query, int page, char *error, size_t errorSize);
bool mod_manager_request_files(const char *modUrl, const char *modName, char *error, size_t errorSize);
bool mod_manager_request_download(const char *fileUrl, const char *fileName, char *error, size_t errorSize);

#endif
