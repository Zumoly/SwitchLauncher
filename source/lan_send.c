#include <arpa/inet.h>
#include <fcntl.h>
#include <pthread.h>
#include <strings.h>
#include <sys/socket.h>
#include <curl/curl.h>
#include <jansson.h>
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "lan_send.h"
#include "sd_archive.h"

bool lanCertificateFingerprint(char fingerprint[LOCALSEND_FINGERPRINT_SIZE])
{
    FILE *file = fopen(LOCALSEND_CLIENT_FINGERPRINT,"rb");
    if (!file) return false;
    char line[68];
    size_t length = fread(line,1,sizeof(line)-1,file);
    bool complete = feof(file) && !ferror(file);
    fclose(file);
    line[length] = 0;
    length = strcspn(line,"\r\n");
    if (!complete || length != LOCALSEND_FINGERPRINT_SIZE-1 ||
        strspn(line,"0123456789abcdefABCDEF") != length) return false;
    memcpy(fingerprint,line,length);
    fingerprint[length] = 0;
    return true;
}

static pthread_once_t deviceIdentityOnce = PTHREAD_ONCE_INIT;
static char deviceFingerprint[LOCALSEND_FINGERPRINT_SIZE];

static void loadDeviceIdentity(void)
{
    if (lanCertificateFingerprint(deviceFingerprint)) return;
    static const char path[] = "sdmc:/config/switch-launcher/localsend-device-id";
    FILE *file = fopen(path,"rb");
    char saved[LOCALSEND_FINGERPRINT_SIZE] = {0};
    if (file) {
        size_t size = fread(saved,1,sizeof(saved),file);
        fclose(file);
        if (size == sizeof(saved)-1 && strspn(saved,"0123456789abcdefABCDEF") == size) {
            memcpy(deviceFingerprint,saved,size);
            return;
        }
    }
    snprintf(deviceFingerprint,sizeof(deviceFingerprint),"%016llx%016llx%016llx%016llx",
        (unsigned long long)randomGet64(),(unsigned long long)randomGet64(),
        (unsigned long long)randomGet64(),(unsigned long long)randomGet64());
    mkdir("sdmc:/config",0777);
    mkdir("sdmc:/config/switch-launcher",0777);
    char temp[] = "sdmc:/config/switch-launcher/.localsend-device-id-XXXXXX";
    int fd = mkstemp(temp);
    if (fd < 0) return;
    bool written = write(fd,deviceFingerprint,sizeof(deviceFingerprint)-1) == sizeof(deviceFingerprint)-1 &&
        !fsync(fd);
    if (close(fd)) written = false;
    if (!written || rename(temp,path)) unlink(temp);
}

const char *lanDeviceFingerprint(void)
{
    pthread_once(&deviceIdentityOnce,loadDeviceIdentity);
    return deviceFingerprint;
}

json_t *lanDeviceInfo(void)
{
    return json_pack("{s:s,s:s,s:s,s:s,s:s,s:i,s:s,s:b}",
        "alias","Switch Launcher","version","2.1","deviceModel","Nintendo Switch","deviceType","mobile",
        "fingerprint",lanDeviceFingerprint(),"port",LOCALSEND_DEVICE_PORT,"protocol","http","download",0);
}

bool lanSendAddress(const char *address, char endpoint[32])
{
    char ip[16];
    size_t n = strcspn(address,":");
    if (!n || n >= sizeof(ip)) return false;
    memcpy(ip,address,n);
    ip[n] = 0;
    struct in_addr addr;
    if (inet_pton(AF_INET,ip,&addr) != 1) return false;
    unsigned port = LOCALSEND_DEVICE_PORT;
    if (address[n]) {
        const char *digits = address+n+1;
        size_t count = strlen(digits);
        if (!count || count > 5 || strspn(digits,"0123456789") != count) return false;
        port = (unsigned)strtoul(digits,NULL,10);
        if (!port || port > 65535) return false;
    }
    snprintf(endpoint,32,"%s:%u",ip,port);
    return true;
}

