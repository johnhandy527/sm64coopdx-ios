#include "mod_manager_html.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HTML_BASE_URL "https://mods.sm64coopdx.com"
#define HTML_TEXT_SIZE 2048

typedef struct {
    const char *start;
    const char *tagEnd;
    const char *close;
    const char *after;
    char href[MOD_MANAGER_URL_SIZE];
    char text[MOD_MANAGER_NAME_SIZE];
} HtmlAnchor;

static bool html_ascii_equal(char a, char b) {
    return tolower((unsigned char)a) == tolower((unsigned char)b);
}

static bool html_starts_case(const char *text, const char *prefix) {
    while (*prefix != '\0') {
        if (*text == '\0' || !html_ascii_equal(*text, *prefix)) {
            return false;
        }
        text++;
        prefix++;
    }
    return true;
}

static const char *html_find_case(const char *text, const char *needle) {
    if (text == NULL || needle == NULL) {
        return NULL;
    }
    if (needle[0] == '\0') {
        return text;
    }
    for (const char *p = text; *p != '\0'; p++) {
        if (html_starts_case(p, needle)) {
            return p;
        }
    }
    return NULL;
}

static void html_trim(char *text) {
    char *start = text;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }
    if (start != text) {
        memmove(text, start, strlen(start) + 1);
    }
    size_t length = strlen(text);
    while (length > 0 && isspace((unsigned char)text[length - 1])) {
        text[--length] = '\0';
    }
}

static void html_clean_display(char *text) {
    char *read = text;
    char *write = text;
    while (*read != '\0') {
        /* Do not let website text inject DJUI color codes. */
        if (read[0] == '\\' && read[1] == '#') {
            read += 2;
            while (*read != '\0' && *read != '\\') {
                read++;
            }
            if (*read == '\\') {
                read++;
            }
            continue;
        }
        unsigned char c = (unsigned char)*read++;
        if (c < 32 || c == 127) {
            c = ' ';
        }
        *write++ = (char)c;
    }
    *write = '\0';
    html_trim(text);
}

static void html_put_byte(char byte, char *out, size_t outSize, size_t *used, bool *pendingSpace) {
    if (*used + 1 >= outSize) {
        return;
    }
    if (*pendingSpace && *used > 0) {
        out[(*used)++] = ' ';
        if (*used + 1 >= outSize) {
            return;
        }
    }
    *pendingSpace = false;
    out[(*used)++] = byte;
    out[*used] = '\0';
}

static void html_put_codepoint(unsigned long codepoint, char *out, size_t outSize,
                               size_t *used, bool *pendingSpace) {
    if (codepoint == 0 || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
        return;
    }
    if (codepoint < 0x80) {
        html_put_byte((char)codepoint, out, outSize, used, pendingSpace);
    } else if (codepoint < 0x800) {
        html_put_byte((char)(0xC0 | (codepoint >> 6)), out, outSize, used, pendingSpace);
        html_put_byte((char)(0x80 | (codepoint & 0x3F)), out, outSize, used, pendingSpace);
    } else if (codepoint < 0x10000) {
        html_put_byte((char)(0xE0 | (codepoint >> 12)), out, outSize, used, pendingSpace);
        html_put_byte((char)(0x80 | ((codepoint >> 6) & 0x3F)), out, outSize, used, pendingSpace);
        html_put_byte((char)(0x80 | (codepoint & 0x3F)), out, outSize, used, pendingSpace);
    } else {
        html_put_byte((char)(0xF0 | (codepoint >> 18)), out, outSize, used, pendingSpace);
        html_put_byte((char)(0x80 | ((codepoint >> 12) & 0x3F)), out, outSize, used, pendingSpace);
        html_put_byte((char)(0x80 | ((codepoint >> 6) & 0x3F)), out, outSize, used, pendingSpace);
        html_put_byte((char)(0x80 | (codepoint & 0x3F)), out, outSize, used, pendingSpace);
    }
}

