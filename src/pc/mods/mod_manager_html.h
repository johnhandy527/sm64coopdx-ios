#ifndef SM64_MOD_MANAGER_HTML_H
#define SM64_MOD_MANAGER_HTML_H

#include <stdbool.h>
#include <stddef.h>
#include "mod_manager.h"

bool mod_manager_html_parse_catalog(const char *html, ModManagerMod *mods, int maxMods,
                                    int *count, char *error, size_t errorSize);
bool mod_manager_html_parse_files(const char *html, ModManagerFile *files, int maxFiles,
                                  int *count, char *error, size_t errorSize);

#endif
