#include <switch.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sd_files.h"
#include "sd_archive.h"

bool sdJoin(char path[SD_PATH_SIZE], const char *parent, const char *name)
{
    int length = snprintf(path, SD_PATH_SIZE, "%s%s%s", parent,
        !strcmp(parent, "sdmc:/") ? "" : "/", name);
    return length >= 0 && length < SD_PATH_SIZE;
}

bool sdParent(char path[SD_PATH_SIZE])
{
    if (!strcmp(path, "sdmc:/")) return false;
    char *end = strrchr(path, '/');
    if (!end || end < path+5) return false;
    if (end == path+5) ++end;
    *end = 0;
    return true;
}

bool sdContains(const char *folder, const char *path)
{
    size_t length = strlen(folder);
    return length && !strncasecmp(folder, path, length) &&
        (folder[length-1] == '/' || path[length] == '/' || !path[length]);
}

bool sdValidName(const char *name)
{
    size_t length = strlen(name);
    const char *invalid = "/\\:*?\"<>|";
    if (!length || length >= SD_ENTRY_NAME || !strcmp(name, ".") || !strcmp(name, "..") ||
        name[length-1] == '.' || name[length-1] == ' ') return false;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
        if (*p < 0x20 || strchr(invalid, *p)) return false;
    return true;
}

static int entryOrder(const void *left, const void *right)
{
    const SdEntry *a = left, *b = right;
    if (a->directory != b->directory) return a->directory ? -1 : 1;
    return strcasecmp(a->name, b->name);
}

static int entryReverseOrder(const void *left, const void *right)
{
    const SdEntry *a = left, *b = right;
    if (a->directory != b->directory) return a->directory ? -1 : 1;
    return strcasecmp(b->name,a->name);
}

static int entrySizeOrder(const SdEntry *a, const SdEntry *b, bool descending)
{
    if (!a->directory && !b->directory && a->size != b->size)
        return (a->size < b->size) == descending ? 1 : -1;
    return entryOrder(a,b);
}

static int entrySmallestFirst(const void *left, const void *right)
{
    return entrySizeOrder(left,right,false);
}

static int entryLargestFirst(const void *left, const void *right)
{
    return entrySizeOrder(left,right,true);
}

void sdSortEntries(SdEntry *items, size_t count, SdSort order)
{
    static int (*const compare[SdSortCount])(const void *, const void *) = {
        entryOrder, entryReverseOrder, entrySmallestFirst, entryLargestFirst
    };
    if (count > 1 && (unsigned)order < SdSortCount)
        qsort(items,count,sizeof(*items),compare[order]);
}

bool sdReadFolder(const char *path, SdEntry **items, size_t *count)
{
    if (strncmp(path, "sdmc:/", 6)) return false;
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    FsDir dir;
    if (!fs || R_FAILED(fsFsOpenDirectory(fs, path+5, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir)))
        return false;
    const size_t batch = 16;
    FsDirectoryEntry *entries = malloc(batch*sizeof(*entries));
    SdEntry *list = NULL;
    size_t length = 0, capacity = 0;
    bool ok = entries != NULL;
    while (ok) {
        s64 read = 0;
        ok = R_SUCCEEDED(fsDirRead(&dir, &read, batch, entries));
        if (!ok || !read) break;
        for (s64 i = 0; i < read; ++i) {
            const FsDirectoryEntry *entry = &entries[i];
            if (!sdValidName(entry->name)) continue;
            if (length == capacity) {
                size_t next = capacity ? capacity*2 : 32;
                SdEntry *grown = realloc(list, next*sizeof(*list));
                if (!grown) {
                    ok = false;
                    break;
                }
                list = grown;
                capacity = next;
            }
            SdEntry *out = &list[length++];
            memcpy(out->name, entry->name, strlen(entry->name)+1);
            out->selected = false;
            out->directory = entry->type == FsDirEntryType_Dir;
            out->size = entry->file_size > 0 ? (uint64_t)entry->file_size : 0;
        }
    }
    free(entries);
    fsDirClose(&dir);
    if (!ok) {
        free(list);
        return false;
    }
    sdSortEntries(list,length,SdSortAZ);
    *items = list;
    *count = length;
    return true;
}

bool sdRename(const char *source, const char *destination, bool directory, char message[SD_RESULT_SIZE])
{
    if (strncmp(source, "sdmc:/", 6) || strncmp(destination, "sdmc:/", 6) ||
        !strcmp(source, "sdmc:/") || !strcmp(destination, "sdmc:/")) return false;
    if (!strcmp(source, destination)) {
        snprintf(message, SD_RESULT_SIZE, "The source and destination are the same.");
        return false;
    }
    if (directory && strcasecmp(source,destination) && sdContains(source, destination)) {
        snprintf(message, SD_RESULT_SIZE, "A folder cannot be moved into itself.");
        return false;
    }
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    if (!fs) {
        snprintf(message, SD_RESULT_SIZE, "The SD card is unavailable.");
        return false;
    }
    Result rc = directory ? fsFsRenameDirectory(fs, source+5, destination+5) :
        fsFsRenameFile(fs, source+5, destination+5);
    if (R_FAILED(rc)) {
        snprintf(message, SD_RESULT_SIZE, !access(destination,F_OK) ?
            "A file or folder with that name already exists." : "Could not move or rename the item (0x%08X).", rc);
        return false;
    }
    return true;
}

