#pragma once

#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include "titanhub/vhd_types.hpp"
#include "titanhub/vm_disk_types.hpp"

#include <array>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <fstream>
#include <filesystem>
#include <cstring>
#include <algorithm>
#include <iostream>

namespace titanhub::vhd {

enum class VirtualDiskFormat : uint32_t {
    Unknown     = 0,
    VhdFixed    = 1,
    VhdDynamic  = 2,
    VhdxDynamic = 3,
    VhdxFixed   = 4,
    VdiDynamic  = 5,
    VdiFixed    = 6,
    VmdkSparse  = 7,
    VmdkFlat    = 8,
    Qcow2       = 9,
    RawImage    = 10
};

inline const char* VirtualDiskFormatToString(VirtualDiskFormat fmt) noexcept {
    switch (fmt) {
        case VirtualDiskFormat::VhdFixed:    return "VHD (Fixed)";
        case VirtualDiskFormat::VhdDynamic:  return "VHD (Dynamic Sparse)";
        case VirtualDiskFormat::VhdxDynamic: return "VHDX (Dynamic Sparse)";
        case VirtualDiskFormat::VhdxFixed:   return "VHDX (Fixed)";
        case VirtualDiskFormat::VdiDynamic:  return "VirtualBox VDI (Dynamic Sparse)";
        case VirtualDiskFormat::VdiFixed:    return "VirtualBox VDI (Fixed)";
        case VirtualDiskFormat::VmdkSparse:  return "VMware VMDK (Sparse)";
        case VirtualDiskFormat::VmdkFlat:    return "VMware VMDK (Flat)";
        case VirtualDiskFormat::Qcow2:       return "QEMU QCOW2 (Dynamic CoW)";
        case VirtualDiskFormat::RawImage:    return "Raw Disk Image";
        default:                             return "Unknown Virtual Disk";
    }
}

struct VirtualPartition {
    uint32_t                index{0};
    uint64_t                startSector{0};
    uint64_t                sectorCount{0};
    uint64_t                startOffsetBytes{0};
    uint64_t                lengthBytes{0};
    uint8_t                 mbrType{0};
    bool                    isGpt{false};
    std::array<uint8_t, 16> typeGuid{};
    std::array<uint8_t, 16> uniqueGuid{};
    std::string             partName;
    FsFormat                detectedFs{FsFormat::Unknown};
    std::string             fsLabel;
};

struct PartitionTableInfo {
    bool                          hasMbrSignature{false};
    bool                          hasProtectiveMbr{false};
    bool                          isGpt{false};
    bool                          gptHeaderValid{false};
    uint32_t                      gptRevision{0};
    uint32_t                      gptHeaderSize{0};
    uint32_t                      gptHeaderCrc32Stored{0};
    uint32_t                      gptHeaderCrc32Computed{0};
    bool                          gptHeaderCrc32Valid{false};
    uint64_t                      gptCurrentLba{0};
    uint64_t                      gptBackupLba{0};
    uint64_t                      gptFirstUsableLba{0};
    uint64_t                      gptLastUsableLba{0};
    std::array<uint8_t, 16>       gptDiskGuid{};
    uint64_t                      gptPartitionEntryLba{0};
    uint32_t                      gptNumEntries{0};
    uint32_t                      gptEntrySize{0};
    uint32_t                      gptEntriesCrc32Stored{0};
    uint32_t                      gptEntriesCrc32Computed{0};
    bool                          gptEntriesCrc32Valid{false};
    bool                          gptBackupHeaderPresent{false};
    bool                          gptBackupHeaderCrc32Valid{false};
    std::vector<VirtualPartition> partitions;
};

struct DiskIntegrityReport {
    bool                     containerHeaderValid{false};
    bool                     containerChecksumChecked{false};
    bool                     containerChecksumValid{true};
    bool                     boundaryReadsValid{false};
    bool                     eofRecoveryValid{false};
    bool                     partitionTableChecked{false};
    bool                     gptCrcValid{true};
    bool                     partitionBoundsValid{true};
    bool                     overallValid{false};
    std::string              containerNote;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
    PartitionTableInfo       partitionTable;
};

inline uint32_t ComputeCrc32(const uint8_t* data, size_t len) noexcept {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

inline uint32_t ComputeVhdChecksum(const uint8_t* data, size_t len, size_t checksumOffset) noexcept {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        if (i >= checksumOffset && i < checksumOffset + 4) {
            continue;
        }
        sum += static_cast<uint32_t>(data[i]);
    }
    return ~sum;
}

inline std::string FormatGuid(const std::array<uint8_t, 16>& g) {
    uint32_t d1 = 0;
    uint16_t d2 = 0, d3 = 0;
    std::memcpy(&d1, g.data() + 0, 4);
    std::memcpy(&d2, g.data() + 4, 2);
    std::memcpy(&d3, g.data() + 6, 2);
    char buf[40]{};
    std::snprintf(buf, sizeof(buf),
                  "%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                  d1, static_cast<unsigned>(d2), static_cast<unsigned>(d3),
                  static_cast<unsigned>(g[8]), static_cast<unsigned>(g[9]),
                  static_cast<unsigned>(g[10]), static_cast<unsigned>(g[11]),
                  static_cast<unsigned>(g[12]), static_cast<unsigned>(g[13]),
                  static_cast<unsigned>(g[14]), static_cast<unsigned>(g[15]));
    return std::string(buf);
}

namespace detail {

inline bool IsPowerOfTwo(uint64_t v) noexcept {
    return v != 0 && (v & (v - 1)) == 0;
}

inline bool QueryFileSize(std::ifstream& file, uint64_t& outSize) {
    file.clear();
    file.seekg(0, std::ios::end);
    const std::streampos endPos = file.tellg();
    if (endPos < 0) {
        return false;
    }
    outSize = static_cast<uint64_t>(endPos);
    return true;
}

inline bool IsSafeRelativeExtentPath(std::string_view rel) {
    if (rel.empty() || rel.find('\0') != std::string_view::npos) return false;
    if (rel.front() == '/' || rel.front() == '\\') return false;
    if (rel.find(':') != std::string_view::npos) return false;
    std::filesystem::path p(rel);
    if (p.is_absolute() || p.has_root_name() || p.has_root_directory()) return false;
    for (const auto& part : p) {
        if (part == "..") return false;
    }
    return true;
}

} // namespace detail

// ============================================================================
// IVirtualDisk Interface
// ============================================================================
class IVirtualDisk {
public:
    virtual ~IVirtualDisk() = default;

    virtual VirtualDiskFormat GetFormat() const noexcept = 0;
    virtual uint64_t GetVirtualSize() const noexcept = 0;
    virtual uint32_t GetSectorSize() const noexcept = 0;
    virtual const std::filesystem::path& GetPath() const noexcept = 0;

    virtual void Close() noexcept = 0;
    virtual bool ReadBytes(uint64_t byteOffset, size_t length, void* outBuffer) = 0;

    virtual bool VerifyContainerHeader(std::string& outNote, bool& outChecksumChecked, bool& outChecksumValid) const {
        outChecksumChecked = false;
        outChecksumValid = true;
        outNote = std::string(VirtualDiskFormatToString(GetFormat())) + " header validated";
        return GetVirtualSize() > 0 && GetSectorSize() >= 512 && detail::IsPowerOfTwo(GetSectorSize());
    }

    bool ReadSectors(uint64_t startSector, uint32_t count, void* outBuffer) {
        const uint32_t sectorSize = GetSectorSize();
        if (sectorSize == 0) return false;
        if (startSector > (std::numeric_limits<uint64_t>::max() / sectorSize)) return false;
        const uint64_t length64 = static_cast<uint64_t>(count) * sectorSize;
        if (length64 > std::numeric_limits<size_t>::max()) return false;
        const uint64_t offset = startSector * sectorSize;
        return ReadBytes(offset, static_cast<size_t>(length64), outBuffer);
    }