/* Convert a bounded HTML fragment to readable text, decoding the entities used by XenForo. */
static void html_text_range(const char *start, const char *end, char *out, size_t outSize) {
    if (outSize == 0) {
        return;
    }
    out[0] = '\0';
    size_t used = 0;
    bool pendingSpace = false;
    const char *p = start;
    while (p < end && *p != '\0') {
        if (*p == '<') {
            const char *tagEnd = memchr(p, '>', (size_t)(end - p));
            if (tagEnd == NULL) {
                break;
            }
            pendingSpace = true;
            p = tagEnd + 1;
            continue;
        }
        if (*p == '&') {
            const char *semi = memchr(p + 1, ';', (size_t)(end - p - 1) < 24 ? (size_t)(end - p - 1) : 24);
            if (semi != NULL) {
                size_t length = (size_t)(semi - p - 1);
                const char *entity = p + 1;
                bool handled = true;
                if (length == 3 && html_starts_case(entity, "amp")) {
                    html_put_byte('&', out, outSize, &used, &pendingSpace);
                } else if (length == 4 && html_starts_case(entity, "quot")) {
                    html_put_byte('"', out, outSize, &used, &pendingSpace);
                } else if (length == 4 && html_starts_case(entity, "apos")) {
                    html_put_byte('\'', out, outSize, &used, &pendingSpace);
                } else if (length == 2 && html_starts_case(entity, "lt")) {
                    html_put_byte('<', out, outSize, &used, &pendingSpace);
                } else if (length == 2 && html_starts_case(entity, "gt")) {
                    html_put_byte('>', out, outSize, &used, &pendingSpace);
                } else if (length == 4 && html_starts_case(entity, "nbsp")) {
                    pendingSpace = true;
                } else if (length > 1 && entity[0] == '#') {
                    char *numberEnd = NULL;
                    int base = 10;
                    const char *number = entity + 1;
                    if (*number == 'x' || *number == 'X') {
                        base = 16;
                        number++;
                    }
                    unsigned long codepoint = strtoul(number, &numberEnd, base);
                    if (numberEnd == semi) {
                        html_put_codepoint(codepoint, out, outSize, &used, &pendingSpace);
                    } else {
                        handled = false;
                    }
                } else {
                    handled = false;
                }
                if (handled) {
                    p = semi + 1;
                    continue;
                }
            }
        }
        unsigned char c = (unsigned char)*p++;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f') {
            pendingSpace = true;
        } else {
            html_put_byte((char)c, out, outSize, &used, &pendingSpace);
        }
    }
    out[used] = '\0';
    html_trim(out);
    html_clean_display(out);
}

static bool html_name_char(char c) {
    return isalnum((unsigned char)c) || c == '-' || c == '_' || c == ':';
}

static bool html_attribute(const char *tagStart, const char *tagEnd, const char *wanted,
                           char *out, size_t outSize) {
    const char *p = tagStart + 1;
    while (p < tagEnd && !isspace((unsigned char)*p) && *p != '>') {
        p++;
    }
    while (p < tagEnd) {
        while (p < tagEnd && (isspace((unsigned char)*p) || *p == '/')) {
            p++;
        }
        if (p >= tagEnd) {
            break;
        }
        const char *nameStart = p;
        while (p < tagEnd && html_name_char(*p)) {
            p++;
        }
        const char *nameEnd = p;
        while (p < tagEnd && isspace((unsigned char)*p)) {
            p++;
        }
        if (p >= tagEnd || *p != '=') {
            while (p < tagEnd && !isspace((unsigned char)*p)) {
                p++;
            }
            continue;
        }
        p++;
        while (p < tagEnd && isspace((unsigned char)*p)) {
            p++;
        }
        if (p >= tagEnd) {
            break;
        }
        char quote = (*p == '\'' || *p == '"') ? *p++ : '\0';
        const char *valueStart = p;
        if (quote != '\0') {
            while (p < tagEnd && *p != quote) {
                p++;
            }
        } else {
            while (p < tagEnd && !isspace((unsigned char)*p) && *p != '>') {
                p++;
            }
        }
        const char *valueEnd = p;
        if (quote != '\0' && p < tagEnd) {
            p++;
        }
        if ((size_t)(nameEnd - nameStart) == strlen(wanted) && html_starts_case(nameStart, wanted)) {
            html_text_range(valueStart, valueEnd, out, outSize);
            return true;
        }
    }
    return false;
}

