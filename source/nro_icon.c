#include <switch.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nro_icon.h"

#ifndef O_BINARY
#define O_BINARY 0
#endif

#define NRO_ICON_LIMIT (128*1024)

static bool readLayout(FILE *file, NroHeader *header, NroAssetHeader *assets, u64 *length)
{
    long end = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
    if (end < 0 || fseek(file, sizeof(NroStart), SEEK_SET) ||
        fread(header, sizeof(*header), 1, file) != 1 || header->magic != NROHEADER_MAGIC ||
        header->size < sizeof(NroStart)+sizeof(*header) ||
        (u64)end < (u64)header->size+sizeof(*assets) ||
        fseek(file, header->size, SEEK_SET) || fread(assets, sizeof(*assets), 1, file) != 1 ||
        assets->magic != NROASSETHEADER_MAGIC || assets->version != NROASSETHEADER_VERSION)
        return false;
    *length = end;
    u64 available = *length-header->size;
    const NroAssetSection sections[] = {assets->icon, assets->nacp, assets->romfs};
    for (size_t i = 0; i < 3; ++i) {
        NroAssetSection a = sections[i];
        if (!a.size) continue;
        if (a.offset < sizeof(*assets) || a.offset > available || a.size > available-a.offset)
            return false;
        for (size_t j = 0; j < i; ++j) {
            NroAssetSection b = sections[j];
            if (b.size && a.offset < b.offset+b.size && b.offset < a.offset+a.size) return false;
        }
    }
    return true;
}

unsigned char *readEmbeddedNroIcon(const char *path, int *size)
{
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    NroHeader header;
    NroAssetHeader assets;
    u64 length;
    unsigned char *icon = NULL;
    if (readLayout(file, &header, &assets, &length) && assets.icon.size &&
        assets.icon.size <= NRO_ICON_LIMIT && !fseek(file, header.size+assets.icon.offset, SEEK_SET)) {
        icon = malloc(assets.icon.size);
        if (icon && fread(icon, 1, assets.icon.size, file) != assets.icon.size) {
            free(icon);
            icon = NULL;
        }
        if (icon) *size = (int)assets.icon.size;
    }
    fclose(file);
    return icon;
}

static bool readNacp(FILE *file, const NroHeader *header, const NroAssetHeader *assets, NacpStruct *nacp)
{
    return assets->nacp.size >= sizeof(*nacp) &&
        !fseek(file,(long)(header->size+assets->nacp.offset),SEEK_SET) &&
        fread(nacp,sizeof(*nacp),1,file) == 1;
}

bool readEmbeddedNroAuthor(const char *path, char author[NRO_AUTHOR_SIZE])
{
    author[0] = 0;
    FILE *file = fopen(path,"rb");
    if (!file) return false;
    NroHeader header;
    NroAssetHeader assets;
    u64 length;
    NacpStruct nacp;
    bool ok = readLayout(file,&header,&assets,&length) && readNacp(file,&header,&assets,&nacp);
    fclose(file);
    if (ok) {
        for (size_t i = 0; i < sizeof(nacp.lang)/sizeof(*nacp.lang); ++i) {
            const NacpLanguageEntry *entry = &nacp.lang[i];
            if (!entry->name[0] || !entry->author[0]) continue;
            snprintf(author,NRO_AUTHOR_SIZE,"%.*s",NRO_AUTHOR_SIZE-1,entry->author);
            break;
        }
    }
    return ok;
}

static bool writeRegion(FILE *file, long offset, const unsigned char *bytes, size_t size)
{
    clearerr(file);
    return !fseek(file,offset,SEEK_SET) && fwrite(bytes,1,size,file) == size &&
        !fflush(file) && !fsync(fileno(file));
}

static bool checkRegion(FILE *file, long offset, const unsigned char *expected, size_t size)
{
    unsigned char buffer[4096];
    if (fseek(file,offset,SEEK_SET)) return false;
    while (size) {
        size_t chunk = size < sizeof(buffer) ? size : sizeof(buffer);
        if (fread(buffer,1,chunk,file) != chunk || memcmp(buffer,expected,chunk)) return false;
        expected += chunk;
        size -= chunk;
    }
    return true;
}