static bool copyFile(const char *source, int fd, SdTransfer *job, unsigned char *buffer, size_t capacity)
{
    FILE *in = fopen(source,"rb");
    FILE *out = fdopen(fd,"wb");
    if (!out) close(fd);
    bool ok = in && out;
    while (ok && !atomic_load(&job->cancel)) {
        size_t bytes = fread(buffer, 1, capacity, in);
        if (!bytes) {
            ok = !ferror(in);
            break;
        }
        ok = fwrite(buffer, 1, bytes, out) == bytes;
        if (ok) atomic_fetch_add(&job->copied, bytes);
    }
    if (ok && !atomic_load(&job->cancel)) ok = !fflush(out) && !fsync(fd);
    if (in) fclose(in);
    if (out && fclose(out)) ok = false;
    return ok && !atomic_load(&job->cancel);
}

static bool copyFolder(const char *source, const char *target, SdTransfer *job,
    unsigned char *buffer, size_t capacity, int depth)
{
    if (depth >= 48 || atomic_load(&job->cancel)) return false;
    SdEntry *list = NULL;
    size_t count = 0;
    if (!sdReadFolder(source,&list,&count)) return false;
    bool ok = true;
    for (size_t i = 0; i < count && ok && !atomic_load(&job->cancel); ++i) {
        char from[SD_PATH_SIZE], to[SD_PATH_SIZE];
        if (!sdJoin(from,source,list[i].name) || !sdJoin(to,target,list[i].name)) {
            ok = false;
            break;
        }
        if (list[i].directory) {
            ok = !mkdir(to,0777) && copyFolder(from,to,job,buffer,capacity,depth+1);
        } else {
            int fd = open(to,O_CREAT | O_EXCL | O_WRONLY,0666);
            ok = fd >= 0 && copyFile(from,fd,job,buffer,capacity);
        }
    }
    free(list);
    return ok && !atomic_load(&job->cancel);
}

static bool publishItem(const char *source, SdTransfer *job, bool directory)
{
    if (!job->replace)
        return sdRename(source,job->destination,directory,job->message);

    struct stat current;
    if (directory || stat(job->destination,&current) || !S_ISREG(current.st_mode)) {
        snprintf(job->message,sizeof(job->message),"Destination changed. Start the operation again.");
        return false;
    }
    char parent[SD_PATH_SIZE], backup[SD_PATH_SIZE], name[64];
    snprintf(parent,sizeof(parent),"%s",job->destination);
    snprintf(name,sizeof(name),".switch-launcher-replace-%016llx",(unsigned long long)armGetSystemTick());
    if (!sdParent(parent) || !sdJoin(backup,parent,name) ||
        !sdRename(job->destination,backup,false,job->message)) return false;
    if (!sdRename(source,job->destination,false,job->message)) {
        char restoreMessage[SD_RESULT_SIZE];
        if (!sdRename(backup,job->destination,false,restoreMessage))
            snprintf(job->message,sizeof(job->message),"Replacement failed. Original saved as %s.",name);
        return false;
    }
    if (unlink(backup))
        snprintf(job->message,sizeof(job->message),"Replaced file. Original remains as %s.",name);
    return true;
}

static bool copyItem(SdTransfer *job)
{
    char parent[SD_PATH_SIZE], temp[SD_PATH_SIZE], name[70];
    snprintf(parent,sizeof(parent),"%s",job->destination);
    if (!sdParent(parent) || sdContains(job->source,job->destination) ||
        (!job->replace && !access(job->destination,F_OK))) {
        snprintf(job->message,sizeof(job->message),"Select a different destination with no name conflict.");
        return false;
    }
    snprintf(name,sizeof(name),".switch-launcher-copy-%016llx",(unsigned long long)armGetSystemTick());
    if (!sdJoin(temp,parent,name)) return false;
    bool folder = job->directory;
    int fd = -1;
    if (folder ? mkdir(temp,0777) != 0 : (fd = open(temp,O_CREAT | O_EXCL | O_WRONLY,0666)) < 0) {
        snprintf(job->message,sizeof(job->message),"Could not create a temporary item on the SD card.");
        return false;
    }
    const size_t capacity = 256*1024;
    unsigned char *buffer = malloc(capacity);
    bool ok = buffer && (folder ? copyFolder(job->source,temp,job,buffer,capacity,0) :
        copyFile(job->source,fd,job,buffer,capacity));
    if (!buffer && fd >= 0) close(fd);
    free(buffer);
    if (ok && !atomic_load(&job->cancel) && publishItem(temp,job,folder)) return true;
    if (folder) {
        FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
        if (!fs || R_FAILED(fsFsDeleteDirectoryRecursively(fs,temp+5)))
            snprintf(job->message,sizeof(job->message),"A partial copy remains in %s.",name);
    } else if (unlink(temp))
        snprintf(job->message,sizeof(job->message),"A partial copy remains in %s.",name);
    return false;
}

