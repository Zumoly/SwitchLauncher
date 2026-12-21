#include <switch.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <strings.h>
#include <memory>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>
#include "forwarder.h"

namespace {
using Bytes = std::vector<uint8_t>;
using Hash = std::array<uint8_t, 32>;
struct Member { std::string name; Bytes bytes; };
using Members = std::vector<Member>;

constexpr size_t Sector = 512, NcaHeader = 0xC00, IvfcBlock = 0x4000;
constexpr uint32_t None = 0xFFFFFFFF;
constexpr const char *OutputDir = "sdmc:/switch/SwitchLauncher/forwarders";

size_t aligned(size_t value, size_t boundary)
{
    return (value+boundary-1)&~(boundary-1);
}

bool fits(size_t size, size_t at, uint64_t length)
{
    return at <= size && length <= size-at;
}

uint64_t get(const Bytes &data, size_t at, size_t width)
{
    uint64_t result = 0;
    for (size_t i = 0; i < width; ++i) result |= uint64_t(data[at+i])<<(i*8);
    return result;
}

void put(Bytes &data, size_t at, uint64_t value, size_t width)
{
    for (size_t i = 0; i < width; ++i) data[at+i] = uint8_t(value>>(8*i));
}

void append(Bytes &data, const void *src, size_t size)
{
    if (!size) return;
    auto begin = static_cast<const uint8_t *>(src);
    data.insert(data.end(), begin, begin+size);
}

void append(Bytes &data, const Bytes &other)
{
    append(data, other.data(), other.size());
}

Bytes text(const std::string &value)
{
    return Bytes(value.begin(), value.end());
}

Hash digest(const void *data, size_t size)
{
    Hash hash{};
    sha256CalculateHash(hash.data(), data, size);
    return hash;
}

Hash digest(const Bytes &data)
{
    return digest(data.data(), data.size());
}

bool readFile(const char *path, Bytes &bytes, size_t limit)
{
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    long size = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
    bool ok = size > 0 && static_cast<size_t>(size) <= limit && !fseek(file, 0, SEEK_SET);
    if (ok) {
        bytes.resize(size);
        ok = fread(bytes.data(), 1, bytes.size(), file) == bytes.size();
    }
    fclose(file);
    return ok;
}

Bytes packPfs(const Members &files)
{
    Bytes index(16+24*files.size());
    Bytes names;
    size_t offset = 0;
    memcpy(index.data(), "PFS0", 4);
    put(index, 4, files.size(), 4);
    for (size_t i = 0; i < files.size(); ++i) {
        size_t at = 16+24*i;
        put(index, at, offset, 8);
        put(index, at+8, files[i].bytes.size(), 8);
        put(index, at+16, names.size(), 4);
        append(names, files[i].name.c_str(), files[i].name.size()+1);
        offset += files[i].bytes.size();
    }
    names.resize(aligned(index.size()+names.size(), 16)-index.size());
    put(index, 8, names.size(), 4);
    append(index, names);
    for (const auto &file : files) append(index, file.bytes);
    return index;
}

bool readPfs(const char *path, Members &files, size_t maxBytes, bool loader)
{
    Bytes pfs;
    if (!readFile(path, pfs, maxBytes) || pfs.size() < 16 || memcmp(pfs.data(), "PFS0", 4))
        return false;
    size_t count = get(pfs, 4, 4), namesSize = get(pfs, 8, 4);
    if (!count || count > 16 || !fits(pfs.size(), 16+24*count, namesSize)) return false;
    size_t names = 16+24*count, content = names+namesSize;
    for (size_t i = 0; i < count; ++i) {
        size_t entry = 16+24*i, name = get(pfs, entry+16, 4);
        uint64_t start = get(pfs, entry, 8), size = get(pfs, entry+8, 8);
        if (name >= namesSize || start > pfs.size()-content || !fits(pfs.size(), content+start, size))
            return false;
        const char *str = reinterpret_cast<const char *>(pfs.data()+names+name);
        const char *end = static_cast<const char *>(memchr(str, 0, namesSize-name));
        if (!end || end == str || end-str >= (loader ? 32 : 48)) return false;
        std::string member(str, end);
        if (loader && member != "main" && member != "main.npdm" && member != "rtld" &&
            member != "sdk" && member.compare(0, 3, "sub")) return false;
        for (const auto &file : files) if (file.name == member) return false;
        if (!size) return false;
        files.push_back({std::move(member), Bytes(pfs.begin()+content+start, pfs.begin()+content+start+size)});
    }
    return true;
}

Bytes *findMember(Members &files, const char *name)
{
    for (auto &file : files) if (file.name == name) return &file.bytes;
    return nullptr;
}

uint32_t pathHash(const std::string &name)
{
    uint32_t hash = 123456789;
    for (unsigned char ch : name) hash = ((hash>>5)|(hash<<27))^ch;
    return hash;
}

Bytes rootRomFs(const Members &files)
{
    Bytes result(0x200);
    Bytes fileTable;
    std::array<uint32_t, 3> fileBuckets{None, None, None};
    size_t previous = 0;
    for (const auto &file : files) {
        result.resize(aligned(result.size(), 16));
        size_t offset = result.size()-0x200;
        append(result, file.bytes);
        size_t entry = fileTable.size();
        if (entry) put(fileTable, previous+4, entry, 4);
        fileTable.resize(entry+32+aligned(file.name.size(), 4));
        put(fileTable, entry+4, None, 4);
        put(fileTable, entry+8, offset, 8);
        put(fileTable, entry+16, file.bytes.size(), 8);
        size_t bucket = pathHash(file.name)%fileBuckets.size();
        put(fileTable, entry+24, fileBuckets[bucket], 4);
        put(fileTable, entry+28, file.name.size(), 4);
        memcpy(fileTable.data()+entry+32, file.name.data(), file.name.size());
        fileBuckets[bucket] = uint32_t(entry);
        previous = entry;
    }
    result.resize(aligned(result.size(), 4));
    Bytes directories(24);
    put(directories, 4, None, 4);
    put(directories, 8, None, 4);
    put(directories, 12, files.empty() ? None : 0, 4);
    put(directories, 16, None, 4);
    std::array<uint32_t, 3> dirBuckets{None, None, None};
    dirBuckets[pathHash("")%dirBuckets.size()] = 0;
    put(result, 0, 80, 8);
    put(result, 8, result.size(), 8);
    put(result, 16, sizeof(dirBuckets), 8);
    append(result, dirBuckets.data(), sizeof(dirBuckets));
    put(result, 24, result.size(), 8);
    put(result, 32, directories.size(), 8);
    append(result, directories);
    put(result, 40, result.size(), 8);
    put(result, 48, sizeof(fileBuckets), 8);
    append(result, fileBuckets.data(), sizeof(fileBuckets));
    put(result, 56, result.size(), 8);
    put(result, 64, fileTable.size(), 8);
    put(result, 72, 0x200, 8);
    append(result, fileTable);
    return result;
}

Bytes hashBlocks(const Bytes &data, size_t block)
{
    Bytes table;
    for (size_t pos = 0; pos < data.size(); pos += block) {
        auto hash = digest(data.data()+pos, std::min(block, data.size()-pos));
        append(table, hash.data(), hash.size());
    }
    return table;
}

void bindSection(Bytes &nca, size_t index, size_t start, Bytes &header)
{
    nca.resize(aligned(nca.size(), Sector));
    size_t row = 0x240+16*index;
    put(nca, row, start/Sector, 4);
    put(nca, row+4, nca.size()/Sector, 4);
    put(nca, row+8, 1, 4);
    memcpy(nca.data()+0x400+Sector*index, header.data(), Sector);
    auto hash = digest(header);
    memcpy(nca.data()+0x280+32*index, hash.data(), hash.size());
}

void pfsSection(Bytes &nca, size_t index, const Members &files, size_t block)
{
    size_t start = nca.size();
    auto pfs = packPfs(files);
    auto table = hashBlocks(pfs, block);
    auto master = digest(table);
    Bytes header(Sector);
    put(header, 0, 2, 2);
    header[2] = 1;
    header[3] = 2;
    header[4] = 1;
    memcpy(header.data()+8, master.data(), master.size());
    put(header, 0x28, block, 4);
    put(header, 0x2C, 2, 4);
    put(header, 0x38, table.size(), 8);
    put(header, 0x40, aligned(table.size(), Sector), 8);
    put(header, 0x48, pfs.size(), 8);
    append(nca, table);
    nca.resize(start+aligned(table.size(), Sector));
    append(nca, pfs);
    bindSection(nca, index, start, header);
}

void romSection(Bytes &nca, size_t index, const Members &files)
{
    size_t start = nca.size();
    Bytes header(Sector);
    put(header, 0, 2, 2);
    header[3] = 3;
    header[4] = 1;
    memcpy(header.data()+8, "IVFC", 4);
    put(header, 12, 0x20000, 4);
    put(header, 16, 32, 4);
    put(header, 20, 7, 4);
    std::array<Bytes, 6> levels;
    levels[5] = rootRomFs(files);
    size_t rawSize = levels[5].size();
    levels[5].resize(aligned(rawSize, IvfcBlock));
    for (int i = 4; i >= 0; --i) {
        levels[i] = hashBlocks(levels[i+1], IvfcBlock);
        levels[i].resize(aligned(levels[i].size(), IvfcBlock));
    }
    auto master = digest(levels[0]);
    memcpy(header.data()+0xC8, master.data(), master.size());
    for (size_t i = 0; i < levels.size(); ++i) {
        size_t row = 24+24*i;
        put(header, row, nca.size()-start, 8);
        put(header, row+8, i == 5 ? rawSize : levels[i].size(), 8);
        put(header, row+16, 14, 4);
        append(nca, levels[i]);
    }
    bindSection(nca, index, start, header);
}

void finishNca(Bytes &nca, uint64_t id, uint8_t type, const std::array<uint8_t, 32> &key)
{
    memcpy(nca.data()+0x200, "NCA3", 4);
    nca[0x205] = type;
    put(nca, 0x208, nca.size(), 8);
    put(nca, 0x210, id, 8);
    put(nca, 0x21C, 0x000C1100, 4);
    Aes128XtsContext ctx{};
    aes128XtsContextCreate(&ctx, key.data(), key.data()+16, true);
    for (size_t sector = 0; sector < NcaHeader/Sector; ++sector) {
        auto *data = nca.data()+sector*Sector;
        aes128XtsContextResetSector(&ctx, sector, true);
        aes128XtsEncrypt(&ctx, data, data, Sector);
    }
}

bool patchNpdm(Bytes &npdm, bool native, bool arm32, int address, uint64_t &id)
{
    if (npdm.size() < 128 || memcmp(npdm.data(), "META", 4)) return false;
    size_t aci = get(npdm, 0x70, 4), acid = get(npdm, 0x78, 4);
    if (!fits(npdm.size(), aci, 0x18) || !fits(npdm.size(), acid, 0x220)
        || memcmp(npdm.data()+aci, "ACI0", 4) || memcmp(npdm.data()+acid+0x200, "ACID", 4))
        return false;
    bool isa64 = (npdm[12]&1) != 0;
    if (native) {
        id = get(npdm, aci+16, 8);
        return !isa64 && (id>>56 == 1 || id>>56 == 5) && (id & 0xFFF) == 0
            && id > UINT64_C(0x0100000000010000);
    }
    if (isa64 == arm32 || address < 0 || address > 3) return false;
    if (arm32 && address != 0 && address != 2) address = 0;
    npdm[12] = (npdm[12]&~14u)|(address<<1);
    put(npdm, aci+16, id, 8);
    put(npdm, acid+0x210, id, 8);
    put(npdm, acid+0x218, id, 8);
    return true;
}

int hexValue(char value)
{
    if (value >= '0' && value <= '9') return value-'0';
    if (value >= 'a' && value <= 'f') return value-'a'+10;
    if (value >= 'A' && value <= 'F') return value-'A'+10;
    return -1;
}

bool readNamedKey(const char *expected, uint8_t *key, size_t size)
{
    const char *paths[] = {"sdmc:/switch/prod.keys", "sdmc:/prod.keys"};
    for (const char *path : paths) {
        FILE *file = fopen(path, "rb");
        if (!file) continue;
        char line[512];
        bool valid = false;
        while (fgets(line, sizeof(line), file)) {
            char keyName[32], value[65];
            if (sscanf(line, " %31[a-zA-Z0-9_] = %64[0-9a-fA-F]", keyName, value) != 2 ||
                strcmp(keyName, expected) || strlen(value) != size*2) continue;
            for (size_t i = 0; i < size; ++i)
                key[i] = uint8_t(hexValue(value[2*i])*16+hexValue(value[2*i+1]));
            valid = true;
            break;
        }
        fclose(file);
        if (valid) return true;
    }
    return false;
}

bool readHeaderKey(std::array<uint8_t,32> &key)
{
    return readNamedKey("header_key",key.data(),key.size());
}

Bytes controlData(const char *name, const char *author, uint64_t id)
{
    NacpStruct nacp{};
    for (size_t i = 0; i < 16; ++i) {
        NacpLanguageEntry language{};
        snprintf(language.name, sizeof(language.name), "%s", name);
        snprintf(language.author, sizeof(language.author), "%s", author ? author : "");
        memcpy(reinterpret_cast<uint8_t *>(&nacp)+i*sizeof(language), &language, sizeof(language));
    }
    nacp.supported_language_flag = 1;
    nacp.presence_group_id = id;
    nacp.save_data_owner_id = id;
    nacp.pseudo_device_id_seed = id;
    nacp.add_on_content_base_id = id+0x1000;
    for (auto &local : nacp.local_communication_id) local = id;
    nacp.add_on_content_registration_type = 1;
    nacp.video_capture = 2;
    nacp.logo_type = 2;
    snprintf(nacp.display_version, sizeof(nacp.display_version), "1.0.0");
    Bytes bytes;
    append(bytes, &nacp, sizeof(nacp));
    return bytes;
}

Bytes makeCnmt(uint64_t id, const Bytes &program, const Bytes &control)
{
    Bytes cnmt(0x30);
    put(cnmt, 0, id, 8);
    cnmt[0xC] = 0x80;
    put(cnmt, 0xE, 0x10, 2);
    put(cnmt, 0x10, 2, 2);
    put(cnmt, 0x20, id|0x800, 8);
    const Bytes *contents[] = {&program, &control};
    const uint8_t types[] = {1, 3};
    for (size_t i = 0; i < 2; ++i) {
        auto hash = digest(*contents[i]);
        size_t row = cnmt.size();
        cnmt.resize(row+56);
        memcpy(cnmt.data()+row, hash.data(), 32);
        memcpy(cnmt.data()+row+32, hash.data(), 16);
        put(cnmt, row+48, contents[i]->size(), 5);
        cnmt[row+54] = types[i];
    }
    auto hash = digest(cnmt);
    append(cnmt, hash.data(), hash.size());
    return cnmt;
}

std::string contentName(const Bytes &content, bool meta)
{
    const auto hash = digest(content);
    char hex[33];
    for (size_t i = 0; i < 16; ++i) snprintf(hex+i*2, 3, "%02x", hash[i]);
    return std::string(hex)+(meta ? ".cnmt.nca" : ".nca");
}

struct StorageRecord {
    NcmContentMetaKey key;
    uint8_t storage;
    uint8_t padding[7];
};
static_assert(sizeof(StorageRecord) == 24);

struct InstallMeta {
    NcmContentMetaHeader header;
    NcmApplicationMetaExtendedHeader application;
    std::array<NcmContentInfo, 3> files;
};
static_assert(sizeof(InstallMeta) == 96);

struct InstalledFile {
    NcmContentId id{};
    bool created{};
};

Result invalidInstall()
{
    return MAKERESULT(Module_Libnx, LibnxError_BadInput);
}

Result existingRecords(Service *manager, uint64_t id, std::vector<StorageRecord> &records)
{
    bool found = false;
    NsApplicationRecord page[64];
    for (s32 offset = 0; !found;) {
        s32 count = 0;
        Result rc = nsListApplicationRecord(page, 64, offset, &count);
        if (R_FAILED(rc)) return rc;
        for (s32 i = 0; i < count; ++i)
            if (page[i].application_id == id) found = true;
        if (count < 64) break;
        offset += count;
    }
    if (!found) return 0;
    s32 size = 0;
    Result rc = nsCountApplicationContentMeta(id, &size);
    if (R_FAILED(rc)) return rc;
    if (size < 0 || size > 128) return invalidInstall();
    if (!size) return 0;
    records.resize(size);
    struct {uint64_t offset, id;} in{0, id};
    s32 received = 0;
    rc = serviceDispatchInOut(manager, 17, in, received,
        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
        .buffers = {{records.data(), records.size()*sizeof(StorageRecord)}});
    if (R_SUCCEEDED(rc) && (received < 0 || received > size)) return invalidInstall();
    if (R_SUCCEEDED(rc)) records.resize(received);
    return rc;
}

Result registerFile(NcmContentStorage &storage, InstalledFile &file, const Bytes &nca)
{
    auto hash = digest(nca);
    memcpy(&file.id, hash.data(), sizeof(file.id));
    bool present = false;
    Result rc = ncmContentStorageHas(&storage, &present, &file.id);
    if (R_FAILED(rc) || present) return rc;
    NcmPlaceHolderId holder{};
    rc = ncmContentStorageGeneratePlaceHolderId(&storage, &holder);
    if (R_FAILED(rc)) return rc;
    rc = ncmContentStorageCreatePlaceHolder(&storage, &file.id, &holder, nca.size());
    if (R_FAILED(rc)) return rc;
    rc = ncmContentStorageWritePlaceHolder(&storage, &holder, 0, nca.data(), nca.size());
    if (R_SUCCEEDED(rc)) rc = ncmContentStorageRegister(&storage, &file.id, &holder);
    if (R_FAILED(rc)) ncmContentStorageDeletePlaceHolder(&storage, &holder);
    else file.created = true;
    return rc;
}

Result installToStorage(Service *manager, uint64_t id,
    const std::array<const Bytes *, 3> &ncas, bool &rollbackIncomplete)
{
    NcmContentMetaKey key{};
    key.id = id;
    key.type = NcmContentMetaType_Application;
    key.install_type = NcmContentInstallType_Full;
    std::vector<StorageRecord> records;
    Result rc = existingRecords(manager, id, records);
    if (R_FAILED(rc)) return rc;
    NcmStorageId destination = NcmStorageId_SdCard;
    StorageRecord *base = nullptr;
    for (auto &record : records) {
        if (record.key.type != key.type || record.key.id != id) continue;
        if (base || record.key.version != 0) return invalidInstall();
        base = &record;
        if (record.storage == NcmStorageId_BuiltInUser) destination = NcmStorageId_BuiltInUser;
        else if (record.storage != NcmStorageId_None && record.storage != NcmStorageId_SdCard)
            return invalidInstall();
    }
    if (base) {
        base->key = key;
        base->storage = destination;
    } else records.push_back({key, static_cast<uint8_t>(destination), {}});

    NcmContentMetaDatabase db{};
    rc = ncmOpenContentMetaDatabase(&db, destination);
    if (R_FAILED(rc)) return rc;
    NcmContentStorage storage{};
    rc = ncmOpenContentStorage(&storage, destination);
    if (R_FAILED(rc)) {
        ncmContentMetaDatabaseClose(&db);
        return rc;
    }

    std::array<InstalledFile, 3> installed{};
    Bytes previous;
    bool hadPrevious = false, dbChanged = false;
    rc = ncmContentMetaDatabaseHas(&db, &hadPrevious, &key);
    if (R_SUCCEEDED(rc) && hadPrevious) {
        uint64_t bytes = 0;
        rc = ncmContentMetaDatabaseGetSize(&db, &bytes, &key);
        if (R_SUCCEEDED(rc) && (!bytes || bytes > 65536)) rc = invalidInstall();
        if (R_SUCCEEDED(rc)) {
            previous.resize(bytes);
            uint64_t read = 0;
            rc = ncmContentMetaDatabaseGet(&db, &key, &read, previous.data(), bytes);
            if (R_SUCCEEDED(rc) && read != bytes) rc = invalidInstall();
        }
    }
    InstallMeta metadata{};
    metadata.header.extended_header_size = sizeof(metadata.application);
    metadata.header.content_count = metadata.files.size();
    metadata.application.patch_id = id|0x800;
    const uint8_t types[] = {NcmContentType_Meta, NcmContentType_Program, NcmContentType_Control};
    for (size_t i = 0; i < ncas.size() && R_SUCCEEDED(rc); ++i) {
        rc = registerFile(storage, installed[i], *ncas[i]);
        metadata.files[i].content_id = installed[i].id;
        metadata.files[i].content_type = types[i];
        ncmU64ToContentInfoSize(ncas[i]->size(), &metadata.files[i]);
    }
    if (R_SUCCEEDED(rc)) {
        rc = ncmContentMetaDatabaseSet(&db, &key, &metadata, sizeof(metadata));
        dbChanged = R_SUCCEEDED(rc);
        if (dbChanged) rc = ncmContentMetaDatabaseCommit(&db);
    }
    if (R_SUCCEEDED(rc)) {
        struct {uint8_t event; uint8_t padding[7]; uint64_t title;} in{3, {}, id};
        rc = serviceDispatchIn(manager, 16, in,
            .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In},
            .buffers = {{records.data(), records.size()*sizeof(StorageRecord)}});
    }
    if (R_FAILED(rc)) {
        if (dbChanged) {
            Result restore = hadPrevious
                ? ncmContentMetaDatabaseSet(&db, &key, previous.data(), previous.size())
                : ncmContentMetaDatabaseRemove(&db, &key);
            if (R_SUCCEEDED(restore)) restore = ncmContentMetaDatabaseCommit(&db);
            rollbackIncomplete = R_FAILED(restore);
        }
        if (!rollbackIncomplete) {
            for (const auto &file : installed)
                if (file.created && R_FAILED(ncmContentStorageDelete(&storage, &file.id)))
                    rollbackIncomplete = true;
        }
    } else {
        serviceDispatchIn(manager, 404, id);
    }
    ncmContentStorageClose(&storage);
    ncmContentMetaDatabaseClose(&db);
    return rc;
}

