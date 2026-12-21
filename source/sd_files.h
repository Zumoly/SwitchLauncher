#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#define SD_PATH_SIZE 512
#define SD_ENTRY_NAME 512
#define SD_RESULT_SIZE 160

typedef struct {
    char name[SD_ENTRY_NAME];
    uint64_t size;
    bool directory, selected;
} SdEntry;

typedef enum { SdSortAZ, SdSortZA, SdSortSmallest, SdSortLargest, SdSortCount } SdSort;

typedef enum { SdArchiveNone, SdArchiveCompress, SdArchiveExtract } SdArchiveMode;

typedef struct {
    char source[SD_PATH_SIZE], destination[SD_PATH_SIZE];
    SdArchiveMode archive;
    bool directory, move, remove, properties, replace, ok;
    atomic_bool cancel, done;
    atomic_uint_fast64_t copied;
    char message[SD_RESULT_SIZE];
} SdTransfer;

bool sdJoin(char path[SD_PATH_SIZE], const char *parent, const char *name);
bool sdParent(char path[SD_PATH_SIZE]);
bool sdContains(const char *folder, const char *path);
bool sdValidName(const char *name);
bool sdReadFolder(const char *path, SdEntry **items, size_t *count);
void sdSortEntries(SdEntry *items, size_t count, SdSort order);
bool sdRename(const char *source, const char *destination, bool directory, char message[SD_RESULT_SIZE]);
void *sdRunTransfer(void *job);
