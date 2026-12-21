#pragma once
#include "sd_files.h"

typedef enum { UpdateNoCandidate, UpdateSame, UpdateNewer, UpdateOlder } UpdateVersion;

typedef struct {
    char target[SD_PATH_SIZE], directory[SD_PATH_SIZE];
    char candidate[SD_PATH_SIZE], version[16], current[16];
    char message[SD_RESULT_SIZE];
    atomic_bool done;
    UpdateVersion comparison;
    bool applying, installed, allowDowngrade;
} LauncherUpdate;

bool launcherUpdateSetup(LauncherUpdate *job, const char *runningPath);
void *launcherUpdateRun(void *data);
bool launcherUpdateListBackups(const LauncherUpdate *job, SdEntry **items, size_t *count);
bool launcherUpdateDeleteBackup(const LauncherUpdate *job, const char *name);
