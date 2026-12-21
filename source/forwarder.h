#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

uint64_t forwarderTitleId(const char *target);
bool readInstalledForwarderTarget(uint64_t id, char *path, size_t capacity);

// address is the NPDM address-space field. Native templates retain their own value.
bool buildForwarder(const char *target, bool nativeTemplate, int address, const char *name, const char *author, bool install,
    const unsigned char *jpeg, size_t jpegSize, char *message, size_t messageSize);

bool installNativeNsp(const char *path, char *message, size_t messageSize);

#ifdef __cplusplus
}
#endif