Result installPackage(uint64_t id, const Bytes &program, const Bytes &control, const Bytes &meta,
    bool &rollbackIncomplete)
{
    u64 running = 0;
    svcGetInfo(&running, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    if (id == running) return invalidInstall();
    Result rc = nsInitialize();
    if (R_FAILED(rc)) return rc;
    Service modern{};
    Service *manager = nsGetServiceSession_ApplicationManagerInterface();
    if (hosversionAtLeast(3, 0, 0)) {
        rc = nsGetApplicationManagerInterface(&modern);
        manager = &modern;
    }
    if (R_SUCCEEDED(rc)) {
        rc = ncmInitialize();
        if (R_SUCCEEDED(rc)) {
            rc = installToStorage(manager, id, {&meta, &program, &control}, rollbackIncomplete);
            ncmExit();
        }
    }
    if (serviceIsActive(&modern)) serviceClose(&modern);
    nsExit();
    return rc;
}

bool writePackage(const Bytes &bytes, const char *name, uint64_t id, char *message, size_t length)
{
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/SwitchLauncher", 0777);
    mkdir(OutputDir, 0777);
    char safe[48];
    size_t used = 0;
    for (const unsigned char ch : std::string(name)) {
        if (used == sizeof(safe)-1) break;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_') safe[used++] = char(ch);
        else if (ch == ' ' && used && safe[used-1] != '_') safe[used++] = '_';
    }
    if (!used) {
        memcpy(safe, "Forwarder", 9);
        used = 9;
    }
    safe[used] = 0;
    char path[240], filename[106];
    unsigned suffix = 0;
    do {
        if (suffix) snprintf(filename, sizeof(filename), "%s [%016" PRIX64 "] (%u).nsp", safe, id, suffix);
        else snprintf(filename, sizeof(filename), "%s [%016" PRIX64 "].nsp", safe, id);
        snprintf(path, sizeof(path), "%s/%s", OutputDir, filename);
        ++suffix;
    } while (!access(path, F_OK) && suffix < 1000);
    if (!access(path, F_OK)) return false;
    const std::string temp = std::string(path)+".tmp";
    FILE *file = fopen(temp.c_str(), "wb");
    if (!file) return false;
    bool ok = fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (fclose(file) || !ok || rename(temp.c_str(), path)) {
        unlink(temp.c_str());
        return false;
    }
    snprintf(message, length, "%s", filename);
    return true;
}
}

