#include "online.h"
#include <curl/curl.h>
#include <jansson.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *data;
    size_t size, capacity, limit;
} Buffer;

static Buffer brave_cache;
static char brave_query[513];

static size_t receive(char *data, size_t unit, size_t count, void *context)
{
    Buffer *buffer = context;
    if (unit && count > SIZE_MAX / unit)
        return 0;
    size_t length = unit * count;
    if (length > buffer->limit - buffer->size)
        return 0;
    size_t needed = buffer->size + length;
    if (needed > buffer->capacity) {
        size_t capacity = buffer->capacity ? buffer->capacity * 2 : 16384;
        if (capacity < needed)
            capacity = needed;
        if (capacity > buffer->limit)
            capacity = buffer->limit;
        char *grown = realloc(buffer->data, capacity);
        if (!grown)
            return 0;
        buffer->data = grown;
        buffer->capacity = capacity;
    }
    if (length)
        memcpy(buffer->data + buffer->size, data, length);
    buffer->size = needed;
    return length;
}

static bool request(CURL *curl, const char *url, Buffer *buffer, bool follow, char error[160])
{
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "SwitchLauncher/1.8.81 (Nintendo Switch homebrew; interactive)");
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, (long)follow);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, buffer);
    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (code != CURLE_OK)
        snprintf(error, 160, "Download failed (%s)", curl_easy_strerror(code));
    else if (!follow && (status == 401 || status == 403))
        snprintf(error, 160, "Serper rejected the key. Press Y to update it.");
    else if (!follow && status == 429)
        snprintf(error, 160, "Serper rate limit reached. Try again later.");
    else if (status != 200)
        snprintf(error, 160, "%s returned HTTP %ld.", follow ? "Server" : "Serper", status);
    return code == CURLE_OK && status == 200;
}

static const char *value(json_t *object, const char *key)
{
    const char *s = json_string_value(json_object_get(object, key));
    return s ? s : "";
}

static bool supported(const char *mime)
{
    return !strcmp(mime, "image/png") || !strcmp(mime, "image/jpeg");
}

static bool media_host(const char *url)
{
    return !strncmp(url, "https://upload.wikimedia.org/", 29) ||
           !strncmp(url, "https://thumb.wikimedia.org/", 28);
}

static int by_rank(const void *first, const void *second)
{
    int a = ((const Hit *)first)->rank;
    int b = ((const Hit *)second)->rank;
    return (a > b) - (a < b);
}

static bool commons_search(const char *query, int offset, SearchPage *page, char error[160])
{
    CURL *curl = curl_easy_init();
    if (!curl) {
        snprintf(error, 160, "Could not initialize the connection.");
        return false;
    }
    char terms[544];
    snprintf(terms, sizeof terms, "%s filetype:bitmap", query);
    char *encoded = curl_easy_escape(curl, terms, 0);
    char url[2048];
    Buffer buffer = {.limit = 1024 * 1024};
    bool ok = false;
    if (encoded) {
        snprintf(url, sizeof url,
                 "https://commons.wikimedia.org/w/api.php?action=query&format=json&formatversion=2"
                 "&generator=search&gsrnamespace=6&gsrlimit=%d&gsroffset=%d"
                 "&prop=imageinfo&iiprop=url%%7Cthumbmime%%7Cmime&iiurlwidth=800&iiurlheight=800&gsrsearch=%s",
                 PAGE_LIMIT, offset, encoded);
        ok = request(curl, url, &buffer, true, error);
        curl_free(encoded);
    } else {
        snprintf(error, 160, "Could not encode the search terms.");
    }
    curl_easy_cleanup(curl);

    json_t *root = ok && buffer.size ? json_loadb(buffer.data, buffer.size, 0, NULL) : NULL;
    free(buffer.data);
    if (!ok)
        return false;
    if (!root || json_object_get(root, "error")) {
        snprintf(error, 160, "Wikimedia returned an unreadable search response.");
        json_decref(root);
        return false;
    }

    page->count = 0;
    json_int_t next = json_integer_value(json_object_get(json_object_get(root, "continue"), "gsroffset"));
    page->next = next > offset && next <= INT_MAX ? (int)next : 0;
    json_t *pages = json_object_get(json_object_get(root, "query"), "pages");
    size_t i;
    json_t *item;
    json_array_foreach(pages, i, item) {
        if (page->count == PAGE_LIMIT)
            break;
        json_t *info = json_array_get(json_object_get(item, "imageinfo"), 0);
        const char *link = value(info, "thumburl");
        if (!supported(value(info, "thumbmime")) || !media_host(link))
            link = supported(value(info, "mime")) ? value(info, "url") : "";
        if (!media_host(link) || strlen(link) >= LINK_SIZE)
            continue;
        const char *title = value(item, "title");
        Hit *hit = &page->hits[page->count++];
        snprintf(hit->title, sizeof hit->title, "%s", !strncmp(title, "File:", 5) ? title + 5 : title);
        snprintf(hit->url, sizeof hit->url, "%s", link);
        hit->fallback[0] = 0;
        snprintf(hit->source, sizeof hit->source, "%s", value(info, "descriptionurl"));
        hit->rank = (int)json_integer_value(json_object_get(item, "index"));
    }
    qsort(page->hits, page->count, sizeof page->hits[0], by_rank);
    json_decref(root);
    return true;
}