typedef struct { char bytes[8192]; size_t length; } Reply;

static size_t receiveReply(char *bytes, size_t size, size_t count, void *context)
{
    Reply *reply = context;
    size_t length = size*count;
    if (length > sizeof(reply->bytes)-reply->length) return 0;
    memcpy(reply->bytes+reply->length,bytes,length);
    reply->length += length;
    return length;
}

static int transferProgress(void *context, curl_off_t totalDown, curl_off_t down,
    curl_off_t totalUp, curl_off_t up)
{
    (void)totalDown;
    (void)down;
    LanSend *job = context;
    if (totalUp > 0) atomic_store(&job->sent,job->sentBase+(uint64_t)up);
    return atomic_load(&job->cancel);
}

static size_t readUpload(char *out, size_t size, size_t count, void *context)
{
    FILE *file = context;
    size_t read = fread(out,1,size*count,file);
    return ferror(file) ? CURL_READFUNC_ABORT : read;
}

static long request(CURL *curl, LanSend *job, const char *protocol, const char *route,
    const char *body, FILE *upload, curl_off_t length, Reply *reply)
{
    char url[1024];
    int size = snprintf(url,sizeof(url),"%s://%s/api/localsend/v2/%s",protocol,job->address,route);
    if (size < 0 || (size_t)size >= sizeof(url)) return 0;
    reply->length = 0;
    curl_easy_reset(curl);
    curl_easy_setopt(curl,CURLOPT_URL,url);
    curl_easy_setopt(curl,CURLOPT_PROXY,"");
    curl_easy_setopt(curl,CURLOPT_PROTOCOLS,(long)(CURLPROTO_HTTP|CURLPROTO_HTTPS));
    curl_easy_setopt(curl,CURLOPT_CONNECTTIMEOUT,4L);
    curl_easy_setopt(curl,CURLOPT_TIMEOUT,upload ? 0L : body && *body ? 120L : 5L);
    curl_easy_setopt(curl,CURLOPT_LOW_SPEED_LIMIT,1L);
    curl_easy_setopt(curl,CURLOPT_LOW_SPEED_TIME,upload ? 30L : 120L);
    // LocalSend uses a self-signed certificate for the explicitly entered LAN peer.
    curl_easy_setopt(curl,CURLOPT_SSL_VERIFYPEER,0L);
    curl_easy_setopt(curl,CURLOPT_SSL_VERIFYHOST,0L);
    if (!strcmp(protocol,"https") && !access(LOCALSEND_CLIENT_IDENTITY,R_OK)) {
        curl_easy_setopt(curl,CURLOPT_SSLCERT,LOCALSEND_CLIENT_IDENTITY);
        curl_easy_setopt(curl,CURLOPT_SSLCERTTYPE,"P12");
        curl_easy_setopt(curl,CURLOPT_KEYPASSWD,LOCALSEND_CLIENT_PASSWORD);
    }
    curl_easy_setopt(curl,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(curl,CURLOPT_WRITEFUNCTION,receiveReply);
    curl_easy_setopt(curl,CURLOPT_WRITEDATA,reply);
    if (upload || !body || *body) {
        curl_easy_setopt(curl,CURLOPT_NOPROGRESS,0L);
        curl_easy_setopt(curl,CURLOPT_XFERINFOFUNCTION,transferProgress);
        curl_easy_setopt(curl,CURLOPT_XFERINFODATA,job);
    }
    struct curl_slist *headers = NULL;
    if (upload || body) {
        headers = curl_slist_append(NULL,upload ?
            "Content-Type: application/octet-stream" : "Content-Type: application/json");
        if (!headers) return 0;
        curl_easy_setopt(curl,CURLOPT_HTTPHEADER,headers);
        curl_easy_setopt(curl,CURLOPT_POST,1L);
        if (upload) {
            curl_easy_setopt(curl,CURLOPT_READFUNCTION,readUpload);
            curl_easy_setopt(curl,CURLOPT_READDATA,upload);
            curl_easy_setopt(curl,CURLOPT_POSTFIELDSIZE_LARGE,length);
        } else curl_easy_setopt(curl,CURLOPT_POSTFIELDS,body);
    }
    long code = 0;
    if (curl_easy_perform(curl) == CURLE_OK) curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&code);
    curl_slist_free_all(headers);
    return code;
}

