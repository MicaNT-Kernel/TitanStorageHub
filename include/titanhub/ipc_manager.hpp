#pragma once

#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsvc.h>
#include <winioctl.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace titanhub {

#pragma pack(push, 1)
struct IpcRequestHeader {
    uint64_t magic{0};
    uint32_t command{0};
    uint32_t payloadLength{0};
};

struct IpcResponseHeader {
    uint64_t magic{0};
    uint32_t statusCode{0};
    uint32_t payloadLength{0};
};
#pragma pack(pop)

static_assert(sizeof(IpcRequestHeader) == 16, "IpcRequestHeader must be 16 bytes");
static_assert(sizeof(IpcResponseHeader) == 16, "IpcResponseHeader must be 16 bytes");

class MultiEngineIpcManager {
public:
    // Strict 1 MiB payload cap matching MAX_IPC_PAYLOAD_SIZE across all 7 Titan daemons.
    static constexpr uint32_t MAX_IPC_PAYLOAD_BYTES = 1U * 1024U * 1024U; // 1 MiB
    static constexpr uint32_t CMD_UNSUPPORTED       = 0xFFFFFFFFU;
    static constexpr uint32_t MAX_TIMEOUT_MS        = 30000U;
    static constexpr size_t   MAX_PARSED_IPC_ENTRIES = 4096U;

    struct ServiceIpcSpec {
        FsFormat       format;
        const char*    name;
        const char*    serviceId;
        const wchar_t* pipeName;
        const char*    unixSocketPath;
        uint64_t       magic;
        uint32_t       protocolVersion;
        uint32_t       cmdPing;
        uint32_t       cmdServiceStatus;
        uint32_t       cmdListMounts;
        uint32_t       cmdMount;
        uint32_t       cmdUnmount;
        uint32_t       cmdScrub;
        uint32_t       cmdListSubvols;
        uint32_t       cmdSnapshot;
        char           argDelimiter;          // '|' for TitanReFS/TitanNTFS, ' ' for others
        bool           supportsExtraMountArg; // true for Btrfs/Ext/XFS/F2FS; false for ZFS/ReFS/NTFS
    };

    static const std::array<ServiceIpcSpec, 7>& GetServiceSpecs() noexcept {
        // Verified directly against each sibling daemon's IPC wire protocol:
        //  - TitanZFS   (include/titanzfs/ipc.hpp + src/service/titanzfs_svc.cpp):
        //      magic "ZFSIPC01" (0x5A46534950433031ULL), Ping=0, ZpoolScrub=5, ZfsList=7,
        //      ZfsSnapshot=9, ZfsMount=11, ZfsUnmount=12, ServiceStatus=13.
        //      (NEVER send cmd 6 to TitanZFS — 6 is IpcCmdZpoolDestroy!)
        //  - TitanReFS  (include/titanrefs/ipc.hpp + src/service/titanrefs_svc.cpp):
        //      magic "REFSIPC1" (0x5245465349504331ULL), Ping=0, Mount=2, Unmount=3, Scrub=4,
        //      ServiceStatus=6, ListMounts=7, mount payload "<dev>|<drive>".
        //  - TitanNTFS  (include/titanntfs/ipc.hpp + src/service/titanntfs_svc.cpp):
        //      magic "NTFSIPC1" (0x4E54465349504331ULL), Ping=0, Mount=2, Unmount=3, Scrub=4,
        //      ServiceStatus=6, ListMounts=7, mount payload "<dev>|<drive>".
        //  - TitanBtrfs (include/titanbtrfs/ipc.hpp + src/service/titanbtrfs_svc.cpp):
        //      magic "BTRFSIP1" (0x4254524653495031ULL), Ping=0, Mount=2, Unmount=3, Scrub=4,
        //      ServiceStatus=6, ListMounts=7, SubvolList=8, SubvolSnapshot=10, mount "<dev> <drive> [subvol]".
        //  - TitanExt   (src/service/titanext_svc.cpp):
        //      magic "EXT4IPC1" (0x4558543449504331ULL), Mount=2, Unmount=3, ServiceStatus=6,
        //      ListMounts=7, mount "<dev> <drive> [label]".
        //  - TitanXFS   (src/service/titanxfs_svc.cpp):
        //      magic "XFSIPC1" (0x58465349504331ULL), Ping=1, Mount=2, Unmount=3, Scrub=4,
        //      ServiceStatus=6, ListMounts=7, mount "<dev> <drive> [label]".
        //  - TitanF2FS  (src/service/titanf2fs_svc.cpp):
        //      magic "F2FSIPC1" (0x4632465349504331ULL), Probe/Ping=1, Mount=2, Unmount=3, Scrub=4,
        //      ServiceStatus=6, ListMounts=7, mount "<dev> <drive> [label]".
        static constexpr std::array<ServiceIpcSpec, 7> kSpecs{{
            {FsFormat::ZFS,   "TitanZFS",   "TitanZFS",   L"\\\\.\\pipe\\titanzfs_ipc",   "/tmp/titanzfs_ipc.sock",   0x5A46534950433031ULL, 1, 0,               13, 7, 11, 12, 5,               7,               9,               ' ', false},
            {FsFormat::ReFS,  "TitanReFS",  "TitanReFS",  L"\\\\.\\pipe\\titanrefs_ipc",  "/tmp/titanrefs_ipc.sock",  0x5245465349504331ULL, 1, 0,                6, 7,  2,  3, 4,               CMD_UNSUPPORTED, CMD_UNSUPPORTED, '|', false},
            {FsFormat::NTFS,  "TitanNTFS",  "TitanNTFS",  L"\\\\.\\pipe\\titanntfs_ipc",  "/tmp/titanntfs_ipc.sock",  0x4E54465349504331ULL, 1, 0,                6, 7,  2,  3, 4,               CMD_UNSUPPORTED, CMD_UNSUPPORTED, '|', false},
            {FsFormat::Btrfs, "TitanBtrfs", "TitanBtrfs", L"\\\\.\\pipe\\titanbtrfs_ipc", "/tmp/titanbtrfs_ipc.sock", 0x4254524653495031ULL, 1, 0,                6, 7,  2,  3, 4,               8,               10,              ' ', true},
            {FsFormat::Ext4,  "TitanExt",   "TitanExt",   L"\\\\.\\pipe\\titanext_ipc",   "/tmp/titanext_ipc.sock",   0x4558543449504331ULL, 1, CMD_UNSUPPORTED,  6, 7,  2,  3, CMD_UNSUPPORTED, CMD_UNSUPPORTED, CMD_UNSUPPORTED, ' ', true},
            {FsFormat::XFS,   "TitanXFS",   "TitanXFS",   L"\\\\.\\pipe\\titanxfs_ipc",   "/tmp/titanxfs_ipc.sock",   0x58465349504331ULL,   1, 1,                6, 7,  2,  3, 4,               CMD_UNSUPPORTED, CMD_UNSUPPORTED, ' ', true},
            {FsFormat::F2FS,  "TitanF2FS",  "TitanF2FS",  L"\\\\.\\pipe\\titanf2fs_ipc",  "/tmp/titanf2fs_ipc.sock",  0x4632465349504331ULL, 1, 1,                6, 7,  2,  3, 4,               CMD_UNSUPPORTED, CMD_UNSUPPORTED, ' ', true}
        }};
        return kSpecs;
    }