static bool https_link(const char *url)
{
    if (strncmp(url, "https://", 8) || !url[8] || strlen(url) >= LINK_SIZE)
        return false;
    for (const unsigned char *p = (const unsigned char *)url + 8; *p; ++p) {
        if (*p <= ' ' || *p == 127 || *p == '\\')
            return false;
    }
    return true;
}

static const char *skip_string(const char *start)
{
    if (*start != '"')
        return NULL;
    for (const char *p = start + 1; *p; ++p) {
        if (*p == '"')
            return p + 1;
        if (*p == '\\' && *++p == 0)
            break;
    }
    return NULL;
}

static const char *object_end(const char *start)
{
    unsigned depth = 0;
    for (const char *p = start; *p; ++p) {
        if (*p == '"') {
            const char *after = skip_string(p);
            if (!after)
                return NULL;
            p = after - 1;
        } else if (*p == '{') {
            ++depth;
        } else if (*p == '}' && --depth == 0) {
            return p + 1;
        }
    }
    return NULL;
}

static const char *brave_string(const char *object, const char *end, const char *field,
                                char *out, size_t capacity, bool truncate)
{
    out[0] = 0;
    const char *found = strstr(object, field);
    if (!found || found >= end)
        return NULL;
    const char *start = found + strlen(field);
    const char *after = start < end ? skip_string(start) : NULL;
    if (!after || after > end)
        return NULL;
    json_t *text = json_loadb(start, after - start, JSON_DECODE_ANY, NULL);
    const char *decoded = json_string_value(text);
    if (decoded && (truncate || strlen(decoded) < capacity))
        snprintf(out, capacity, "%s", decoded);
    json_decref(text);
    return after;
}

static bool brave_results(const char *html, int offset, SearchPage *page)
{
    static const char proxy_prefix[] = "https://imgs.search.brave.com/";
    const char *results = strstr(html, "results:[{title:");
    page->count = 0;
    page->next = 0;
    if (!results)
        return strstr(html, "results:[]") && strstr(html, "type:\"images\"");
    const char *entry = results + sizeof("results:[") - 1;
    int index = 0;
    for (; *entry == '{';) {
        const char *end = object_end(entry);
        if (!end)
            return false;
        Hit hit = {0};
        const char *after_title = brave_string(entry, end, "{title:", hit.title, sizeof hit.title, true);
        if (after_title)
            brave_string(after_title, end, ",url:", hit.source, sizeof hit.source, false);
        char original[LINK_SIZE], resized[LINK_SIZE];
        const char *after_original = brave_string(entry, end, "properties:{url:", original,
                                                  sizeof original, false);
        resized[0] = 0;
        if (after_original)
            brave_string(after_original, end, ",resized:", resized, sizeof resized, false);
        bool has_proxy = https_link(resized) && !strncmp(resized, proxy_prefix, sizeof proxy_prefix - 1);
        bool has_original = https_link(original);
        if ((has_proxy || has_original) && index++ >= offset) {
            if (page->count == PAGE_LIMIT) {
                page->next = offset + PAGE_LIMIT;
                break;
            }
            snprintf(hit.url, sizeof hit.url, "%s", has_proxy ? resized : original);
            if (has_proxy && has_original && strcmp(resized, original))
                snprintf(hit.fallback, sizeof hit.fallback, "%s", original);
            if (!https_link(hit.source))
                snprintf(hit.source, sizeof hit.source, "%s", has_original ? original : hit.url);
            if (!*hit.title)
                snprintf(hit.title, sizeof hit.title, "Brave Images result %d", index);
            page->hits[page->count++] = hit;
        }
        if (*end != ',')
            break;
        entry = end + 1;
    }
    return true;
}