    PartitionTableInfo InspectPartitionTable() {
        PartitionTableInfo info{};
        const uint32_t sectorSize = GetSectorSize();
        if (sectorSize < 512 || sectorSize > 65536) {
            return info;
        }

        std::vector<uint8_t> sector0(sectorSize, 0);
        if (!ReadBytes(0, sector0.size(), sector0.data())) {
            return info;
        }

        // Validate MBR Signature: 0x55, 0xAA at 510
        if (sector0[510] != 0x55 || sector0[511] != 0xAA) {
            return info;
        }
        info.hasMbrSignature = true;

        // Check if Protective MBR for GPT
        for (int i = 0; i < 4; ++i) {
            const size_t entryOffset = 446 + (static_cast<size_t>(i) * 16);
            const uint8_t sysId = sector0[entryOffset + 4];
            if (sysId == 0xEE) {
                info.hasProtectiveMbr = true;
                break;
            }
        }

        if (info.hasProtectiveMbr) {
            // Read Primary GPT Header at LBA 1
            std::vector<uint8_t> gptHeader(sectorSize, 0);
            if (gptHeader.size() >= 92 &&
                ReadBytes(sectorSize, sectorSize, gptHeader.data()) &&
                std::memcmp(gptHeader.data(), "EFI PART", 8) == 0) {

                info.isGpt = true;
                info.gptHeaderValid = true;
                std::memcpy(&info.gptRevision, gptHeader.data() + 8, sizeof(info.gptRevision));
                std::memcpy(&info.gptHeaderSize, gptHeader.data() + 12, sizeof(info.gptHeaderSize));
                std::memcpy(&info.gptHeaderCrc32Stored, gptHeader.data() + 16, sizeof(info.gptHeaderCrc32Stored));
                std::memcpy(&info.gptCurrentLba, gptHeader.data() + 24, sizeof(info.gptCurrentLba));
                std::memcpy(&info.gptBackupLba, gptHeader.data() + 32, sizeof(info.gptBackupLba));
                std::memcpy(&info.gptFirstUsableLba, gptHeader.data() + 40, sizeof(info.gptFirstUsableLba));
                std::memcpy(&info.gptLastUsableLba, gptHeader.data() + 48, sizeof(info.gptLastUsableLba));
                std::memcpy(info.gptDiskGuid.data(), gptHeader.data() + 56, 16);
                std::memcpy(&info.gptPartitionEntryLba, gptHeader.data() + 72, sizeof(info.gptPartitionEntryLba));
                std::memcpy(&info.gptNumEntries, gptHeader.data() + 80, sizeof(info.gptNumEntries));
                std::memcpy(&info.gptEntrySize, gptHeader.data() + 84, sizeof(info.gptEntrySize));
                std::memcpy(&info.gptEntriesCrc32Stored, gptHeader.data() + 88, sizeof(info.gptEntriesCrc32Stored));

                if (info.gptHeaderSize >= 92 && info.gptHeaderSize <= sectorSize) {
                    std::vector<uint8_t> hdrCopy(gptHeader.begin(), gptHeader.begin() + info.gptHeaderSize);
                    std::memset(hdrCopy.data() + 16, 0, 4); // Zero CRC32 field before computing
                    info.gptHeaderCrc32Computed = ComputeCrc32(hdrCopy.data(), hdrCopy.size());
                    info.gptHeaderCrc32Valid = (info.gptHeaderCrc32Computed == info.gptHeaderCrc32Stored);
                }

                // Check Backup GPT header if backupLba lies inside virtual disk
                const uint64_t totalSectors = GetVirtualSize() / sectorSize;
                if (info.gptBackupLba > 1 && info.gptBackupLba < totalSectors) {
                    std::vector<uint8_t> backupHdr(sectorSize, 0);
                    if (ReadBytes(info.gptBackupLba * sectorSize, sectorSize, backupHdr.data()) &&
                        std::memcmp(backupHdr.data(), "EFI PART", 8) == 0) {
                        info.gptBackupHeaderPresent = true;
                        uint32_t bakHdrSize = 0;
                        uint32_t bakStoredCrc = 0;
                        std::memcpy(&bakHdrSize, backupHdr.data() + 12, sizeof(bakHdrSize));
                        std::memcpy(&bakStoredCrc, backupHdr.data() + 16, sizeof(bakStoredCrc));
                        if (bakHdrSize >= 92 && bakHdrSize <= sectorSize) {
                            std::vector<uint8_t> bakCopy(backupHdr.begin(), backupHdr.begin() + bakHdrSize);
                            std::memset(bakCopy.data() + 16, 0, 4);
                            info.gptBackupHeaderCrc32Valid = (ComputeCrc32(bakCopy.data(), bakCopy.size()) == bakStoredCrc);
                        }
                    }
                }

                if (info.gptEntrySize >= 128 && info.gptEntrySize <= 4096 &&
                    info.gptNumEntries > 0 && info.gptNumEntries <= 1024 &&
                    info.gptPartitionEntryLba <= (std::numeric_limits<uint64_t>::max() / sectorSize)) {

                    const uint64_t tableSize64 = static_cast<uint64_t>(info.gptNumEntries) *
                                                 static_cast<uint64_t>(info.gptEntrySize);
                    std::vector<uint8_t> entryTable(static_cast<size_t>(tableSize64), 0);
                    if (ReadBytes(info.gptPartitionEntryLba * sectorSize, entryTable.size(), entryTable.data())) {
                        info.gptEntriesCrc32Computed = ComputeCrc32(entryTable.data(), entryTable.size());
                        info.gptEntriesCrc32Valid = (info.gptEntriesCrc32Computed == info.gptEntriesCrc32Stored);

                        uint32_t partIdx = 1;
                        for (uint32_t p = 0; p < info.gptNumEntries; ++p) {
                            const size_t entryByteOff = static_cast<size_t>(p) * static_cast<size_t>(info.gptEntrySize);
                            const uint8_t* pEntry = entryTable.data() + entryByteOff;

                            // Empty Partition Type GUID is all zeros
                            bool allZero = true;
                            for (int b = 0; b < 16; ++b) {
                                if (pEntry[b] != 0) { allZero = false; break; }
                            }
                            if (allZero) continue;

                            uint64_t firstLba = 0;
                            uint64_t lastLba = 0;
                            std::memcpy(&firstLba, pEntry + 32, sizeof(firstLba));
                            std::memcpy(&lastLba, pEntry + 40, sizeof(lastLba));
                            if (lastLba < firstLba) continue;

                            const uint64_t deltaLba = lastLba - firstLba;
                            if (deltaLba == std::numeric_limits<uint64_t>::max()) continue;
                            const uint64_t sectorCount = deltaLba + 1ULL;
                            if (firstLba > (std::numeric_limits<uint64_t>::max() / sectorSize) ||
                                sectorCount > (std::numeric_limits<uint64_t>::max() / sectorSize)) {
                                continue;
                            }

                            VirtualPartition vp{};
                            vp.index = partIdx++;
                            vp.startSector = firstLba;
                            vp.sectorCount = sectorCount;
                            vp.startOffsetBytes = firstLba * sectorSize;
                            vp.lengthBytes = sectorCount * sectorSize;
                            vp.isGpt = true;
                            std::memcpy(vp.typeGuid.data(), pEntry + 0, 16);
                            std::memcpy(vp.uniqueGuid.data(), pEntry + 16, 16);

                            // Extract UTF-16LE GPT partition name (bytes 56..127, 36 code units)
                            for (size_t u = 0; u < 36; ++u) {
                                uint16_t ch = 0;
                                std::memcpy(&ch, pEntry + 56 + u * 2, sizeof(ch));
                                if (ch == 0) break;
                                if (ch >= 0x20 && ch <= 0x7E) {
                                    vp.partName.push_back(static_cast<char>(ch));
                                }
                            }
                            while (!vp.partName.empty() && vp.partName.back() == ' ') {
                                vp.partName.pop_back();
                            }

                            ProbePartitionFilesystem(vp);
                            info.partitions.push_back(std::move(vp));
                        }
                    }
                }
            }
        }

        // If not GPT or GPT had no partitions, parse legacy MBR table
        if (info.partitions.empty() && !info.isGpt) {
            uint32_t partIdx = 1;
            for (int i = 0; i < 4; ++i) {
                const size_t entryOffset = 446 + (static_cast<size_t>(i) * 16);
                const uint8_t sysId = sector0[entryOffset + 4];
                if (sysId == 0 || sysId == 0xEE) continue;

                uint32_t startLba = 0;
                uint32_t sectorCount = 0;
                std::memcpy(&startLba, sector0.data() + entryOffset + 8, sizeof(startLba));
                std::memcpy(&sectorCount, sector0.data() + entryOffset + 12, sizeof(sectorCount));
                if (sectorCount == 0) continue;

                VirtualPartition vp{};
                vp.index = partIdx++;
                vp.startSector = startLba;
                vp.sectorCount = sectorCount;
                vp.startOffsetBytes = static_cast<uint64_t>(startLba) * sectorSize;
                vp.lengthBytes = static_cast<uint64_t>(sectorCount) * sectorSize;
                vp.mbrType = sysId;
                vp.isGpt = false;

                ProbePartitionFilesystem(vp);
                info.partitions.push_back(std::move(vp));
            }
        }

        return info;
    }

    std::vector<VirtualPartition> DiscoverPartitions() {
        return InspectPartitionTable().partitions;
    }