static bool saveNroBackup(FILE *source, u64 length, const char *path)
{
    char backup[536];
    int fd = -1;
    for (unsigned copy = 0; copy < 1000; ++copy) {
        int count = copy ? snprintf(backup,sizeof(backup),"%s.%u.bk",path,copy) :
            snprintf(backup,sizeof(backup),"%s.bk",path);
        if (count < 0 || count >= (int)sizeof(backup)) return false;
        fd = open(backup,O_CREAT | O_EXCL | O_RDWR | O_BINARY,0666);
        if (fd >= 0 || errno != EEXIST) break;
    }
    if (fd < 0) return false;
    FILE *out = fdopen(fd,"w+b");
    if (!out) close(fd);
    const size_t block = 64*1024;
    unsigned char *buffer = malloc(block*2);
    bool ok = out && buffer && !fseek(source,0,SEEK_SET);
    for (u64 left = length; ok && left;) {
        size_t chunk = left < block ? (size_t)left : block;
        ok = fread(buffer,1,chunk,source) == chunk && fwrite(buffer,1,chunk,out) == chunk;
        left -= chunk;
    }
    if (ok) ok = !fflush(out) && !fsync(fd) && ftell(out) == (long)length &&
        !fseek(out,0,SEEK_SET) && !fseek(source,0,SEEK_SET);
    for (u64 left = length; ok && left;) {
        size_t chunk = left < block ? (size_t)left : block;
        ok = fread(buffer,1,chunk,source) == chunk && fread(buffer+block,1,chunk,out) == chunk &&
            !memcmp(buffer,buffer+block,chunk);
        left -= chunk;
    }
    free(buffer);
    if (out && fclose(out)) ok = false;
    if (!ok) unlink(backup);
    return ok;
}

bool replaceEmbeddedNroIcon(const char *path, const unsigned char *jpeg, size_t size,
    const char *author, char *message, size_t messageSize)
{
    if (!jpeg || size < 4 || size > NRO_ICON_LIMIT || memcmp(jpeg,"\xff\xd8\xff",3) ||
        memcmp(jpeg+size-2,"\xff\xd9",2)) {
        snprintf(message,messageSize,"Replacement must be a valid JPG icon.");
        return false;
    }
    FILE *file = fopen(path,"r+b");
    NroHeader header;
    NroAssetHeader assets;
    u64 length;
    if (!file || !readLayout(file,&header,&assets,&length) ||
        !assets.icon.size || assets.icon.size > NRO_ICON_LIMIT) {
        if (file) fclose(file);
        snprintf(message,messageSize,"Could not open this NRO's embedded icon for writing.");
        return false;
    }
    size_t capacity = (size_t)assets.icon.size;
    if (size > capacity) {
        fclose(file);
        snprintf(message,messageSize,"Image is too large for this NRO's icon slot. Try simpler artwork.");
        return false;
    }
    long offset = (long)(header.size+assets.icon.offset);
    long nacpOffset = 0;
    NacpStruct originalNacp, newNacp;
    if (author) {
        if (!*author || strlen(author) >= NRO_AUTHOR_SIZE || !readNacp(file,&header,&assets,&originalNacp)) {
            fclose(file);
            snprintf(message,messageSize,"Could not edit this NRO's author.");
            return false;
        }
        newNacp = originalNacp;
        bool named = false;
        for (size_t i = 0; i < sizeof(newNacp.lang)/sizeof(*newNacp.lang); ++i) {
            NacpLanguageEntry *entry = &newNacp.lang[i];
            if (!entry->name[0]) continue;
            named = true;
            memset(entry->author,0,sizeof(entry->author));
            memcpy(entry->author,author,strlen(author));
        }
        if (!named) {
            fclose(file);
            snprintf(message,messageSize,"This NRO does not have a named language entry to edit.");
            return false;
        }
        nacpOffset = (long)(header.size+assets.nacp.offset);
    }
    unsigned char *original = malloc(capacity), *replacement = calloc(1,capacity);
    bool haveOriginal = original && replacement && !fseek(file,offset,SEEK_SET) &&
        fread(original,1,capacity,file) == capacity;
    if (!haveOriginal || !saveNroBackup(file,length,path)) {
        free(original);
        free(replacement);
        fclose(file);
        snprintf(message,messageSize,"Could not verify a full NRO backup. Check available SD space.");
        return false;
    }
    memcpy(replacement,jpeg,size);
    bool ok = writeRegion(file,offset,replacement,capacity) && checkRegion(file,offset,replacement,capacity);
    bool triedAuthor = ok && author;
    if (triedAuthor)
        ok = writeRegion(file,nacpOffset,(const unsigned char *)&newNacp,sizeof(newNacp)) &&
            checkRegion(file,nacpOffset,(const unsigned char *)&newNacp,sizeof(newNacp));
    bool restored = true;
    if (!ok) {
        restored = writeRegion(file,offset,original,capacity) && checkRegion(file,offset,original,capacity);
        if (triedAuthor) {
            bool authorRestored = writeRegion(file,nacpOffset,(const unsigned char *)&originalNacp,sizeof(originalNacp)) &&
                checkRegion(file,nacpOffset,(const unsigned char *)&originalNacp,sizeof(originalNacp));
            restored = restored && authorRestored;
        }
    }
    fclose(file);
    free(original);
    free(replacement);
    if (ok) snprintf(message,messageSize,"%s Original NRO saved as .bk beside it.",author ? "Icon and author updated." : "Icon replaced.");
    else snprintf(message,messageSize,"%s",restored ? "NRO write failed. The original data was restored." :
        "NRO write failed. Recover the original NRO from the .bk backup.");
    return ok;
}