static bool brave_search(const char *query, int offset, SearchPage *page, char error[160])
{
    if (!offset || !brave_cache.data || strcmp(query, brave_query)) {
        CURL *curl = curl_easy_init();
        char *encoded = curl ? curl_easy_escape(curl, query, 0) : NULL;
        char url[2048];
        Buffer response = {.limit = 4 * 1024 * 1024};
        bool ok = false;
        if (encoded) {
            snprintf(url, sizeof url, "https://search.brave.com/images?safesearch=strict&q=%s", encoded);
            ok = request(curl, url, &response, true, error);
            if (ok && receive("", 1, 1, &response) != 1) {
                snprintf(error, 160, "Brave returned a response that was too large.");
                ok = false;
            }
        } else {
            snprintf(error, 160, "Could not prepare the Brave search.");
        }
        curl_free(encoded);
        if (curl)
            curl_easy_cleanup(curl);
        if (!ok) {
            free(response.data);
            return false;
        }
        free(brave_cache.data);
        brave_cache = response;
        snprintf(brave_query, sizeof brave_query, "%s", query);
    }
    if (brave_results(brave_cache.data, offset, page))
        return true;
    snprintf(error, 160, "Brave returned an unreadable results page. Try ZR to change providers.");
    return false;
}

void web_cleanup(void)
{
    free(brave_cache.data);
    brave_cache = (Buffer){0};
}

static bool google_results(const char *data, size_t size, int offset, SearchPage *page)
{
    json_t *root = size ? json_loadb(data, size, 0, NULL) : NULL;
    json_t *images = json_object_get(root, "images");
    bool valid = json_is_array(images);
    page->count = 0;
    page->next = 0;
    size_t i;
    json_t *item;
    json_array_foreach(images, i, item) {
        if (page->count == PAGE_LIMIT)
            break;
        const char *url = value(item, "imageUrl");
        const char *thumb = value(item, "thumbnailUrl");
        if (!https_link(url)) {
            url = thumb;
            thumb = "";
        }
        if (!https_link(url))
            continue;
        const char *source = value(item, "link");
        const char *title = value(item, "title");
        Hit *hit = &page->hits[page->count++];
        snprintf(hit->title, sizeof hit->title, "%s", *title ? title : "Google Images result");
        snprintf(hit->url, sizeof hit->url, "%s", url);
        snprintf(hit->fallback, sizeof hit->fallback, "%s",
                 https_link(thumb) && strcmp(url, thumb) ? thumb : "");
        snprintf(hit->source, sizeof hit->source, "%s", https_link(source) ? source : url);
        hit->rank = (int)i;
    }
    if (page->count && offset <= INT_MAX - PAGE_LIMIT)
        page->next = offset + PAGE_LIMIT;
    json_decref(root);
    return valid;
}

static bool google_search(const char *key, const char *query, int offset, SearchPage *page, char error[160])
{
    if (!*key) {
        snprintf(error, 160, "Press Y to enter a Serper key or ZR to switch to Wikimedia.");
        return false;
    }
    CURL *curl = curl_easy_init();
    json_t *payload = json_pack("{s:s,s:i,s:i}", "q", query, "num", PAGE_LIMIT,
                                "page", offset / PAGE_LIMIT + 1);
    char *body = payload ? json_dumps(payload, JSON_COMPACT) : NULL;
    json_decref(payload);
    char header[KEY_SIZE + 16];
    snprintf(header, sizeof header, "X-API-KEY: %s", key);
    struct curl_slist *headers = curl_slist_append(NULL, "Content-Type: application/json");
    struct curl_slist *complete = headers ? curl_slist_append(headers, header) : NULL;
    bool ok = false;
    Buffer buffer = {.limit = 1024 * 1024};
    if (curl && body && complete) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, complete);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
        ok = request(curl, "https://google.serper.dev/images", &buffer, false, error);
        if (ok && !google_results(buffer.data, buffer.size, offset, page)) {
            snprintf(error, 160, "Serper returned an unreadable image search response.");
            ok = false;
        }
    } else {
        snprintf(error, 160, "Could not prepare the Google search.");
    }
    if (curl)
        curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    free(body);
    free(buffer.data);
    return ok;
}

bool web_search(Provider provider, const char *key, const char *query, int offset,
                SearchPage *page, char error[160])
{
    switch (provider) {
        case BRAVE: return brave_search(query, offset, page, error);
        case GOOGLE: return google_search(key, query, offset, page, error);
        case WIKIMEDIA: return commons_search(query, offset, page, error);
    }
    snprintf(error, 160, "Unknown search provider.");
    return false;
}

static bool load_image(const char *url, unsigned char **image, size_t *size, char error[160])
{
    CURL *curl = curl_easy_init();
    if (!curl) {
        snprintf(error, 160, "Could not initialize the connection.");
        return false;
    }
    Buffer buffer = {.limit = 4 * 1024 * 1024};
    bool ok = request(curl, url, &buffer, true, error);
    curl_easy_cleanup(curl);
    if (ok) {
        *image = (unsigned char *)buffer.data;
        *size = buffer.size;
    } else free(buffer.data);
    return ok;
}

bool web_image(const Hit *hit, unsigned char **image, size_t *size, char error[160])
{
    return load_image(hit->url, image, size, error) ||
           (*hit->fallback && load_image(hit->fallback, image, size, error));
}