    static const ServiceIpcSpec* FindServiceSpec(FsFormat fmt) noexcept {
        FsFormat lookupFmt = fmt;
        if (fmt == FsFormat::Ext2 || fmt == FsFormat::Ext3) {
            lookupFmt = FsFormat::Ext4;
        }
        for (const auto& spec : GetServiceSpecs()) {
            if (spec.format == lookupFmt) {
                return &spec;
            }
        }
        return nullptr;
    }

    // ========================================================================
    // Pure Wire Frame Encoding / Decoding (Cross-Platform & Bounds-Checked)
    // ========================================================================
    static bool EncodeRequestFrame(uint64_t magic, uint32_t cmd, std::string_view payload,
                                   std::vector<uint8_t>& outFrame) {
        outFrame.clear();
        if (payload.size() > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }
        IpcRequestHeader hdr{};
        hdr.magic = magic;
        hdr.command = cmd;
        hdr.payloadLength = static_cast<uint32_t>(payload.size());
        outFrame.resize(sizeof(hdr) + payload.size());
        std::memcpy(outFrame.data(), &hdr, sizeof(hdr));
        if (!payload.empty()) {
            std::memcpy(outFrame.data() + sizeof(hdr), payload.data(), payload.size());
        }
        return true;
    }

    static bool DecodeRequestFrame(std::span<const uint8_t> frame, uint64_t expectedMagic,
                                   uint32_t& outCmd, std::string& outPayload) {
        outCmd = 0;
        outPayload.clear();
        if (frame.size() < sizeof(IpcRequestHeader)) {
            return false;
        }
        IpcRequestHeader hdr{};
        std::memcpy(&hdr, frame.data(), sizeof(hdr));
        if (hdr.magic != expectedMagic || hdr.payloadLength > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }
        if (frame.size() - sizeof(hdr) != hdr.payloadLength) {
            return false;
        }
        outCmd = hdr.command;
        if (hdr.payloadLength > 0) {
            outPayload.assign(reinterpret_cast<const char*>(frame.data() + sizeof(hdr)), hdr.payloadLength);
        }
        return true;
    }

    static bool EncodeResponseFrame(uint64_t magic, uint32_t statusCode, std::string_view payload,
                                    std::vector<uint8_t>& outFrame) {
        outFrame.clear();
        if (payload.size() > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }
        IpcResponseHeader hdr{};
        hdr.magic = magic;
        hdr.statusCode = statusCode;
        hdr.payloadLength = static_cast<uint32_t>(payload.size());
        outFrame.resize(sizeof(hdr) + payload.size());
        std::memcpy(outFrame.data(), &hdr, sizeof(hdr));
        if (!payload.empty()) {
            std::memcpy(outFrame.data() + sizeof(hdr), payload.data(), payload.size());
        }
        return true;
    }

    static bool DecodeResponseFrame(std::span<const uint8_t> frame, uint64_t expectedMagic,
                                    uint32_t& outStatusCode, std::string& outPayload) {
        outStatusCode = 0;
        outPayload.clear();
        if (frame.size() < sizeof(IpcResponseHeader)) {
            return false;
        }
        IpcResponseHeader hdr{};
        std::memcpy(&hdr, frame.data(), sizeof(hdr));
        if (hdr.magic != expectedMagic || hdr.payloadLength > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }
        if (frame.size() - sizeof(hdr) != hdr.payloadLength) {
            return false;
        }
        outStatusCode = hdr.statusCode;
        if (hdr.payloadLength > 0) {
            outPayload.assign(reinterpret_cast<const char*>(frame.data() + sizeof(hdr)), hdr.payloadLength);
        }
        return true;
    }

    static std::string BuildMountPayload(const ServiceIpcSpec& spec, const std::string& dev,
                                         const std::string& drive, const std::string& extra) {
        std::string req = dev;
        req.push_back(spec.argDelimiter);
        req += drive;
        if (!extra.empty()) {
            req.push_back(spec.argDelimiter);
            req += extra;
        }
        return req;
    }

    static std::string BuildUnmountPayload(const ServiceIpcSpec& spec, const std::string& drive,
                                           const std::string& extra = {}) {
        std::string req = drive;
        if (!extra.empty()) {
            req.push_back(spec.argDelimiter);
            req += extra;
        }
        return req;
    }

    static bool IsPlainTextOkResponse(std::string_view resp) noexcept {
        size_t start = 0;
        while (start < resp.size() && (resp[start] == ' ' || resp[start] == '\t' || resp[start] == '\r' || resp[start] == '\n')) {
            ++start;
        }
        resp.remove_prefix(start);
        if (resp.size() < 2) return false;
        const char c0 = (resp[0] >= 'a' && resp[0] <= 'z') ? static_cast<char>(resp[0] - 32) : resp[0];
        const char c1 = (resp[1] >= 'a' && resp[1] <= 'z') ? static_cast<char>(resp[1] - 32) : resp[1];
        if (c0 != 'O' || c1 != 'K') return false;
        if (resp.size() == 2) return true;
        const char c2 = resp[2];
        return c2 == ' ' || c2 == ':' || c2 == '|' || c2 == '\t' || c2 == '\r' || c2 == '\n';
    }

