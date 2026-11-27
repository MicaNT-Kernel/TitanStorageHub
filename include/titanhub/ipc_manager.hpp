#pragma once

#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include <array>
#include <charconv>
#include <string>
#include <string_view>
#include <vector>
#include <sstream>
#include <iostream>
#include <memory>
#include <cstring>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsvc.h>
#include <winioctl.h>
#endif

namespace titanhub {

class MultiEngineIpcManager {
public:
    static constexpr uint32_t MAX_IPC_PAYLOAD_BYTES = 4U * 1024U * 1024U; // 4 MiB cap

    struct ServiceIpcSpec {
        FsFormat       format;
        const char*    name;
        const char*    serviceId;
        const wchar_t* pipeName;
        uint64_t       magic;
        uint32_t       cmdServiceStatus;
        uint32_t       cmdListMounts;
        uint32_t       cmdMount;
        uint32_t       cmdUnmount;
        char           argDelimiter; // '|' for TitanReFS/TitanNTFS, ' ' for others
    };

    static const std::array<ServiceIpcSpec, 7>& GetServiceSpecs() noexcept {
        static constexpr std::array<ServiceIpcSpec, 7> kSpecs{{
            // TitanZFS: magic "ZFSIPC01" (0x5A46534950433031ULL)
            // Command IDs: ServiceStatus=13, ListMounts=7, Mount=11, Unmount=12
            // (NEVER send cmd 6 to TitanZFS — 6 is IpcCmdZpoolDestroy!)
            {FsFormat::ZFS,   "TitanZFS",   "TitanZFS",   L"\\\\.\\pipe\\titanzfs_ipc",   0x5A46534950433031ULL, 13, 7, 11, 12, ' '},
            {FsFormat::ReFS,  "TitanReFS",  "TitanReFS",  L"\\\\.\\pipe\\titanrefs_ipc",  0x5245465349504331ULL,  6, 7,  2,  3, '|'},
            {FsFormat::NTFS,  "TitanNTFS",  "TitanNTFS",  L"\\\\.\\pipe\\titanntfs_ipc",  0x4E54465349504331ULL,  6, 7,  2,  3, '|'},
            {FsFormat::Btrfs, "TitanBtrfs", "TitanBtrfs", L"\\\\.\\pipe\\titanbtrfs_ipc", 0x4254524653495031ULL,  6, 7,  2,  3, ' '},
            {FsFormat::Ext4,  "TitanExt",   "TitanExt",   L"\\\\.\\pipe\\titanext_ipc",   0x4558543449504331ULL,  6, 7,  2,  3, ' '},
            {FsFormat::XFS,   "TitanXFS",   "TitanXFS",   L"\\\\.\\pipe\\titanxfs_ipc",   0x58465349504331ULL,    6, 7,  2,  3, ' '},
            {FsFormat::F2FS,  "TitanF2FS",  "TitanF2FS",  L"\\\\.\\pipe\\titanf2fs_ipc",  0x4632465349504331ULL,  6, 7,  2,  3, ' '}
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

    static bool IsMountSuccessResponse(std::string_view resp) noexcept {
        return resp.find("\"status\":\"mounted\"") != std::string_view::npos ||
               resp.find("\"status\": \"mounted\"") != std::string_view::npos ||
               resp.find("\"status\":\"ok\"") != std::string_view::npos ||
               resp.find("\"status\": \"ok\"") != std::string_view::npos ||
               IsPlainTextOkResponse(resp);
    }

    static bool IsUnmountSuccessResponse(std::string_view resp) noexcept {
        return resp.find("\"status\":\"unmounted\"") != std::string_view::npos ||
               resp.find("\"status\": \"unmounted\"") != std::string_view::npos ||
               resp.find("\"status\":\"ok\"") != std::string_view::npos ||
               resp.find("\"status\": \"ok\"") != std::string_view::npos ||
               IsPlainTextOkResponse(resp);
    }

    static void ParseMountsJson(const std::string& resp, FsFormat fmt, std::vector<VolumeInfo>& outMounts) {
        auto extractStringField = [](std::string_view obj, std::string_view key) -> std::string {
            std::string pattern;
            pattern.reserve(key.size() + 2);
            pattern.push_back('"');
            pattern.append(key);
            pattern.push_back('"');

            size_t pos = 0;
            while ((pos = obj.find(pattern, pos)) != std::string_view::npos) {
                pos += pattern.size();
                while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t')) ++pos;
                if (pos >= obj.size() || obj[pos] != ':') continue;
                ++pos;
                while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t')) ++pos;
                if (pos >= obj.size() || obj[pos] != '"') return {};
                const size_t valStart = pos + 1;
                size_t valEnd = valStart;
                while (valEnd < obj.size()) {
                    if (obj[valEnd] == '"') {
                        size_t bsCount = 0;
                        size_t k = valEnd;
                        while (k > valStart && obj[k - 1] == '\\') {
                            ++bsCount;
                            --k;
                        }
                        if ((bsCount % 2) == 0) {
                            return std::string(obj.substr(valStart, valEnd - valStart));
                        }
                    }
                    ++valEnd;
                }
                return {};
            }
            return {};
        };

        auto extractUint64Field = [](std::string_view obj, std::string_view key) -> uint64_t {
            std::string pattern;
            pattern.reserve(key.size() + 2);
            pattern.push_back('"');
            pattern.append(key);
            pattern.push_back('"');

            size_t pos = 0;
            while ((pos = obj.find(pattern, pos)) != std::string_view::npos) {
                pos += pattern.size();
                while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t')) ++pos;
                if (pos >= obj.size() || obj[pos] != ':') continue;
                ++pos;
                while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t')) ++pos;
                if (pos >= obj.size()) return 0;
                uint64_t val = 0;
                const auto res = std::from_chars(obj.data() + pos, obj.data() + obj.size(), val);
                return (res.ec == std::errc{}) ? val : 0;
            }
            return 0;
        };

        // Iterate leaf JSON objects `{ ... }` with strict per-object boundary clamping
        const std::string_view sv(resp);
        size_t i = 0;
        while (i < sv.size()) {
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
                if (c == '"') {
                    size_t bsCount = 0;
                    size_t k = j;
                    while (k > objStart && sv[k - 1] == '\\') {
                        ++bsCount;
                        --k;
                    }
                    if ((bsCount % 2) == 0) {
                        inString = !inString;
                    }
                } else if (!inString) {
                    if (c == '{') {
                        // Outer wrapper object (e.g. {"mounts":[{...}]}); advance to inner object
                        hasNestedObject = true;
                        i = j;
                        break;
                    }
                    if (c == '}') {
                        objEnd = j;
                        break;
                    }
                }
            }

            if (hasNestedObject) {
                continue;
            }
            if (objEnd == std::string_view::npos) {
                // Truncated/unterminated object: stop safely
                break;
            }

            const std::string_view obj = sv.substr(objStart, objEnd - objStart + 1);
            std::string drive = extractStringField(obj, "drive");
            if (!drive.empty()) {
                std::string dev = extractStringField(obj, "device");
                std::string subvol = extractStringField(obj, "subvol");
                uint64_t totalBytes = extractUint64Field(obj, "totalBytes");

                VolumeInfo vol;
                vol.format = fmt;
                vol.path = std::move(dev);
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

    static bool SendPipeCommand(const std::wstring& pipeName, uint64_t magic, uint32_t cmd,
                                const std::string& request, std::string& response, uint32_t timeoutMs = 2000) {
        response.clear();
        if (request.size() > MAX_IPC_PAYLOAD_BYTES) {
            return false;
        }

#ifdef _WIN32
        if (!WaitNamedPipeW(pipeName.c_str(), timeoutMs)) {
            return false;
        }

        HANDLE hPipe = CreateFileW(
            pipeName.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr
        );
        if (hPipe == INVALID_HANDLE_VALUE) return false;

        auto writeExact = [hPipe](const void* data, size_t len) -> bool {
            const auto* ptr = static_cast<const uint8_t*>(data);
            size_t totalWritten = 0;
            while (totalWritten < len) {
                DWORD chunkWritten = 0;
                const DWORD toWrite = static_cast<DWORD>(len - totalWritten);
                if (!WriteFile(hPipe, ptr + totalWritten, toWrite, &chunkWritten, nullptr) || chunkWritten == 0) {
                    return false;
                }
                totalWritten += chunkWritten;
            }
            return true;
        };

        auto readExact = [hPipe](void* data, size_t len) -> bool {
            auto* ptr = static_cast<uint8_t*>(data);
            size_t totalRead = 0;
            while (totalRead < len) {
                DWORD chunkRead = 0;
                const DWORD toRead = static_cast<DWORD>(len - totalRead);
                if (!ReadFile(hPipe, ptr + totalRead, toRead, &chunkRead, nullptr) || chunkRead == 0) {
                    return false;
                }
                totalRead += chunkRead;
            }
            return true;
        };

#pragma pack(push, 1)
        struct ReqHeader {
            uint64_t magic;
            uint32_t cmd;
            uint32_t payloadLen;
        };
        struct RespHdr {
            uint64_t magic;
            uint32_t status;
            uint32_t payloadLen;
        };
#pragma pack(pop)

        ReqHeader reqHdr{magic, cmd, static_cast<uint32_t>(request.size())};
        if (!writeExact(&reqHdr, sizeof(reqHdr))) {
            CloseHandle(hPipe);
            return false;
        }

        if (!request.empty() && !writeExact(request.data(), request.size())) {
            CloseHandle(hPipe);
            return false;
        }

        RespHdr respHdr{};
        if (!readExact(&respHdr, sizeof(respHdr))) {
            CloseHandle(hPipe);
            return false;
        }

        if (respHdr.magic != magic || respHdr.payloadLen > MAX_IPC_PAYLOAD_BYTES) {
            CloseHandle(hPipe);
            return false;
        }

        if (respHdr.payloadLen > 0) {
            response.resize(respHdr.payloadLen);
            if (!readExact(response.data(), respHdr.payloadLen)) {
                response.clear();
                CloseHandle(hPipe);
                return false;
            }
        }

        CloseHandle(hPipe);
        return true;
#else
        (void)pipeName; (void)magic; (void)cmd; (void)request; (void)response; (void)timeoutMs;
        return false;
#endif
    }

    static void PollServices(std::vector<ServiceTelemetry>& outServices) {
        outServices.clear();
        const auto& specs = GetServiceSpecs();

#ifdef _WIN32
        SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
#endif

        for (const auto& s : specs) {
            ServiceTelemetry st;
            st.name = s.name;
            st.serviceId = s.serviceId;
            std::wstring wPipe(s.pipeName);
            st.pipeName = std::string(wPipe.begin(), wPipe.end());

#ifdef _WIN32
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

            // Probe pipe for live responsiveness using each service's verified ServiceStatus command
            std::string resp;
            if (SendPipeCommand(s.pipeName, s.magic, s.cmdServiceStatus, "", resp, 100)) {
                st.isRunning = true;
                const size_t pos = resp.find("\"mountCount\":");
                if (pos != std::string::npos && pos + 13 < resp.size()) {
                    const char* p = resp.data() + pos + 13;
                    const char* end = resp.data() + resp.size();
                    while (p < end && (*p == ' ' || *p == '\t')) ++p;
                    uint32_t mc = 0;
                    if (std::from_chars(p, end, mc).ec == std::errc{}) {
                        st.mountCount = mc;
                    }
                }
            }
#endif
            outServices.push_back(std::move(st));
        }

#ifdef _WIN32
        if (scm) CloseServiceHandle(scm);
#endif
    }

    static void PollMountedVolumes(std::vector<VolumeInfo>& outMounts) {
        outMounts.clear();
        const auto& specs = GetServiceSpecs();

        for (const auto& s : specs) {
            std::string resp;
            if (SendPipeCommand(s.pipeName, s.magic, s.cmdListMounts, "", resp, 250)) {
                ParseMountsJson(resp, s.format, outMounts);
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

        const std::string req = BuildMountPayload(*spec, dev, drive, extra);
        std::string resp;
        if (!SendPipeCommand(spec->pipeName, spec->magic, spec->cmdMount, req, resp, 5000)) {
            err = "Failed to communicate with service background daemon. Is the service running?";
            return false;
        }

        if (IsMountSuccessResponse(resp)) {
            return true;
        }

        err = resp.empty() ? "Service rejected mount request." : resp;
        return false;
    }

    static bool UnmountVolume(FsFormat fmt, const std::string& drive, std::string& err) {
        const ServiceIpcSpec* spec = FindServiceSpec(fmt);
        if (!spec) {
            err = "Unsupported filesystem format.";
            return false;
        }

        const std::string req = BuildUnmountPayload(*spec, drive);
        std::string resp;
        if (!SendPipeCommand(spec->pipeName, spec->magic, spec->cmdUnmount, req, resp, 5000)) {
            err = "Failed to communicate with service daemon.";
            return false;
        }

        if (IsUnmountSuccessResponse(resp)) {
            return true;
        }

        err = resp.empty() ? "Service rejected unmount request." : resp;
        return false;
    }
};

} // namespace titanhub