static const char *html_next_anchor(const char *p) {
    if (p == NULL) {
        return NULL;
    }
    while ((p = html_find_case(p, "<a")) != NULL) {
        if (p[2] == '>' || p[2] == '/' || isspace((unsigned char)p[2])) {
            return p;
        }
        p += 2;
    }
    return NULL;
}

static bool html_read_anchor(const char *start, const char *htmlEnd, HtmlAnchor *anchor) {
    memset(anchor, 0, sizeof(*anchor));
    anchor->start = start;
    anchor->tagEnd = memchr(start, '>', (size_t)(htmlEnd - start));
    if (anchor->tagEnd == NULL || !html_attribute(start, anchor->tagEnd, "href", anchor->href, sizeof(anchor->href))) {
        return false;
    }
    anchor->close = html_find_case(anchor->tagEnd + 1, "</a>");
    if (anchor->close != NULL && anchor->close >= htmlEnd) {
        anchor->close = NULL;
    }
    const char *textEnd = anchor->close != NULL ? anchor->close : htmlEnd;
    html_text_range(anchor->tagEnd + 1, textEnd, anchor->text, sizeof(anchor->text));
    anchor->after = anchor->close != NULL ? anchor->close + 4 : anchor->tagEnd + 1;
    return true;
}

static bool html_mod_url(const char *href, char *out, size_t outSize) {
    const char *path = NULL;
    size_t baseLength = strlen(HTML_BASE_URL);
    if (strncmp(href, HTML_BASE_URL, baseLength) == 0 && href[baseLength] == '/') {
        path = href + baseLength;
    } else if (href[0] == '/') {
        path = href;
    } else {
        return false;
    }
    if (strncmp(path, "/mods/", 6) != 0) {
        return false;
    }
    const char *segment = path + 6;
    const char *slash = strchr(segment, '/');
    if (slash == NULL || slash == segment) {
        return false;
    }
    if (slash[1] != '\0' && slash[1] != '?' && slash[1] != '#') {
        return false;
    }
    const char *dot = NULL;
    for (const char *p = segment; p < slash; p++) {
        if (*p == '.') {
            dot = p;
        } else if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_') {
            return false;
        }
    }
    if (dot == NULL || dot == segment || dot + 1 == slash) {
        return false;
    }
    for (const char *p = dot + 1; p < slash; p++) {
        if (!isdigit((unsigned char)*p)) {
            return false;
        }
    }
    int length = (int)(slash - segment);
    if (length <= 0 || (size_t)length + strlen(HTML_BASE_URL) + 8 >= outSize) {
        return false;
    }
    snprintf(out, outSize, "%s/mods/%.*s/", HTML_BASE_URL, length, segment);
    return true;
}

static const char *html_next_mod_anchor(const char *p, const char *htmlEnd) {
    while ((p = html_next_anchor(p)) != NULL && p < htmlEnd) {
        HtmlAnchor anchor;
        char url[MOD_MANAGER_URL_SIZE];
        if (html_read_anchor(p, htmlEnd, &anchor) && html_mod_url(anchor.href, url, sizeof(url))) {
            return p;
        }
        p = anchor.after != NULL ? anchor.after : p + 2;
    }
    return NULL;
}

static bool html_find_member(const char *start, const char *end, HtmlAnchor *member) {
    const char *p = start;
    while ((p = html_next_anchor(p)) != NULL && p < end) {
        if (html_read_anchor(p, end, member) && strstr(member->href, "/members/") != NULL && member->text[0] != '\0') {
            return true;
        }
        p = member->after != NULL ? member->after : p + 2;
    }
    return false;
}

