#include <errno.h>
#include <fcntl.h>
#include <minizip/unzip.h>
#include <minizip/zip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sd_archive.h"

enum { ArchiveBufferSize = 65536 };

typedef struct {
    unsigned char *buffer;
    atomic_bool *cancel;
    atomic_uint_fast64_t *processed;
} ArchiveWork;

static void countArchived(ArchiveWork *work, size_t bytes)
{
    if (work->processed) atomic_fetch_add(work->processed,bytes);
}

static bool zipItem(zipFile zip, const char *path, const char *name, const char *archive,
    bool folder, int level, ArchiveWork *work, unsigned depth)
{
    if (atomic_load(work->cancel) || depth >= 48) return false;
    if (!strcmp(path,archive)) return true;
    struct stat info;
    if (stat(path,&info) || (folder ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode))) return false;
    char entry[SD_PATH_SIZE+1];
    int length = snprintf(entry,sizeof(entry),"%s%s",name,folder ? "/" : "");
    if (length < 0 || (size_t)length >= sizeof(entry)) return false;
    int method = !folder && level ? Z_DEFLATED : 0;
    bool large = !folder && (uint64_t)info.st_size >= UINT32_MAX-0x1000000u;
    if (zipOpenNewFileInZip4_64(zip,entry,NULL,NULL,0,NULL,0,NULL,method,method ? level : 0,0,
        -MAX_WBITS,DEF_MEM_LEVEL,Z_DEFAULT_STRATEGY,NULL,0,0,1u<<11,large) != ZIP_OK) return false;
    bool ok = true;
    if (!folder) {
        FILE *file = fopen(path,"rb");
        ok = file != NULL;
        while (ok && !atomic_load(work->cancel)) {
            size_t read = fread(work->buffer,1,ArchiveBufferSize,file);
            if (!read) { ok = !ferror(file); break; }
            ok = zipWriteInFileInZip(zip,work->buffer,(unsigned)read) == ZIP_OK;
            if (ok) countArchived(work,read);
        }
        if (file) fclose(file);
    }
    if (zipCloseFileInZip(zip) != ZIP_OK) ok = false;
    if (!folder || !ok) return ok && !atomic_load(work->cancel);
    SdEntry *items = NULL;
    size_t count = 0;
    ok = sdReadFolder(path,&items,&count);
    for (size_t i = 0; ok && i < count; ++i) {
        char child[SD_PATH_SIZE], relative[SD_PATH_SIZE];
        int size = snprintf(relative,sizeof(relative),"%s/%s",name,items[i].name);
        ok = size >= 0 && (size_t)size < sizeof(relative) && sdJoin(child,path,items[i].name) &&
            zipItem(zip,child,relative,archive,items[i].directory,level,work,depth+1);
    }
    free(items);
    return ok && !atomic_load(work->cancel);
}

bool sdWriteZip(const char *source, const char *archive, bool folder,
    int level, atomic_bool *cancel, atomic_uint_fast64_t *processed)
{
    const char *leaf = strrchr(source,'/');
    if (!leaf || !leaf[1] || !strcmp(source,archive)) return false;
    zipFile zip = zipOpen64(archive,APPEND_STATUS_CREATE);
    if (!zip) return false;
    ArchiveWork work = {malloc(ArchiveBufferSize),cancel,processed};
    bool ok = work.buffer && zipItem(zip,source,leaf+1,archive,folder,level,&work,0);
    free(work.buffer);
    return zipClose(zip,NULL) == ZIP_OK && ok && !atomic_load(cancel);
}

static bool ensureDirectory(const char *path)
{
    if (!mkdir(path,0777)) return true;
    if (errno != EEXIST) return false;
    struct stat info;
    return !stat(path,&info) && S_ISDIR(info.st_mode);
}

static bool resolveZipEntry(char destination[SD_PATH_SIZE], const char *root, char *name, bool folder)
{
    if (!*name || *name == '/' || strlen(root) >= SD_PATH_SIZE) return false;
    snprintf(destination,SD_PATH_SIZE,"%s",root);
    char *part = name;
    for (;;) {
        char *slash = strchr(part,'/');
        if (slash) *slash = 0;
        if (!sdValidName(part)) return false;
        char next[SD_PATH_SIZE];
        if (!sdJoin(next,destination,part)) return false;
        snprintf(destination,SD_PATH_SIZE,"%s",next);
        if (slash || folder) {
            if (!ensureDirectory(destination)) return false;
        }
        if (!slash || (folder && !slash[1])) return true;
        part = slash+1;
    }
}

static bool extractItem(unzFile zip, const char *root, ArchiveWork *work)
{
    unz_file_info64 info;
    char name[SD_PATH_SIZE];
    if (unzGetCurrentFileInfo64(zip,&info,name,sizeof(name),NULL,0,NULL,0) != UNZ_OK ||
        !info.size_filename || info.size_filename >= sizeof(name)) return false;
    name[info.size_filename] = 0;
    if (strlen(name) != info.size_filename || (info.flag & 1u)) return false;
    for (char *c = name; *c; ++c) if (*c == '\\') *c = '/';
    unsigned mode = (info.external_fa >> 16) & 0170000;
    if (mode && mode != 0040000 && mode != 0100000) return false;
    bool folder = name[info.size_filename-1] == '/' || mode == 0040000 || (info.external_fa & 0x10u);
    char destination[SD_PATH_SIZE];
    if (!resolveZipEntry(destination,root,name,folder)) return false;
    if (folder) return !info.uncompressed_size;
    if (unzOpenCurrentFile(zip) != UNZ_OK) return false;
    int fd = open(destination,O_CREAT | O_EXCL | O_WRONLY,0666);
    FILE *file = fd >= 0 ? fdopen(fd,"wb") : NULL;
    if (!file && fd >= 0) close(fd);
    bool ok = file != NULL;
    uint64_t written = 0;
    while (ok && !atomic_load(work->cancel)) {
        int bytes = unzReadCurrentFile(zip,work->buffer,ArchiveBufferSize);
        if (bytes <= 0) { ok = bytes == 0; break; }
        ok = (uint64_t)bytes <= info.uncompressed_size-written &&
            fwrite(work->buffer,1,(size_t)bytes,file) == (size_t)bytes;
        if (ok) {
            written += (uint64_t)bytes;
            countArchived(work,(size_t)bytes);
        }
    }
    if (file && fclose(file)) ok = false;
    int closed = unzCloseCurrentFile(zip);
    return ok && closed == UNZ_OK && written == info.uncompressed_size && !atomic_load(work->cancel);
}

bool sdExtractZip(const char *archive, const char *directory,
    atomic_bool *cancel, atomic_uint_fast64_t *processed)
{
    unzFile zip = unzOpen64(archive);
    if (!zip) return false;
    ArchiveWork work = {malloc(ArchiveBufferSize),cancel,processed};
    bool ok = work.buffer != NULL;
    int result = unzGoToFirstFile(zip);
    while (ok && result == UNZ_OK && !atomic_load(cancel)) {
        ok = extractItem(zip,directory,&work);
        if (ok) result = unzGoToNextFile(zip);
    }
    free(work.buffer);
    return unzClose(zip) == UNZ_OK && ok && result == UNZ_END_OF_LIST_OF_FILE && !atomic_load(cancel);
}
