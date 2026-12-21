#pragma once
#include <stdbool.h>
#include <stddef.h>

unsigned char *readEmbeddedNroIcon(const char *path, int *size);
#define NRO_AUTHOR_SIZE 256
bool readEmbeddedNroAuthor(const char *path, char author[NRO_AUTHOR_SIZE]);
bool replaceEmbeddedNroIcon(const char *path, const unsigned char *jpeg, size_t size,
    const char *author, char *message, size_t messageSize);
