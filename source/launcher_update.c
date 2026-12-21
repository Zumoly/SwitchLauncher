#include <switch.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "launcher_update.h"

typedef struct { unsigned parts[3]; } Version;

static bool parseVersion(const char *text, Version *version)
{
    for (unsigned i = 0; i < 3; ++i) {
        if (!isdigit((unsigned char)*text)) return false;
        char *end;
        unsigned long part = strtoul(text,&end,10);
        if (part > 999999 || *end != (i < 2 ? '.' : 0)) return false;
        version->parts[i] = (unsigned)part;
        if (i < 2) text = end+1;
    }
    return true;
}

static int compareVersion(Version left, Version right)
{
    for (unsigned i = 0; i < 3; ++i) {
        if (left.parts[i] != right.parts[i])
            return left.parts[i] > right.parts[i] ? 1 : -1;
    }
    return 0;
}

static bool sectionFits(const NroAssetSection *section, uint64_t size, uint64_t minimum)
{
    return section->offset >= sizeof(NroAssetHeader) && section->offset <= size &&
        section->size >= minimum && section->size <= size-section->offset;
}

static bool readVersion(const char *path, char text[16], Version *version)
{
    struct stat info;
    if (stat(path,&info) || !S_ISREG(info.st_mode) ||
        info.st_size < (off_t)(sizeof(NroStart)+sizeof(NroHeader)) || info.st_size > LONG_MAX)
        return false;
    FILE *file = fopen(path,"rb");
    if (!file) return false;
    NroHeader header;
    NroAssetHeader assets;
    NacpStruct nacp;
    uint64_t size = (uint64_t)info.st_size;
    bool ok = !fseek(file,sizeof(NroStart),SEEK_SET) && fread(&header,sizeof(header),1,file) == 1 &&
        header.magic == NROHEADER_MAGIC && header.size >= sizeof(NroStart)+sizeof(header) &&
        header.size <= size && size-header.size >= sizeof(assets);
    for (unsigned i = 0; ok && i < 3; ++i) {
        const NroSegment *segment = &header.segments[i];
        ok = segment->file_off <= header.size && segment->size <= header.size-segment->file_off;
    }
    if (ok) ok = !fseek(file,(long)header.size,SEEK_SET) && fread(&assets,sizeof(assets),1,file) == 1 &&
        assets.magic == NROASSETHEADER_MAGIC && assets.version == NROASSETHEADER_VERSION &&
        sectionFits(&assets.nacp,size-header.size,sizeof(nacp)) &&
        sectionFits(&assets.romfs,size-header.size,1) &&
        !fseek(file,(long)(header.size+assets.nacp.offset),SEEK_SET) && fread(&nacp,sizeof(nacp),1,file) == 1;
    fclose(file);
    if (!ok) return false;
    bool named = false;
    for (size_t i = 0; !named && i < sizeof(nacp.lang)/sizeof(*nacp.lang); ++i)
        named = !strncmp(nacp.lang[i].name,"Switch Launcher",sizeof(nacp.lang[i].name)) &&
            (!strncmp(nacp.lang[i].author,"Zumoly",sizeof(nacp.lang[i].author)) ||
             !strncmp(nacp.lang[i].author,"Moussa GOITA",sizeof(nacp.lang[i].author)));
    if (!named || !memchr(nacp.display_version,0,sizeof(nacp.display_version))) return false;
    if (!parseVersion(nacp.display_version,version)) return false;
    snprintf(text,16,"%s",nacp.display_version);
    return true;
}