typedef struct {
    char id[16], path[SD_PATH_SIZE];
    curl_off_t size;
    bool temporary;
} TransferFile;

static json_t *prepareFiles(LanSend *job, TransferFile *files)
{
    json_t *entries = json_object();
    if (!entries) return NULL;
    for (size_t i = 0; i < job->count; ++i) {
        const LanSendItem *item = &job->items[i];
        TransferFile *file = &files[i];
        if (atomic_load(&job->cancel)) goto fail;
        if (item->folder) {
            snprintf(file->path,sizeof(file->path),"%s",job->staging);
            int fd = mkstemp(file->path);
            if (fd < 0) goto fail;
            close(fd);
            file->temporary = true;
            if (!sdWriteZip(item->path,file->path,true,0,&job->cancel,NULL)) {
                snprintf(job->message,sizeof(job->message),"Could not package a folder. Check SD space and access.");
                goto fail;
            }
        } else snprintf(file->path,sizeof(file->path),"%s",item->path);
        struct stat st;
        if (stat(file->path,&st) || !S_ISREG(st.st_mode) || st.st_size < 0) goto fail;
        file->size = st.st_size;
        snprintf(file->id,sizeof(file->id),"%u",(unsigned)i+1);
        char name[SD_ENTRY_NAME+5];
        snprintf(name,sizeof(name),"%s%s",strrchr(item->path,'/')+1,item->folder ? ".zip" : "");
        if (json_object_set_new(entries,file->id,json_pack("{s:s,s:s,s:I,s:s}",
            "id",file->id,"fileName",name,"size",(json_int_t)file->size,
            "fileType",item->folder ? "application/zip" : "application/octet-stream"))) goto fail;
    }
    return entries;
fail:
    json_decref(entries);
    return NULL;
}