    bool VerifyIntegrity(DiskIntegrityReport& outReport) {
        outReport = DiskIntegrityReport{};
        const uint64_t virtualSize = GetVirtualSize();
        const uint32_t sectorSize = GetSectorSize();

        // 1. Validate container header & container-specific checksums
        outReport.containerHeaderValid = VerifyContainerHeader(
            outReport.containerNote,
            outReport.containerChecksumChecked,
            outReport.containerChecksumValid
        );
        if (!outReport.containerHeaderValid) {
            outReport.errors.push_back("Container header geometry validation failed: " + outReport.containerNote);
        }
        if (outReport.containerChecksumChecked && !outReport.containerChecksumValid) {
            outReport.errors.push_back("Container header checksum mismatch: " + outReport.containerNote);
        }
        if (virtualSize < sectorSize || sectorSize < 512 || sectorSize > 65536 || !detail::IsPowerOfTwo(sectorSize)) {
            outReport.errors.push_back("Invalid virtual disk geometry (virtualSize=" +
                                       std::to_string(virtualSize) + ", sectorSize=" + std::to_string(sectorSize) + ")");
            outReport.overallValid = false;
            return false;
        }

        // 2. Boundary sector readability + EOF recovery verification
        const uint64_t totalSectors = virtualSize / sectorSize;
        std::vector<uint8_t> sec0(sectorSize, 0xAA);
        std::vector<uint8_t> secMid(sectorSize, 0xAA);
        std::vector<uint8_t> secLast(sectorSize, 0xAA);
        const bool okFirst = ReadBytes(0, sectorSize, sec0.data());
        const bool okMid = ReadBytes((totalSectors / 2ULL) * sectorSize, sectorSize, secMid.data());
        const bool okLast = ReadBytes((totalSectors - 1ULL) * sectorSize, sectorSize, secLast.data());
        outReport.boundaryReadsValid = (okFirst && okMid && okLast);
        if (!outReport.boundaryReadsValid) {
            outReport.errors.push_back("Boundary sector reads (first/middle/last) failed");
        }

        // Clipped past-EOF read must zero-fill overrun bytes and recover cleanly on subsequent read
        const size_t tailValid = static_cast<size_t>(std::min<uint64_t>(16ULL, virtualSize));
        std::vector<uint8_t> clipBuf(sectorSize, 0xCC);
        std::vector<uint8_t> sec0After(sectorSize, 0x55);
        const bool okClip = ReadBytes(virtualSize - tailValid, clipBuf.size(), clipBuf.data());
        bool tailZeroed = okClip;
        for (size_t i = tailValid; i < clipBuf.size(); ++i) {
            if (clipBuf[i] != 0) { tailZeroed = false; break; }
        }
        const bool okRecover = ReadBytes(0, sectorSize, sec0After.data()) && (sec0After == sec0);
        outReport.eofRecoveryValid = (okClip && tailZeroed && okRecover);
        if (!outReport.eofRecoveryValid) {
            outReport.errors.push_back("EOF boundary clip or post-EOF stream recovery failed");
        }

        // 3. Partition table & GPT CRC32 verification
        outReport.partitionTable = InspectPartitionTable();
        outReport.partitionTableChecked = true;
        const auto& pt = outReport.partitionTable;

        if (pt.hasProtectiveMbr && !pt.gptHeaderValid) {
            outReport.gptCrcValid = false;
            outReport.errors.push_back("Protective MBR (0xEE) present, but Primary GPT header at LBA 1 is missing or corrupted");
        } else if (pt.gptHeaderValid) {
            if (pt.gptHeaderSize < 92 || pt.gptHeaderSize > sectorSize) {
                outReport.gptCrcValid = false;
                outReport.errors.push_back("Invalid GPT headerSize (" + std::to_string(pt.gptHeaderSize) + ")");
            } else {
                if (!pt.gptHeaderCrc32Valid) {
                    outReport.gptCrcValid = false;
                    char buf[128]{};
                    std::snprintf(buf, sizeof(buf),
                                  "GPT Header CRC32 mismatch (stored=0x%08X, computed=0x%08X)",
                                  pt.gptHeaderCrc32Stored, pt.gptHeaderCrc32Computed);
                    outReport.errors.push_back(buf);
                }
                if (!pt.gptEntriesCrc32Valid) {
                    outReport.gptCrcValid = false;
                    char buf[128]{};
                    std::snprintf(buf, sizeof(buf),
                                  "GPT Partition Entry Array CRC32 mismatch (stored=0x%08X, computed=0x%08X)",
                                  pt.gptEntriesCrc32Stored, pt.gptEntriesCrc32Computed);
                    outReport.errors.push_back(buf);
                }
                if (pt.gptCurrentLba != 1) {
                    outReport.warnings.push_back("Primary GPT currentLba is " + std::to_string(pt.gptCurrentLba) + " (expected 1)");
                }
                if (pt.gptBackupHeaderPresent && !pt.gptBackupHeaderCrc32Valid) {
                    outReport.warnings.push_back("Backup GPT header present but CRC32 mismatch");
                }
            }
        }

        // 4. Verify every partition's bounds and boundary sector readability
        std::vector<uint8_t> partProbe(sectorSize, 0);
        for (const auto& p : pt.partitions) {
            if (p.startOffsetBytes > virtualSize || p.lengthBytes > virtualSize - p.startOffsetBytes) {
                outReport.partitionBoundsValid = false;
                outReport.errors.push_back("Partition " + std::to_string(p.index) + " exceeds virtual disk capacity");
                continue;
            }
            const bool okPartFirst = ReadBytes(p.startOffsetBytes, sectorSize, partProbe.data());
            const uint64_t partLastOff = p.startOffsetBytes + p.lengthBytes - sectorSize;
            const bool okPartLast = ReadBytes(partLastOff, sectorSize, partProbe.data());
            if (!okPartFirst || !okPartLast) {
                outReport.partitionBoundsValid = false;
                outReport.errors.push_back("Partition " + std::to_string(p.index) + " boundary sector read failed");
            }
        }

        outReport.overallValid = outReport.containerHeaderValid &&
                                 outReport.containerChecksumValid &&
                                 outReport.boundaryReadsValid &&
                                 outReport.eofRecoveryValid &&
                                 outReport.gptCrcValid &&
                                 outReport.partitionBoundsValid &&
                                 outReport.errors.empty();
        return outReport.overallValid;
    }

private:
    void ProbePartitionFilesystem(VirtualPartition& part) {
        // Read up to first 256 KiB of partition to detect filesystem format & label (including ZFS Label 0 Uberblocks)
        constexpr size_t PROBE_SIZE = 262144;
        const size_t toRead = static_cast<size_t>(std::min<uint64_t>(PROBE_SIZE, part.lengthBytes));
        if (toRead < 512) return;

        std::vector<uint8_t> probeBuf(toRead, 0);
        if (ReadBytes(part.startOffsetBytes, toRead, probeBuf.data())) {
            std::string label;
            part.detectedFs = DiskFormatDetector::DetectFormatFromBuffer(
                std::span<const uint8_t>(probeBuf.data(), toRead),
                &label
            );
            part.fsLabel = std::move(label);
        }
    }
};

// ============================================================================
// Raw / Flat Disk Image Implementation (.img, .raw, VMDK Flat extents)
// ============================================================================
class RawDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<RawDisk> Open(const std::filesystem::path& path,
                                         std::string* outError = nullptr,
                                         VirtualDiskFormat format = VirtualDiskFormat::RawImage,
                                         uint64_t baseOffsetBytes = 0,
                                         uint64_t declaredSizeBytes = 0) {
        auto disk = std::unique_ptr<RawDisk>(new RawDisk(path, format, baseOffsetBytes, declaredSizeBytes));
        if (!disk->Initialize(outError)) {
            return nullptr;
        }
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return 512; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            m_File.close();
        }
    }

    bool ReadBytes(uint64_t byteOffset, size_t length, void* outBuffer) override {
        if (!m_File.is_open() || outBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;

        uint8_t* dst = static_cast<uint8_t*>(outBuffer);
        size_t remaining = length;
        const uint64_t avail = m_VirtualSize - byteOffset;
        if (remaining > avail) {
            remaining = static_cast<size_t>(avail);
            std::memset(dst + remaining, 0, length - remaining);
        }

        if (m_BaseOffset > (std::numeric_limits<uint64_t>::max() - byteOffset)) {
            return false;
        }
        const uint64_t fileOffset = m_BaseOffset + byteOffset;

        m_File.clear();
        m_File.seekg(static_cast<std::streamoff>(fileOffset), std::ios::beg);
        m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(remaining));
        const std::streamsize got = m_File.gcount();
        if (got < static_cast<std::streamsize>(remaining)) {
            const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
            std::memset(dst + valid, 0, remaining - valid);
        }
        return true;
    }

private:
    RawDisk(std::filesystem::path path, VirtualDiskFormat format, uint64_t baseOffset, uint64_t declaredSize)
        : m_Path(std::move(path)), m_Format(format), m_BaseOffset(baseOffset), m_DeclaredSize(declaredSize) {}

    bool Initialize(std::string* outError) {
        m_File.open(m_Path, std::ios::binary);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open raw disk file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize == 0) {
            if (outError) *outError = "Raw disk image is empty or unreadable";
            return false;
        }

        if (m_BaseOffset >= fileSize) {
            if (outError) *outError = "Flat disk extent offset exceeds backing file size";
            return false;
        }

        const uint64_t backedBytes = fileSize - m_BaseOffset;
        m_VirtualSize = (m_DeclaredSize > 0) ? m_DeclaredSize : backedBytes;
        return m_VirtualSize > 0;
    }

    std::filesystem::path m_Path;
    std::ifstream         m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::RawImage};
    uint64_t              m_BaseOffset{0};
    uint64_t              m_DeclaredSize{0};
    uint64_t              m_VirtualSize{0};
};