bool launcherUpdateSetup(LauncherUpdate *job, const char *runningPath)
{
    static const char fallback[] = "sdmc:/switch/SwitchLauncher/SwitchLauncher.nro";
    job->target[0] = job->directory[0] = 0;
    if (!runningPath || !*runningPath) runningPath = fallback;
    int length = snprintf(job->target,sizeof(job->target),"%s%s",
        runningPath[0] == '/' ? "sdmc:" : "",runningPath);
    if (length < 0 || (size_t)length >= sizeof(job->target) || strncmp(job->target,"sdmc:/",6))
        snprintf(job->target,sizeof(job->target),"%s",fallback);
    const char *ext = strrchr(job->target,'.');
    if (!ext || strcasecmp(ext,".nro")) snprintf(job->target,sizeof(job->target),"%s",fallback);
    char parent[SD_PATH_SIZE];
    snprintf(parent,sizeof(parent),"%s",job->target);
    return sdParent(parent) && sdJoin(job->directory,parent,"Update") &&
        (!mkdir(job->directory,0777) || errno == EEXIST);
}

static bool backupPath(const LauncherUpdate *job, const char *name, char path[SD_PATH_SIZE])
{
    const char prefix[] = "SwitchLauncher-";
    const char suffix[] = ".nro.bak";
    size_t length = strlen(name);
    char parent[SD_PATH_SIZE], versionText[16];
    Version version;
    if (length <= sizeof(prefix)+sizeof(suffix)-2 ||
        strncasecmp(name,prefix,sizeof(prefix)-1) ||
        strcasecmp(name+length-(sizeof(suffix)-1),suffix) || !sdValidName(name))
        return false;
    snprintf(parent,sizeof(parent),"%s",job->target);
    return sdParent(parent) && sdJoin(path,parent,name) && readVersion(path,versionText,&version);
}

bool launcherUpdateListBackups(const LauncherUpdate *job, SdEntry **items, size_t *count)
{
    char parent[SD_PATH_SIZE];
    snprintf(parent,sizeof(parent),"%s",job->target);
    if (!sdParent(parent) || !sdReadFolder(parent,items,count)) return false;
    size_t kept = 0;
    for (size_t i = 0; i < *count; ++i) {
        char path[SD_PATH_SIZE];
        if (!(*items)[i].directory && backupPath(job,(*items)[i].name,path))
            (*items)[kept++] = (*items)[i];
    }
    *count = kept;
    return true;
}

bool launcherUpdateDeleteBackup(const LauncherUpdate *job, const char *name)
{
    char path[SD_PATH_SIZE];
    return backupPath(job,name,path) && !unlink(path);
}

static void scanUpdates(LauncherUpdate *job)
{
    job->candidate[0] = job->version[0] = 0;
    job->comparison = UpdateNoCandidate;
    Version installed, newest = {0};
    if (!readVersion(job->target,job->current,&installed)) {
        snprintf(job->message,sizeof(job->message),"Could not identify the installed Switch Launcher NRO.");
        return;
    }
    DIR *folder = opendir(job->directory);
    if (!folder) {
        snprintf(job->message,sizeof(job->message),"Could not open the Update folder.");
        return;
    }
    bool sawNro = false;
    struct dirent *entry;
    while ((entry = readdir(folder))) {
        const char *ext = strrchr(entry->d_name,'.');
        if (!ext || strcasecmp(ext,".nro")) continue;
        sawNro = true;
        char path[SD_PATH_SIZE], text[16];
        Version version;
        if (!sdJoin(path,job->directory,entry->d_name) || !readVersion(path,text,&version)) continue;
        int order = compareVersion(version,newest);
        if (!job->candidate[0] || order > 0 || (!order && strcmp(path,job->candidate) < 0)) {
            newest = version;
            snprintf(job->candidate,sizeof(job->candidate),"%s",path);
            snprintf(job->version,sizeof(job->version),"%s",text);
        }
    }
    closedir(folder);
    if (!job->candidate[0]) {
        snprintf(job->message,sizeof(job->message),"%s",sawNro ?
            "No readable Switch Launcher version was found in the NRO files." :
            "No .nro files found in this Update folder.");
        return;
    }
    int comparison = compareVersion(newest,installed);
    job->comparison = comparison == 0 ? UpdateSame : comparison > 0 ? UpdateNewer : UpdateOlder;
}

