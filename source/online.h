#pragma once
#include <stdbool.h>
#include <stddef.h>

#define PAGE_LIMIT 16
#define LINK_SIZE 2048
#define KEY_SIZE 160

typedef enum { BRAVE, GOOGLE, WIKIMEDIA } Provider;

typedef struct {
    char title[300];
    char url[LINK_SIZE];
    char fallback[LINK_SIZE];
    char source[LINK_SIZE];
    int rank;
} Hit;

typedef struct {
    Hit hits[PAGE_LIMIT];
    int count, next;
} SearchPage;

bool web_search(Provider provider, const char *key, const char *query, int offset,
                SearchPage *page, char error[160]);
bool web_image(const Hit *hit, unsigned char **image, size_t *size, char error[160]);
void web_cleanup(void);