    static bool StartsWithAsciiPrefix(std::string_view s, std::string_view prefix) noexcept {
        size_t start = 0;
        while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
            ++start;
        }
        s.remove_prefix(start);
        if (s.size() < prefix.size()) return false;
        for (size_t i = 0; i < prefix.size(); ++i) {
            char a = (s[i] >= 'a' && s[i] <= 'z') ? static_cast<char>(s[i] - 32) : s[i];
            char b = (prefix[i] >= 'a' && prefix[i] <= 'z') ? static_cast<char>(prefix[i] - 32) : prefix[i];
            if (a != b) return false;
        }
        return true;
    }

    static bool IsMountSuccessResponse(std::string_view resp) noexcept {
        return resp.find("\"status\":\"mounted\"") != std::string_view::npos ||
               resp.find("\"status\": \"mounted\"") != std::string_view::npos ||
               resp.find("\"status\":\"ok\"") != std::string_view::npos ||
               resp.find("\"status\": \"ok\"") != std::string_view::npos ||
               StartsWithAsciiPrefix(resp, "Mounted ") ||
               IsPlainTextOkResponse(resp);
    }

    static bool IsUnmountSuccessResponse(std::string_view resp) noexcept {
        return resp.find("\"status\":\"unmounted\"") != std::string_view::npos ||
               resp.find("\"status\": \"unmounted\"") != std::string_view::npos ||
               resp.find("\"status\":\"ok\"") != std::string_view::npos ||
               resp.find("\"status\": \"ok\"") != std::string_view::npos ||
               StartsWithAsciiPrefix(resp, "Unmounted ") ||
               IsPlainTextOkResponse(resp);
    }

    static bool IsJsonDelimiter(char c) noexcept {
        return c == ',' || c == '}' || c == ']' || c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    static bool FindJsonLeafFieldValue(std::string_view obj, std::string_view key, size_t& outValPos) noexcept {
        outValPos = std::string_view::npos;
        if (obj.size() < 2 || obj.front() != '{' || obj.back() != '}') {
            return false;
        }
        const size_t limit = obj.size() - 1; // index of closing '}'
        auto skipWs = [&](size_t& p) noexcept {
            while (p < limit && (obj[p] == ' ' || obj[p] == '\t' || obj[p] == '\r' || obj[p] == '\n')) {
                ++p;
            }
        };
        auto parseStringEnd = [&](size_t openQuote, size_t& outCloseQuote) noexcept -> bool {
            size_t p = openQuote + 1;
            while (p < limit) {
                if (obj[p] == '\\') {
                    p += 2;
                    continue;
                }
                if (obj[p] == '"') {
                    outCloseQuote = p;
                    return true;
                }
                ++p;
            }
            return false;
        };

        size_t p = 1;
        while (p < limit) {
            skipWs(p);
            if (p < limit && obj[p] == ',') {
                ++p;
                continue;
            }
            if (p >= limit) break;
            if (obj[p] != '"') {
                // Malformed key token in fuzz/corrupt input: skip safely to next comma
                while (p < limit && obj[p] != ',') ++p;
                continue;
            }

            size_t keyEnd = 0;
            if (!parseStringEnd(p, keyEnd)) {
                return false;
            }
            const std::string_view curKey = obj.substr(p + 1, keyEnd - (p + 1));
            p = keyEnd + 1;
            skipWs(p);
            if (p >= limit || obj[p] != ':') {
                while (p < limit && obj[p] != ',') ++p;
                continue;
            }
            ++p; // skip ':'
            skipWs(p);
            if (p >= limit) return false;

            if (curKey == key) {
                outValPos = p;
                return true;
            }

            // Skip this field's value cleanly without matching keys nested inside string values
            if (obj[p] == '"') {
                size_t valEnd = 0;
                if (!parseStringEnd(p, valEnd)) return false;
                p = valEnd + 1;
            } else if (obj[p] == '[') {
                size_t depth = 1;
                ++p;
                bool inStr = false;
                while (p < limit && depth > 0) {
                    if (inStr) {
                        if (obj[p] == '\\') {
                            p += 2;
                            continue;
                        }
                        if (obj[p] == '"') inStr = false;
                    } else {
                        if (obj[p] == '"') inStr = true;
                        else if (obj[p] == '[') ++depth;
                        else if (obj[p] == ']') --depth;
                    }
                    ++p;
                }
            } else {
                while (p < limit && obj[p] != ',') ++p;
            }
        }
        return false;
    }

    static std::string ExtractJsonLeafStringField(std::string_view obj, std::string_view key) {
        size_t valPos = 0;
        if (!FindJsonLeafFieldValue(obj, key, valPos)) return {};
        if (valPos >= obj.size() || obj[valPos] != '"') return {};
        const size_t valStart = valPos + 1;
        size_t p = valStart;
        while (p < obj.size()) {
            if (obj[p] == '\\') {
                if (p + 1 >= obj.size()) return {};
                p += 2;
                continue;
            }
            if (obj[p] == '"') {
                return std::string(obj.substr(valStart, p - valStart));
            }
            ++p;
        }
        return {};
    }

    static uint64_t ExtractJsonLeafUint64Field(std::string_view obj, std::string_view key) noexcept {
        size_t valPos = 0;
        if (!FindJsonLeafFieldValue(obj, key, valPos)) return 0;
        if (valPos >= obj.size() || obj[valPos] < '0' || obj[valPos] > '9') return 0;
        uint64_t val = 0;
        const auto res = std::from_chars(obj.data() + valPos, obj.data() + obj.size(), val);
        if (res.ec != std::errc{}) return 0;
        if (res.ptr < obj.data() + obj.size() && !IsJsonDelimiter(*res.ptr)) return 0;
        return val;
    }

    static bool ExtractJsonLeafBoolField(std::string_view obj, std::string_view key) noexcept {
        size_t valPos = 0;
        if (!FindJsonLeafFieldValue(obj, key, valPos)) return false;
        if (valPos + 4 <= obj.size() && obj.substr(valPos, 4) == "true") {
            return (valPos + 4 == obj.size()) || IsJsonDelimiter(obj[valPos + 4]);
        }
        return false;
    }

    static uint32_t ParseServiceMountCount(std::string_view resp) noexcept {
        auto parseAfter = [&](std::string_view token, bool allowWsBeforeColon, uint32_t& outVal) -> bool {
            size_t pos = 0;
            while ((pos = resp.find(token, pos)) != std::string_view::npos) {
                pos += token.size();
                if (allowWsBeforeColon) {
                    while (pos < resp.size() && (resp[pos] == ' ' || resp[pos] == '\t')) ++pos;
                    if (pos >= resp.size() || resp[pos] != ':') continue;
                    ++pos;
                }
                const char* p = resp.data() + pos;
                const char* end = resp.data() + resp.size();
                while (p < end && (*p == ' ' || *p == '\t')) ++p;
                if (p >= end || *p < '0' || *p > '9') continue;
                uint32_t val = 0;
                const auto res = std::from_chars(p, end, val);
                if (res.ec == std::errc{} && (res.ptr == end || IsJsonDelimiter(*res.ptr))) {
                    outVal = val;
                    return true;
                }
            }
            return false;
        };

        uint32_t count = 0;
        if (parseAfter("\"mountCount\"", true, count)) return count;
        if (parseAfter("Mounted Volumes:", false, count)) return count;
        if (parseAfter("Active Mounts:", false, count)) return count;
        return 0;
    }

    static void ParseMountsJson(const std::string& resp, FsFormat fmt, std::vector<VolumeInfo>& outMounts) {
        // Iterate leaf JSON objects `{ ... }` in O(N) with strict per-object boundary clamping
        const std::string_view sv(resp);
        size_t i = 0;
        while (i < sv.size() && outMounts.size() < MAX_PARSED_IPC_ENTRIES) {
            if (sv[i] != '{') {
                ++i;
                continue;
            }

            const size_t objStart = i;
            bool inString = false;
            bool hasNestedObject = false;
            size_t objEnd = std::string_view::npos;

            for (size_t j = objStart + 1; j < sv.size(); ++j) {
                const char c = sv[j];
                if (inString) {
                    if (c == '\\') {
                        ++j; // safely skip escaped char (loop checks j < sv.size())
                        continue;
                    }
                    if (c == '"') {
                        inString = false;
                    }
                } else {
                    if (c == '"') {
                        inString = true;
                    } else if (c == '{') {
                        hasNestedObject = true;
                        i = j;
                        break;
                    } else if (c == '}') {
                        objEnd = j;
                        break;
                    }
                }
            }

            if (hasNestedObject) {
                continue;
            }
            if (objEnd == std::string_view::npos) {
                break;
            }

            const std::string_view obj = sv.substr(objStart, objEnd - objStart + 1);
            std::string drive = ExtractJsonLeafStringField(obj, "drive");
            if (!drive.empty()) {
                std::string dev = ExtractJsonLeafStringField(obj, "device");
                std::string subvol = ExtractJsonLeafStringField(obj, "subvol");
                std::string label = ExtractJsonLeafStringField(obj, "label");
                uint64_t totalBytes = ExtractJsonLeafUint64Field(obj, "totalBytes");

                VolumeInfo vol;
                vol.format = fmt;
                vol.path = std::move(dev);
                vol.label = std::move(label);
                vol.mountedDriveLetter = std::move(drive);
                vol.activeSubvolume = std::move(subvol);
                vol.fileSystemName = FsFormatToString(fmt);
                vol.driveType = "Titan Virtual (" + std::string(FsFormatToString(fmt)) + ")";
                vol.totalBytes = totalBytes;
                vol.isMounted = true;
                vol.isPhysical = (vol.path.find("\\\\.\\") == 0);
                outMounts.push_back(std::move(vol));
            }

            i = objEnd + 1;
        }
    }

    static void ParseMountsResponse(const std::string& resp, FsFormat fmt, std::vector<VolumeInfo>& outMounts) {
        if (resp.empty()) return;

        // 1. JSON responses (TitanBtrfs, TitanExt, TitanXFS, TitanF2FS)
        size_t firstNonWs = resp.find_first_not_of(" \t\r\n");
        if (firstNonWs == std::string::npos) return;
        if (resp[firstNonWs] == '{' || resp[firstNonWs] == '[') {
            ParseMountsJson(resp, fmt, outMounts);
            return;
        }

        // 2. TitanZFS tabular `zfs list` response:
        //    NAME                  USED  AVAIL  REFER  MOUNTPOINT
        //    tank/data             256K  64.0M  256K   Z:
        if (fmt == FsFormat::ZFS) {
            std::istringstream iss(resp);
            std::string line;
            while (std::getline(iss, line) && outMounts.size() < MAX_PARSED_IPC_ENTRIES) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) continue;
                if (line.find("NAME") == 0 || line.find("no datasets") == 0) continue;
                std::istringstream ls(line);
                std::string name, used, avail, refer, mountpoint;
                if (!(ls >> name >> used >> avail >> refer >> mountpoint)) continue;
                if (name.find('@') != std::string::npos) continue; // Snapshot row
                if (mountpoint == "none" || mountpoint == "-" || mountpoint.empty()) continue;

                VolumeInfo vol;
                vol.format = FsFormat::ZFS;
                vol.path = name;
                vol.label = name;
                vol.mountedDriveLetter = mountpoint;
                vol.activeSubvolume = name;
                vol.fileSystemName = FsFormatToString(FsFormat::ZFS);
                vol.driveType = "Titan Virtual (ZFS)";
                vol.isMounted = true;
                vol.isPhysical = false;
                outMounts.push_back(std::move(vol));
            }
            return;
        }

        // 3. TitanReFS / TitanNTFS plain-text line format: "R: -> C:\path\vol.img"
        std::istringstream iss(resp);
        std::string line;
        while (std::getline(iss, line) && outMounts.size() < MAX_PARSED_IPC_ENTRIES) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t arrow = line.find("->");
            if (arrow == std::string::npos) continue;
            auto trimView = [](std::string_view sv) noexcept -> std::string_view {
                const size_t first = sv.find_first_not_of(" \t");
                if (first == std::string_view::npos) return {};
                const size_t last = sv.find_last_not_of(" \t");
                return sv.substr(first, last - first + 1);
            };
            const std::string_view driveSv = trimView(std::string_view(line).substr(0, arrow));
            const std::string_view devSv = trimView(std::string_view(line).substr(arrow + 2));
            if (driveSv.empty() || devSv.empty()) continue;

            VolumeInfo vol;
            vol.format = fmt;
            vol.path = std::string(devSv);
            vol.mountedDriveLetter = std::string(driveSv);
            vol.fileSystemName = FsFormatToString(fmt);
            vol.driveType = "Titan Virtual (" + std::string(FsFormatToString(fmt)) + ")";
            vol.isMounted = true;
            vol.isPhysical = (vol.path.find("\\\\.\\") == 0);
            outMounts.push_back(std::move(vol));
        }
    }

    static void ParseSubvolumesResponse(const std::string& resp, FsFormat fmt,
                                        std::vector<SubvolSnapshotEntry>& outEntries) {
        if (resp.empty()) return;

        if (fmt == FsFormat::ZFS) {
            std::istringstream iss(resp);
            std::string line;
            uint64_t syntheticId = 1;
            while (std::getline(iss, line) && outEntries.size() < MAX_PARSED_IPC_ENTRIES) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty() || line.find("NAME") == 0 || line.find("no datasets") == 0) continue;
                std::istringstream ls(line);
                std::string name, used, avail, refer, mountpoint;
                if (!(ls >> name >> used >> avail >> refer >> mountpoint)) continue;
                SubvolSnapshotEntry ent{};
                ent.format = FsFormat::ZFS;
                ent.id = syntheticId++;
                ent.name = name;
                ent.isSnapshot = (name.find('@') != std::string::npos);
                if (mountpoint != "none" && mountpoint != "-") {
                    ent.driveLetter = mountpoint;
                }
                outEntries.push_back(std::move(ent));
            }
            return;
        }

        // TitanBtrfs JSON: {"subvolumes":[{"drive":"B:","id":256,"name":"@home","isSnapshot":false}]}
        const std::string_view sv(resp);
        size_t i = 0;
        while (i < sv.size() && outEntries.size() < MAX_PARSED_IPC_ENTRIES) {
            if (sv[i] != '{') {
                ++i;
                continue;
            }
            const size_t objStart = i;
            bool inString = false;
            bool hasNested = false;
            size_t objEnd = std::string_view::npos;
            for (size_t j = objStart + 1; j < sv.size(); ++j) {
                const char c = sv[j];
                if (inString) {
                    if (c == '\\') {
                        ++j;
                        continue;
                    }
                    if (c == '"') inString = false;
                } else {
                    if (c == '"') inString = true;
                    else if (c == '{') { hasNested = true; i = j; break; }
                    else if (c == '}') { objEnd = j; break; }
                }
            }
            if (hasNested) continue;
            if (objEnd == std::string_view::npos) break;

            const std::string_view obj = sv.substr(objStart, objEnd - objStart + 1);
            std::string name = ExtractJsonLeafStringField(obj, "name");
            if (!name.empty()) {
                SubvolSnapshotEntry ent{};
                ent.format = fmt;
                ent.id = ExtractJsonLeafUint64Field(obj, "id");
                ent.driveLetter = ExtractJsonLeafStringField(obj, "drive");
                ent.name = std::move(name);
                ent.isSnapshot = ExtractJsonLeafBoolField(obj, "isSnapshot");
                outEntries.push_back(std::move(ent));
            }
            i = objEnd + 1;
        }
    }

    // ========================================================================
    // Low-Level Transport: Windows OVERLAPPED Named Pipe & POSIX Unix Socket
    // ========================================================================
    static bool SendPipeCommand(const std::wstring& pipeName, uint64_t magic, uint32_t cmd,
                                const std::string& request, std::string& response,
                                uint32_t timeoutMs = 2000, uint32_t* outStatusCode = nullptr) {
        response.clear();
        if (outStatusCode) *outStatusCode = 0;
        if (request.size() > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }
        if (timeoutMs == 0) timeoutMs = 1;
        if (timeoutMs > MAX_TIMEOUT_MS) timeoutMs = MAX_TIMEOUT_MS;

#ifdef _WIN32
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        auto remainingMs = [&deadline]() -> DWORD {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) return 0;
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            return static_cast<DWORD>(std::max<int64_t>(1, ms));
        };

        if (!WaitNamedPipeW(pipeName.c_str(), remainingMs())) {
            const DWORD err = GetLastError();
            if (err != ERROR_PIPE_BUSY) {
                return false;
            }
            const DWORD rem = remainingMs();
            if (rem == 0 || !WaitNamedPipeW(pipeName.c_str(), rem)) {
                return false;
            }
        }

        HANDLE hPipe = CreateFileW(
            pipeName.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
            nullptr
        );
        if (hPipe == INVALID_HANDLE_VALUE) {
            return false;
        }

        HANDLE hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!hEvent) {
            CloseHandle(hPipe);
            return false;
        }

        struct PipeGuards {
            HANDLE pipe;
            HANDLE evt;
            ~PipeGuards() {
                if (evt) CloseHandle(evt);
                if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
            }
        } guards{hPipe, hEvent};

        auto writeExactOverlapped = [&](const void* data, size_t len) -> bool {
            const auto* ptr = static_cast<const uint8_t*>(data);
            size_t totalWritten = 0;
            while (totalWritten < len) {
                const DWORD rem = remainingMs();
                if (rem == 0) return false;

                ResetEvent(hEvent);
                OVERLAPPED ov{};
                ov.hEvent = hEvent;
                DWORD chunkWritten = 0;
                const DWORD toWrite = static_cast<DWORD>(len - totalWritten);

                BOOL ok = WriteFile(hPipe, ptr + totalWritten, toWrite, &chunkWritten, &ov);
                if (!ok) {
                    const DWORD err = GetLastError();
                    if (err != ERROR_IO_PENDING) {
                        return false;
                    }
                    const DWORD waitRes = WaitForSingleObject(hEvent, rem);
                    if (waitRes != WAIT_OBJECT_0) {
                        CancelIoEx(hPipe, &ov);
                        DWORD dummy = 0;
                        GetOverlappedResult(hPipe, &ov, &dummy, TRUE);
                        return false;
                    }
                    if (!GetOverlappedResult(hPipe, &ov, &chunkWritten, FALSE)) {
                        return false;
                    }
                }
                if (chunkWritten == 0) return false;
                totalWritten += chunkWritten;
            }
            return true;
        };

        auto readExactOverlapped = [&](void* data, size_t len) -> bool {
            auto* ptr = static_cast<uint8_t*>(data);
            size_t totalRead = 0;
            while (totalRead < len) {
                const DWORD rem = remainingMs();
                if (rem == 0) return false;

                ResetEvent(hEvent);
                OVERLAPPED ov{};
                ov.hEvent = hEvent;
                DWORD chunkRead = 0;
                const DWORD toRead = static_cast<DWORD>(len - totalRead);

                BOOL ok = ReadFile(hPipe, ptr + totalRead, toRead, &chunkRead, &ov);
                if (!ok) {
                    const DWORD err = GetLastError();
                    if (err != ERROR_IO_PENDING) {
                        return false;
                    }
                    const DWORD waitRes = WaitForSingleObject(hEvent, rem);
                    if (waitRes != WAIT_OBJECT_0) {
                        CancelIoEx(hPipe, &ov);
                        DWORD dummy = 0;
                        GetOverlappedResult(hPipe, &ov, &dummy, TRUE);
                        return false;
                    }
                    if (!GetOverlappedResult(hPipe, &ov, &chunkRead, FALSE)) {
                        return false;
                    }
                }
                if (chunkRead == 0) return false;
                totalRead += chunkRead;
            }
            return true;
        };

        IpcRequestHeader reqHdr{magic, cmd, static_cast<uint32_t>(request.size())};
        if (!writeExactOverlapped(&reqHdr, sizeof(reqHdr))) {
            return false;
        }
        if (!request.empty() && !writeExactOverlapped(request.data(), request.size())) {
            return false;
        }

        IpcResponseHeader respHdr{};
        if (!readExactOverlapped(&respHdr, sizeof(respHdr))) {
            return false;
        }
        if (respHdr.magic != magic || respHdr.payloadLength > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }

        if (respHdr.payloadLength > 0) {
            response.resize(respHdr.payloadLength);
            if (!readExactOverlapped(response.data(), respHdr.payloadLength)) {
                response.clear();
                return false;
            }
        }

        if (outStatusCode) *outStatusCode = respHdr.statusCode;
        return true;