static bool archiveTransfer(SdTransfer *job)
{
    char parent[SD_PATH_SIZE], temp[SD_PATH_SIZE], name[64];
    snprintf(parent,sizeof(parent),"%s",job->destination);
    snprintf(name,sizeof(name),".switch-launcher-zip-%016llx",(unsigned long long)armGetSystemTick());
    if (!sdParent(parent) || !sdJoin(temp,parent,name)) return false;
    bool extract = job->archive == SdArchiveExtract;
    if (extract) {
        if (mkdir(temp,0777)) return false;
    } else {
        int fd = open(temp,O_CREAT | O_EXCL | O_WRONLY,0666);
        if (fd < 0) return false;
        close(fd);
    }
    bool ok = extract ? sdExtractZip(job->source,temp,&job->cancel,&job->copied) :
        sdWriteZip(job->source,temp,job->directory,6,&job->cancel,&job->copied);
    if (ok && !atomic_load(&job->cancel) && publishItem(temp,job,extract)) return true;
    bool removed;
    if (extract) {
        FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
        removed = fs && R_SUCCEEDED(fsFsDeleteDirectoryRecursively(fs,temp+5));
    } else removed = !unlink(temp);
    if (!removed)
        snprintf(job->message,sizeof(job->message),"A temporary archive item remains as %s.",name);
    return false;
}

static bool deleteItem(SdTransfer *job)
{
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    const char *path = job->source;
    if (!fs || strncmp(path,"sdmc:/",6) || !path[6]) return false;
    Result rc = job->directory ? fsFsDeleteDirectoryRecursively(fs,path+5) : fsFsDeleteFile(fs,path+5);
    if (R_FAILED(rc)) {
        snprintf(job->message,sizeof(job->message),job->directory ?
            "Folder deletion failed or was incomplete (0x%08X)." : "File deletion failed (0x%08X).",rc);
        return false;
    }
    return true;
}

static bool sumFolder(const char *path, SdTransfer *job, unsigned depth)
{
    if (depth >= 48 || atomic_load(&job->cancel)) return false;
    SdEntry *items = NULL;
    size_t count = 0;
    if (!sdReadFolder(path,&items,&count)) return false;
    bool ok = true;
    for (size_t i = 0; i < count && ok && !atomic_load(&job->cancel); ++i) {
        if (items[i].directory) {
            char child[SD_PATH_SIZE];
            ok = sdJoin(child,path,items[i].name) && sumFolder(child,job,depth+1);
        } else {
            uint64_t total = atomic_load(&job->copied);
            ok = items[i].size <= UINT64_MAX-total;
            if (ok) atomic_store(&job->copied,total+items[i].size);
        }
    }
    free(items);
    return ok && !atomic_load(&job->cancel);
}

static bool measureItem(SdTransfer *job)
{
    if (job->directory) return sumFolder(job->source,job,0);
    struct stat info;
    if (stat(job->source,&info) || !S_ISREG(info.st_mode) || info.st_size < 0) return false;
    atomic_store(&job->copied,(uint64_t)info.st_size);
    return true;
}

void *sdRunTransfer(void *data)
{
    SdTransfer *job = data;
    if (job->properties) {
        job->ok = measureItem(job);
        if (!job->ok) snprintf(job->message,sizeof(job->message),"%s",
            atomic_load(&job->cancel) ? "Size check cancelled." : "Could not read the complete item.");
        atomic_store(&job->done,true);
        return NULL;
    }
    if (job->archive) {
        job->ok = archiveTransfer(job);
        if (!job->message[0]) {
            const char *message = job->ok ? (job->archive == SdArchiveExtract ? "ZIP extracted." : "ZIP archive created.") :
                atomic_load(&job->cancel) ? "Archive operation cancelled." :
                job->archive == SdArchiveExtract ? "Could not extract this ZIP. Check the archive and available space." :
                "Could not create the ZIP. Check SD access and available space.";
            snprintf(job->message,sizeof(job->message),"%s",message);
        }
        atomic_store(&job->done,true);
        return NULL;
    }
    job->ok = job->remove ? deleteItem(job) : job->move ?
        publishItem(job->source,job,job->directory) : copyItem(job);
    if (job->ok && !job->message[0]) snprintf(job->message,sizeof(job->message),"%s completed.",job->remove ? "Delete" : job->move ? "Move" : "Copy");
    else if (!job->message[0]) snprintf(job->message,sizeof(job->message),"%s",
        job->remove ? "Could not delete this item." : atomic_load(&job->cancel) ? "Copy cancelled." : "Copy failed. Check available space and file access.");
    atomic_store(&job->done,true);
    return NULL;
}
