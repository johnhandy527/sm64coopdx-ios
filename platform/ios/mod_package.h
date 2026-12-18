#ifndef IOS_MOD_PACKAGE_H
#define IOS_MOD_PACKAGE_H

#include <stdbool.h>

#define IOS_MOD_MAX_DOWNLOAD (64 * 1024 * 1024)

// Extract one Lua mod into an empty, private staging directory. The caller
// discards the entire staging directory on failure and publishes it on success.
bool ios_mod_extract_zip(const char *archive, const char *staging);

#endif
