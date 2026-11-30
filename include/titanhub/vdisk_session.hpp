#pragma once

#include "titanhub/types.hpp"
#include "titanhub/virtual_disk.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace titanhub {

struct VirtualDiskSessionSummary {
    uint64_t                           sessionId{0};
    std::filesystem::path              imagePath;
    vhd::VirtualDiskFormat             containerFormat{vhd::VirtualDiskFormat::Unknown};
    uint64_t                           virtualSizeBytes{0};
    uint32_t                           sectorSize{512};
    vhd::PartitionTableInfo            partitionTable;
    std::vector<VolumeInfo>            volumes;
};

// ============================================================================
// Thread-Safe Persistent Virtual Disk Session Manager
// Keeps opened IVirtualDisk instances alive across GUI/CLI lifetime until
// explicitly detached or shut down.
// ============================================================================
class VirtualDiskSessionManager {
public:
    VirtualDiskSessionManager() = default;
    ~VirtualDiskSessionManager() {
        DetachAll();
    }

    VirtualDiskSessionManager(const VirtualDiskSessionManager&) = delete;
    VirtualDiskSessionManager& operator=(const VirtualDiskSessionManager&) = delete;

    bool AttachDisk(const std::filesystem::path& imagePath,
                    const std::vector<std::string>& occupiedDrives,
                    VirtualDiskSessionSummary& outSummary,
                    std::string& outError) {
        outSummary = VirtualDiskSessionSummary{};
        outError.clear();

        auto diskUnique = vhd::OpenVirtualDisk(imagePath, &outError);
        if (!diskUnique) {
            return false;
        }

        // Convert to shared_ptr so open handle stays alive inside our session store
        std::shared_ptr<vhd::IVirtualDisk> disk(std::move(diskUnique));
        vhd::PartitionTableInfo ptInfo = disk->InspectPartitionTable();

        // If disk has no partition table, probe offset 0 directly as a raw filesystem image
        FsFormat rawFs = FsFormat::Unknown;
        std::string rawLabel;
        if (ptInfo.partitions.empty()) {
            const size_t probeLen = static_cast<size_t>(std::min<uint64_t>(262144ULL, disk->GetVirtualSize()));
            if (probeLen >= 512) {
                std::vector<uint8_t> buf(probeLen, 0);
                if (disk->ReadBytes(0, probeLen, buf.data())) {
                    rawFs = DiskFormatDetector::DetectFormatFromBuffer(buf, &rawLabel);
                }
            }
        }

        std::lock_guard<std::mutex> lock(mutex_);

        std::set<std::string> usedDrives(occupiedDrives.begin(), occupiedDrives.end());
        for (const auto& s : sessions_) {
            for (const auto& v : s.volumes) {
                if (!v.mountedDriveLetter.empty()) {
                    usedDrives.insert(v.mountedDriveLetter);
                }
            }
        }

        auto allocateDriveLetter = [&usedDrives]() -> std::string {
            // Prefer V..Z first, then U..D
            static constexpr char kOrder[] = {
                'V', 'W', 'X', 'Y', 'Z', 'U', 'T', 'S', 'R', 'Q', 'P',
                'O', 'N', 'M', 'L', 'K', 'J', 'I', 'H', 'G', 'F', 'E', 'D'
            };
            for (char c : kOrder) {
                std::string cand(1, c);
                cand.push_back(':');
                if (usedDrives.find(cand) == usedDrives.end()) {
                    usedDrives.insert(cand);
                    return cand;
                }
            }
            return "V:";
        };

        const uint64_t sid = nextSessionId_++;
        const std::string fmtStr = vhd::VirtualDiskFormatToString(disk->GetFormat());
        const std::string stem = imagePath.stem().string();

        SessionEntry entry{};
        entry.sessionId = sid;
        entry.imagePath = imagePath;
        entry.containerFormat = disk->GetFormat();
        entry.disk = disk;
        entry.partitionTable = ptInfo;

        if (ptInfo.partitions.empty()) {
            VolumeInfo vi{};
            vi.format = rawFs;
            vi.label = rawLabel.empty() ? stem : rawLabel;
            vi.path = imagePath.string();
            vi.fileSystemName = FsFormatToString(rawFs);
            vi.driveType = "Virtual Disk (" + fmtStr + ")";
            vi.totalBytes = disk->GetVirtualSize();
            vi.usedBytes = 0;
            vi.sectorSize = disk->GetSectorSize();
            vi.mountedDriveLetter = allocateDriveLetter();
            vi.activeSubvolume = "@vdisk" + std::to_string(sid) + ":raw";
            vi.virtualSessionId = sid;
            vi.isMounted = true;
            vi.isPhysical = false;
            entry.volumes.push_back(std::move(vi));
        } else {
            for (const auto& part : ptInfo.partitions) {
                VolumeInfo vi{};
                vi.format = part.detectedFs;
                if (!part.fsLabel.empty()) {
                    vi.label = part.fsLabel;
                } else if (!part.partName.empty()) {
                    vi.label = part.partName;
                } else {
                    vi.label = stem + "_p" + std::to_string(part.index);
                }
                vi.path = imagePath.string();
                vi.fileSystemName = FsFormatToString(part.detectedFs);
                vi.driveType = "Virtual Disk (" + fmtStr + ")";
                vi.totalBytes = part.lengthBytes;
                vi.usedBytes = 0;
                vi.sectorSize = disk->GetSectorSize();
                vi.mountedDriveLetter = allocateDriveLetter();
                vi.activeSubvolume = "@vdisk" + std::to_string(sid) + ":p" + std::to_string(part.index);
                vi.virtualSessionId = sid;
                vi.isMounted = true;
                vi.isPhysical = false;
                entry.volumes.push_back(std::move(vi));
            }
        }

        outSummary.sessionId = sid;
        outSummary.imagePath = imagePath;
        outSummary.containerFormat = entry.containerFormat;
        outSummary.virtualSizeBytes = disk->GetVirtualSize();
        outSummary.sectorSize = disk->GetSectorSize();
        outSummary.partitionTable = entry.partitionTable;
        outSummary.volumes = entry.volumes;

        sessions_.push_back(std::move(entry));
        return true;
    }