extern "C" uint64_t forwarderTitleId(const char *target)
{
    const auto hash = digest(target, strlen(target));
    uint64_t high = 0;
    memcpy(&high, hash.data(), sizeof(high));
    return UINT64_C(0x0500000000000000) | (high & UINT64_C(0x00FFFFFFFFFFF000));
}

extern "C" bool buildForwarder(const char *target, bool nativeTemplate, int address, const char *name, const char *author, bool install,
    const unsigned char *jpeg, size_t jpegSize, char *message, size_t messageSize)
{
    auto error = [&](const char *reason) { snprintf(message, messageSize, "%s", reason); return false; };
    if (!target || !name || !*name) return error("Choose a target and enter a name.");
    if (!jpeg || !jpegSize || jpegSize > 0x20000) return error("Choose a valid icon.");
    Members exe, runtime;
    uint64_t id = 0;
    bool arm32 = false;
    if (nativeTemplate) {
        if (!readPfs(target, exe, 8*1024*1024, true))
            return error("Select an unencrypted loader ExeFS NSP containing main and main.npdm.");
    } else {
        FILE *file = fopen(target, "rb");
        unsigned char start[20];
        bool valid = file && fread(start,1,sizeof(start),file) == sizeof(start) && !memcmp(start+16,"NRO0",4);
        arm32 = valid && start[3] == 0xEA;
        if (file) fclose(file);
        if (!valid || strchr(target, '"')) return error("Select a readable NRO with a valid path.");
        Bytes main, npdm;
        if (!readFile(arm32 ? "romfs:/forwarder/hbl32-main" : "romfs:/forwarder/main", main, 1024*1024) ||
            !readFile(arm32 ? "romfs:/forwarder/hbl32-main.npdm" : "romfs:/forwarder/main.npdm", npdm, 16384)) return error("The bundled loader is unavailable.");
        exe = {{"main",std::move(main)}, {"main.npdm",std::move(npdm)}};
        runtime = {{"nextNroPath",text(target)}, {"nextArgv",text(std::string("\"")+target+"\"")}};
        id = forwarderTitleId(target);
    }
    auto *npdm = findMember(exe, "main.npdm");
    auto *main = findMember(exe, "main");
    if (!main || main->size() < 4 || memcmp(main->data(),"NSO0",4) || !npdm ||
        !patchNpdm(*npdm, nativeTemplate, arm32, address, id))
        return error(nativeTemplate ? "The special template must be a valid AArch32 loader." : "Invalid forwarder loader.");
    std::array<uint8_t,32> key{};
    if (!readHeaderKey(key)) return error("A header_key is required in /switch/prod.keys.");
    Bytes program(NcaHeader), control(NcaHeader), meta(NcaHeader);
    pfsSection(program, 0, exe, 0x10000);
    if (!runtime.empty()) romSection(program, 1, runtime);
    finishNca(program, id, 0, key);
    romSection(control, 0, {{"control.nacp",controlData(name,author,id)},
        {"icon_AmericanEnglish.dat",Bytes(jpeg,jpeg+jpegSize)}});
    finishNca(control, id, 2, key);
    char cnmt[40];
    snprintf(cnmt, sizeof(cnmt), "Application_%016" PRIX64 ".cnmt", id);
    pfsSection(meta, 0, {{cnmt,makeCnmt(id,program,control)}}, 4096);
    finishNca(meta, id, 1, key);
    if (install) {
        bool rollbackIncomplete = false;
        Result rc = installPackage(id, program, control, meta, rollbackIncomplete);
        if (R_FAILED(rc)) {
            snprintf(message, messageSize, rollbackIncomplete ?
                "Install failed (0x%08X); cleanup was incomplete." :
                "Install failed (0x%08X). Save NSP is available.", rc);
            return false;
        }
        snprintf(message, messageSize, "%016" PRIX64, id);
        return true;
    }
    const auto programName = contentName(program, false), controlName = contentName(control, false),
        metaName = contentName(meta, true);
    auto package = packPfs({{programName,std::move(program)}, {controlName,std::move(control)},
        {metaName,std::move(meta)}});
    if (!writePackage(package, name, id, message, messageSize)) return error("Could not write the NSP to the SD card.");
    return true;
}