// ============================================================================
// VHD Implementation (Fixed & Dynamic)
// ============================================================================
class VhdDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<VhdDisk> Open(const std::filesystem::path& path, std::string* outError = nullptr) {
        auto disk = std::unique_ptr<VhdDisk>(new VhdDisk(path));
        if (!disk->Initialize(outError)) {
            return nullptr;
        }
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return 512; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            m_File.close();
        }
    }

    bool ReadBytes(uint64_t byteOffset, size_t length, void* outBuffer) override {
        if (!m_File.is_open() || outBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;

        uint8_t* dst = static_cast<uint8_t*>(outBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;

        // 64-bit overflow-safe clip to virtual size
        const uint64_t avail = m_VirtualSize - currentOffset;
        if (remaining > avail) {
            remaining = static_cast<size_t>(avail);
            std::memset(dst + remaining, 0, length - remaining);
        }

        if (m_Format == VirtualDiskFormat::VhdFixed) {
            m_File.clear();
            m_File.seekg(static_cast<std::streamoff>(currentOffset), std::ios::beg);
            m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(remaining));
            const std::streamsize got = m_File.gcount();
            if (got < static_cast<std::streamsize>(remaining)) {
                const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                std::memset(dst + valid, 0, remaining - valid);
            }
            return true;
        }

        // Dynamic VHD Block Traversal (with per-block sector bitmap enforcement)
        const uint64_t bitmapBytesTotal = static_cast<uint64_t>(m_BitmapSizeSectors) * 512ULL;
        while (remaining > 0) {
            const uint64_t blockIdx = currentOffset / m_BlockSize;
            const uint32_t inBlockOffset = static_cast<uint32_t>(currentOffset % m_BlockSize);
            const size_t blockChunk = std::min<size_t>(remaining, static_cast<size_t>(m_BlockSize - inBlockOffset));

            if (blockIdx >= m_Bat.size() || m_Bat[static_cast<size_t>(blockIdx)] == 0xFFFFFFFFU) {
                // Block unallocated / sparse: return zeros
                std::memset(dst, 0, blockChunk);
            } else {
                const uint64_t blockBaseOffset = static_cast<uint64_t>(m_Bat[static_cast<size_t>(blockIdx)]) * 512ULL;

                // Load per-block sector bitmap (MSB-first bit per 512-byte sector per Microsoft VHD spec)
                if (m_CachedBitmapBlockIdx != blockIdx) {
                    m_CachedBitmap.assign(static_cast<size_t>(bitmapBytesTotal), 0);
                    m_File.clear();
                    m_File.seekg(static_cast<std::streamoff>(blockBaseOffset), std::ios::beg);
                    m_File.read(reinterpret_cast<char*>(m_CachedBitmap.data()), static_cast<std::streamsize>(bitmapBytesTotal));
                    const std::streamsize got = m_File.gcount();
                    if (got == static_cast<std::streamsize>(bitmapBytesTotal)) {
                        m_CachedBitmapBlockIdx = blockIdx;
                    } else {
                        const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                        std::memset(m_CachedBitmap.data() + valid, 0, m_CachedBitmap.size() - valid);
                        m_CachedBitmapBlockIdx = std::numeric_limits<uint64_t>::max();
                    }
                }

                auto isSectorAllocated = [&](uint32_t sec) -> bool {
                    const size_t byteIdx = sec / 8U;
                    const uint8_t bitMask = static_cast<uint8_t>(0x80U >> (sec % 8U));
                    return byteIdx < m_CachedBitmap.size() && (m_CachedBitmap[byteIdx] & bitMask) != 0;
                };

                size_t blockDone = 0;
                while (blockDone < blockChunk) {
                    const uint32_t curInBlock = inBlockOffset + static_cast<uint32_t>(blockDone);
                    const uint32_t sectorInBlock = curInBlock / 512U;
                    const uint32_t inSectorOffset = curInBlock % 512U;
                    const size_t firstSectorBytes = std::min<size_t>(blockChunk - blockDone, 512U - inSectorOffset);

                    const bool allocated = isSectorAllocated(sectorInBlock);
                    size_t runBytes = firstSectorBytes;
                    uint32_t nextSec = sectorInBlock + 1;
                    while (blockDone + runBytes < blockChunk && isSectorAllocated(nextSec) == allocated) {
                        const size_t nextChunk = std::min<size_t>(blockChunk - (blockDone + runBytes), size_t(512));
                        runBytes += nextChunk;
                        ++nextSec;
                    }

                    if (!allocated) {
                        // Sector bit == 0: MUST zero-fill instead of returning stale disk bytes
                        std::memset(dst + blockDone, 0, runBytes);
                    } else {
                        const uint64_t dataFileOffset = blockBaseOffset + bitmapBytesTotal + curInBlock;
                        m_File.clear();
                        m_File.seekg(static_cast<std::streamoff>(dataFileOffset), std::ios::beg);
                        m_File.read(reinterpret_cast<char*>(dst + blockDone), static_cast<std::streamsize>(runBytes));
                        const std::streamsize got = m_File.gcount();
                        if (got < static_cast<std::streamsize>(runBytes)) {
                            const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                            std::memset(dst + blockDone + valid, 0, runBytes - valid);
                        }
                    }

                    blockDone += runBytes;
                }
            }

            dst += blockChunk;
            currentOffset += blockChunk;
            remaining -= blockChunk;
        }

        return true;
    }

    bool VerifyContainerHeader(std::string& outNote, bool& outChecksumChecked, bool& outChecksumValid) const override {
        outChecksumChecked = m_FooterChecksumPresent || m_DynChecksumPresent;
        outChecksumValid = (!m_FooterChecksumPresent || m_FooterChecksumValid) &&
                           (!m_DynChecksumPresent || m_DynChecksumValid);
        if (!outChecksumValid) {
            outNote = "VHD header/footer one's-complement checksum mismatch";
            return false;
        }
        outNote = m_FooterChecksumPresent
            ? "VHD header/footer checksum verified"
            : "VHD structure valid (footer checksum unset)";
        return m_VirtualSize > 0;
    }

private:
    explicit VhdDisk(std::filesystem::path path) : m_Path(std::move(path)) {}

    bool Initialize(std::string* outError) {
        m_File.open(m_Path, std::ios::binary);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < 512) {
            if (outError) *outError = "File too small to be a valid VHD (< 512 bytes)";
            return false;
        }

        // 1. Try reading footer from end of file
        VhdFooter footer{};
        m_File.clear();
        m_File.seekg(static_cast<std::streamoff>(fileSize - 512), std::ios::beg);
        m_File.read(reinterpret_cast<char*>(&footer), 512);

        if (m_File.gcount() != 512 || std::memcmp(footer.cookie, VHD_COOKIE_FOOTER, 8) != 0) {
            // Also check offset 0 (dynamic VHD duplicate header)
            m_File.clear();
            m_File.seekg(0, std::ios::beg);
            m_File.read(reinterpret_cast<char*>(&footer), 512);
            if (m_File.gcount() != 512 || std::memcmp(footer.cookie, VHD_COOKIE_FOOTER, 8) != 0) {
                if (outError) *outError = "Invalid VHD cookie signature ('conectix' expected)";
                return false;
            }
        }

        const uint32_t storedFooterChecksum = SwapBe32(footer.checksum);
        if (storedFooterChecksum != 0) {
            m_FooterChecksumPresent = true;
            const uint32_t computedFooterChecksum = ComputeVhdChecksum(
                reinterpret_cast<const uint8_t*>(&footer), sizeof(footer), offsetof(VhdFooter, checksum)
            );
            m_FooterChecksumValid = (computedFooterChecksum == storedFooterChecksum);
        }

        const uint32_t diskType = SwapBe32(footer.diskType);
        m_VirtualSize = SwapBe64(footer.currentSize);
        if (m_VirtualSize == 0) {
            if (outError) *outError = "Invalid VHD virtual size (0)";
            return false;
        }

        if (diskType == static_cast<uint32_t>(VhdDiskType::Fixed)) {
            m_Format = VirtualDiskFormat::VhdFixed;
            return true;
        }

        if (diskType == static_cast<uint32_t>(VhdDiskType::Dynamic)) {
            m_Format = VirtualDiskFormat::VhdDynamic;
            const uint64_t dynOffset = SwapBe64(footer.dataOffset);
            if (fileSize < 1024 || dynOffset == 0xFFFFFFFFFFFFFFFFULL || dynOffset > fileSize - 1024) {
                if (outError) *outError = "Invalid dynamic VHD header offset";
                return false;
            }

            VhdDynamicHeader dyn{};
            m_File.clear();
            m_File.seekg(static_cast<std::streamoff>(dynOffset), std::ios::beg);
            m_File.read(reinterpret_cast<char*>(&dyn), sizeof(dyn));
            if (m_File.gcount() != static_cast<std::streamsize>(sizeof(dyn))) {
                if (outError) *outError = "Failed to read dynamic VHD header";
                return false;
            }

            if (std::memcmp(dyn.cookie, VHD_COOKIE_DYNAMIC, 8) != 0) {
                if (outError) *outError = "Invalid VHD dynamic cookie signature ('cxsparse' expected)";
                return false;
            }

            const uint32_t storedDynChecksum = SwapBe32(dyn.checksum);
            if (storedDynChecksum != 0) {
                m_DynChecksumPresent = true;
                const uint32_t computedDynChecksum = ComputeVhdChecksum(
                    reinterpret_cast<const uint8_t*>(&dyn), sizeof(dyn), offsetof(VhdDynamicHeader, checksum)
                );
                m_DynChecksumValid = (computedDynChecksum == storedDynChecksum);
            }

            m_BlockSize = SwapBe32(dyn.blockSize);
            if (m_BlockSize < 512 || m_BlockSize > (256U * 1024U * 1024U) || !detail::IsPowerOfTwo(m_BlockSize)) {
                if (outError) *outError = "Invalid VHD dynamic block size";
                return false;
            }

            // In dynamic VHD, each block has a sector bitmap preceding its data
            // Bitmap size = ceil(BlockSize / 512 / 8) bytes, rounded up to 512-byte sectors
            const uint32_t sectorsPerBlock = m_BlockSize / 512U;
            const uint32_t bitmapBytes = (sectorsPerBlock + 7U) / 8U;
            m_BitmapSizeSectors = (bitmapBytes + 511U) / 512U;

            const uint64_t batOffset = SwapBe64(dyn.tableOffset);
            const uint32_t maxEntries = SwapBe32(dyn.maxTableEntries);
            constexpr uint32_t MAX_VHD_BAT_ENTRIES = 1048576U; // 4 MiB max BAT
            const uint64_t batBytes = static_cast<uint64_t>(maxEntries) * sizeof(uint32_t);
            if (maxEntries == 0 || maxEntries > MAX_VHD_BAT_ENTRIES ||
                batOffset > fileSize || batBytes > fileSize - batOffset) {
                if (outError) *outError = "Corrupted VHD BAT table configuration";
                return false;
            }

            m_Bat.resize(maxEntries);
            m_File.clear();
            m_File.seekg(static_cast<std::streamoff>(batOffset), std::ios::beg);
            m_File.read(reinterpret_cast<char*>(m_Bat.data()), static_cast<std::streamsize>(batBytes));
            if (m_File.gcount() != static_cast<std::streamsize>(batBytes)) {
                if (outError) *outError = "Truncated VHD BAT table";
                return false;
            }

            // Convert BAT entries from Big-Endian to Host
            for (auto& entry : m_Bat) {
                entry = SwapBe32(entry);
            }

            return true;
        }

        if (outError) *outError = "Unsupported VHD disk type: " + std::to_string(diskType);
        return false;
    }

    std::filesystem::path m_Path;
    std::ifstream         m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::Unknown};
    uint64_t              m_VirtualSize{0};
    uint32_t              m_BlockSize{2097152};
    uint32_t              m_BitmapSizeSectors{1};
    bool                  m_FooterChecksumPresent{false};
    bool                  m_FooterChecksumValid{true};
    bool                  m_DynChecksumPresent{false};
    bool                  m_DynChecksumValid{true};
    std::vector<uint32_t> m_Bat;
    std::vector<uint8_t>  m_CachedBitmap;
    uint64_t              m_CachedBitmapBlockIdx{std::numeric_limits<uint64_t>::max()};
};