#else
        (void)pipeName; (void)magic; (void)cmd; (void)request; (void)response; (void)timeoutMs; (void)outStatusCode;
        return false;
#endif
    }

    static bool SendUnixCommand(const char* sockPath, uint64_t magic, uint32_t cmd,
                                const std::string& request, std::string& response,
                                uint32_t timeoutMs = 2000, uint32_t* outStatusCode = nullptr) {
        response.clear();
        if (outStatusCode) *outStatusCode = 0;
        if (!sockPath || sockPath[0] == '\0' || request.size() > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }
        if (timeoutMs == 0) timeoutMs = 1;
        if (timeoutMs > MAX_TIMEOUT_MS) timeoutMs = MAX_TIMEOUT_MS;

#ifndef _WIN32
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        auto remainingMs = [&deadline]() -> int {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) return 0;
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            return static_cast<int>(std::max<int64_t>(1, ms));
        };

        int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return false;

        struct FdGuard {
            int s;
            ~FdGuard() { if (s >= 0) ::close(s); }
        } guard{fd};

        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0) {
            (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }

        struct sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        const size_t pathLen = std::strlen(sockPath);
        if (pathLen >= sizeof(addr.sun_path)) {
            return false;
        }
        std::memcpy(addr.sun_path, sockPath, pathLen + 1);

        if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
            if (errno != EINPROGRESS && errno != EAGAIN) {
                return false;
            }
            struct pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLOUT;
            const int pr = ::poll(&pfd, 1, remainingMs());
            if (pr <= 0 || !(pfd.revents & POLLOUT)) {
                return false;
            }
            int soErr = 0;
            socklen_t soLen = sizeof(soErr);
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &soLen) < 0 || soErr != 0) {
                return false;
            }
        }

        auto writeExactTimed = [&](const void* data, size_t len) -> bool {
            const auto* ptr = static_cast<const uint8_t*>(data);
            size_t total = 0;
            while (total < len) {
                const int rem = remainingMs();
                if (rem <= 0) return false;
                struct pollfd pfd{};
                pfd.fd = fd;
                pfd.events = POLLOUT;
                const int pr = ::poll(&pfd, 1, rem);
                if (pr < 0) {
                    if (errno == EINTR) continue;
                    return false;
                }
                if (pr == 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
                    return false;
                }
#ifdef MSG_NOSIGNAL
                const ssize_t n = ::send(fd, ptr + total, len - total, MSG_NOSIGNAL);
#else
                const ssize_t n = ::write(fd, ptr + total, len - total);
#endif
                if (n < 0) {
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
                    return false;
                }
                if (n == 0) return false;
                total += static_cast<size_t>(n);
            }
            return true;
        };

        auto readExactTimed = [&](void* data, size_t len) -> bool {
            auto* ptr = static_cast<uint8_t*>(data);
            size_t total = 0;
            while (total < len) {
                const int rem = remainingMs();
                if (rem <= 0) return false;
                struct pollfd pfd{};
                pfd.fd = fd;
                pfd.events = POLLIN;
                const int pr = ::poll(&pfd, 1, rem);
                if (pr < 0) {
                    if (errno == EINTR) continue;
                    return false;
                }
                if (pr == 0) return false;
                const ssize_t n = ::read(fd, ptr + total, len - total);
                if (n < 0) {
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
                    return false;
                }
                if (n == 0) return false;
                total += static_cast<size_t>(n);
            }
            return true;
        };

        IpcRequestHeader reqHdr{magic, cmd, static_cast<uint32_t>(request.size())};
        if (!writeExactTimed(&reqHdr, sizeof(reqHdr))) {
            return false;
        }
        if (!request.empty() && !writeExactTimed(request.data(), request.size())) {
            return false;
        }

        IpcResponseHeader respHdr{};
        if (!readExactTimed(&respHdr, sizeof(respHdr))) {
            return false;
        }
        if (respHdr.magic != magic || respHdr.payloadLength > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }

        if (respHdr.payloadLength > 0) {
            response.resize(respHdr.payloadLength);
            if (!readExactTimed(response.data(), respHdr.payloadLength)) {
                response.clear();
                return false;
            }
        }

        if (outStatusCode) *outStatusCode = respHdr.statusCode;
        return true;