namespace {
struct NspEntry {
    std::string name;
    uint64_t offset, size;
};

bool readAt(FILE *file, uint64_t offset, void *buffer, size_t size)
{
    return offset <= uint64_t(std::numeric_limits<long>::max()) &&
        !fseek(file, static_cast<long>(offset), SEEK_SET) && fread(buffer, 1, size, file) == size;
}

bool nspIndex(FILE *file, std::vector<NspEntry> &entries)
{
    if (fseek(file, 0, SEEK_END)) return false;
    const long length = ftell(file);
    Bytes header(16);
    if (length < 16 || !readAt(file, 0, header.data(), header.size()) ||
        memcmp(header.data(), "PFS0", 4)) return false;
    const size_t count = get(header, 4, 4), namesSize = get(header, 8, 4);
    if (!count || count > 4096 || !namesSize || namesSize > 1024*1024) return false;
    const size_t names = 24*count, tableSize = names+namesSize, base = 16+tableSize;
    if (base > uint64_t(length)) return false;
    Bytes table(tableSize);
    if (!readAt(file, 16, table.data(), table.size())) return false;
    for (size_t i = 0; i < count; ++i) {
        size_t row = i*24, name = get(table, row+16, 4);
        uint64_t pos = get(table, row, 8), size = get(table, row+8, 8);
        if (name >= namesSize || !size || pos > uint64_t(length)-base ||
            size > uint64_t(length)-base-pos) return false;
        auto *start = reinterpret_cast<const char *>(table.data()+names+name);
        auto *end = static_cast<const char *>(memchr(start, 0, namesSize-name));
        if (!end || end == start || end-start > 48) return false;
        std::string filename(start, end);
        for (const auto &entry : entries)
            if (entry.name == filename ||
                (base+pos < entry.offset+entry.size && entry.offset < base+pos+size)) return false;
        entries.push_back({std::move(filename),base+pos,size});
    }
    return true;
}

bool suffix(const std::string &value, const char *ending)
{
    const size_t size = strlen(ending);
    return value.size() >= size && !value.compare(value.size()-size, size, ending);
}

void decryptNcaHeader(Bytes &header, const std::array<uint8_t,32> &key)
{
    Aes128XtsContext ctx{};
    aes128XtsContextCreate(&ctx, key.data(), key.data()+16, false);
    for (size_t i = 0; i < NcaHeader/Sector; ++i) {
        auto *data = header.data()+i*Sector;
        aes128XtsContextResetSector(&ctx, i, true);
        aes128XtsDecrypt(&ctx, data, data, Sector);
    }
}
 
bool extractNcaHeader(FILE *file, const NspEntry &entry, const std::array<uint8_t,32> &key, Bytes &header)
{
    header.resize(NcaHeader);
    if (entry.size < NcaHeader || !readAt(file, entry.offset, header.data(), header.size())) return false;
    decryptNcaHeader(header,key);
    return !memcmp(header.data()+0x200,"NCA3",4) && get(header,0x208,8) == entry.size;
}

using RightsId = std::array<uint8_t,16>;
struct NspTicket { RightsId rights{}; Bytes ticket, certificates; size_t body = 0; };

bool resolveTicket(FILE *file, const std::vector<NspEntry> &entries, const Bytes &header,
    std::vector<NspTicket> &tickets, const NspTicket **resolved)
{
    *resolved = nullptr;
    RightsId rights{};
    memcpy(rights.data(),header.data()+0x230,rights.size());
    if (rights == RightsId{}) return true;
    for (const auto &ticket : tickets) if (ticket.rights == rights) {
        *resolved = &ticket;
        return true;
    }
    char id[33];
    for (size_t i = 0; i < rights.size(); ++i) snprintf(id+2*i,3,"%02x",rights[i]);
    auto load = [&](const std::string &name, Bytes &data, size_t limit) {
        for (const auto &entry : entries) if (!strcasecmp(entry.name.c_str(),name.c_str())) {
            if (!entry.size || entry.size > limit) return false;
            data.resize(entry.size);
            return readAt(file,entry.offset,data.data(),data.size());
        }
        return false;
    };
    NspTicket ticket{};
    ticket.rights = rights;
    if (!load(std::string(id)+".tik",ticket.ticket,65536) ||
        !load(std::string(id)+".cert",ticket.certificates,65536) || ticket.ticket.size() < 4) return false;
    unsigned signature = get(ticket.ticket,0,4);
    static const size_t offsets[] = {0x240,0x140,0x80,0x240,0x140,0x80};
    if (signature < 0x10000 || signature >= 0x10000+sizeof(offsets)/sizeof(*offsets)) return false;
    ticket.body = offsets[signature-0x10000];
    if (!fits(ticket.ticket.size(),ticket.body,0x180) ||
        ticket.ticket[ticket.body+0x140] != 2 ||
        memcmp(ticket.ticket.data()+ticket.body+0x160,rights.data(),rights.size())) return false;
    tickets.push_back(std::move(ticket));
    *resolved = &tickets.back();
    return true;
}

Result importNspTickets(const std::vector<NspTicket> &tickets, bool &imported)
{
    if (tickets.empty()) return 0;
    Service es{};
    Result rc = smGetService(&es,"es");
    if (R_FAILED(rc)) return rc;
    for (const auto &item : tickets) {
        rc = serviceDispatch(&es,1,
            .buffer_attrs={SfBufferAttr_HipcMapAlias | SfBufferAttr_In,SfBufferAttr_HipcMapAlias | SfBufferAttr_In},
            .buffers={{item.ticket.data(),item.ticket.size()},{item.certificates.data(),item.certificates.size()}});
        if (R_FAILED(rc)) break;
        imported = true;
    }
    serviceClose(&es);
    return rc;
}

bool readCnmt(FILE *file, const NspEntry &entry, const Bytes &header, const NspTicket *ticket, Bytes &cnmt)
{
    // Hierarchical SHA-256 partition with an unencrypted PFS0 payload.
    const size_t h = 0x400;
    const uint64_t section = get(header,0x240,4)*Sector, end = get(header,0x244,4)*Sector;
    const uint64_t start = get(header,h+0x40,8), length = get(header,h+0x48,8);
    if (header[0x205] != 1 || header[h+2] != 1 || header[h+3] != 2 || (header[h+4] != 1 && header[h+4] != 3) ||
        get(header,h+0x2C,4) != 2 || section < NcaHeader || end > entry.size || end <= section ||
        start > end-section || length > end-section-start || length < 40 || length > 4*1024*1024) return false;
    Bytes pfs(length);
    if (!readAt(file,entry.offset+section+start,pfs.data(),pfs.size())) return false;
    if (header[h+4] == 3) {
        const char *areas[] = {"application","ocean","system"};
        if (((section+start)&0xf)) return false;
        unsigned generation = std::max(header[0x206],header[0x220]);
        if (generation) --generation;
        char name[40];
        std::array<uint8_t,16> area{}, key{}, counter{};
        const uint8_t *wrapped = header.data()+0x320;
        if (ticket) {
            if (ticket->ticket[ticket->body+0x141] != 0) return false;
            snprintf(name,sizeof(name),"titlekek_%02x",generation);
            wrapped = ticket->ticket.data()+ticket->body+0x40;
        } else {
            if (header[0x207] >= sizeof(areas)/sizeof(*areas)) return false;
            snprintf(name,sizeof(name),"key_area_key_%s_%02x",areas[header[0x207]],generation);
        }
        if (!readNamedKey(name,area.data(),area.size())) return false;
        Aes128Context aes{};
        aes128ContextCreate(&aes,area.data(),false);
        aes128DecryptBlock(&aes,key.data(),wrapped);
        for (unsigned i = 0; i < 8; ++i) {
            counter[i] = header[h+0x147-i];
            counter[15-i] = (section+start) >> (4+8*i);
        }
        Aes128CtrContext ctr{};
        aes128CtrContextCreate(&ctr,key.data(),counter.data());
        aes128CtrCrypt(&ctr,pfs.data(),pfs.data(),pfs.size());
    }
    if (memcmp(pfs.data(),"PFS0",4) || get(pfs,4,4) != 1) return false;
    uint64_t names = get(pfs,8,4), pos = get(pfs,16,8), size = get(pfs,24,8);
    if (names > pfs.size()-40 || pos > pfs.size()-40-names || !fits(pfs.size(),40+names+pos,size) || size < 64)
        return false;
    cnmt.assign(pfs.begin()+40+names+pos,pfs.begin()+40+names+pos+size);
    const auto hash = digest(cnmt.data(),cnmt.size()-32);
    return !memcmp(hash.data(),cnmt.data()+cnmt.size()-32,32);
}

std::string idFilename(const void *value, bool meta)
{
    char name[33];
    auto *bytes = static_cast<const uint8_t *>(value);
    for (size_t i = 0; i < 16; ++i) snprintf(name+2*i,3,"%02x",bytes[i]);
    return std::string(name)+(meta ? ".cnmt.nca" : ".nca");
}

struct NspContent {
    const NspEntry *entry;
    NcmContentInfo info;
    Hash hash{};
    bool meta;
};

Result streamContent(FILE *file, NcmContentStorage &storage, const NspContent &content,
    InstalledFile &installed, Bytes &buffer)
{
    installed.id = content.info.content_id;
    bool present = false;
    Result rc = ncmContentStorageHas(&storage,&present,&installed.id);
    if (R_FAILED(rc)) return rc;
    if (present) {
        s64 size = 0;
        rc = ncmContentStorageGetSizeFromContentId(&storage,&size,&installed.id);
        return R_FAILED(rc) ? rc : size == s64(content.entry->size) ? 0 : invalidInstall();
    }
    NcmPlaceHolderId holder{};
    rc = ncmContentStorageGeneratePlaceHolderId(&storage,&holder);
    if (R_FAILED(rc)) return rc;
    rc = ncmContentStorageCreatePlaceHolder(&storage,&installed.id,&holder,content.entry->size);
    if (R_FAILED(rc)) return rc;
    Sha256Context hash{};
    sha256ContextCreate(&hash);
    for (uint64_t offset = 0; R_SUCCEEDED(rc) && offset < content.entry->size;) {
        const size_t size = std::min<uint64_t>(buffer.size(),content.entry->size-offset);
        if (!readAt(file,content.entry->offset+offset,buffer.data(),size)) {
            rc = invalidInstall();
            break;
        }
        sha256ContextUpdate(&hash,buffer.data(),size);
        rc = ncmContentStorageWritePlaceHolder(&storage,&holder,offset,buffer.data(),size);
        offset += size;
    }
    Hash actual{};
    sha256ContextGetHash(&hash,actual.data());
    if (R_SUCCEEDED(rc) && (memcmp(actual.data(),&installed.id,sizeof(installed.id)) ||
        (!content.meta && actual != content.hash))) rc = invalidInstall();
    if (R_SUCCEEDED(rc)) rc = ncmContentStorageRegister(&storage,&installed.id,&holder);
    if (R_FAILED(rc)) ncmContentStorageDeletePlaceHolder(&storage,&holder);
    else installed.created = true;
    return rc;
}

Result installNspContent(FILE *file, Service *manager, uint64_t appId, const NcmContentMetaKey &key,
    const std::vector<NspContent> &contents, const Bytes &metadata, const std::vector<NspTicket> &tickets,
    bool &cleanupFailed, bool &ticketImported, bool &ticketError)
{
    std::vector<StorageRecord> records;
    Result rc = existingRecords(manager,appId,records);
    if (R_FAILED(rc)) return rc;
    NcmStorageId destination = NcmStorageId_SdCard;
    bool same = false, hasBase = false;
    for (auto &record : records) {
        if (record.key.type == NcmContentMetaType_Application && record.key.id == appId &&
            (record.storage == NcmStorageId_BuiltInUser || record.storage == NcmStorageId_SdCard)) {
            hasBase = true;
            destination = static_cast<NcmStorageId>(record.storage);
        }
    }
    if (!hasBase && key.type != NcmContentMetaType_Application) return invalidInstall();
    for (auto &record : records) {
        if (record.key.id != key.id || record.key.type != key.type) continue;
        if (record.key.version > key.version ||
            (record.storage != NcmStorageId_None && record.storage != destination)) return invalidInstall();
        if (record.key.version == key.version) {
            record.storage = destination;
            same = true;
        }
    }
    if (!same) records.push_back({key,static_cast<uint8_t>(destination),{}});

    NcmContentMetaDatabase db{};
    NcmContentStorage storage{};
    rc = ncmOpenContentMetaDatabase(&db,destination);
    if (R_FAILED(rc)) return rc;
    rc = ncmOpenContentStorage(&storage,destination);
    if (R_FAILED(rc)) {
        ncmContentMetaDatabaseClose(&db);
        return rc;
    }
    Bytes previous;
    bool hadPrevious = false, changed = false;
    rc = ncmContentMetaDatabaseHas(&db,&hadPrevious,&key);
    if (R_SUCCEEDED(rc) && hadPrevious) {
        uint64_t size = 0, read = 0;
        rc = ncmContentMetaDatabaseGetSize(&db,&size,&key);
        if (R_SUCCEEDED(rc) && (!size || size > 1024*1024)) rc = invalidInstall();
        if (R_SUCCEEDED(rc)) {
            previous.resize(size);
            rc = ncmContentMetaDatabaseGet(&db,&key,&read,previous.data(),size);
            if (R_SUCCEEDED(rc) && read != size) rc = invalidInstall();
        }
    }
    std::vector<InstalledFile> installed(contents.size());
    Bytes buffer(256*1024);
    for (size_t i = 0; i < contents.size() && R_SUCCEEDED(rc); ++i)
        rc = streamContent(file,storage,contents[i],installed[i],buffer);
    if (R_SUCCEEDED(rc)) {
        rc = importNspTickets(tickets,ticketImported);
        ticketError = R_FAILED(rc);
    }
    if (R_SUCCEEDED(rc)) {
        rc = ncmContentMetaDatabaseSet(&db,&key,metadata.data(),metadata.size());
        changed = R_SUCCEEDED(rc);
        if (changed) rc = ncmContentMetaDatabaseCommit(&db);
    }
    if (R_SUCCEEDED(rc)) {
        struct {uint8_t event; uint8_t padding[7]; uint64_t title;} in{3,{},appId};
        rc = serviceDispatchIn(manager,16,in,
            .buffer_attrs={SfBufferAttr_HipcMapAlias | SfBufferAttr_In},
            .buffers={{records.data(),records.size()*sizeof(StorageRecord)}});
    }
    if (R_FAILED(rc)) {
        if (changed) {
            Result undo = hadPrevious ? ncmContentMetaDatabaseSet(&db,&key,previous.data(),previous.size()) :
                ncmContentMetaDatabaseRemove(&db,&key);
            if (R_SUCCEEDED(undo)) undo = ncmContentMetaDatabaseCommit(&db);
            cleanupFailed = R_FAILED(undo);
        }
        if (!cleanupFailed)
            for (const auto &item : installed)
                if (item.created && R_FAILED(ncmContentStorageDelete(&storage,&item.id))) cleanupFailed = true;
    } else {
        serviceDispatchIn(manager,404,appId);
        if (hosversionAtLeast(6,0,0) && key.type == NcmContentMetaType_Patch && R_SUCCEEDED(avmInitialize())) {
            avmPushLaunchVersion(appId,key.version);
            avmExit();
        }
    }
    ncmContentStorageClose(&storage);
    ncmContentMetaDatabaseClose(&db);
    return rc;
}
}