    bool DetachVolume(uint64_t sessionId, const std::string& driveLetter, const std::string& activeSubvol) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
            if (sessionId != 0 && it->sessionId != sessionId) {
                continue;
            }
            auto vit = std::find_if(it->volumes.begin(), it->volumes.end(), [&](const VolumeInfo& v) {
                return v.mountedDriveLetter == driveLetter &&
                       (activeSubvol.empty() || v.activeSubvolume == activeSubvol);
            });
            if (vit != it->volumes.end()) {
                it->volumes.erase(vit);
                if (it->volumes.empty()) {
                    if (it->disk) {
                        it->disk->Close();
                    }
                    sessions_.erase(it);
                }
                return true;
            }
        }
        return false;
    }

    bool DetachSession(uint64_t sessionId) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = std::find_if(sessions_.begin(), sessions_.end(), [&](const SessionEntry& s) {
            return s.sessionId == sessionId;
        });
        if (it == sessions_.end()) {
            return false;
        }
        if (it->disk) {
            it->disk->Close();
        }
        sessions_.erase(it);
        return true;
    }

    void DetachAll() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& s : sessions_) {
            if (s.disk) {
                s.disk->Close();
            }
        }
        sessions_.clear();
    }

    std::vector<VolumeInfo> GetMountedVolumes() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<VolumeInfo> out;
        for (const auto& s : sessions_) {
            for (const auto& v : s.volumes) {
                out.push_back(v);
            }
        }
        return out;
    }

    bool ReadSessionBytes(uint64_t sessionId, uint64_t byteOffset, size_t length, void* outBuffer) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& s : sessions_) {
            if (s.sessionId == sessionId && s.disk) {
                return s.disk->ReadBytes(byteOffset, length, outBuffer);
            }
        }
        return false;
    }

    std::vector<std::pair<std::string, vhd::DiskIntegrityReport>> VerifyAllSessions() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::pair<std::string, vhd::DiskIntegrityReport>> reports;
        for (auto& s : sessions_) {
            if (s.disk) {
                vhd::DiskIntegrityReport rep{};
                s.disk->VerifyIntegrity(rep);
                reports.emplace_back(s.imagePath.filename().string(), std::move(rep));
            }
        }
        return reports;
    }

    size_t SessionCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return sessions_.size();
    }

private:
    struct SessionEntry {
        uint64_t                           sessionId{0};
        std::filesystem::path              imagePath;
        vhd::VirtualDiskFormat             containerFormat{vhd::VirtualDiskFormat::Unknown};
        std::shared_ptr<vhd::IVirtualDisk> disk;
        vhd::PartitionTableInfo            partitionTable;
        std::vector<VolumeInfo>            volumes;
    };

    mutable std::mutex        mutex_;
    uint64_t                  nextSessionId_{1};
    std::vector<SessionEntry> sessions_;
};

} // namespace titanhub