// ============================================================================
// VHDX Implementation (Modern Hyper-V / VirtualBox VHDX)
// ============================================================================
class VhdxDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<VhdxDisk> Open(const std::filesystem::path& path, std::string* outError = nullptr) {
        auto disk = std::unique_ptr<VhdxDisk>(new VhdxDisk(path));
        if (!disk->Initialize(outError)) {
            return nullptr;
        }
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return m_LogicalSectorSize; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            m_File.close();
        }
    }

    bool ReadBytes(uint64_t byteOffset, size_t length, void* outBuffer) override {
        if (!m_File.is_open() || outBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;

        uint8_t* dst = static_cast<uint8_t*>(outBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;

        // 64-bit overflow-safe clip to virtual size
        const uint64_t avail = m_VirtualSize - currentOffset;
        if (remaining > avail) {
            remaining = static_cast<size_t>(avail);
            std::memset(dst + remaining, 0, length - remaining);
        }

        while (remaining > 0) {
            const uint64_t blockIdx = currentOffset / m_BlockSize;
            const uint32_t inBlockOffset = static_cast<uint32_t>(currentOffset % m_BlockSize);
            const size_t chunk = std::min<size_t>(remaining, static_cast<size_t>(m_BlockSize - inBlockOffset));

            // In VHDX, sector bitmap blocks are interspersed in the BAT every ChunkRatio entries:
            // ChunkRatio = (1 << 23) * LogicalSectorSize / BlockSize
            const uint64_t batEntryIndex = m_ChunkRatio > 0
                ? (blockIdx + (blockIdx / m_ChunkRatio))
                : blockIdx;

            if (batEntryIndex >= m_Bat.size()) {
                std::memset(dst, 0, chunk);
            } else {
                const uint64_t batEntry = m_Bat[static_cast<size_t>(batEntryIndex)];
                const uint32_t state = static_cast<uint32_t>(batEntry & 0x7ULL);
                const uint64_t fileOffsetMB = batEntry >> 20;

                if (state == VhdxBlockFullyPresent || state == VhdxBlockPartiallyPresent) {
                    const uint64_t blockFileOffset = (fileOffsetMB * 1048576ULL) + inBlockOffset;
                    m_File.clear();
                    m_File.seekg(static_cast<std::streamoff>(blockFileOffset), std::ios::beg);
                    m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(chunk));
                    const std::streamsize got = m_File.gcount();
                    if (got < static_cast<std::streamsize>(chunk)) {
                        const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                        std::memset(dst + valid, 0, chunk - valid);
                    }
                } else {
                    // BlockZero or NotPresent: sparse zeros
                    std::memset(dst, 0, chunk);
                }
            }

            dst += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        return true;
    }

private:
    explicit VhdxDisk(std::filesystem::path path) : m_Path(std::move(path)) {}

    bool Initialize(std::string* outError) {
        m_File.open(m_Path, std::ios::binary);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < sizeof(VhdxFileIdentifier)) {
            if (outError) *outError = "File too small to be a valid VHDX";
            return false;
        }

        // 1. Verify VHDX File Identifier at offset 0
        VhdxFileIdentifier ident{};
        m_File.clear();
        m_File.seekg(0, std::ios::beg);
        m_File.read(reinterpret_cast<char*>(&ident), sizeof(ident));
        if (m_File.gcount() != static_cast<std::streamsize>(sizeof(ident)) ||
            std::memcmp(ident.signature, VHDX_FILE_IDENTIFIER, 8) != 0) {
            if (outError) *outError = "Invalid VHDX signature ('vhdxfile' expected)";
            return false;
        }

        // 2. Read Region Table Header at 192KB (offset 0x30000) or fallback 256KB (offset 0x40000)
        std::vector<uint8_t> regionBuf(65536, 0);
        m_File.clear();
        m_File.seekg(0x30000, std::ios::beg);
        m_File.read(reinterpret_cast<char*>(regionBuf.data()), static_cast<std::streamsize>(regionBuf.size()));
        std::streamsize regRead = m_File.gcount();

        if (regRead < 16 || std::memcmp(regionBuf.data(), VHDX_REGION_SIGNATURE, 4) != 0) {
            regionBuf.assign(65536, 0);
            m_File.clear();
            m_File.seekg(0x40000, std::ios::beg);
            m_File.read(reinterpret_cast<char*>(regionBuf.data()), static_cast<std::streamsize>(regionBuf.size()));
            regRead = m_File.gcount();
            if (regRead < 16 || std::memcmp(regionBuf.data(), VHDX_REGION_SIGNATURE, 4) != 0) {
                if (outError) *outError = "Invalid VHDX region table signature ('regi' expected)";
                return false;
            }
        }

        uint32_t regEntryCount = 0;
        std::memcpy(&regEntryCount, regionBuf.data() + 8, sizeof(regEntryCount));
        const uint32_t maxRegEntries = static_cast<uint32_t>((static_cast<size_t>(regRead) - 16) / sizeof(VhdxRegionEntry));
        const uint32_t safeRegEntries = std::min<uint32_t>({regEntryCount, maxRegEntries, 2047U});

        uint64_t batOffset = 0;
        uint32_t batLength = 0;
        uint64_t metaOffset = 0;
        uint32_t metaLength = 0;

        for (uint32_t i = 0; i < safeRegEntries; ++i) {
            VhdxRegionEntry entry{};
            std::memcpy(&entry, regionBuf.data() + 16 + static_cast<size_t>(i) * sizeof(VhdxRegionEntry), sizeof(entry));
            if (std::memcmp(entry.guid, VHDX_BAT_GUID, 16) == 0) {
                batOffset = entry.fileOffset;
                batLength = entry.length;
            } else if (std::memcmp(entry.guid, VHDX_METADATA_GUID, 16) == 0) {
                metaOffset = entry.fileOffset;
                metaLength = entry.length;
            }
        }

        constexpr uint32_t MAX_VHDX_META_LENGTH = 16U * 1024U * 1024U;   // 16 MiB
        constexpr uint32_t MAX_VHDX_BAT_LENGTH  = 256U * 1024U * 1024U;  // 256 MiB

        if (batOffset == 0 || metaOffset == 0) {
            if (outError) *outError = "Missing BAT or Metadata region in VHDX";
            return false;
        }
        if (metaLength < sizeof(VhdxMetadataTableHeader) || metaLength > MAX_VHDX_META_LENGTH ||
            metaOffset > fileSize || static_cast<uint64_t>(metaLength) > fileSize - metaOffset) {
            if (outError) *outError = "Invalid or out-of-bounds VHDX metadata region";
            return false;
        }
        if (batLength == 0 || batLength > MAX_VHDX_BAT_LENGTH ||
            batOffset > fileSize || static_cast<uint64_t>(batLength) > fileSize - batOffset) {
            if (outError) *outError = "Invalid or out-of-bounds VHDX BAT region";
            return false;
        }

        // 3. Parse Metadata Region to get Disk Size, Logical Sector Size, and Block Size
        std::vector<uint8_t> metaBuf(metaLength, 0);
        m_File.clear();
        m_File.seekg(static_cast<std::streamoff>(metaOffset), std::ios::beg);
        m_File.read(reinterpret_cast<char*>(metaBuf.data()), static_cast<std::streamsize>(metaBuf.size()));
        if (m_File.gcount() != static_cast<std::streamsize>(metaBuf.size()) ||
            metaBuf.size() < sizeof(VhdxMetadataTableHeader)) {
            if (outError) *outError = "Failed to read VHDX metadata region";
            return false;
        }

        VhdxMetadataTableHeader metaHeader{};
        std::memcpy(&metaHeader, metaBuf.data(), sizeof(metaHeader));
        if (std::memcmp(metaHeader.signature, VHDX_METADATA_SIGNATURE, 8) != 0) {
            if (outError) *outError = "Invalid VHDX metadata signature ('metadata' expected)";
            return false;
        }

        const size_t maxMetaEntries = (metaBuf.size() - sizeof(VhdxMetadataTableHeader)) / sizeof(VhdxMetadataEntry);
        if (metaHeader.entryCount > maxMetaEntries || metaHeader.entryCount > 2047U) {
            if (outError) *outError = "Invalid VHDX metadata entry count";
            return false;
        }

        m_VirtualSize = 0;
        m_BlockSize = 0;
        m_LogicalSectorSize = 512;

        for (uint16_t m = 0; m < metaHeader.entryCount; ++m) {
            VhdxMetadataEntry item{};
            const size_t entryOff = sizeof(VhdxMetadataTableHeader) + static_cast<size_t>(m) * sizeof(VhdxMetadataEntry);
            std::memcpy(&item, metaBuf.data() + entryOff, sizeof(item));

            // 64-bit bounds check kills 32-bit wraparound heap over-read
            const uint64_t itemEnd = static_cast<uint64_t>(item.offset) + static_cast<uint64_t>(item.length);
            if (itemEnd > metaBuf.size()) {
                if (outError) *outError = "Corrupted VHDX metadata item bounds";
                return false;
            }

            const uint8_t* pData = metaBuf.data() + item.offset;
            if (std::memcmp(item.itemId, VHDX_META_DISK_SIZE_GUID, 16) == 0 && item.length >= 8) {
                std::memcpy(&m_VirtualSize, pData, sizeof(m_VirtualSize));
            } else if (std::memcmp(item.itemId, VHDX_META_SECTOR_SIZE_GUID, 16) == 0 && item.length >= 4) {
                std::memcpy(&m_LogicalSectorSize, pData, sizeof(m_LogicalSectorSize));
            } else if (std::memcmp(item.itemId, VHDX_META_FILE_PARAMS_GUID, 16) == 0 && item.length >= 8) {
                std::memcpy(&m_BlockSize, pData, sizeof(m_BlockSize));
            }
        }

        if (m_VirtualSize == 0) {
            if (outError) *outError = "Failed to extract VHDX virtual disk size from metadata";
            return false;
        }
        if (m_LogicalSectorSize != 512 && m_LogicalSectorSize != 4096) {
            if (outError) *outError = "Invalid VHDX logical sector size (must be 512 or 4096)";
            return false;
        }
        if (m_BlockSize < m_LogicalSectorSize || m_BlockSize > (256U * 1024U * 1024U) || !detail::IsPowerOfTwo(m_BlockSize)) {
            if (outError) *outError = "Invalid VHDX block size (must be non-zero power of 2 <= 256 MiB)";
            return false;
        }

        // Calculate Chunk Ratio for VHDX: (1 << 23) * LogicalSectorSize / BlockSize
        m_ChunkRatio = ((static_cast<uint64_t>(1) << 23) * m_LogicalSectorSize) / m_BlockSize;
        if (m_ChunkRatio == 0) {
            if (outError) *outError = "Invalid VHDX chunk ratio (0)";
            return false;
        }

        // 4. Load BAT (Block Allocation Table)
        const size_t totalBatEntries = batLength / sizeof(uint64_t);
        const size_t batReadBytes = totalBatEntries * sizeof(uint64_t);
        m_Bat.resize(totalBatEntries);
        m_File.clear();
        m_File.seekg(static_cast<std::streamoff>(batOffset), std::ios::beg);
        m_File.read(reinterpret_cast<char*>(m_Bat.data()), static_cast<std::streamsize>(batReadBytes));
        if (m_File.gcount() != static_cast<std::streamsize>(batReadBytes)) {
            if (outError) *outError = "Truncated VHDX BAT table";
            return false;
        }

        m_Format = VirtualDiskFormat::VhdxDynamic;
        return true;
    }

    std::filesystem::path m_Path;
    std::ifstream         m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::Unknown};
    uint64_t              m_VirtualSize{0};
    uint32_t              m_BlockSize{33554432};
    uint32_t              m_LogicalSectorSize{512};
    uint64_t              m_ChunkRatio{0};
    std::vector<uint64_t> m_Bat;
};