extern "C" bool installNativeNsp(const char *path, char *message, size_t messageSize)
{
    auto error = [&](const char *reason) { snprintf(message,messageSize,"%s",reason); return false; };
    std::unique_ptr<FILE,decltype(&fclose)> file(fopen(path,"rb"),fclose);
    std::vector<NspEntry> entries;
    if (!file || !nspIndex(file.get(),entries)) return error("Could not read this NSP package.");
    const NspEntry *meta = nullptr;
    for (const auto &entry : entries) {
        if (suffix(entry.name,".cnmt.nca")) {
            if (meta) return error("Multiple titles in one NSP. Press X for your external installer.");
            meta = &entry;
        }
    }
    if (!meta) return error("No content metadata found in this NSP.");
    std::array<uint8_t,32> key{};
    if (!readHeaderKey(key)) return error("A header_key is required in /switch/prod.keys.");
    Bytes header, cnmt;
    std::vector<NspTicket> tickets;
    const NspTicket *ticket = nullptr;
    if (!extractNcaHeader(file.get(),*meta,key,header)) return error("Could not read the content metadata header.");
    if (!resolveTicket(file.get(),entries,header,tickets,&ticket))
        return error("Missing or invalid matching ticket and certificate.");
    if (!readCnmt(file.get(),*meta,header,ticket,cnmt))
        return error("Unsupported encrypted metadata or missing key in prod.keys.");
    NcmContentMetaKey record{};
    record.id = get(cnmt,0,8);
    record.version = get(cnmt,8,4);
    record.type = cnmt[0xC];
    record.install_type = NcmContentInstallType_Full;
    const size_t extended = get(cnmt,0xE,2), count = get(cnmt,0x10,2);
    if (!count || get(cnmt,0x12,2) || !fits(cnmt.size()-32,32+extended,count*sizeof(NcmPackagedContentInfo)) ||
        record.id != get(header,0x210,8)) return error("Invalid package content metadata.");
    uint64_t appId = record.id;
    if (record.type == NcmContentMetaType_Application) {
        if (extended != sizeof(NcmApplicationMetaExtendedHeader) || (record.id & 0xfff) ||
            get(cnmt,32,8) != (appId|0x800)) return error("Invalid game metadata.");
    } else if (record.type == NcmContentMetaType_Patch) {
        if (extended != sizeof(NcmPatchMetaExtendedHeader)) return error("Invalid update metadata.");
        appId = get(cnmt,32,8);
        if (record.id != (appId|0x800)) return error("Invalid update title ID.");
    } else if (record.type == NcmContentMetaType_AddOnContent) {
        if (extended != sizeof(NcmLegacyAddOnContentMetaExtendedHeader) &&
            extended != sizeof(NcmAddOnContentMetaExtendedHeader)) return error("Invalid DLC metadata.");
        appId = get(cnmt,32,8);
        if (record.id <= appId+0x1000 || record.id >= appId+0x2000) return error("Invalid DLC title ID.");
    } else return error("This NSP content type is unsupported.");

    uint64_t running = 0;
    svcGetInfo(&running,InfoType_ProgramId,CUR_PROCESS_HANDLE,0);
    if ((appId & 0xfff) || appId <= UINT64_C(0x0100000000010000) ||
        (appId>>56 != 1 && appId>>56 != 5) || appId == running) return error("This title is protected.");
    NspContent first{meta,{}, {}, true};
    if (meta->name.size() != 41) return error("Invalid metadata filename.");
    auto *id = reinterpret_cast<uint8_t *>(&first.info.content_id);
    for (size_t i = 0; i < 16; ++i) {
        int high = hexValue(meta->name[2*i]), low = hexValue(meta->name[2*i+1]);
        if (high < 0 || low < 0) return error("Invalid metadata content ID.");
        id[i] = high*16+low;
    }
    first.info.content_type = NcmContentType_Meta;
    ncmU64ToContentInfoSize(meta->size,&first.info);
    std::vector<NspContent> contents{first};
    for (size_t i = 0; i < count; ++i) {
        NcmPackagedContentInfo info{};
        memcpy(&info,cnmt.data()+32+extended+i*sizeof(info),sizeof(info));
        if (info.info.content_type == NcmContentType_DeltaFragment) continue;
        if (info.info.content_type == NcmContentType_Meta ||
            memcmp(&info.info.content_id,info.hash,sizeof(info.info.content_id)))
            return error("Invalid NSP content ID.");
        std::string name = idFilename(&info.info.content_id,false);
        auto entry = std::find_if(entries.begin(),entries.end(),[&](const auto &item){ return item.name == name; });
        if (entry == entries.end() || entry->size != (uint64_t(info.info.size_high)<<32 | info.info.size_low) ||
            !extractNcaHeader(file.get(),*entry,key,header)) return error("Missing or invalid NSP content.");
        if (!resolveTicket(file.get(),entries,header,tickets,&ticket))
            return error("Missing or invalid matching ticket and certificate.");
        for (const auto &content : contents)
            if (content.entry == &*entry) return error("Duplicate NSP content ID.");
        NspContent item{&*entry,info.info,{},false};
        memcpy(item.hash.data(),info.hash,item.hash.size());
        contents.push_back(item);
    }
    if (contents.size() < 2) return error("The NSP contains no installable content.");
    NcmContentMetaHeader databaseHeader{};
    databaseHeader.extended_header_size = extended;
    databaseHeader.content_count = contents.size();
    databaseHeader.attributes = cnmt[0x14];
    Bytes metadata;
    append(metadata,&databaseHeader,sizeof(databaseHeader));
    append(metadata,cnmt.data()+32,extended);
    for (const auto &content : contents) append(metadata,&content.info,sizeof(content.info));
    bool cleanupFailed = false, ticketImported = false, ticketError = false;
    Result rc = nsInitialize();
    if (R_SUCCEEDED(rc)) {
        Service modern{};
        Service *manager = nsGetServiceSession_ApplicationManagerInterface();
        if (hosversionAtLeast(3,0,0)) {
            rc = nsGetApplicationManagerInterface(&modern);
            manager = &modern;
        }
        if (R_SUCCEEDED(rc)) {
            rc = ncmInitialize();
            if (R_SUCCEEDED(rc)) {
                rc = installNspContent(file.get(),manager,appId,record,contents,metadata,tickets,cleanupFailed,ticketImported,ticketError);
                ncmExit();
            }
        }
        if (serviceIsActive(&modern)) serviceClose(&modern);
        nsExit();
    }
    if (R_FAILED(rc)) {
        const char *reason = cleanupFailed ? "Content cleanup incomplete." : ticketError ?
            "Horizon rejected the ticket or ticket service access." : "Check storage and base game availability.";
        snprintf(message,messageSize,"Install failed (0x%08X). %s%s",rc,reason,
            ticketImported ? " A ticket was imported." : "");
        return false;
    }
    snprintf(message,messageSize,"Installed %016" PRIX64 " (version %u).",record.id,record.version);
    return true;
}