static void sendPayload(LanSend *job, TransferFile *files, json_t *entries)
{
    CURL *curl = curl_easy_init();
    if (!curl) return;
    Reply reply;
    const char *protocol = "https";
    long code = request(curl,job,protocol,"info",NULL,NULL,0,&reply);
    if (!code && !atomic_load(&job->cancel)) {
        protocol = "http";
        code = request(curl,job,protocol,"info",NULL,NULL,0,&reply);
    }
    json_t *info = code == 200 ? json_loadb(reply.bytes,reply.length,0,NULL) : NULL;
    if (!json_is_string(json_object_get(info,"alias"))) {
        snprintf(job->message,sizeof(job->message),"No LocalSend receiver at %s.",job->address);
        goto finish;
    }
    char fingerprint[LOCALSEND_FINGERPRINT_SIZE];
    if (!strcmp(protocol,"https") && !access(LOCALSEND_CLIENT_IDENTITY,R_OK) &&
        !lanCertificateFingerprint(fingerprint)) {
        snprintf(job->message,sizeof(job->message),"Update the LocalSend identity on the SD card.");
        goto finish;
    }
    json_t *device = lanDeviceInfo();
    json_t *payload = device ? json_pack("{s:o,s:O}","info",device,"files",entries) : NULL;
    char *body = payload ? json_dumps(payload,JSON_COMPACT) : NULL;
    json_decref(payload);
    if (!body) goto finish;
    atomic_store(&job->phase,LanSendWaiting);
    code = request(curl,job,protocol,"prepare-upload",body,NULL,0,&reply);
    free(body);
    if (code != 200) {
        if (code == 401) snprintf(job->message,sizeof(job->message),"Turn off the receive PIN in LocalSend, then retry.");
        else if (code == 403) {
            json_t *error = json_loadb(reply.bytes,reply.length,0,NULL);
            const char *reason = json_string_value(json_object_get(error,"message"));
            if (reason && strstr(reason,"Fingerprint"))
                snprintf(job->message,sizeof(job->message),"Windows rejected the certificate fingerprint. Update the SD identity.");
            else if (reason)
                snprintf(job->message,sizeof(job->message),"LocalSend rejected the transfer: %.110s",reason);
            else snprintf(job->message,sizeof(job->message),"The receiver declined the transfer (HTTP 403).");
            json_decref(error);
        } else if (code == 204) snprintf(job->message,sizeof(job->message),"The receiver selected no items to transfer.");
        else snprintf(job->message,sizeof(job->message),"Receiver did not accept the transfer (HTTP %ld).",code);
        goto finish;
    }
    json_t *accepted = json_loadb(reply.bytes,reply.length,0,NULL);
    const char *session = json_string_value(json_object_get(accepted,"sessionId"));
    char *sid = session && strlen(session) < 128 ? curl_easy_escape(curl,session,0) : NULL;
    size_t acceptedCount = 0;
    uint64_t total = 0;
    for (size_t i = 0; sid && i < job->count; ++i) {
        if (!json_is_string(json_object_get(json_object_get(accepted,"files"),files[i].id))) continue;
        ++acceptedCount;
        total += (uint64_t)files[i].size;
    }
    atomic_store(&job->total,total);
    if (acceptedCount) atomic_store(&job->phase,LanSendUploading);
    for (size_t i = 0; sid && i < job->count && !atomic_load(&job->cancel); ++i) {
        const TransferFile *file = &files[i];
        const char *token = json_string_value(json_object_get(json_object_get(accepted,"files"),file->id));
        if (!token) continue;
        char *key = strlen(token) < 128 ? curl_easy_escape(curl,token,0) : NULL;
        FILE *stream = key ? fopen(file->path,"rb") : NULL;
        if (!stream) { curl_free(key); break; }
        char route[850];
        snprintf(route,sizeof(route),"upload?sessionId=%s&fileId=%s&token=%s",sid,file->id,key);
        curl_free(key);
        code = request(curl,job,protocol,route,NULL,stream,file->size,&reply);
        fclose(stream);
        if (code < 200 || code >= 300) break;
        job->sentBase += (uint64_t)file->size;
        atomic_store(&job->sent,job->sentBase);
        ++job->completed;
    }
    bool cancelled = atomic_load(&job->cancel);
    job->ok = job->completed && job->completed == acceptedCount && !cancelled;
    if (sid && !job->ok) {
        char route[425];
        snprintf(route,sizeof(route),"cancel?sessionId=%s",sid);
        request(curl,job,protocol,route,"",NULL,0,&reply);
    }
    curl_free(sid);
    json_decref(accepted);
finish:
    json_decref(info);
    curl_easy_cleanup(curl);
}

void *lanSendRun(void *data)
{
    LanSend *job = data;
    job->completed = job->sentBase = 0;
    job->ok = false;
    TransferFile *files = job->count && job->count <= LanSendLimit ? calloc(job->count,sizeof(*files)) : NULL;
    json_t *entries = files ? prepareFiles(job,files) : NULL;
    if (entries && !atomic_load(&job->cancel)) sendPayload(job,files,entries);
    if (files) for (size_t i = 0; i < job->count; ++i)
        if (files[i].temporary) unlink(files[i].path);
    free(files);
    json_decref(entries);
    if (job->completed)
        snprintf(job->message,sizeof(job->message),"Sent %zu of %zu file%s/folder%s.",job->completed,
            job->count,job->count == 1 ? "" : "s",job->count == 1 ? "" : "s");
    else if (atomic_load(&job->cancel)) snprintf(job->message,sizeof(job->message),"Transfer cancelled.");
    else if (!job->message[0]) snprintf(job->message,sizeof(job->message),"Transfer failed. Check LocalSend and the LAN connection.");
    atomic_store(&job->done,true);
    return NULL;
}

