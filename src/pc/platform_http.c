#include "platform_http.h"

#if !defined(TARGET_IOS)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HTTP_TEXT_LIMIT (16U * 1024U * 1024U)

typedef size_t (*HttpWriteCallback)(void *userdata, const void *data, size_t size);

static void http_set_error(char *error, size_t errorSize, const char *message) {
    if (error != NULL && errorSize > 0) {
        snprintf(error, errorSize, "%s", message != NULL ? message : "Network request failed");
    }
}

#if defined(_WIN32)

#include <windows.h>
#include <wininet.h>

typedef struct {
    HttpWriteCallback writeCallback;
    void *userdata;
    PlatformHttpProgressCallback progressCallback;
    void *progressUserdata;
} WindowsHttpContext;

static bool windows_http_perform(const char *url, HttpWriteCallback writeCallback, void *userdata,
                                 PlatformHttpProgressCallback progressCallback, void *progressUserdata,
                                 char *error, size_t errorSize) {
    HINTERNET internet = InternetOpenA("sm64coopdx-mod-manager", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
    if (internet == NULL) {
        http_set_error(error, errorSize, "Could not initialize the Windows network client");
        return false;
    }

    HINTERNET request = InternetOpenUrlA(internet, url, NULL, 0,
                                         INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE, 0);
    if (request == NULL) {
        http_set_error(error, errorSize, "Could not open the HTTPS URL");
        InternetCloseHandle(internet);
        return false;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (HttpQueryInfoA(request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
                       &status, &statusSize, NULL) && (status < 200 || status >= 300)) {
        char message[128];
        snprintf(message, sizeof(message), "Website returned HTTP %lu", (unsigned long)status);
        http_set_error(error, errorSize, message);
        InternetCloseHandle(request);
        InternetCloseHandle(internet);
        return false;
    }

    DWORD total = 0;
    DWORD totalSize = sizeof(total);
    if (!HttpQueryInfoA(request, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER,
                        &total, &totalSize, NULL)) {
        total = 0;
    }

    WindowsHttpContext context = {
        .writeCallback = writeCallback,
        .userdata = userdata,
        .progressCallback = progressCallback,
        .progressUserdata = progressUserdata,
    };
    uint64_t downloaded = 0;
    bool success = true;
    char buffer[16384];

    for (;;) {
        DWORD bytesRead = 0;
        if (!InternetReadFile(request, buffer, sizeof(buffer), &bytesRead)) {
            http_set_error(error, errorSize, "Failed while reading the website response");
            success = false;
            break;
        }
        if (bytesRead == 0) {
            break;
        }
        if (context.writeCallback(context.userdata, buffer, bytesRead) != bytesRead) {
            http_set_error(error, errorSize, "Could not save the website response");
            success = false;
            break;
        }
        downloaded += bytesRead;
        if (progressCallback != NULL) {
            progressCallback(progressUserdata, downloaded, total);
        }
    }

    InternetCloseHandle(request);
    InternetCloseHandle(internet);
    return success;
}

#else

#include <curl/curl.h>

typedef struct {
    HttpWriteCallback writeCallback;
    void *userdata;
    PlatformHttpProgressCallback progressCallback;
    void *progressUserdata;
} CurlHttpContext;

static size_t curl_http_write(char *data, size_t size, size_t count, void *userdata) {
    size_t bytes = size * count;
    CurlHttpContext *context = (CurlHttpContext *)userdata;
    if (bytes == 0) {
        return 0;
    }
    return context->writeCallback(context->userdata, data, bytes);
}

static int curl_http_progress(void *userdata, curl_off_t total, curl_off_t downloaded,
                              curl_off_t uploadTotal, curl_off_t uploaded) {
    (void)uploadTotal;
    (void)uploaded;
    CurlHttpContext *context = (CurlHttpContext *)userdata;
    if (context->progressCallback != NULL) {
        context->progressCallback(context->progressUserdata,
                                  downloaded > 0 ? (uint64_t)downloaded : 0,
                                  total > 0 ? (uint64_t)total : 0);
    }
    return 0;
}

static bool curl_http_perform(const char *url, HttpWriteCallback writeCallback, void *userdata,
                              PlatformHttpProgressCallback progressCallback, void *progressUserdata,
                              long timeout, char *error, size_t errorSize) {
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        http_set_error(error, errorSize, "Could not initialize libcurl");
        return false;
    }

    CURL *curl = curl_easy_init();
    if (curl == NULL) {
        http_set_error(error, errorSize, "Could not initialize the HTTPS request");
        return false;
    }

    CurlHttpContext context = {
        .writeCallback = writeCallback,
        .userdata = userdata,
        .progressCallback = progressCallback,
        .progressUserdata = progressUserdata,
    };
    char curlError[CURL_ERROR_SIZE] = { 0 };

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "sm64coopdx-mod-manager/1.0");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, curlError);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_http_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &context);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curl_http_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &context);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif

    CURLcode result = curl_easy_perform(curl);
    bool success = result == CURLE_OK;
    if (!success) {
        http_set_error(error, errorSize,
                       curlError[0] != '\0' ? curlError : curl_easy_strerror(result));
    } else {
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        if (status < 200 || status >= 300) {
            char message[128];
            snprintf(message, sizeof(message), "Website returned HTTP %ld", status);
            http_set_error(error, errorSize, message);
            success = false;
        }
    }

    curl_easy_cleanup(curl);
    return success;
}