#else
        (void)sockPath; (void)magic; (void)cmd; (void)request; (void)response; (void)timeoutMs; (void)outStatusCode;
        return false;
#endif
    }

    static bool SendServiceCommand(const ServiceIpcSpec& spec, uint32_t cmd,
                                   const std::string& request, std::string& response,
                                   uint32_t timeoutMs = 2000, uint32_t* outStatusCode = nullptr) {
        if (cmd == CMD_UNSUPPORTED) {
            response.clear();
            return false;
        }
#ifdef _WIN32
        return SendPipeCommand(spec.pipeName, spec.magic, cmd, request, response, timeoutMs, outStatusCode);
#else
        return SendUnixCommand(spec.unixSocketPath, spec.magic, cmd, request, response, timeoutMs, outStatusCode);
#endif
    }

    // ========================================================================
    // High-Level Multi-Daemon Discovery & Operations
    // ========================================================================
    static void PollServices(std::vector<ServiceTelemetry>& outServices, uint32_t probeTimeoutMs = 120) {
        outServices.clear();
        const auto& specs = GetServiceSpecs();

#ifdef _WIN32
        SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
#endif

        for (const auto& s : specs) {
            ServiceTelemetry st;
            st.name = s.name;
            st.serviceId = s.serviceId;
            st.magic = s.magic;
            st.protocolVersion = s.protocolVersion;

#ifdef _WIN32
            {
                std::wstring wPipe(s.pipeName);
                st.pipeName = std::string(wPipe.begin(), wPipe.end());
            }
            if (scm) {
                std::wstring wId(s.serviceId, s.serviceId + std::strlen(s.serviceId));
                SC_HANDLE svc = OpenServiceW(scm, wId.c_str(), SERVICE_QUERY_STATUS);
                if (svc) {
                    st.isInstalled = true;
                    SERVICE_STATUS_PROCESS ssp{};
                    DWORD bytesNeeded = 0;
                    if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytesNeeded)) {
                        st.isRunning = (ssp.dwCurrentState == SERVICE_RUNNING);
                    }
                    CloseServiceHandle(svc);
                }
            }
