#ifndef SM64_PLATFORM_HTTP_H
#define SM64_PLATFORM_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*PlatformHttpProgressCallback)(void *userdata, uint64_t downloaded, uint64_t total);

/* Fetch an HTML/text response. The returned buffer is allocated with malloc. */
bool platform_http_get(const char *url, char **data, size_t *size, char *error, size_t errorSize);

/* Stream a response to path. The caller is responsible for validating the URL and destination. */
bool platform_http_download(const char *url, const char *path, PlatformHttpProgressCallback callback,
                            void *userdata, char *error, size_t errorSize);

#endif