#endif

typedef struct {
    char *data;
    size_t size;
    size_t capacity;
} HttpTextBuffer;

static size_t http_text_write(void *userdata, const void *data, size_t size) {
    HttpTextBuffer *buffer = (HttpTextBuffer *)userdata;
    if (size > HTTP_TEXT_LIMIT - buffer->size) {
        return 0;
    }
    size_t required = buffer->size + size + 1;
    if (required > buffer->capacity) {
        size_t capacity = buffer->capacity == 0 ? 8192 : buffer->capacity;
        while (capacity < required) {
            if (capacity > HTTP_TEXT_LIMIT + 1) {
                return 0;
            }
            capacity *= 2;
        }
        char *newData = (char *)realloc(buffer->data, capacity);
        if (newData == NULL) {
            return 0;
        }
        buffer->data = newData;
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
    buffer->data[buffer->size] = '\0';
    return size;
}

typedef struct {
    FILE *file;
    PlatformHttpProgressCallback callback;
    void *userdata;
    uint64_t downloaded;
} HttpFileBuffer;

static size_t http_file_write(void *userdata, const void *data, size_t size) {
    HttpFileBuffer *buffer = (HttpFileBuffer *)userdata;
    size_t written = fwrite(data, 1, size, buffer->file);
    if (written == size) {
        buffer->downloaded += written;
    }
    return written;
}

bool platform_http_get(const char *url, char **data, size_t *size, char *error, size_t errorSize) {
    if (error != NULL && errorSize > 0) { error[0] = '\0'; }
    if (data == NULL || size == NULL || url == NULL || url[0] == '\0') {
        http_set_error(error, errorSize, "Invalid HTTP request");
        return false;
    }
    *data = NULL;
    *size = 0;

    HttpTextBuffer buffer = { 0 };
#if defined(_WIN32)
    bool success = windows_http_perform(url, http_text_write, &buffer, NULL, NULL, error, errorSize);
#else
    bool success = curl_http_perform(url, http_text_write, &buffer, NULL, NULL, 45, error, errorSize);
#endif
    if (!success) {
        free(buffer.data);
        if (error != NULL && errorSize > 0 && error[0] == '\0') {
            http_set_error(error, errorSize, "The website response was too large or could not be read");
        }
        return false;
    }
    if (buffer.data == NULL) {
        buffer.data = (char *)malloc(1);
        if (buffer.data == NULL) {
            http_set_error(error, errorSize, "Out of memory");
            return false;
        }
        buffer.data[0] = '\0';
    }
    *data = buffer.data;
    *size = buffer.size;
    return true;
}

bool platform_http_download(const char *url, const char *path, PlatformHttpProgressCallback callback,
                            void *userdata, char *error, size_t errorSize) {
    if (error != NULL && errorSize > 0) { error[0] = '\0'; }
    if (url == NULL || path == NULL || url[0] == '\0' || path[0] == '\0') {
        http_set_error(error, errorSize, "Invalid download request");
        return false;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        http_set_error(error, errorSize, "Could not create the temporary download file");
        return false;
    }
    HttpFileBuffer buffer = {
        .file = file,
        .callback = callback,
        .userdata = userdata,
        .downloaded = 0,
    };

#if defined(_WIN32)
    bool success = windows_http_perform(url, http_file_write, &buffer, callback, userdata, error, errorSize);
#else
    bool success = curl_http_perform(url, http_file_write, &buffer, callback, userdata, 300, error, errorSize);
#endif
    if (fclose(file) != 0) {
        success = false;
        http_set_error(error, errorSize, "Could not finish writing the download");
    }
    if (!success) {
        remove(path);
        if (error != NULL && errorSize > 0 && error[0] == '\0') {
            http_set_error(error, errorSize, "The download did not complete");
        }
        return false;
    }
    if (callback != NULL) {
        callback(userdata, buffer.downloaded, buffer.downloaded);
    }
    return true;
}

#endif /* !TARGET_IOS */
