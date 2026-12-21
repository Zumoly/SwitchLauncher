#pragma once

#include <jansson.h>
#include "sd_files.h"

#define LOCALSEND_CLIENT_IDENTITY "sdmc:/config/switch-launcher/localsend-client.p12"
#define LOCALSEND_CLIENT_PASSWORD "localsend"
#define LOCALSEND_CLIENT_FINGERPRINT "sdmc:/config/switch-launcher/localsend-client.sha256"
#define LOCALSEND_FINGERPRINT_SIZE 65
#define LOCALSEND_DEVICE_PORT 53317

enum { LanSendLimit = 32 };
enum { LanSendPacking, LanSendWaiting, LanSendUploading };
typedef struct { char path[SD_PATH_SIZE]; bool folder; } LanSendItem;

typedef struct {
    LanSendItem items[LanSendLimit];
    size_t count, completed;
    char staging[SD_PATH_SIZE], address[32];
    bool ok;
    atomic_bool done, cancel;
    atomic_uint_fast64_t sent, total;
    atomic_int phase;
    uint64_t sentBase;
    char message[160];
} LanSend;

bool lanCertificateFingerprint(char fingerprint[LOCALSEND_FINGERPRINT_SIZE]);
const char *lanDeviceFingerprint(void);
json_t *lanDeviceInfo(void);
bool lanSendAddress(const char *address, char endpoint[32]);
void *lanSendRun(void *data);
