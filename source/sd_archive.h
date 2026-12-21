#pragma once
#include "sd_files.h"

bool sdWriteZip(const char *source, const char *archive, bool folder,
    int level, atomic_bool *cancel, atomic_uint_fast64_t *processed);
bool sdExtractZip(const char *archive, const char *directory,
    atomic_bool *cancel, atomic_uint_fast64_t *processed);