static bool copyVerified(const char *source, char *stage)
{
    FILE *in = fopen(source,"rb");
    if (!in) return false;
    int fd = mkstemp(stage);
    if (fd < 0) { fclose(in); return false; }
    FILE *out = fdopen(fd,"wb");
    if (!out) close(fd);
    enum { BufferSize = 128*1024 };
    unsigned char *buffer = malloc(BufferSize);
    Sha256Context hash;
    sha256ContextCreate(&hash);
    bool ok = out && buffer;
    while (ok) {
        size_t count = fread(buffer,1,BufferSize,in);
        if (!count) { ok = !ferror(in); break; }
        sha256ContextUpdate(&hash,buffer,count);
        ok = fwrite(buffer,1,count,out) == count;
    }
    if (ok) ok = !fflush(out) && !fsync(fd);
    if (out && fclose(out)) ok = false;
    fclose(in);
    unsigned char expected[32], actual[32];
    sha256ContextGetHash(&hash,expected);
    FILE *check = ok ? fopen(stage,"rb") : NULL;
    ok = check != NULL;
    if (check) {
        sha256ContextCreate(&hash);
        size_t count;
        while ((count = fread(buffer,1,BufferSize,check))) sha256ContextUpdate(&hash,buffer,count);
        sha256ContextGetHash(&hash,actual);
        ok = !ferror(check) && !memcmp(expected,actual,sizeof(expected));
        fclose(check);
    }
    free(buffer);
    if (!ok) unlink(stage);
    return ok;
}

static void installUpdate(LauncherUpdate *job)
{
    char old[16], offered[16];
    Version before, next;
    if (!readVersion(job->target,old,&before) || strcmp(old,job->current) ||
        !readVersion(job->candidate,offered,&next) || strcmp(offered,job->version)) {
        snprintf(job->message,sizeof(job->message),"The launcher or update changed. Press R to check again.");
        return;
    }
    int comparison = compareVersion(next,before);
    if (!comparison || (comparison < 0 && !job->allowDowngrade)) {
        snprintf(job->message,sizeof(job->message),"%s",comparison ?
            "Confirm the downgrade before installing." : "This version is already installed.");
        return;
    }
    char parent[SD_PATH_SIZE], stage[SD_PATH_SIZE], backup[SD_PATH_SIZE];
    snprintf(parent,sizeof(parent),"%s",job->target);
    if (!sdParent(parent) || !sdJoin(stage,parent,".launcher-update-XXXXXX") ||
        !copyVerified(job->candidate,stage)) {
        snprintf(job->message,sizeof(job->message),"Could not stage and verify the new NRO. Check SD free space.");
        return;
    }
    bool matching = readVersion(stage,offered,&next) && !strcmp(offered,job->version);
    char backupName[72];
    bool available = false;
    for (int number = 0; matching && number < 100; ++number) {
        if (number) snprintf(backupName,sizeof(backupName),"SwitchLauncher-%s-%d.nro.bak",old,number);
        else snprintf(backupName,sizeof(backupName),"SwitchLauncher-%s.nro.bak",old);
        if (!sdJoin(backup,parent,backupName)) break;
        if (access(backup,F_OK) && errno == ENOENT) { available = true; break; }
    }
    if (!available || !sdRename(job->target,backup,false,job->message)) {
        if (!job->message[0]) snprintf(job->message,sizeof(job->message),"Could not keep a backup of the current NRO.");
        unlink(stage);
        return;
    }
    if (!sdRename(stage,job->target,false,job->message)) {
        char restore[SD_RESULT_SIZE];
        if (sdRename(backup,job->target,false,restore))
            snprintf(job->message,sizeof(job->message),"Could not install the update. The previous NRO was restored.");
        else snprintf(job->message,sizeof(job->message),"Restore %s manually. The previous NRO is intact.",backupName);
        unlink(stage);
        return;
    }
    job->installed = true;
    snprintf(job->message,sizeof(job->message),"Installed %s. Restart Switch Launcher to use it.",job->version);
}

void *launcherUpdateRun(void *data)
{
    LauncherUpdate *job = data;
    job->message[0] = 0;
    if (job->applying) installUpdate(job);
    else scanUpdates(job);
    atomic_store(&job->done,true);
    return NULL;
}
