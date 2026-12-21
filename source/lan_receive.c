#include <arpa/inet.h>
#include <ctype.h>
#include <curl/curl.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <jansson.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <switch.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "lan_receive.h"
#include "lan_send.h"

enum { ReceiveLimit = 512, MetadataLimit = 512*1024 };

typedef struct {
    char id[96], name[SD_PATH_SIZE], token[33], digest[65];
    uint64_t size;
    bool done;
} IncomingFile;

typedef struct {
    LanReceive *job;
    IncomingFile *files;
    size_t count, complete, roots;
    uint64_t totalBytes, completedBytes;
    uint32_t peer;
    long long deadline;
    char id[33], stage[SD_PATH_SIZE], final[SD_PATH_SIZE];
} Incoming;

typedef struct {
    char bytes[8192], method[8], route[1024];
    const char *body;
    size_t buffered;
    uint64_t size;
    bool hasLength, expect, chunked;
} HttpRequest;

static long long milliseconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC,&now);
    return (long long)now.tv_sec*1000 + now.tv_nsec/1000000;
}

static void randomId(char id[33])
{
    snprintf(id,33,"%016llx%016llx",(unsigned long long)randomGet64(),(unsigned long long)randomGet64());
}

static bool identifier(const char *value, size_t bound)
{
    return value && *value && strlen(value) < bound &&
        strspn(value,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == strlen(value);
}

static ssize_t receiveBytes(int client, void *out, size_t size, LanReceive *job, long long deadline)
{
    while (!atomic_load(&job->stop) && milliseconds() < deadline) {
        struct pollfd pending = {.fd=client,.events=POLLIN};
        int state = poll(&pending,1,100);
        if (state < 0 && errno != EINTR) break;
        if (state > 0) return recv(client,out,size,MSG_DONTWAIT);
    }
    return -1;
}

static bool sendBytes(int client, const char *bytes, size_t size)
{
    long long deadline = milliseconds()+2000;
    while (size && milliseconds() < deadline) {
        struct pollfd pending = {.fd=client,.events=POLLOUT};
        if (poll(&pending,1,100) <= 0) continue;
        ssize_t sent = send(client,bytes,size,MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent <= 0) return false;
        bytes += sent;
        size -= (size_t)sent;
    }
    return !size;
}

static bool respond(int client, int code, const char *json)
{
    size_t size = json ? strlen(json) : 0;
    char header[144];
    int length = snprintf(header,sizeof(header),"HTTP/1.1 %d Status\r\nConnection: close\r\n"
        "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n",code,size);
    return length > 0 && (size_t)length < sizeof(header) &&
        sendBytes(client,header,(size_t)length) && (!size || sendBytes(client,json,size));
}

static bool readRequest(int client, HttpRequest *request, LanReceive *job)
{
    size_t used = 0;
    long long deadline = milliseconds()+3000;
    char *body = NULL;
    while (!body && used < sizeof(request->bytes)-1) {
        ssize_t size = receiveBytes(client,request->bytes+used,sizeof(request->bytes)-1-used,job,deadline);
        if (size <= 0) return false;
        used += (size_t)size;
        request->bytes[used] = 0;
        body = strstr(request->bytes,"\r\n\r\n");
    }
    if (!body) return false;
    char *line = strstr(request->bytes,"\r\n");
    if (!line || line > body) return false;
    *line = 0;
    char version[16], extra;
    if (sscanf(request->bytes,"%7s %1023s %15s %c",request->method,request->route,version,&extra) != 3 ||
        strncmp(version,"HTTP/1.",7)) return false;
    while (line < body) {
        char *header = line+2;
        line = strstr(header,"\r\n");
        if (!line || line > body) return false;
        *line = 0;
        if (!strncasecmp(header,"Content-Length:",15)) {
            if (request->hasLength) return false;
            const char *value = header+15;
            while (*value == ' ' || *value == '\t') ++value;
            if (!isdigit((unsigned char)*value)) return false;
            errno = 0;
            char *end;
            request->size = strtoull(value,&end,10);
            if (errno || *end) return false;
            request->hasLength = true;
        } else if (!strncasecmp(header,"Transfer-Encoding:",18)) {
            const char *value = header+18;
            while (*value == ' ' || *value == '\t') ++value;
            if (request->chunked || strcasecmp(value,"chunked")) return false;
            request->chunked = true;
        } else if (!strncasecmp(header,"Expect:",7)) {
            const char *value = header+7;
            while (*value == ' ' || *value == '\t') ++value;
            request->expect = !strcasecmp(value,"100-continue");
            if (!request->expect) return false;
        }
    }
    request->body = body+4;
    request->buffered = used-(size_t)(request->body-request->bytes);
    return request->chunked ? !request->hasLength : request->buffered <= request->size;
}

static bool allowBody(int client, const HttpRequest *request)
{
    static const char response[] = "HTTP/1.1 100 Continue\r\n\r\n";
    return !request->expect || sendBytes(client,response,sizeof(response)-1);
}

static bool safeRelative(const char *name)
{
    if (!name || !*name || strlen(name) >= SD_PATH_SIZE) return false;
    char copy[SD_PATH_SIZE];
    snprintf(copy,sizeof(copy),"%s",name);
    char *component = copy;
    for (;;) {
        char *slash = strchr(component,'/');
        if (slash) *slash = 0;
        if (!sdValidName(component)) return false;
        if (!slash) return true;
        component = slash+1;
    }
}

static void clearIncoming(Incoming *transfer)
{
    if (transfer->stage[0]) {
        FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
        if (fs) fsFsDeleteDirectoryRecursively(fs,transfer->stage+5);
    }
    free(transfer->files);
    LanReceive *job = transfer->job;
    *transfer = (Incoming){.job=job};
    atomic_store(&job->state,ReceiveListening);
    atomic_store(&job->receivedBytes,0);
    atomic_store(&job->totalBytes,0);
}

static bool openStage(Incoming *transfer)
{
    char directory[SD_PATH_SIZE], staging[64], name[64];
    pthread_mutex_lock(&transfer->job->lock);
    snprintf(directory,sizeof(directory),"%s",transfer->job->directory);
    pthread_mutex_unlock(&transfer->job->lock);
    snprintf(staging,sizeof(staging),".receiving-%.16s",transfer->id);
    snprintf(name,sizeof(name),"Transfer-%.16s",transfer->id);
    char stage[SD_PATH_SIZE];
    if (strncmp(directory,"sdmc:/",6) || !sdJoin(stage,directory,staging) ||
        !sdJoin(transfer->final,directory,name) || mkdir(stage,0777)) return false;
    snprintf(transfer->stage,sizeof(transfer->stage),"%s",stage);
    for (size_t i = 0; i < transfer->count; ++i) {
        if (strlen(stage)+strlen(transfer->files[i].name)+1 >= SD_PATH_SIZE) return false;
    }
    return true;
}

static bool collectFiles(Incoming *transfer, const json_t *files)
{
    size_t count = json_object_size(files);
    if (!count || count > ReceiveLimit) return false;
    transfer->files = calloc(count,sizeof(*transfer->files));
    if (!transfer->files) return false;
    const char *id;
    json_t *value;
    json_object_foreach((json_t *)files,id,value) {
        IncomingFile *file = &transfer->files[transfer->count];
        const char *name = json_string_value(json_object_get(value,"fileName"));
        const json_t *size = json_object_get(value,"size");
        const char *digest = json_string_value(json_object_get(value,"sha256"));
        if (!identifier(id,sizeof(file->id)) || !safeRelative(name) || !json_is_integer(size) ||
            json_integer_value(size) < 0 ||
            (digest && (strlen(digest) != 64 || strspn(digest,"0123456789abcdefABCDEF") != 64)))
            return false;
        size_t root = strcspn(name,"/");
        bool firstRoot = true;
        for (size_t i = 0; i < transfer->count; ++i) {
            const char *other = transfer->files[i].name;
            if (!strcasecmp(name,other)) return false;
            if (strcspn(other,"/") == root && !strncasecmp(name,other,root)) firstRoot = false;
        }
        if (firstRoot) ++transfer->roots;
        snprintf(file->id,sizeof(file->id),"%s",id);
        snprintf(file->name,sizeof(file->name),"%s",name);
        if (digest) memcpy(file->digest,digest,65);
        file->size = (uint64_t)json_integer_value(size);
        if (file->size > UINT64_MAX-transfer->totalBytes) return false;
        transfer->totalBytes += file->size;
        randomId(file->token);
        ++transfer->count;
    }
    return true;
}

static void receiveLog(const char *format, ...);

static json_t *readMetadata(int client, const HttpRequest *request, LanReceive *job)
{
    if (!request->hasLength || !request->size || request->size > MetadataLimit || !allowBody(client,request))
        return NULL;
    size_t length = (size_t)request->size;
    char *body = malloc(length);
    if (!body) return NULL;
    memcpy(body,request->body,request->buffered);
    size_t used = request->buffered;
    long long deadline = milliseconds()+5000;
    while (used < length) {
        ssize_t n = receiveBytes(client,body+used,length-used,job,deadline);
        if (n <= 0) break;
        used += (size_t)n;
    }
    json_t *metadata = used == length ? json_loadb(body,length,JSON_REJECT_DUPLICATES,NULL) : NULL;
    free(body);
    return metadata;
}

static void rememberPeer(LanReceive *job, const json_t *info, const char *endpoint)
{
    const char *alias = json_string_value(json_object_get(info,"alias"));
    const char *model = json_string_value(json_object_get(info,"deviceModel"));
    const char *fingerprint = json_string_value(json_object_get(info,"fingerprint"));
    if (!alias || !*alias || (fingerprint && !strcasecmp(fingerprint,lanDeviceFingerprint()))) return;
    LanPeer peer = {0};
    snprintf(peer.address,sizeof(peer.address),"%s",endpoint);
    snprintf(peer.alias,sizeof(peer.alias),"%s",alias);
    if (model) snprintf(peer.model,sizeof(peer.model),"%s",model);
    if (fingerprint) snprintf(peer.fingerprint,sizeof(peer.fingerprint),"%s",fingerprint);
    pthread_mutex_lock(&job->lock);
    size_t index = 0;
    while (index < job->peerCount) {
        const LanPeer *known = &job->peers[index];
        if (!strcmp(known->address,peer.address) ||
            (peer.fingerprint[0] && !strcasecmp(known->fingerprint,peer.fingerprint))) break;
        ++index;
    }
    if (index < LanPeerLimit) {
        if (index == job->peerCount) ++job->peerCount;
        if (memcmp(&job->peers[index],&peer,sizeof(peer))) {
            job->peers[index] = peer;
            atomic_fetch_add(&job->peerRevision,1);
        }
    }
    pthread_mutex_unlock(&job->lock);
}

static bool prepareReceive(int client, const HttpRequest *request, Incoming *transfer, uint32_t peer)
{
    if (transfer->count) return respond(client,409,NULL);
    if (!atomic_load(&transfer->job->accepting))
        return respond(client,403,"{\"message\":\"Receiving is turned off on Switch Launcher.\"}");
    json_t *metadata = readMetadata(client,request,transfer->job);
    const char *alias = json_string_value(json_object_get(json_object_get(metadata,"info"),"alias"));
    bool valid = alias && collectFiles(transfer,json_object_get(metadata,"files"));
    if (valid) {
        LanReceive *job = transfer->job;
        const char *fingerprint = json_string_value(json_object_get(json_object_get(metadata,"info"),"fingerprint"));
        LanPeer offer = {0};
        inet_ntop(AF_INET,&peer,offer.address,sizeof(offer.address));
        snprintf(offer.alias,sizeof(offer.alias),"%s",alias);
        if (identifier(fingerprint,sizeof(offer.fingerprint)))
            snprintf(offer.fingerprint,sizeof(offer.fingerprint),"%s",fingerprint);
        pthread_mutex_lock(&job->lock);
        job->offer = offer;
        job->offered = transfer->roots;
        ++job->offerSerial;
        pthread_mutex_unlock(&job->lock);
        atomic_store(&job->state,ReceiveOffered);
    }
    json_decref(metadata);
    if (!valid) {
        receiveLog("Incoming offer rejected: invalid or unsupported metadata.");
        clearIncoming(transfer);
        return respond(client,400,NULL);
    }
    receiveLog("Incoming offer: %zu file entries.",transfer->count);
    LanReceive *job = transfer->job;
    long long expires = milliseconds()+60000;
    while (!atomic_load(&job->stop) && atomic_load(&job->accepting) &&
        atomic_load(&job->state) == ReceiveOffered && milliseconds() < expires)
        svcSleepThread(50000000);
    if (atomic_load(&job->stop) || !atomic_load(&job->accepting) || atomic_load(&job->state) != ReceiveAccept) {
        clearIncoming(transfer);
        return respond(client,403,NULL);
    }
    randomId(transfer->id);
    transfer->peer = peer;
    transfer->deadline = milliseconds()+60000;
    atomic_store(&job->totalBytes,transfer->totalBytes);
    atomic_store(&job->receivedBytes,0);
    atomic_store(&job->state,ReceiveBusy);
    json_t *tokens = json_object();
    bool ok = tokens && openStage(transfer);
    for (size_t i = 0; ok && i < transfer->count; ++i)
        ok = !json_object_set_new(tokens,transfer->files[i].id,json_string(transfer->files[i].token));
    json_t *answer = ok ? json_pack("{s:s,s:O}","sessionId",transfer->id,"files",tokens) : NULL;
    char *json = answer ? json_dumps(answer,JSON_COMPACT) : NULL;
    json_decref(answer);
    json_decref(tokens);
    bool sent = respond(client,json ? 200 : 500,json);
    if (!json || !sent) clearIncoming(transfer);
    free(json);
    return sent;
}

static bool parameter(const char *query, const char *key, char *out, size_t size)
{
    if (!query) return false;
    size_t length = strlen(key);
    for (const char *p = query+1; *p;) {
        const char *end = strchr(p,'&');
        size_t part = end ? (size_t)(end-p) : strlen(p);
        if (part > length && p[length] == '=' && !strncmp(p,key,length)) {
            size_t n = part-length-1;
            if (!n || n >= size) return false;
            memcpy(out,p+length+1,n);
            out[n] = 0;
            return identifier(out,size);
        }
        if (!end) break;
        p = end+1;
    }
    return false;
}

static bool createReceivePath(const Incoming *transfer, const char *name, char output[SD_PATH_SIZE])
{
    char path[SD_PATH_SIZE];
    if (!sdJoin(path,transfer->stage,name)) return false;
    for (char *slash = strchr(path+strlen(transfer->stage)+1,'/'); slash; slash = strchr(slash+1,'/')) {
        *slash = 0;
        if (mkdir(path,0777)) {
            struct stat info;
            if (errno != EEXIST || stat(path,&info) || !S_ISDIR(info.st_mode)) return false;
        }
        *slash = '/';
    }
    snprintf(output,SD_PATH_SIZE,"%s",path);
    return true;
}

typedef struct {
    int client;
    LanReceive *job;
    const char *buffer;
    size_t buffered;
    uint64_t progress;
    char storage[16384];
} UploadBody;

static bool refillUpload(UploadBody *input)
{
    if (input->buffered) return true;
    ssize_t size = receiveBytes(input->client,input->storage,sizeof(input->storage),input->job,milliseconds()+12000);
    if (size <= 0) return false;
    input->buffer = input->storage;
    input->buffered = (size_t)size;
    return true;
}

static bool byteFromUpload(UploadBody *input, char *out)
{
    if (!refillUpload(input)) return false;
    *out = *input->buffer++;
    --input->buffered;
    return true;
}

static bool uploadLine(UploadBody *input, char line[96])
{
    for (size_t i = 0; i < 95; ++i) {
        char c;
        if (!byteFromUpload(input,&c) || !c || c == '\n') return false;
        if (c == '\r') {
            line[i] = 0;
            return byteFromUpload(input,&c) && c == '\n';
        }
        line[i] = c;
    }
    return false;
}

static bool consumeUpload(UploadBody *input, FILE *stream, Sha256Context *sha, uint64_t remaining)
{
    while (remaining && !atomic_load(&input->job->stop)) {
        if (!refillUpload(input)) return false;
        size_t bytes = remaining < input->buffered ? (size_t)remaining : input->buffered;
        if (fwrite(input->buffer,1,bytes,stream) != bytes) return false;
        if (sha) sha256ContextUpdate(sha,input->buffer,bytes);
        input->buffer += bytes;
        input->buffered -= bytes;
        remaining -= bytes;
        input->progress += bytes;
        atomic_store(&input->job->receivedBytes,input->progress);
    }
    return remaining == 0;
}

static bool consumeChunked(UploadBody *input, FILE *stream, Sha256Context *sha, uint64_t remaining)
{
    char line[96];
    for (;;) {
        if (!uploadLine(input,line) || !isxdigit((unsigned char)line[0])) return false;
        errno = 0;
        char *end;
        unsigned long long length = strtoull(line,&end,16);
        if (errno || (*end && *end != ';') || length > remaining) return false;
        if (!length) {
            if (remaining) return false;
            for (int trailer = 0; trailer < 32; ++trailer) {
                if (!uploadLine(input,line)) return false;
                if (!line[0]) return true;
            }
            return false;
        }
        if (!consumeUpload(input,stream,sha,length) || !uploadLine(input,line) || line[0]) return false;
        remaining -= length;
    }
}

static int storeUpload(int client, const HttpRequest *request, Incoming *transfer, IncomingFile *file)
{
    if (!request->chunked && (!request->hasLength || request->size != file->size)) return 400;
    char path[SD_PATH_SIZE];
    if (!createReceivePath(transfer,file->name,path)) return 500;
    int fd = open(path,O_CREAT | O_EXCL | O_WRONLY,0666);
    if (fd < 0) return 500;
    FILE *stream = fdopen(fd,"wb");
    if (!stream) { close(fd); unlink(path); return 500; }
    Sha256Context sha;
    Sha256Context *checksum = file->digest[0] ? &sha : NULL;
    if (checksum) sha256ContextCreate(checksum);
    UploadBody input = {.client=client,.job=transfer->job,
        .buffer=request->body,.buffered=request->buffered,.progress=transfer->completedBytes};
    bool ok = allowBody(client,request) &&
        (request->chunked ? consumeChunked(&input,stream,checksum,file->size) :
        consumeUpload(&input,stream,checksum,file->size));
    if (ok) ok = !fflush(stream) && !fsync(fd);
    if (fclose(stream)) ok = false;
    int result = ok ? 200 : 500;
    if (result == 200 && file->digest[0]) {
        unsigned char bytes[32];
        char digest[65];
        sha256ContextGetHash(&sha,bytes);
        for (size_t i = 0; i < sizeof(bytes); ++i) snprintf(digest+i*2,3,"%02x",bytes[i]);
        if (strcasecmp(digest,file->digest)) result = 422;
    }
    if (result != 200) {
        unlink(path);
        atomic_store(&transfer->job->receivedBytes,transfer->completedBytes);
    }
    return result;
}

static void processClient(int client, Incoming *transfer, uint32_t peer, const char *identity)
{
    HttpRequest request = {0};
    if (!readRequest(client,&request,transfer->job)) { respond(client,400,NULL); return; }
    char *query = strchr(request.route,'?');
    size_t routeLen = query ? (size_t)(query-request.route) : strlen(request.route);
    const char *prefix = "/api/localsend/v2/";
    size_t prefixLen = strlen(prefix);
    if (routeLen <= prefixLen || strncmp(request.route,prefix,prefixLen)) { respond(client,404,NULL); return; }
    const char *route = request.route+prefixLen;
    size_t length = routeLen-prefixLen;
    if (!strcmp(request.method,"GET") && length == 4 && !strncmp(route,"info",length)) {
        respond(client,200,identity);
        return;
    }
    if (!strcmp(request.method,"POST") && length == 8 && !strncmp(route,"register",length)) {
        json_t *info = readMetadata(client,&request,transfer->job);
        json_int_t port = json_integer_value(json_object_get(info,"port"));
        const char *version = json_string_value(json_object_get(info,"version"));
        char ip[INET_ADDRSTRLEN], endpoint[32];
        if (port > 0 && port <= 65535 && version && !strncmp(version,"2.",2) &&
            inet_ntop(AF_INET,&peer,ip,sizeof(ip))) {
            snprintf(endpoint,sizeof(endpoint),"%s:%d",ip,(int)port);
            rememberPeer(transfer->job,info,endpoint);
        }
        json_decref(info);
        respond(client,200,identity);
        return;
    }
    if (strcmp(request.method,"POST")) { respond(client,405,NULL); return; }
    if (length == 14 && !strncmp(route,"prepare-upload",length)) {
        prepareReceive(client,&request,transfer,peer);
        return;
    }
    char session[33];
    if (!transfer->count || peer != transfer->peer || !parameter(query,"sessionId",session,sizeof(session)) ||
        strcmp(session,transfer->id)) { respond(client,403,NULL); return; }
    if (length == 6 && !strncmp(route,"cancel",length)) {
        clearIncoming(transfer);
        respond(client,200,NULL);
        return;
    }
    if (length != 6 || strncmp(route,"upload",length)) { respond(client,404,NULL); return; }
    char id[96], token[33];
    if (!parameter(query,"fileId",id,sizeof(id)) || !parameter(query,"token",token,sizeof(token))) {
        respond(client,400,NULL);
        return;
    }
    for (size_t i = 0; i < transfer->count; ++i) {
        IncomingFile *file = &transfer->files[i];
        if (strcmp(id,file->id) || strcmp(token,file->token)) continue;
        int code = file->done ? 200 : storeUpload(client,&request,transfer,file);
        if (code != 200) receiveLog("Upload rejected: HTTP %d.",code);
        if (code == 200 && !file->done) {
            file->done = true;
            transfer->completedBytes += file->size;
            ++transfer->complete;
        }
        transfer->deadline = milliseconds()+60000;
        if (code == 200 && transfer->complete == transfer->count) {
            char message[SD_RESULT_SIZE];
            if (!sdRename(transfer->stage,transfer->final,true,message)) code = 500;
            else {
                transfer->stage[0] = 0;
                atomic_store(&transfer->job->received,(unsigned)transfer->roots);
                atomic_fetch_add(&transfer->job->notification,1);
                receiveLog("Received %zu items (%zu files).",transfer->roots,transfer->count);
            }
            clearIncoming(transfer);
        }
        respond(client,code,NULL);
        return;
    }
    respond(client,403,NULL);
}

static void receiveLog(const char *format, ...)
{
    FILE *log = fopen("sdmc:/switch/SwitchLauncher/localsend-receive.log","a");
    if (!log) return;
    va_list args;
    va_start(args,format);
    vfprintf(log,format,args);
    va_end(args);
    fputc('\n',log);
    fclose(log);
}

typedef struct { char bytes[8192]; size_t length; } RegisterReply;

static size_t storeRegisterReply(char *data, size_t size, size_t count, void *context)
{
    RegisterReply *reply = context;
    size_t length = size*count;
    if (length > sizeof(reply->bytes)-reply->length) return 0;
    memcpy(reply->bytes+reply->length,data,length);
    reply->length += length;
    return length;
}

static long registerWithPc(LanReceive *job, const char *peer, const char *identity)
{
    CURL *curl = curl_easy_init();
    if (!curl) return 0;
    struct curl_slist *contentType = curl_slist_append(NULL,"Content-Type: application/json");
    char url[128];
    RegisterReply reply = {0};
    long status = 0;
    curl_easy_setopt(curl,CURLOPT_PROXY,"");
    curl_easy_setopt(curl,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(curl,CURLOPT_CONNECTTIMEOUT_MS,1500L);
    curl_easy_setopt(curl,CURLOPT_TIMEOUT_MS,2000L);
    curl_easy_setopt(curl,CURLOPT_PROTOCOLS,(long)(CURLPROTO_HTTPS|CURLPROTO_HTTP));
    curl_easy_setopt(curl,CURLOPT_SSL_VERIFYPEER,0L);
    curl_easy_setopt(curl,CURLOPT_SSL_VERIFYHOST,0L);
    if (!access(LOCALSEND_CLIENT_IDENTITY,R_OK)) {
        curl_easy_setopt(curl,CURLOPT_SSLCERT,LOCALSEND_CLIENT_IDENTITY);
        curl_easy_setopt(curl,CURLOPT_SSLCERTTYPE,"P12");
        curl_easy_setopt(curl,CURLOPT_KEYPASSWD,LOCALSEND_CLIENT_PASSWORD);
    }
    curl_easy_setopt(curl,CURLOPT_POSTFIELDS,identity);
    curl_easy_setopt(curl,CURLOPT_HTTPHEADER,contentType);
    curl_easy_setopt(curl,CURLOPT_WRITEFUNCTION,storeRegisterReply);
    curl_easy_setopt(curl,CURLOPT_WRITEDATA,&reply);
    for (int scheme = 0; contentType && scheme < 2; ++scheme) {
        snprintf(url,sizeof(url),"%s://%s/api/localsend/v2/register",scheme ? "http" : "https",peer);
        reply.length = 0;
        curl_easy_setopt(curl,CURLOPT_URL,url);
        if (curl_easy_perform(curl) == CURLE_OK) curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&status);
        if (status) break;
    }
    if (status == 200) {
        json_t *info = json_loadb(reply.bytes,reply.length,0,NULL);
        rememberPeer(job,info,peer);
        json_decref(info);
    }
    curl_slist_free_all(contentType);
    curl_easy_cleanup(curl);
    return status;
}

void *lanReceiveRun(void *context)
{
    LanReceive *job = context;
    Incoming transfer = {.job=job};
    FILE *log = fopen("sdmc:/switch/SwitchLauncher/localsend-receive.log","w");
    if (log) fclose(log);
    bool nifm = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    int server = socket(AF_INET,SOCK_STREAM,0);
    int udp = socket(AF_INET,SOCK_DGRAM,0);
    int reuse = 1;
    if (server >= 0) setsockopt(server,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof(reuse));
    struct sockaddr_in endpoint = {.sin_family=AF_INET,.sin_port=htons(LOCALSEND_DEVICE_PORT)};
    char *identity = NULL, *announce = NULL;
    if (server < 0 || udp < 0 || bind(server,(struct sockaddr *)&endpoint,sizeof(endpoint)) || listen(server,24)) {
        snprintf(job->error,sizeof(job->error),"Could not listen for LocalSend on port %d.",LOCALSEND_DEVICE_PORT);
        goto done;
    }
    char fingerprint[LOCALSEND_FINGERPRINT_SIZE];
    bool certificate = !access(LOCALSEND_CLIENT_IDENTITY,R_OK);
    bool matchingFingerprint = lanCertificateFingerprint(fingerprint);
    json_t *info = lanDeviceInfo();
    if (info) {
        identity = json_dumps(info,JSON_COMPACT);
        if (!json_object_set_new(info,"announce",json_true())) announce = json_dumps(info,JSON_COMPACT);
        json_decref(info);
    }
    if (!identity || !announce) {
        snprintf(job->error,sizeof(job->error),"Could not initialize LocalSend receiving.");
        goto done;
    }
    receiveLog("Listening on TCP %d (LocalSend HTTP).",LOCALSEND_DEVICE_PORT);
    receiveLog("Client certificate for encrypted peer discovery: %s.",
        certificate ? (matchingFingerprint ? "fingerprint loaded" : "fingerprint missing") : "missing");
    atomic_store(&job->ready,true);
    inet_pton(AF_INET,"224.0.0.167",&endpoint.sin_addr);
    unsigned char hops = 1;
    setsockopt(udp,IPPROTO_IP,IP_MULTICAST_TTL,&hops,sizeof(hops));
    long long nextAnnounce = 0, nextPeer = 0, nextAddress = 0;
    int bursts = 3;
    char registeredPeer[32] = "";
    long previousStatus = -1;
    uint32_t previousAddress = 0;
    while (!atomic_load(&job->stop)) {
        long long now = milliseconds();
        if (atomic_exchange(&job->announceNow,false)) {
            nextAnnounce = nextPeer = 0;
            bursts = 3;
        }
        if (transfer.count && now >= transfer.deadline) clearIncoming(&transfer);
        if (nifm && now >= nextAddress) {
            uint32_t address = 0;
            if (R_FAILED(nifmGetCurrentIpAddress(&address))) address = 0;
            atomic_store(&job->ipv4,address);
            if (address != previousAddress) {
                char ip[INET_ADDRSTRLEN];
                if (inet_ntop(AF_INET,&address,ip,sizeof(ip))) receiveLog("Switch IPv4 address: %s",ip);
                nextPeer = 0;
                nextAnnounce = 0;
                bursts = 3;
                if (previousAddress) {
                    pthread_mutex_lock(&job->lock);
                    job->peerCount = 0;
                    memset(job->peers,0,sizeof(job->peers));
                    pthread_mutex_unlock(&job->lock);
                    atomic_fetch_add(&job->peerRevision,1);
                }
                previousAddress = address;
            }
            nextAddress = now+5000;
        }
        char peerEndpoint[32];
        pthread_mutex_lock(&job->lock);
        snprintf(peerEndpoint,sizeof(peerEndpoint),"%s",job->peer);
        pthread_mutex_unlock(&job->lock);
        if (strcmp(registeredPeer,peerEndpoint)) {
            snprintf(registeredPeer,sizeof(registeredPeer),"%s",peerEndpoint);
            previousStatus = -1;
            nextPeer = 0;
            atomic_store(&job->peerRegistered,false);
        }
        if (peerEndpoint[0] && (!certificate || matchingFingerprint) && !transfer.count && now >= nextPeer) {
            long result = registerWithPc(job,peerEndpoint,identity);
            atomic_store(&job->peerRegistered,result == 200);
            if (result != previousStatus) receiveLog("Registration with saved PC: HTTP %ld",result);
            previousStatus = result;
            nextPeer = milliseconds()+(result == 200 ? 30000 : 10000);
        }
        if (now >= nextAnnounce) {
            sendto(udp,announce,strlen(announce),0,(struct sockaddr *)&endpoint,sizeof(endpoint));
            nextAnnounce = milliseconds()+(--bursts > 0 ? 650 : 15000);
            if (bursts < 0) bursts = 0;
        }
        struct pollfd pending = {.fd=server,.events=POLLIN};
        if (poll(&pending,1,100) <= 0 || !(pending.revents & POLLIN)) continue;
        struct sockaddr_in remote;
        socklen_t size = sizeof(remote);
        int client = accept(server,(struct sockaddr *)&remote,&size);
        if (client < 0) continue;
        processClient(client,&transfer,remote.sin_addr.s_addr,identity);
        close(client);
    }
done:
    clearIncoming(&transfer);
    free(identity);
    free(announce);
    if (server >= 0) close(server);
    if (udp >= 0) close(udp);
    if (nifm) nifmExit();
    if (job->error[0]) receiveLog("%s",job->error);
    atomic_store(&job->ipv4,0);
    atomic_store(&job->ready,false);
    atomic_store(&job->peerRegistered,false);
    atomic_store(&job->done,true);
    return NULL;
}