static size_t html_version_at(const char *text, char *version, size_t versionSize) {
    const char *p = text;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    const char *start = NULL;
    if (p[0] != '\0' && (p[0] == 'v' || p[0] == 'V') && isdigit((unsigned char)p[1])) {
        start = p;
    } else if (isdigit((unsigned char)p[0])) {
        const char *end = p;
        bool dot = false;
        while (*end != '\0' && !isspace((unsigned char)*end)) {
            if (*end == '.') {
                dot = true;
            }
            if (*end == '-' || *end == '/') {
                return 0;
            }
            end++;
        }
        if (dot) {
            start = p;
        }
    }
    if (start == NULL) {
        /* Some cards put the version in a separate span after a short description. */
        for (int i = 0; p[i] != '\0' && i < 100; i++) {
            if ((p[i] == 'v' || p[i] == 'V') && isdigit((unsigned char)p[i + 1]) &&
                (i == 0 || isspace((unsigned char)p[i - 1]))) {
                start = p + i;
                break;
            }
        }
    }
    if (start == NULL) {
        return 0;
    }
    const char *end = start;
    while (*end != '\0' && !isspace((unsigned char)*end) && *end != ',' && *end != ';') {
        end++;
    }
    while (end > start && (end[-1] == '.' || end[-1] == ':')) {
        end--;
    }
    size_t length = (size_t)(end - start);
    if (length == 0 || length >= versionSize) {
        return 0;
    }
    memcpy(version, start, length);
    version[length] = '\0';
    return length;
}

static void html_description(const char *text, size_t skip, char *description, size_t descriptionSize) {
    const char *start = text + skip;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }
    const char *end = start + strlen(start);
    const char *markers[] = { "Updated:", "Updated ", "Downloads", "Category:", "Author",
                              "Creation date", "Tags", "Featured", "Reviews", "Rating" };
    for (size_t i = 0; i < sizeof(markers) / sizeof(markers[0]); i++) {
        const char *marker = strstr(start, markers[i]);
        if (marker != NULL && marker < end) {
            end = marker;
        }
    }
    size_t length = (size_t)(end - start);
    if (length >= descriptionSize) {
        length = descriptionSize - 1;
    }
    memcpy(description, start, length);
    description[length] = '\0';
    html_trim(description);
}

static void html_parse_metadata(const char *htmlEnd, const HtmlAnchor *anchor, ModManagerMod *mod) {
    const char *regionEnd = htmlEnd;
    const char *nextMod = html_next_mod_anchor(anchor->after, htmlEnd);
    if (nextMod != NULL) {
        regionEnd = nextMod;
    }
    HtmlAnchor member;
    if (html_find_member(anchor->after, regionEnd, &member)) {
        size_t authorLength = strlen(member.text);
        if (authorLength >= sizeof(mod->author)) {
            authorLength = sizeof(mod->author) - 1;
        }
        memcpy(mod->author, member.text, authorLength);
        mod->author[authorLength] = '\0';
        regionEnd = member.start;
    }
    if ((size_t)(regionEnd - anchor->after) > 6000) {
        regionEnd = anchor->after + 6000;
    }
    char text[HTML_TEXT_SIZE] = { 0 };
    html_text_range(anchor->after, regionEnd, text, sizeof(text));
    char version[MOD_MANAGER_VERSION_SIZE] = { 0 };
    size_t versionLength = html_version_at(text, version, sizeof(version));
    if (versionLength > 0) {
        snprintf(mod->version, sizeof(mod->version), "%s", version);
    }
    html_description(text, versionLength, mod->description, sizeof(mod->description));
}

static void html_add_mod(ModManagerMod *mods, int maxMods, int *count,
                         const char *url, const char *name, const char *htmlEnd,
                         const HtmlAnchor *anchor) {
    for (int i = 0; i < *count; i++) {
        if (strcmp(mods[i].url, url) == 0) {
            if (name[0] != '\0' && (mods[i].name[0] == '\0' || strlen(name) > strlen(mods[i].name))) {
                snprintf(mods[i].name, sizeof(mods[i].name), "%s", name);
                html_parse_metadata(htmlEnd, anchor, &mods[i]);
            }
            return;
        }
    }
    if (*count >= maxMods || name[0] == '\0') {
        return;
    }
    ModManagerMod *mod = &mods[*count];
    memset(mod, 0, sizeof(*mod));
    snprintf(mod->name, sizeof(mod->name), "%s", name);
    snprintf(mod->url, sizeof(mod->url), "%s", url);
    html_parse_metadata(htmlEnd, anchor, mod);
    (*count)++;
}