// ============================================================================
// VDI Implementation (Oracle VirtualBox VDI)
// ============================================================================
class VdiDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<VdiDisk> Open(const std::filesystem::path& path, std::string* outError = nullptr) {
        auto disk = std::unique_ptr<VdiDisk>(new VdiDisk(path));
        if (!disk->Initialize(outError)) return nullptr;
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return m_SectorSize; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }

    void Close() noexcept override {
        if (m_File.is_open()) m_File.close();
    }

    bool ReadBytes(uint64_t byteOffset, size_t length, void* outBuffer) override {
        if (!m_File.is_open() || outBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;

        uint8_t* dst = static_cast<uint8_t*>(outBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;

        // 64-bit overflow-safe clip to virtual size
        const uint64_t avail = m_VirtualSize - currentOffset;
        if (remaining > avail) {
            remaining = static_cast<size_t>(avail);
            std::memset(dst + remaining, 0, length - remaining);
        }

        const uint64_t blockStride = static_cast<uint64_t>(m_BlockSize) + static_cast<uint64_t>(m_BlockExtra);
        while (remaining > 0) {
            const uint64_t blockIdx = currentOffset / m_BlockSize;
            const uint32_t inBlockOffset = static_cast<uint32_t>(currentOffset % m_BlockSize);
            const size_t chunk = std::min<size_t>(remaining, static_cast<size_t>(m_BlockSize - inBlockOffset));

            if (blockIdx >= m_Bat.size() ||
                m_Bat[static_cast<size_t>(blockIdx)] == 0xFFFFFFFFU ||
                m_Bat[static_cast<size_t>(blockIdx)] == 0xFFFFFFFEU) {
                std::memset(dst, 0, chunk);
            } else {
                const uint64_t blockFileOffset = static_cast<uint64_t>(m_OffsetData) +
                    (static_cast<uint64_t>(m_Bat[static_cast<size_t>(blockIdx)]) * blockStride) + inBlockOffset;
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(blockFileOffset), std::ios::beg);
                m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(chunk));
                const std::streamsize got = m_File.gcount();
                if (got < static_cast<std::streamsize>(chunk)) {
                    const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                    std::memset(dst + valid, 0, chunk - valid);
                }
            }

            dst += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        return true;
    }

private:
    explicit VdiDisk(std::filesystem::path path) : m_Path(std::move(path)) {}

    bool Initialize(std::string* outError) {
        m_File.open(m_Path, std::ios::binary);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open VDI file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < sizeof(VdiHeader)) {
            if (outError) *outError = "File too small to be a valid VDI";
            return false;
        }

        VdiHeader hdr{};
        m_File.clear();
        m_File.seekg(0, std::ios::beg);
        m_File.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
        if (m_File.gcount() != static_cast<std::streamsize>(sizeof(hdr)) ||
            hdr.signature != VDI_IMAGE_SIGNATURE) {
            if (outError) *outError = "Invalid VDI image signature (0xBEDA107F expected)";
            return false;
        }

        if (hdr.sectorSize < 512 || hdr.sectorSize > 65536 || !detail::IsPowerOfTwo(hdr.sectorSize)) {
            if (outError) *outError = "Invalid VDI sector size (must be power of 2 in 512..65536)";
            return false;
        }
        if (hdr.blockSize < hdr.sectorSize || hdr.blockSize > (256U * 1024U * 1024U)) {
            if (outError) *outError = "Invalid VDI block size";
            return false;
        }
        if (hdr.blockExtraData > (16U * 1024U * 1024U)) {
            if (outError) *outError = "Invalid VDI blockExtraData size";
            return false;
        }
        if (hdr.diskSize == 0) {
            if (outError) *outError = "Invalid VDI virtual disk size (0)";
            return false;
        }

        m_VirtualSize = hdr.diskSize;
        m_BlockSize = hdr.blockSize;
        m_BlockExtra = hdr.blockExtraData;
        m_OffsetData = hdr.offsetData;
        m_SectorSize = hdr.sectorSize;

        if (hdr.imageType == static_cast<uint32_t>(VdiImageType::NormalFixed)) {
            m_Format = VirtualDiskFormat::VdiFixed;
        } else {
            m_Format = VirtualDiskFormat::VdiDynamic;
        }

        constexpr uint32_t MAX_VDI_BLOCKS = 16U * 1024U * 1024U; // 64 MiB max BAT
        const uint32_t totalBlocks = hdr.totalBlocks;
        if (totalBlocks > MAX_VDI_BLOCKS) {
            if (outError) *outError = "VDI totalBlocks exceeds safety limit";
            return false;
        }

        if (totalBlocks > 0) {
            const uint64_t batBytes = static_cast<uint64_t>(totalBlocks) * sizeof(uint32_t);
            if (hdr.offsetBlocks == 0 || static_cast<uint64_t>(hdr.offsetBlocks) > fileSize ||
                batBytes > fileSize - hdr.offsetBlocks) {
                if (outError) *outError = "Corrupted VDI block allocation table bounds";
                return false;
            }
            m_Bat.resize(totalBlocks);
            m_File.clear();
            m_File.seekg(static_cast<std::streamoff>(hdr.offsetBlocks), std::ios::beg);
            m_File.read(reinterpret_cast<char*>(m_Bat.data()), static_cast<std::streamsize>(batBytes));
            if (m_File.gcount() != static_cast<std::streamsize>(batBytes)) {
                if (outError) *outError = "Truncated VDI block allocation table";
                return false;
            }
        }

        return true;
    }

    std::filesystem::path m_Path;
    std::ifstream         m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::VdiDynamic};
    uint64_t              m_VirtualSize{0};
    uint32_t              m_BlockSize{1048576};
    uint32_t              m_BlockExtra{0};
    uint32_t              m_OffsetData{0};
    uint32_t              m_SectorSize{512};
    std::vector<uint32_t> m_Bat;
};

// ============================================================================
// VMDK Implementation (VMware VMDK Sparse)
// ============================================================================
class VmdkDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<VmdkDisk> Open(const std::filesystem::path& path, std::string* outError = nullptr) {
        auto disk = std::unique_ptr<VmdkDisk>(new VmdkDisk(path));
        if (!disk->Initialize(outError)) return nullptr;
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return 512; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }

    void Close() noexcept override {
        if (m_File.is_open()) m_File.close();
    }

    bool ReadBytes(uint64_t byteOffset, size_t length, void* outBuffer) override {
        if (!m_File.is_open() || outBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;

        uint8_t* dst = static_cast<uint8_t*>(outBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;

        // 64-bit overflow-safe clip to virtual size
        const uint64_t avail = m_VirtualSize - currentOffset;
        if (remaining > avail) {
            remaining = static_cast<size_t>(avail);
            std::memset(dst + remaining, 0, length - remaining);
        }

        const uint64_t grainBytes = m_GrainSizeSectors * 512ULL;
        while (remaining > 0) {
            const uint64_t grainIdx = currentOffset / grainBytes;
            const uint64_t inGrainOffset = currentOffset % grainBytes;
            const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, grainBytes - inGrainOffset));

            const uint64_t gdIdx = grainIdx / m_NumGTEsPerGT;
            const uint64_t gtIdx = grainIdx % m_NumGTEsPerGT;

            uint32_t grainSector = 0;
            if (gdIdx < m_Gd.size() && m_Gd[static_cast<size_t>(gdIdx)] != 0) {
                const uint64_t gtOffset = static_cast<uint64_t>(m_Gd[static_cast<size_t>(gdIdx)]) * 512ULL;
                if (m_CachedGtOffset != gtOffset) {
                    const size_t gtBytes = static_cast<size_t>(m_NumGTEsPerGT) * sizeof(uint32_t);
                    m_CachedGt.assign(m_NumGTEsPerGT, 0);
                    m_File.clear();
                    m_File.seekg(static_cast<std::streamoff>(gtOffset), std::ios::beg);
                    m_File.read(reinterpret_cast<char*>(m_CachedGt.data()), static_cast<std::streamsize>(gtBytes));
                    if (m_File.gcount() == static_cast<std::streamsize>(gtBytes)) {
                        m_CachedGtOffset = gtOffset;
                    } else {
                        m_CachedGt.clear();
                        m_CachedGtOffset = std::numeric_limits<uint64_t>::max();
                    }
                }
                if (gtIdx < m_CachedGt.size()) {
                    grainSector = m_CachedGt[static_cast<size_t>(gtIdx)];
                }
            }

            if (grainSector == 0) {
                std::memset(dst, 0, chunk);
            } else {
                const uint64_t grainFileOffset = (static_cast<uint64_t>(grainSector) * 512ULL) + inGrainOffset;
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(grainFileOffset), std::ios::beg);
                m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(chunk));
                const std::streamsize got = m_File.gcount();
                if (got < static_cast<std::streamsize>(chunk)) {
                    const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                    std::memset(dst + valid, 0, chunk - valid);
                }
            }

            dst += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        return true;
    }