#else
            st.pipeName = s.unixSocketPath;
#endif

            // Probe IPC endpoint using each daemon's verified ServiceStatus command (NEVER cmd 6 on TitanZFS!)
            std::string resp;
            uint32_t statusCode = 0;
            if (SendServiceCommand(s, s.cmdServiceStatus, "", resp, probeTimeoutMs, &statusCode)) {
                st.isRunning = true;
                st.mountCount = ParseServiceMountCount(resp);
                st.statusDetail = resp.size() > 160 ? resp.substr(0, 160) : resp;
            }
            outServices.push_back(std::move(st));
        }

#ifdef _WIN32
        if (scm) CloseServiceHandle(scm);
#endif
    }

    static void PollMountedVolumes(std::vector<VolumeInfo>& outMounts, uint32_t probeTimeoutMs = 250) {
        outMounts.clear();
        const auto& specs = GetServiceSpecs();

        for (const auto& s : specs) {
            std::string resp;
            if (SendServiceCommand(s, s.cmdListMounts, "", resp, probeTimeoutMs)) {
                ParseMountsResponse(resp, s.format, outMounts);
            }
        }
    }

    static void EnumerateAllSystemDrives(std::vector<VolumeInfo>& outVolumes) {
        outVolumes.clear();

        // 1. Collect all Titan-mounted volumes via IPC
        std::vector<VolumeInfo> titanMounts;
        PollMountedVolumes(titanMounts);

#ifdef _WIN32
        // 2. Query all Windows logical drive strings (A:\, C:\, D:\, etc.)
        wchar_t driveStrings[512]{0};
        DWORD len = GetLogicalDriveStringsW(511, driveStrings);
        if (len > 0) {
            const wchar_t* pDrive = driveStrings;
            while (*pDrive) {
                std::wstring rootPath = pDrive; // e.g. L"C:\\"
                std::string driveLetter;
                if (rootPath.size() >= 2) {
                    driveLetter = std::string(rootPath.begin(), rootPath.begin() + 2);
                }

                // Check if this drive letter is managed by a Titan service
                bool isTitan = false;
                for (const auto& tm : titanMounts) {
                    if (tm.mountedDriveLetter == driveLetter) {
                        VolumeInfo augmented = tm;
                        augmented.driveType = "Titan Virtual (" + std::string(FsFormatToString(tm.format)) + ")";
                        outVolumes.push_back(std::move(augmented));
                        isTitan = true;
                        break;
                    }
                }

                if (!isTitan) {
                    UINT driveType = GetDriveTypeW(rootPath.c_str());
                    if (driveType != DRIVE_NO_ROOT_DIR) {
                        wchar_t volName[MAX_PATH + 1]{0};
                        wchar_t fsName[MAX_PATH + 1]{0};
                        DWORD serialNum = 0, maxComponentLen = 0, flags = 0;

                        GetVolumeInformationW(
                            rootPath.c_str(),
                            volName, MAX_PATH,
                            &serialNum, &maxComponentLen, &flags,
                            fsName, MAX_PATH
                        );

                        ULARGE_INTEGER freeBytesAvail{}, totalBytes{}, totalFreeBytes{};
                        GetDiskFreeSpaceExW(rootPath.c_str(), &freeBytesAvail, &totalBytes, &totalFreeBytes);

                        VolumeInfo vol;
                        vol.mountedDriveLetter = driveLetter;
                        vol.path = std::string(rootPath.begin(), rootPath.end());
                        vol.isMounted = true;
                        vol.isPhysical = (driveType == DRIVE_FIXED || driveType == DRIVE_REMOVABLE);

                        std::wstring wVol(volName);
                        vol.label = std::string(wVol.begin(), wVol.end());
                        if (vol.label.empty()) {
                            vol.label = (driveType == DRIVE_FIXED) ? "Local Disk" : "Removable Drive";
                        }

                        std::wstring wFs(fsName);
                        vol.fileSystemName = std::string(wFs.begin(), wFs.end());
                        vol.format = ParseFsFormatString(vol.fileSystemName);

                        vol.totalBytes = totalBytes.QuadPart;
                        vol.usedBytes = (totalBytes.QuadPart >= totalFreeBytes.QuadPart)
                                            ? (totalBytes.QuadPart - totalFreeBytes.QuadPart) : 0;

                        switch (driveType) {
                            case DRIVE_FIXED:     vol.driveType = "Fixed SSD/HDD"; break;
                            case DRIVE_REMOVABLE: vol.driveType = "Removable USB / SD"; break;
                            case DRIVE_CDROM:     vol.driveType = "Optical / ISO"; break;
                            case DRIVE_REMOTE:    vol.driveType = "Network Share"; break;
                            case DRIVE_RAMDISK:   vol.driveType = "RAM Disk"; break;
                            default:              vol.driveType = "System Volume"; break;
                        }

                        outVolumes.push_back(std::move(vol));
                    }
                }

                pDrive += rootPath.length() + 1;
            }
        }

        // Add any remaining Titan mounts not covered in logical strings
        for (const auto& tm : titanMounts) {
            bool found = false;
            for (const auto& v : outVolumes) {
                if (v.mountedDriveLetter == tm.mountedDriveLetter) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                VolumeInfo v = tm;
                v.driveType = "Titan Virtual (" + std::string(FsFormatToString(tm.format)) + ")";
                outVolumes.push_back(std::move(v));
            }
        }

        // 3. Probe physical drives \\.\PhysicalDrive0 .. 7 for unmounted raw filesystems
        for (int i = 0; i < 8; ++i) {
            std::string physPath = "\\\\.\\PhysicalDrive" + std::to_string(i);
            std::wstring wPhysPath(physPath.begin(), physPath.end());

            HANDLE hDisk = CreateFileW(
                wPhysPath.c_str(),
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                0,
                nullptr
            );

            if (hDisk != INVALID_HANDLE_VALUE) {
                std::vector<uint8_t> buffer(262144, 0); // 256 KiB for ZFS Uberblock detection
                DWORD readBytes = 0;
                if (ReadFile(hDisk, buffer.data(), static_cast<DWORD>(buffer.size()), &readBytes, nullptr) && readBytes >= 512) {
                    std::string label;
                    buffer.resize(readBytes);
                    FsFormat detected = DiskFormatDetector::DetectFormatFromBuffer(buffer, &label);
                    if (detected != FsFormat::Unknown) {
                        bool exists = false;
                        for (const auto& v : outVolumes) {
                            if (v.path == physPath) {
                                exists = true;
                                break;
                            }
                        }
                        if (!exists) {
                            VolumeInfo pVol;
                            pVol.path = physPath;
                            pVol.format = detected;
                            pVol.label = label.empty() ? ("Drive " + std::to_string(i)) : label;
                            pVol.fileSystemName = FsFormatToString(detected);
                            pVol.driveType = "Physical Disk (Raw/Unmounted)";
                            pVol.isPhysical = true;
                            pVol.isMounted = false;

                            DISK_GEOMETRY_EX geom{};
                            DWORD bytesReturned = 0;
                            if (DeviceIoControl(hDisk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &geom, sizeof(geom), &bytesReturned, nullptr)) {
                                pVol.totalBytes = static_cast<uint64_t>(geom.DiskSize.QuadPart);
                            }
                            outVolumes.push_back(std::move(pVol));
                        }
                    }
                }
                CloseHandle(hDisk);
            }
        }
#else
        for (const auto& tm : titanMounts) {
            outVolumes.push_back(tm);
        }
#endif
    }

    static bool MountVolume(FsFormat fmt, const std::string& dev, const std::string& drive,
                            const std::string& extra, std::string& err) {
        const ServiceIpcSpec* spec = FindServiceSpec(fmt);
        if (!spec) {
            err = "Unsupported filesystem format.";
            return false;
        }

        const std::string effectiveExtra = spec->supportsExtraMountArg ? extra : std::string{};
        const std::string req = BuildMountPayload(*spec, dev, drive, effectiveExtra);
        std::string resp;
        uint32_t statusCode = 0;
        if (!SendServiceCommand(*spec, spec->cmdMount, req, resp, 5000, &statusCode)) {
            err = "Failed to communicate with " + std::string(spec->name) + " background daemon. Is the service running?";
            return false;
        }

        if (statusCode == 0 && (IsMountSuccessResponse(resp) || resp.empty())) {
            return true;
        }

        err = resp.empty() ? ("Service rejected mount request (status=" + std::to_string(statusCode) + ").") : resp;
        return false;
    }

    static bool UnmountVolume(FsFormat fmt, const std::string& driveOrDataset, std::string& err) {
        const ServiceIpcSpec* spec = FindServiceSpec(fmt);
        if (!spec) {
            err = "Unsupported filesystem format.";
            return false;
        }

        const std::string req = BuildUnmountPayload(*spec, driveOrDataset);
        std::string resp;
        uint32_t statusCode = 0;
        if (!SendServiceCommand(*spec, spec->cmdUnmount, req, resp, 5000, &statusCode)) {
            err = "Failed to communicate with " + std::string(spec->name) + " daemon.";
            return false;
        }

        if (statusCode == 0 && (IsUnmountSuccessResponse(resp) || resp.empty())) {
            return true;
        }

        err = resp.empty() ? ("Service rejected unmount request (status=" + std::to_string(statusCode) + ").") : resp;
        return false;
    }

    static bool RunScrub(FsFormat fmt, const std::string& target, std::string& outReport, std::string& err) {
        outReport.clear();
        const ServiceIpcSpec* spec = FindServiceSpec(fmt);
        if (!spec) {
            err = "Unsupported filesystem format for scrub.";
            return false;
        }
        if (spec->cmdScrub == CMD_UNSUPPORTED) {
            err = std::string(spec->name) + " daemon does not expose an on-demand IPC scrub command.";
            return false;
        }

        uint32_t statusCode = 0;
        if (!SendServiceCommand(*spec, spec->cmdScrub, target, outReport, 10000, &statusCode)) {
            err = std::string(spec->name) + " daemon is not reachable.";
            return false;
        }
        if (statusCode != 0) {
            err = outReport.empty() ? ("Scrub failed with status " + std::to_string(statusCode)) : outReport;
            return false;
        }
        return true;
    }

    static void RunScrubAll(std::vector<std::pair<std::string, std::string>>& outReports) {
        outReports.clear();
        for (const auto& spec : GetServiceSpecs()) {
            if (spec.cmdScrub == CMD_UNSUPPORTED) {
                continue;
            }
            std::string report;
            uint32_t statusCode = 0;
            if (SendServiceCommand(spec, spec.cmdScrub, "", report, 5000, &statusCode)) {
                if (statusCode == 0) {
                    outReports.emplace_back(spec.name, report.empty() ? "Scrub completed cleanly." : report);
                } else {
                    outReports.emplace_back(spec.name, "Error (" + std::to_string(statusCode) + "): " + report);
                }
            }
        }
    }

    static void ListSubvolumes(std::vector<SubvolSnapshotEntry>& outEntries, uint32_t timeoutMs = 250) {
        outEntries.clear();
        for (const auto& spec : GetServiceSpecs()) {
            if (spec.cmdListSubvols == CMD_UNSUPPORTED) {
                continue;
            }
            std::string resp;
            if (SendServiceCommand(spec, spec.cmdListSubvols, "", resp, timeoutMs)) {
                ParseSubvolumesResponse(resp, spec.format, outEntries);
            }
        }
    }

    static bool CreateSnapshot(FsFormat fmt, const std::string& targetDatasetOrSubvol,
                               const std::string& snapName, std::string& outMsg, std::string& err) {
        outMsg.clear();
        const ServiceIpcSpec* spec = FindServiceSpec(fmt);
        if (!spec || spec->cmdSnapshot == CMD_UNSUPPORTED) {
            err = "Snapshots via IPC are supported on TitanZFS and TitanBtrfs daemons.";
            return false;
        }
        if (targetDatasetOrSubvol.empty() || snapName.empty()) {
            err = "Dataset/subvolume and snapshot name are required.";
            return false;
        }

        std::string payload;
        if (fmt == FsFormat::ZFS) {
            // TitanZFS IpcCmdZfsSnapshot expects "dataset@snapName"
            payload = targetDatasetOrSubvol + "@" + snapName;
        } else {
            // TitanBtrfs IpcCmdSubvolumeSnapshot expects "<source> <dest>"
            payload = targetDatasetOrSubvol + " " + snapName;
        }

        uint32_t statusCode = 0;
        if (!SendServiceCommand(*spec, spec->cmdSnapshot, payload, outMsg, 5000, &statusCode)) {
            err = "Failed to communicate with " + std::string(spec->name) + " daemon.";
            return false;
        }
        if (statusCode != 0) {
            err = outMsg.empty() ? ("Snapshot creation rejected (status=" + std::to_string(statusCode) + ").") : outMsg;
            return false;
        }
        return true;
    }
};

} // namespace titanhub