bool mod_manager_html_parse_catalog(const char *html, ModManagerMod *mods, int maxMods,
                                    int *count, char *error, size_t errorSize) {
    (void)error;
    (void)errorSize;
    if (html == NULL || mods == NULL || count == NULL || maxMods <= 0) {
        return false;
    }
    *count = 0;
    const char *htmlEnd = html + strlen(html);
    const char *p = html;
    while ((p = html_next_anchor(p)) != NULL && p < htmlEnd) {
        HtmlAnchor anchor;
        if (!html_read_anchor(p, htmlEnd, &anchor)) {
            p += 2;
            continue;
        }
        char url[MOD_MANAGER_URL_SIZE];
        if (html_mod_url(anchor.href, url, sizeof(url)) && anchor.text[0] != '\0') {
            html_add_mod(mods, maxMods, count, url, anchor.text, htmlEnd, &anchor);
        }
        p = anchor.after;
    }
    return true;
}

static bool html_file_url(const char *href, char *out, size_t outSize) {
    char absolute[MOD_MANAGER_URL_SIZE] = { 0 };
    if (href[0] == '/') {
        snprintf(absolute, sizeof(absolute), "%s%s", HTML_BASE_URL, href);
    } else if (strncmp(href, "https://", 8) == 0) {
        snprintf(absolute, sizeof(absolute), "%s", href);
    } else {
        return false;
    }
    size_t baseLength = strlen(HTML_BASE_URL);
    if (strncmp(absolute, HTML_BASE_URL, baseLength) != 0 ||
        strncmp(absolute + baseLength, "/mods/", 6) != 0) {
        return false;
    }
    const char *download = html_find_case(absolute + baseLength, "/download");
    if (download == NULL || strstr(download, "file=") == NULL) {
        return false;
    }
    char *fragment = strchr(absolute, '#');
    if (fragment != NULL) {
        *fragment = '\0';
    }
    if (strlen(absolute) >= outSize) {
        return false;
    }
    snprintf(out, outSize, "%s", absolute);
    return true;
}

static bool html_has_file_extension(const char *name) {
    const char *extensions[] = { ".zip" };
    size_t length = strlen(name);
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
        size_t extensionLength = strlen(extensions[i]);
        if (length >= extensionLength && html_starts_case(name + length - extensionLength, extensions[i])) {
            return true;
        }
    }
    return false;
}

static const char *html_find_extension(const char *text, const char **extensionOut) {
    const char *extensions[] = { ".zip" };
    for (const char *p = text; *p != '\0'; p++) {
        for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
            if (html_starts_case(p, extensions[i])) {
                *extensionOut = extensions[i];
                return p;
            }
        }
    }
    return NULL;
}

static void html_file_size(const char *text, const char *afterName, char *size, size_t sizeSize) {
    const char *p = afterName;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    if (!isdigit((unsigned char)*p)) {
        return;
    }
    const char *start = p;
    while (isdigit((unsigned char)*p) || *p == '.' || *p == ',') {
        p++;
    }
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    const char *unit = p;
    while (isalpha((unsigned char)*p)) {
        p++;
    }
    if (p == unit || (size_t)(p - unit) > 3) {
        return;
    }
    size_t length = (size_t)(p - start);
    if (length >= sizeSize) {
        length = sizeSize - 1;
    }
    memcpy(size, start, length);
    size[length] = '\0';
    (void)text;
}