namespace {
bool readForwarderPath(NcmContentStorage &storage, const NcmContentId &program,
    const std::array<uint8_t,32> &key, char *path, size_t capacity)
{
    s64 length = 0;
    if (R_FAILED(ncmContentStorageGetSizeFromContentId(&storage,&length,&program)) ||
        length < static_cast<s64>(NcaHeader)) return false;
    auto read = [&](uint64_t offset, void *data, size_t size) {
        return offset <= uint64_t(length) && size <= uint64_t(length)-offset &&
            R_SUCCEEDED(ncmContentStorageReadContentIdFile(&storage,data,size,&program,offset));
    };
    Bytes header(NcaHeader);
    if (!read(0,header.data(),header.size())) return false;
    decryptNcaHeader(header,key);
    if (memcmp(header.data()+0x200,"NCA3",4) || header[0x205] != 0) return false;
    for (size_t i = 0; i < 4; ++i) {
        const size_t h = 0x400+i*Sector;
        uint64_t start = get(header,0x240+16*i,4)*Sector;
        uint64_t end = get(header,0x244+16*i,4)*Sector;
        if (header[h+2] != 0 || header[h+3] != 3 || header[h+4] != 1 ||
            memcmp(header.data()+h+8,"IVFC",4) || start < NcaHeader || end > uint64_t(length) || end <= start)
            continue;
        uint64_t layers = get(header,h+20,4);
        if (layers < 2 || layers > 7) continue;
        size_t last = h+24+24*(layers-2);
        uint64_t romOffset = get(header,last,8), romSize = get(header,last+8,8);
        Bytes rom(80);
        if (romOffset > end-start || romSize > end-start-romOffset || romSize < rom.size() ||
            !read(start+romOffset,rom.data(),rom.size()) || get(rom,0,8) != rom.size()) continue;
        uint64_t fileOffset = get(rom,56,8), tableSize = get(rom,64,8), dataOffset = get(rom,72,8);
        if (fileOffset > romSize || tableSize > romSize-fileOffset || tableSize > 65536 ||
            dataOffset > romSize) continue;
        Bytes files(tableSize);
        if (!read(start+romOffset+fileOffset,files.data(),files.size())) continue;
        for (size_t row = 0; fits(files.size(),row,32);) {
            size_t name = get(files,row+28,4);
            if (!fits(files.size(),row+32,name)) break;
            if (!get(files,row,4) && name == 11 && !memcmp(files.data()+row+32,"nextNroPath",11)) {
                uint64_t offset = get(files,row+8,8), size = get(files,row+16,8);
                if (offset > romSize-dataOffset || !size || size >= capacity ||
                    size > romSize-dataOffset-offset ||
                    !read(start+romOffset+dataOffset+offset,path,size)) return false;
                path[size] = 0;
                return true;
            }
            row += 32+aligned(name,4);
        }
    }
    return false;
}
}

extern "C" bool readInstalledForwarderTarget(uint64_t id, char *path, size_t capacity)
{
    std::array<uint8_t,32> key{};
    if (!readHeaderKey(key) || R_FAILED(ncmInitialize())) return false;
    bool found = false;
    const NcmStorageId destinations[] = {NcmStorageId_SdCard,NcmStorageId_BuiltInUser};
    for (NcmStorageId destination : destinations) {
        NcmContentMetaDatabase db{};
        if (R_FAILED(ncmOpenContentMetaDatabase(&db,destination))) continue;
        NcmContentMetaKey meta{};
        NcmContentId program{};
        Result rc = ncmContentMetaDatabaseGetLatestContentMetaKey(&db,&meta,id);
        if (R_SUCCEEDED(rc)) rc = ncmContentMetaDatabaseGetContentIdByType(&db,&program,&meta,NcmContentType_Program);
        ncmContentMetaDatabaseClose(&db);
        if (R_FAILED(rc)) continue;
        NcmContentStorage storage{};
        if (R_FAILED(ncmOpenContentStorage(&storage,destination))) continue;
        found = readForwarderPath(storage,program,key,path,capacity);
        ncmContentStorageClose(&storage);
        if (found) break;
    }
    ncmExit();
    return found;
}
