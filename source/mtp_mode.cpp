#include "mtp_mode.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <strings.h>
#include <switch.h>
#include "haze.h"

namespace {
constexpr Result InvalidPath = MAKERESULT(Module_Libnx,LibnxError_BadInput);
constexpr Result NoMemory = MAKERESULT(Module_Libnx,LibnxError_OutOfMemory);
constexpr Result AlreadyExists = MAKERESULT(2,2);
std::atomic<bool> overwriteEnabled{false};

struct SdFile {
    FsFile handle{};
    bool replacement = false;
    bool open = false;
};

const char *sdPath(const char *path)
{
    if (!path || !*path) return "/";
    if (*path != '/' || std::strlen(path) >= FS_MAX_PATH) return nullptr;
    for (const char *p = path+1; *p;) {
        const char *end = std::strchr(p,'/');
        size_t size = end ? static_cast<size_t>(end-p) : std::strlen(p);
        if (!size || (size == 1 && p[0] == '.') || (size == 2 && p[0] == '.' && p[1] == '.'))
            return nullptr;
        for (size_t i = 0; i < size; ++i)
            if (p[i] == ':' || p[i] == '\\' || static_cast<unsigned char>(p[i]) < 32) return nullptr;
        if (!end) break;
        p = end+1;
    }
    return path;
}

class SdStorage final : public haze::FileSystemProxyImpl {
public:
    explicit SdStorage(FsFileSystem *fs) : fs_(fs) {}
    ~SdStorage() { DiscardReplacement(); }
    const char *GetName() const override { return ""; }
    const char *GetDisplayName() const override { return "microSD Card"; }

    Result GetTotalSpace(const char *path, s64 *size) override {
        const char *native = sdPath(path);
        return native ? fsFsGetTotalSpace(fs_,native,size) : InvalidPath;
    }
    Result GetFreeSpace(const char *path, s64 *size) override {
        const char *native = sdPath(path);
        return native ? fsFsGetFreeSpace(fs_,native,size) : InvalidPath;
    }
    Result GetEntryType(const char *path, haze::FileAttrType *out) override {
        const char *native = sdPath(path);
        if (!native) return InvalidPath;
        FsDirEntryType type;
        Result rc = fsFsGetEntryType(fs_,native,&type);
        if (R_SUCCEEDED(rc))
            *out = type == FsDirEntryType_Dir ? haze::FileAttrType_DIR : haze::FileAttrType_FILE;
        return rc;
    }
    Result CreateFile(const char *path, s64 size) override {
        DiscardReplacement();
        const char *native = sdPath(path);
        if (!native || !native[1]) return InvalidPath;
        u32 flags = size >= 0x100000000LL ? FsCreateOption_BigFile : 0;
        Result rc = fsFsCreateFile(fs_,native,0,flags);
        if (rc != AlreadyExists || !overwriteEnabled.load()) return rc;
        FsDirEntryType type;
        if (R_FAILED(fsFsGetEntryType(fs_,native,&type)) || type != FsDirEntryType_File) return rc;
        const int parentLength = static_cast<int>(std::strrchr(native,'/')-native+1);
        const auto stamp = static_cast<unsigned long long>(armGetSystemTick());
        if (std::snprintf(stage_,sizeof(stage_),"%.*s.mtp-%llx.part",parentLength,native,stamp) >= FS_MAX_PATH ||
            std::snprintf(backup_,sizeof(backup_),"%.*s.mtp-%llx.bak",parentLength,native,stamp) >= FS_MAX_PATH) {
            stage_[0] = 0;
            return InvalidPath;
        }
        rc = fsFsCreateFile(fs_,stage_,0,flags);
        if (R_SUCCEEDED(rc)) std::strcpy(destination_,native);
        else stage_[0] = 0;
        return rc;
    }
    Result DeleteFile(const char *path) override {
        const char *native = sdPath(path);
        return native && native[1] ? fsFsDeleteFile(fs_,native) : InvalidPath;
    }
    Result RenameFile(const char *from, const char *to) override {
        const char *a = sdPath(from), *b = sdPath(to);
        return a && b && a[1] && b[1] ? fsFsRenameFile(fs_,a,b) : InvalidPath;
    }
    Result OpenFile(const char *path, haze::FileOpenMode mode, haze::File *out) override {
        const char *native = sdPath(path);
        if (!native || !native[1]) return InvalidPath;
        auto *file = new (std::nothrow) SdFile{};
        if (!file) return NoMemory;
        file->replacement = mode == haze::FileOpenMode_WRITE && stage_[0] && !strcasecmp(destination_,native);
        u32 flags = mode == haze::FileOpenMode_WRITE ? FsOpenMode_Write | FsOpenMode_Append : FsOpenMode_Read;
        Result rc = fsFsOpenFile(fs_,file->replacement ? stage_ : native,flags,&file->handle);
        if (R_SUCCEEDED(rc)) {
            file->open = true;
            out->impl = file;
        } else {
            if (file->replacement) DiscardReplacement();
            delete file;
        }
        return rc;
    }
    Result GetFileSize(haze::File *file, s64 *size) override {
        return fsFileGetSize(&static_cast<SdFile*>(file->impl)->handle,size);
    }
    Result SetFileSize(haze::File *file, s64 size) override {
        auto *native = &static_cast<SdFile*>(file->impl)->handle;
        s64 current;
        Result rc = fsFileGetSize(native,&current);
        if (R_FAILED(rc)) return rc;
        // Grow through streamed writes. Eager large allocation can time out on Windows.
        return size < current ? fsFileSetSize(native,size) : 0;
    }
    Result ReadFile(haze::File *file, s64 offset, void *buffer, u64 size, u64 *read) override {
        return fsFileRead(&static_cast<SdFile*>(file->impl)->handle,offset,buffer,size,FsReadOption_None,read);
    }
    Result WriteFile(haze::File *file, s64 offset, const void *buffer, u64 size) override {
        return fsFileWrite(&static_cast<SdFile*>(file->impl)->handle,offset,buffer,size,FsWriteOption_None);
    }
    Result FlushFile(haze::File *file) override {
        auto *native = static_cast<SdFile*>(file->impl);
        Result rc = fsFileFlush(&native->handle);
        if (R_FAILED(rc) || !native->replacement) return rc;
        fsFileClose(&native->handle);
        native->open = false;
        rc = fsFsRenameFile(fs_,destination_,backup_);
        if (R_FAILED(rc)) return rc;
        rc = fsFsRenameFile(fs_,stage_,destination_);
        if (R_FAILED(rc)) {
            fsFsRenameFile(fs_,backup_,destination_);
            return rc;
        }
        stage_[0] = 0;
        fsFsDeleteFile(fs_,backup_);
        return 0;
    }
    void CloseFile(haze::File *file) override {
        auto *native = static_cast<SdFile*>(file->impl);
        if (native && native->open) fsFileClose(&native->handle);
        if (native && native->replacement) DiscardReplacement();
        delete native;
        file->impl = nullptr;
    }
    Result CreateDirectory(const char *path) override {
        const char *native = sdPath(path);
        return native && native[1] ? fsFsCreateDirectory(fs_,native) : InvalidPath;
    }
    Result DeleteDirectoryRecursively(const char *path) override {
        const char *native = sdPath(path);
        return native && native[1] ? fsFsDeleteDirectoryRecursively(fs_,native) : InvalidPath;
    }
    Result RenameDirectory(const char *from, const char *to) override {
        const char *a = sdPath(from), *b = sdPath(to);
        return a && b && a[1] && b[1] ? fsFsRenameDirectory(fs_,a,b) : InvalidPath;
    }
    Result OpenDirectory(const char *path, haze::Dir *out) override {
        const char *native = sdPath(path);
        if (!native) return InvalidPath;
        auto *dir = new (std::nothrow) FsDir{};
        if (!dir) return NoMemory;
        Result rc = fsFsOpenDirectory(fs_,native,FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles |
            FsDirOpenMode_NoFileSize,dir);
        if (R_SUCCEEDED(rc)) out->impl = dir;
        else delete dir;
        return rc;
    }
    Result ReadDirectory(haze::Dir *dir, s64 *total, size_t maximum, haze::DirEntry *out) override {
        FsDirectoryEntry entries[16];
        *total = 0;
        while (maximum) {
            s64 count = 0;
            s64 batch = maximum > 16 ? 16 : static_cast<s64>(maximum);
            Result rc = fsDirRead(static_cast<FsDir*>(dir->impl),&count,batch,entries);
            if (R_FAILED(rc)) return rc;
            for (s64 i = 0; i < count; ++i) std::strcpy(out[i].name,entries[i].name);
            *total += count;
            if (count < batch) break;
            maximum -= count;
            out += count;
        }
        return 0;
    }
    Result GetDirectoryEntryCount(haze::Dir *dir, s64 *count) override {
        return fsDirGetEntryCount(static_cast<FsDir*>(dir->impl),count);
    }
    void CloseDirectory(haze::Dir *dir) override {
        auto *native = static_cast<FsDir*>(dir->impl);
        if (native) fsDirClose(native);
        delete native;
        dir->impl = nullptr;
    }
private:
    void DiscardReplacement() {
        if (stage_[0]) fsFsDeleteFile(fs_,stage_);
        stage_[0] = 0;
    }