static void html_parse_file_details(const char *htmlEnd, const HtmlAnchor *anchor,
                                    const char *regionEnd, ModManagerFile *file) {
    (void)htmlEnd;
    const char *heading = anchor->after;
    while (heading < regionEnd && *heading != '\0') {
        const char *h3 = html_find_case(heading, "<h3");
        const char *h4 = html_find_case(heading, "<h4");
        const char *candidate = h3 == NULL ? h4 : (h4 == NULL || h3 < h4 ? h3 : h4);
        if (candidate == NULL || candidate >= regionEnd) {
            break;
        }
        const char *tagEnd = memchr(candidate, '>', (size_t)(regionEnd - candidate));
        if (tagEnd == NULL) {
            break;
        }
        const char *close = html_find_case(tagEnd + 1, candidate[2] == '3' ? "</h3>" : "</h4>");
        if (close == NULL || close >= regionEnd) {
            break;
        }
        char headingText[MOD_MANAGER_NAME_SIZE] = { 0 };
        html_text_range(tagEnd + 1, close, headingText, sizeof(headingText));
        if (html_has_file_extension(headingText)) {
            snprintf(file->name, sizeof(file->name), "%s", headingText);
            heading = close + 5;
            break;
        }
        heading = close + 5;
    }

    char text[HTML_TEXT_SIZE] = { 0 };
    html_text_range(anchor->after, regionEnd, text, sizeof(text));
    const char *extension = NULL;
    const char *extensionAt = html_find_extension(text, &extension);
    if (extensionAt != NULL) {
        const char *nameStart = text;
        const char *download = html_find_case(text, "Download");
        if (download != NULL && download < extensionAt) {
            nameStart = download + 8;
            while (*nameStart != '\0' && isspace((unsigned char)*nameStart)) {
                nameStart++;
            }
        }
        const char *nameEnd = extensionAt + strlen(extension);
        if (file->name[0] == '\0' && nameEnd > nameStart) {
            size_t length = (size_t)(nameEnd - nameStart);
            if (length >= sizeof(file->name)) {
                length = sizeof(file->name) - 1;
            }
            memcpy(file->name, nameStart, length);
            file->name[length] = '\0';
            html_trim(file->name);
            html_clean_display(file->name);
        }
        html_file_size(text, nameEnd, file->size, sizeof(file->size));
    }
    (void)heading;
}

bool mod_manager_html_parse_files(const char *html, ModManagerFile *files, int maxFiles,
                                  int *count, char *error, size_t errorSize) {
    if (html == NULL || files == NULL || count == NULL || maxFiles <= 0) {
        return false;
    }
    *count = 0;
    const char *htmlEnd = html + strlen(html);
    const char *p = html;
    while ((p = html_next_anchor(p)) != NULL && p < htmlEnd) {
        HtmlAnchor anchor;
        if (!html_read_anchor(p, htmlEnd, &anchor)) {
            p += 2;
            continue;
        }
        char url[MOD_MANAGER_URL_SIZE];
        if (html_file_url(anchor.href, url, sizeof(url))) {
            bool duplicate = false;
            for (int i = 0; i < *count; i++) {
                if (strcmp(files[i].url, url) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate && *count < maxFiles) {
                const char *regionEnd = htmlEnd;
                const char *next = anchor.after;
                while ((next = html_next_anchor(next)) != NULL && next < htmlEnd) {
                    HtmlAnchor nextAnchor;
                    char nextUrl[MOD_MANAGER_URL_SIZE];
                    if (html_read_anchor(next, htmlEnd, &nextAnchor) &&
                        html_file_url(nextAnchor.href, nextUrl, sizeof(nextUrl))) {
                        regionEnd = next;
                        break;
                    }
                    next = nextAnchor.after != NULL ? nextAnchor.after : next + 2;
                }
                if ((size_t)(regionEnd - anchor.after) > 3000) {
                    regionEnd = anchor.after + 3000;
                }
                ModManagerFile *file = &files[*count];
                memset(file, 0, sizeof(*file));
                snprintf(file->url, sizeof(file->url), "%s", url);
                html_parse_file_details(htmlEnd, &anchor, regionEnd, file);
                if (file->name[0] != '\0') {
                    (*count)++;
                }
            }
        }
        p = anchor.after;
    }
    if (*count == 0 && error != NULL && errorSize > 0) {
        snprintf(error, errorSize, "No downloadable files were found on this mod page");
        return false;
    }
    return true;
}
