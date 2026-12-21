#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    int speed;
    bool connected, transferring, writing;
    uint64_t transferred;
} MtpStatus;

bool mtpStart(void);
void mtpStop(void);
void mtpSetOverwrite(bool enabled);
MtpStatus mtpStatus(void);
#ifdef __cplusplus
}
#endif