private:
    explicit VmdkDisk(std::filesystem::path path) : m_Path(std::move(path)) {}

    bool Initialize(std::string* outError) {
        m_File.open(m_Path, std::ios::binary);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open VMDK file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < sizeof(VmdkSparseHeader)) {
            if (outError) *outError = "File too small to be a valid VMDK sparse extent";
            return false;
        }

        VmdkSparseHeader hdr{};
        m_File.clear();
        m_File.seekg(0, std::ios::beg);
        m_File.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
        if (m_File.gcount() != static_cast<std::streamsize>(sizeof(hdr)) ||
            hdr.magicNumber != VMDK_SPARSE_MAGIC) {
            if (outError) *outError = "Invalid VMDK sparse magic (0x564d444b expected)";
            return false;
        }

        if (hdr.capacity == 0 || hdr.capacity > (std::numeric_limits<uint64_t>::max() / 512ULL)) {
            if (outError) *outError = "Invalid VMDK capacity (overflow or zero)";
            return false;
        }

        constexpr uint64_t MAX_VMDK_GRAIN_SECTORS = (256ULL * 1024ULL * 1024ULL) / 512ULL; // 256 MiB max grain
        constexpr uint32_t MAX_VMDK_GTES_PER_GT   = 65536U;
        constexpr uint64_t MAX_VMDK_GTS           = 4ULL * 1024ULL * 1024ULL; // 16 MiB max GD

        m_GrainSizeSectors = hdr.grainSize;
        if (m_GrainSizeSectors == 0 || m_GrainSizeSectors > MAX_VMDK_GRAIN_SECTORS) {
            if (outError) *outError = "Invalid VMDK grain size";
            return false;
        }

        m_NumGTEsPerGT = hdr.numGTEsPerGT;
        if (m_NumGTEsPerGT == 0 || m_NumGTEsPerGT > MAX_VMDK_GTES_PER_GT) {
            if (outError) *outError = "Invalid VMDK numGTEsPerGT";
            return false;
        }

        m_VirtualSize = hdr.capacity * 512ULL;
        m_Format = VirtualDiskFormat::VmdkSparse;

        const uint64_t totalGrains = (hdr.capacity / m_GrainSizeSectors) +
                                     ((hdr.capacity % m_GrainSizeSectors) != 0 ? 1ULL : 0ULL);
        const uint64_t totalGTs = (totalGrains / m_NumGTEsPerGT) +
                                  ((totalGrains % m_NumGTEsPerGT) != 0 ? 1ULL : 0ULL);
        if (totalGTs > MAX_VMDK_GTS) {
            if (outError) *outError = "VMDK grain directory exceeds safety limit";
            return false;
        }

        if (hdr.gdOffset > 0 && totalGTs > 0) {
            if (hdr.gdOffset > (std::numeric_limits<uint64_t>::max() / 512ULL)) {
                if (outError) *outError = "Invalid VMDK grain directory offset";
                return false;
            }
            const uint64_t gdByteOffset = hdr.gdOffset * 512ULL;
            const uint64_t gdBytes = totalGTs * sizeof(uint32_t);
            if (gdByteOffset > fileSize || gdBytes > fileSize - gdByteOffset) {
                if (outError) *outError = "VMDK grain directory out of file bounds";
                return false;
            }

            m_Gd.resize(static_cast<size_t>(totalGTs));
            m_File.clear();
            m_File.seekg(static_cast<std::streamoff>(gdByteOffset), std::ios::beg);
            m_File.read(reinterpret_cast<char*>(m_Gd.data()), static_cast<std::streamsize>(gdBytes));
            if (m_File.gcount() != static_cast<std::streamsize>(gdBytes)) {
                if (outError) *outError = "Truncated VMDK grain directory";
                return false;
            }
        }

        return true;
    }

    std::filesystem::path m_Path;
    std::ifstream         m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::VmdkSparse};
    uint64_t              m_VirtualSize{0};
    uint64_t              m_GrainSizeSectors{128};
    uint32_t              m_NumGTEsPerGT{512};
    std::vector<uint32_t> m_Gd;
    std::vector<uint32_t> m_CachedGt;
    uint64_t              m_CachedGtOffset{std::numeric_limits<uint64_t>::max()};
};

// ============================================================================
// QCOW2 Implementation (QEMU Copy-On-Write v2/v3)
// ============================================================================
class Qcow2Disk final : public IVirtualDisk {
public:
    static std::unique_ptr<Qcow2Disk> Open(const std::filesystem::path& path, std::string* outError = nullptr) {
        auto disk = std::unique_ptr<Qcow2Disk>(new Qcow2Disk(path));
        if (!disk->Initialize(outError)) return nullptr;
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return 512; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }

    void Close() noexcept override {
        if (m_File.is_open()) m_File.close();
    }

    bool ReadBytes(uint64_t byteOffset, size_t length, void* outBuffer) override {
        if (!m_File.is_open() || outBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;

        uint8_t* dst = static_cast<uint8_t*>(outBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;

        // 64-bit overflow-safe clip to virtual size
        const uint64_t avail = m_VirtualSize - currentOffset;
        if (remaining > avail) {
            remaining = static_cast<size_t>(avail);
            std::memset(dst + remaining, 0, length - remaining);
        }

        const uint64_t clusterSize = 1ULL << m_ClusterBits;
        const uint64_t l2Entries = 1ULL << (m_ClusterBits - 3);

        while (remaining > 0) {
            const uint64_t clusterIdx = currentOffset / clusterSize;
            const uint32_t inClusterOffset = static_cast<uint32_t>(currentOffset % clusterSize);
            const size_t chunk = std::min<size_t>(remaining, static_cast<size_t>(clusterSize - inClusterOffset));

            const uint64_t l1Idx = clusterIdx / l2Entries;
            const uint64_t l2Idx = clusterIdx % l2Entries;

            uint64_t clusterOffset = 0;
            if (l1Idx < m_L1Table.size()) {
                // Mask off OFLAG_COPIED (bit 63), reserved bits 56-62, and low 9 bits
                const uint64_t l2TableOffset = m_L1Table[static_cast<size_t>(l1Idx)] & QCOW2_L1_OFFSET_MASK;
                if (l2TableOffset != 0) {
                    if (m_CachedL2Offset != l2TableOffset) {
                        const uint64_t l2Bytes = l2Entries * sizeof(uint64_t);
                        m_CachedL2.assign(static_cast<size_t>(l2Entries), 0);
                        m_File.clear();
                        m_File.seekg(static_cast<std::streamoff>(l2TableOffset), std::ios::beg);
                        m_File.read(reinterpret_cast<char*>(m_CachedL2.data()), static_cast<std::streamsize>(l2Bytes));
                        if (m_File.gcount() == static_cast<std::streamsize>(l2Bytes)) {
                            for (auto& entry : m_CachedL2) {
                                entry = SwapBe64(entry);
                            }
                            m_CachedL2Offset = l2TableOffset;
                        } else {
                            m_CachedL2.clear();
                            m_CachedL2Offset = std::numeric_limits<uint64_t>::max();
                        }
                    }
                    if (l2Idx < m_CachedL2.size()) {
                        const uint64_t l2Entry = m_CachedL2[static_cast<size_t>(l2Idx)];
                        // Standard uncompressed, non-zero cluster
                        if ((l2Entry & QCOW2_OFLAG_ZERO) == 0 && (l2Entry & QCOW2_OFLAG_COMPRESSED) == 0) {
                            clusterOffset = l2Entry & QCOW2_L2_OFFSET_MASK;
                        }
                    }
                }
            }

            if (clusterOffset == 0) {
                std::memset(dst, 0, chunk);
            } else {
                const uint64_t fileOffset = clusterOffset + inClusterOffset;
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(fileOffset), std::ios::beg);
                m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(chunk));
                const std::streamsize got = m_File.gcount();
                if (got < static_cast<std::streamsize>(chunk)) {
                    const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                    std::memset(dst + valid, 0, chunk - valid);
                }
            }

            dst += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        return true;
    }

private:
    explicit Qcow2Disk(std::filesystem::path path) : m_Path(std::move(path)) {}

    bool Initialize(std::string* outError) {
        m_File.open(m_Path, std::ios::binary);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open QCOW2 file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < sizeof(Qcow2Header)) {
            if (outError) *outError = "File too small to be a valid QCOW2 image";
            return false;
        }

        Qcow2Header hdr{};
        m_File.clear();
        m_File.seekg(0, std::ios::beg);
        m_File.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
        if (m_File.gcount() != static_cast<std::streamsize>(sizeof(hdr)) ||
            SwapBe32(hdr.magic) != QCOW2_MAGIC) {
            if (outError) *outError = "Invalid QCOW2 magic signature (0x514649fb expected)";
            return false;
        }

        const uint32_t version = SwapBe32(hdr.version);
        if (version != 2 && version != 3) {
            if (outError) *outError = "Unsupported QCOW2 version (expected 2 or 3)";
            return false;
        }

        m_ClusterBits = SwapBe32(hdr.clusterBits);
        if (m_ClusterBits < 9 || m_ClusterBits > 21) {
            if (outError) *outError = "Invalid QCOW2 clusterBits (must be 9..21)";
            return false;
        }

        m_VirtualSize = SwapBe64(hdr.size);
        const uint32_t l1Size = SwapBe32(hdr.l1Size);
        const uint64_t l1Offset = SwapBe64(hdr.l1TableOffset);

        constexpr uint32_t MAX_QCOW2_L1_ENTRIES = 16U * 1024U * 1024U; // 128 MiB cap (prevents 32 GiB DoS)
        if (l1Size > MAX_QCOW2_L1_ENTRIES) {
            if (outError) *outError = "QCOW2 L1 table size exceeds safety limit";
            return false;
        }

        if (l1Size > 0) {
            const uint64_t l1Bytes = static_cast<uint64_t>(l1Size) * sizeof(uint64_t);
            if (l1Offset == 0 || l1Offset > fileSize || l1Bytes > fileSize - l1Offset) {
                if (outError) *outError = "QCOW2 L1 table offset/size out of file bounds";
                return false;
            }
            m_L1Table.resize(l1Size);
            m_File.clear();
            m_File.seekg(static_cast<std::streamoff>(l1Offset), std::ios::beg);
            m_File.read(reinterpret_cast<char*>(m_L1Table.data()), static_cast<std::streamsize>(l1Bytes));
            if (m_File.gcount() != static_cast<std::streamsize>(l1Bytes)) {
                if (outError) *outError = "Truncated QCOW2 L1 table";
                return false;
            }
            for (auto& entry : m_L1Table) {
                entry = SwapBe64(entry);
            }
        }

        m_Format = VirtualDiskFormat::Qcow2;
        return true;
    }

