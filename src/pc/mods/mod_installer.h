#ifndef SM64_MOD_INSTALLER_H
#define SM64_MOD_INSTALLER_H

#include <stdbool.h>
#include <stddef.h>
#include "mod_manager.h"

/* Install a downloaded ZIP after validating and staging every archive entry. */
bool mod_installer_install(const char *zipPath, const char *modName,
                           ModManagerInstallType *installType,
                           char *error, size_t errorSize);

#endif