    FsFileSystem *fs_;
    char destination_[FS_MAX_PATH]{}, stage_[FS_MAX_PATH]{}, backup_[FS_MAX_PATH]{};
};

std::atomic<int> transfer{0};
std::atomic<uint64_t> transferred{0};

void onMtpEvent(const haze::CallbackData *event)
{
    switch (event->type) {
        case haze::CallbackType_ReadBegin:
        case haze::CallbackType_WriteBegin:
            transferred.store(0,std::memory_order_relaxed);
            transfer.store(event->type == haze::CallbackType_WriteBegin ? 2 : 1);
            break;
        case haze::CallbackType_ReadProgress:
        case haze::CallbackType_WriteProgress:
            transferred.store(static_cast<uint64_t>(event->progress.offset) + event->progress.size,
                std::memory_order_relaxed);
            break;
        case haze::CallbackType_CloseSession:
        case haze::CallbackType_ReadEnd:
        case haze::CallbackType_WriteEnd:
            transfer.store(0);
            break;
        default:
            break;
    }
}
}

bool mtpStart(void)
{
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    if (!fs) return false;
    transferred.store(0);
    transfer.store(0);
    return haze::Initialize(onMtpEvent,{std::make_shared<SdStorage>(fs)},0x057e,0x201d,"Switch Launcher");
}

void mtpStop(void)
{
    haze::Exit();
    transfer.store(0);
}

void mtpSetOverwrite(bool enabled)
{
    overwriteEnabled.store(enabled);
}

MtpStatus mtpStatus(void)
{
    UsbState state = UsbState_Detached;
    UsbDeviceSpeed speed = UsbDeviceSpeed_None;
    usbDsGetState(&state);
    if (state == UsbState_Configured) usbDsGetSpeed(&speed);
    int active = transfer.load();
    return {static_cast<int>(speed),state == UsbState_Configured,active != 0,active == 2,
        transferred.load(std::memory_order_relaxed)};
}