    std::filesystem::path m_Path;
    std::ifstream         m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::Qcow2};
    uint64_t              m_VirtualSize{0};
    uint32_t              m_ClusterBits{16};
    std::vector<uint64_t> m_L1Table;
    std::vector<uint64_t> m_CachedL2;
    uint64_t              m_CachedL2Offset{std::numeric_limits<uint64_t>::max()};
};

namespace detail {

inline std::unique_ptr<IVirtualDisk> TryOpenVmdkFlatDescriptor(const std::filesystem::path& descriptorPath,
                                                               const std::string& content,
                                                               std::string* outError) {
    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        std::string_view line = (nl == std::string::npos)
            ? std::string_view(content).substr(pos)
            : std::string_view(content).substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? content.size() : (nl + 1);

        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.remove_prefix(1);
        }
        if (line.empty() || line.front() == '#') continue;

        auto nextToken = [](std::string_view& sv) -> std::string_view {
            while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
            size_t end = 0;
            while (end < sv.size() && sv[end] != ' ' && sv[end] != '\t') ++end;
            std::string_view tok = sv.substr(0, end);
            sv.remove_prefix(end);
            return tok;
        };

        std::string_view rest = line;
        const std::string_view access = nextToken(rest);
        if (access != "RW" && access != "RDONLY") continue;

        const std::string_view sectorsTok = nextToken(rest);
        uint64_t sectors = 0;
        const auto secRes = std::from_chars(sectorsTok.data(), sectorsTok.data() + sectorsTok.size(), sectors);
        if (secRes.ec != std::errc{} || secRes.ptr != sectorsTok.data() + sectorsTok.size() ||
            sectors == 0 || sectors > (std::numeric_limits<uint64_t>::max() / 512ULL)) {
            continue;
        }

        const std::string_view extentType = nextToken(rest);
        if (extentType != "FLAT" && extentType != "VMFS") continue;

        while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
        if (rest.empty() || rest.front() != '"') continue;
        rest.remove_prefix(1);

        const size_t closeQuote = rest.find('"');
        if (closeQuote == std::string_view::npos) continue;
        const std::string_view extentRel = rest.substr(0, closeQuote);
        rest.remove_prefix(closeQuote + 1);

        if (!IsSafeRelativeExtentPath(extentRel)) {
            if (outError) *outError = "Rejected unsafe VMDK flat extent path";
            return nullptr;
        }

        uint64_t offsetSectors = 0;
        const std::string_view offTok = nextToken(rest);
        if (!offTok.empty()) {
            const auto offRes = std::from_chars(offTok.data(), offTok.data() + offTok.size(), offsetSectors);
            if (offRes.ec != std::errc{} || offRes.ptr != offTok.data() + offTok.size() ||
                offsetSectors > (std::numeric_limits<uint64_t>::max() / 512ULL)) {
                if (outError) *outError = "Invalid VMDK flat extent offset";
                return nullptr;
            }
        }

        const std::filesystem::path flatPath = descriptorPath.parent_path() / std::filesystem::path(extentRel);
        if (!std::filesystem::exists(flatPath)) {
            if (outError) *outError = "VMDK flat extent file not found: " + flatPath.string();
            return nullptr;
        }

        return RawDisk::Open(flatPath, outError, VirtualDiskFormat::VmdkFlat,
                             offsetSectors * 512ULL, sectors * 512ULL);
    }

    if (outError) *outError = "No valid FLAT extent found in VMDK descriptor";
    return nullptr;
}

} // namespace detail

// ============================================================================
// Factory: OpenVirtualDisk
// ============================================================================
inline std::unique_ptr<IVirtualDisk> OpenVirtualDisk(const std::filesystem::path& path, std::string* outError = nullptr) {
    if (!std::filesystem::exists(path)) {
        if (outError) *outError = "File not found: " + path.string();
        return nullptr;
    }

    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open file: " + path.string();
        return nullptr;
    }

    uint64_t sz = 0;
    if (!detail::QueryFileSize(f, sz) || sz == 0) {
        if (outError) *outError = "Virtual disk file is empty or unreadable";
        return nullptr;
    }

    // 1. Check QCOW2 (Big-Endian "QFI\xfb" = 0x514649fb)
    if (sz >= 4) {
        uint32_t magic32 = 0;
        f.clear();
        f.seekg(0, std::ios::beg);
        f.read(reinterpret_cast<char*>(&magic32), 4);
        if (f.gcount() == 4) {
            if (SwapBe32(magic32) == QCOW2_MAGIC) {
                f.close();
                return Qcow2Disk::Open(path, outError);
            }

            // 2. Check VMDK Sparse ("KDMV" = 0x564d444b)
            if (magic32 == VMDK_SPARSE_MAGIC) {
                f.close();
                return VmdkDisk::Open(path, outError);
            }
        }
    }

    // 3. Check VDI (0xBEDA107F at offset 0x40 / 64)
    if (sz >= 0x44) {
        uint32_t vdiSig = 0;
        f.clear();
        f.seekg(0x40, std::ios::beg);
        f.read(reinterpret_cast<char*>(&vdiSig), 4);
        if (f.gcount() == 4 && vdiSig == VDI_IMAGE_SIGNATURE) {
            f.close();
            return VdiDisk::Open(path, outError);
        }
    }

    // 4. Check VHDX file signature ("vhdxfile" at 0)
    char sig[8]{};
    if (sz >= 8) {
        f.clear();
        f.seekg(0, std::ios::beg);
        f.read(sig, 8);
        if (f.gcount() == 8 && std::memcmp(sig, VHDX_FILE_IDENTIFIER, 8) == 0) {
            f.close();
            return VhdxDisk::Open(path, outError);
        }
    }

    // 5. Check VHD (footer at end of file or offset 0)
    if (sz >= 512) {
        f.clear();
        f.seekg(static_cast<std::streamoff>(sz - 512), std::ios::beg);
        f.read(sig, 8);
        if (f.gcount() == 8 && std::memcmp(sig, VHD_COOKIE_FOOTER, 8) == 0) {
            f.close();
            return VhdDisk::Open(path, outError);
        }

        f.clear();
        f.seekg(0, std::ios::beg);
        f.read(sig, 8);
        if (f.gcount() == 8 && std::memcmp(sig, VHD_COOKIE_FOOTER, 8) == 0) {
            f.close();
            return VhdDisk::Open(path, outError);
        }
    }

    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    // 6. Check VMDK Flat text descriptor (<= 64 KiB)
    if (sz <= 65536) {
        std::string text(static_cast<size_t>(sz), '\0');
        f.clear();
        f.seekg(0, std::ios::beg);
        f.read(text.data(), static_cast<std::streamsize>(sz));
        if (f.gcount() == static_cast<std::streamsize>(sz)) {
            const bool hasDescHeader = (text.find("# Disk DescriptorFile") != std::string::npos);
            const bool isVmdkFlatText = hasDescHeader || (ext == ".vmdk" && text.find("FLAT \"") != std::string::npos);
            if (isVmdkFlatText) {
                f.close();
                return detail::TryOpenVmdkFlatDescriptor(path, text, outError);
            }
        }
    }

    // 7. Check Raw Disk Image (.img / .raw)
    if (ext == ".img" || ext == ".raw") {
        f.close();
        return RawDisk::Open(path, outError, VirtualDiskFormat::RawImage);
    }

    if (outError) *outError = "Unsupported virtual disk format or unrecognized signature.";
    return nullptr;
}

} // namespace titanhub::vhd
