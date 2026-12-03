#pragma once

#include "titanhub/types.hpp"
#include <fstream>
#include <vector>
#include <span>
#include <cstring>
#include <cstdint>
#include <string>
#include <filesystem>
#include <algorithm>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace titanhub {

// ============================================================================
// Castagnoli CRC32C (Polynomial 0x1EDC6F41, reflected 0x82F63B78)
// - ComputeCrc32cRaw: Matches Linux kernel crc32c_le(seed, data, len) without
//   final inversion (used by Ext4 METADATA_CSUM superblock checksums).
// - ComputeCrc32c: Standard RFC 3720 / iSCSI / VHDX / XFS v5 / Btrfs CRC32C
//   with initial 0xFFFFFFFF and final bitwise NOT ("123456789" -> 0xE3069283).
// ============================================================================
inline uint32_t ComputeCrc32cRaw(const uint8_t* data, size_t len, uint32_t seed = 0xFFFFFFFFU) noexcept {
    uint32_t crc = seed;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0x82F63B78U & mask);
        }
    }
    return crc;
}

inline uint32_t ComputeCrc32c(const uint8_t* data, size_t len) noexcept {
    return ~ComputeCrc32cRaw(data, len, 0xFFFFFFFFU);
}

// Linux ext4_superblock_csum: crc32c_le(~0U, sb, offsetof(ext4_super_block, s_checksum))
// where offsetof(s_checksum) == 0x3FC (1020 bytes).
inline uint32_t ComputeExt4SuperblockCrc32c(const uint8_t* superblock1024) noexcept {
    return ComputeCrc32cRaw(superblock1024, 0x3FCU, 0xFFFFFFFFU);
}

struct FsProbeResult {
    FsFormat    format{FsFormat::Unknown};
    std::string label;
    std::string versionDetail;
    bool        superblockChecksumPresent{false};
    bool        superblockChecksumValid{true};
    uint32_t    superblockChecksumStored{0};
    uint32_t    superblockChecksumComputed{0};
    bool        corruptSuperblock{false};
    uint32_t    extFeatureCompat{0};
    uint32_t    extFeatureIncompat{0};
    uint32_t    extFeatureRoCompat{0};
};

class DiskFormatDetector {
public:
    static FsProbeResult ProbeBuffer(std::span<const uint8_t> buffer) {
        FsProbeResult res{};
        const size_t bytesRead = buffer.size();

        if (bytesRead < 512) {
            return res;
        }

        // Helper to trim trailing spaces and nulls
        auto cleanLabel = [](const char* src, size_t maxLen) -> std::string {
            size_t len = 0;
            while (len < maxLen && src[len] != '\0') ++len;
            while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\0')) --len;
            return std::string(src, len);
        };

        auto readLe16 = [&](size_t off) noexcept -> uint16_t {
            uint16_t v = 0;
            std::memcpy(&v, buffer.data() + off, sizeof(v));
            return v;
        };
        auto readLe32 = [&](size_t off) noexcept -> uint32_t {
            uint32_t v = 0;
            std::memcpy(&v, buffer.data() + off, sizeof(v));
            return v;
        };
        auto readLe64 = [&](size_t off) noexcept -> uint64_t {
            uint64_t v = 0;
            std::memcpy(&v, buffer.data() + off, sizeof(v));
            return v;
        };
        auto readBe16 = [&](size_t off) noexcept -> uint16_t {
            return static_cast<uint16_t>((static_cast<uint16_t>(buffer[off]) << 8) |
                                         static_cast<uint16_t>(buffer[off + 1]));
        };
        auto readBe32 = [&](size_t off) noexcept -> uint32_t {
            return (static_cast<uint32_t>(buffer[off]) << 24) |
                   (static_cast<uint32_t>(buffer[off + 1]) << 16) |
                   (static_cast<uint32_t>(buffer[off + 2]) << 8) |
                   static_cast<uint32_t>(buffer[off + 3]);
        };

        // 1. Check BitLocker signature: "-FVE-FS-" at offset 0x03
        if (std::memcmp(buffer.data() + 3, "-FVE-FS-", 8) == 0) {
            res.format = FsFormat::BitLocker;
            res.label = "BitLocker Volume";
            res.versionDetail = "BitLocker";
            return res;
        }

        // 2. Check ReFS Signature: "ReFS" at offset 0x03 (ReFS 3.x VBR)
        if (std::memcmp(buffer.data() + 3, "ReFS", 4) == 0) {
            res.format = FsFormat::ReFS;
            res.label = "Resilient Volume";
            const uint8_t majorVer = buffer[0x30];
            const uint8_t minorVer = buffer[0x31];
            if (majorVer >= 1 && majorVer <= 16) {
                res.versionDetail = "ReFS " + std::to_string(static_cast<unsigned>(majorVer)) +
                                    "." + std::to_string(static_cast<unsigned>(minorVer));
            } else {
                res.versionDetail = "ReFS 3.x";
            }
            return res;
        }

        // 3. Check NTFS Signature: "NTFS    " at offset 0x03 (NTFS 3.1)
        if (std::memcmp(buffer.data() + 3, "NTFS    ", 8) == 0) {
            res.format = FsFormat::NTFS;
            res.label = "Local Disk";
            const uint16_t bps = readLe16(0x0B);
            const uint8_t spc = buffer[0x0D];
            const uint64_t totalSectors = readLe64(0x28);
            const bool validBpb = (bps >= 512 && bps <= 4096 && (bps & (bps - 1U)) == 0 &&
                                   spc != 0 && totalSectors > 0 &&
                                   buffer[510] == 0x55 && buffer[511] == 0xAA);
            res.versionDetail = validBpb ? "NTFS 3.1" : "NTFS";
            return res;
        }

        // 4. Check exFAT Signature: "EXFAT   " at offset 0x03
        if (std::memcmp(buffer.data() + 3, "EXFAT   ", 8) == 0) {
            res.format = FsFormat::exFAT;
            res.label = "EXFAT_VOLUME";
            res.versionDetail = "exFAT";
            return res;
        }

        // 5. Check XFS Signature: "XFSB" at offset 0x00 (XFS v4 / XFS v5 with Castagnoli CRC32C)
        if (std::memcmp(buffer.data(), "XFSB", 4) == 0) {
            res.format = FsFormat::XFS;
            if (bytesRead >= 120) {
                res.label = cleanLabel(reinterpret_cast<const char*>(buffer.data() + 108), 12);
            }
            if (res.label.empty()) res.label = "XFS_VOLUME";

            const uint16_t sbVersionNum = readBe16(100);
            const uint16_t xfsVer = static_cast<uint16_t>(sbVersionNum & 0x000FU);
            if (xfsVer == 5U) {
                res.versionDetail = "XFS v5";
                const uint16_t sectSize = readBe16(102);
                const uint32_t storedCrc = readBe32(0xE0);
                if (storedCrc != 0U && sectSize >= 512U && sectSize <= 4096U &&
                    (sectSize & (sectSize - 1U)) == 0U && bytesRead >= sectSize) {
                    std::vector<uint8_t> sbCopy(buffer.data(), buffer.data() + sectSize);
                    std::memset(sbCopy.data() + 0xE0, 0, 4);
                    const uint32_t computedCrc = ComputeCrc32c(sbCopy.data(), sbCopy.size());
                    res.superblockChecksumPresent = true;
                    res.superblockChecksumStored = storedCrc;
                    res.superblockChecksumComputed = computedCrc;
                    res.superblockChecksumValid = (computedCrc == storedCrc);
                    res.corruptSuperblock = !res.superblockChecksumValid;
                }
            } else if (xfsVer == 4U) {
                res.versionDetail = "XFS v4";
            } else {
                res.versionDetail = "XFS";
            }
            return res;
        }

        // 6. Check APFS Container Superblock: "NXSB" at offset 0x20
        if (bytesRead >= 36 && std::memcmp(buffer.data() + 0x20, "NXSB", 4) == 0) {
            res.format = FsFormat::APFS;
            res.label = "APFS_CONTAINER";
            res.versionDetail = "APFS";
            return res;
        }

        // 7. Check FAT32 Signature: "FAT32   " at offset 0x52
        if (bytesRead >= 90 && std::memcmp(buffer.data() + 0x52, "FAT32   ", 8) == 0) {
            res.format = FsFormat::FAT32;
            res.label = cleanLabel(reinterpret_cast<const char*>(buffer.data() + 0x47), 11);
            if (res.label.empty()) res.label = "FAT32_VOLUME";
            res.versionDetail = "FAT32";
            return res;
        }

        // 8. Check FAT16 / FAT12 Signature: "FAT16   " or "FAT12   " at offset 0x36
        if (bytesRead >= 62 && (std::memcmp(buffer.data() + 0x36, "FAT16   ", 8) == 0 ||
                                std::memcmp(buffer.data() + 0x36, "FAT12   ", 8) == 0)) {
            res.format = FsFormat::FAT16;
            res.label = cleanLabel(reinterpret_cast<const char*>(buffer.data() + 0x2B), 11);
            if (res.label.empty()) res.label = "FAT_VOLUME";
            res.versionDetail = "FAT16";
            return res;
        }

        // 9. Check F2FS Superblock Magic: 0xF2F52010 (LE) at offset 0x400 (primary) or 0x1400 (backup)
        auto probeF2fsAt = [&](size_t sbOff) -> bool {
            if (bytesRead < sbOff + 4) return false;
            if (readLe32(sbOff) != 0xF2F52010U) return false;
            res.format = FsFormat::F2FS;
            if (bytesRead >= sbOff + 8) {
                const uint16_t maj = readLe16(sbOff + 4);
                const uint16_t min = readLe16(sbOff + 6);
                if (maj > 0) {
                    res.versionDetail = "F2FS v" + std::to_string(maj) + "." + std::to_string(min);
                } else {
                    res.versionDetail = "F2FS";
                }
            } else {
                res.versionDetail = "F2FS";
            }
            // F2FS volume_name is UTF-16LE at superblock+0x7C, up to 512 bytes (256 code units)
            if (bytesRead >= sbOff + 0x7C + 2) {
                const size_t maxUnits = std::min<size_t>(256, (bytesRead - (sbOff + 0x7C)) / 2);
                std::string extracted;
                extracted.reserve(32);
                for (size_t u = 0; u < maxUnits; ++u) {
                    const uint16_t ch = readLe16(sbOff + 0x7C + u * 2);
                    if (ch == 0) break;
                    if (ch >= 0x20 && ch <= 0x7E) {
                        extracted.push_back(static_cast<char>(ch));
                    }
                }
                while (!extracted.empty() && extracted.back() == ' ') extracted.pop_back();
                res.label = std::move(extracted);
            }
            if (res.label.empty()) res.label = "F2FS_VOLUME";
            return true;
        };
        if (probeF2fsAt(0x400) || probeF2fsAt(0x1400)) {
            return res;
        }

        // 10. Check HFS+ Volume Header Magic: "H+" or "HX" at offset 1024 (0x400)
        if (bytesRead >= 0x404 && buffer[0x400] == 'H' &&
            (buffer[0x401] == '+' || buffer[0x401] == 'X')) {
            res.format = FsFormat::HFSPlus;
            res.label = "HFSPLUS_VOLUME";
            res.versionDetail = (buffer[0x401] == 'X') ? "HFSX" : "HFS+";
            return res;
        }

        // 11. Check Ext2/Ext3/Ext4 Superblock Magic: 0xEF53 at offset 1080 (0x438)
        //     with full feature flag distinction and Castagnoli CRC32C METADATA_CSUM validation
        if (bytesRead >= 0x440) {
            const uint16_t extMagic = readLe16(0x438);
            if (extMagic == 0xEF53U) {
                if (bytesRead >= 0x488) {
                    res.label = cleanLabel(reinterpret_cast<const char*>(buffer.data() + 0x478), 16);
                }
                if (res.label.empty()) res.label = "EXT_VOLUME";

                uint32_t compatFeatures = 0;
                uint32_t incompatFeatures = 0;
                uint32_t roCompatFeatures = 0;
                if (bytesRead >= 0x460) compatFeatures = readLe32(0x45C);
                if (bytesRead >= 0x464) incompatFeatures = readLe32(0x460);
                if (bytesRead >= 0x468) roCompatFeatures = readLe32(0x464);

                res.extFeatureCompat = compatFeatures;
                res.extFeatureIncompat = incompatFeatures;
                res.extFeatureRoCompat = roCompatFeatures;

                constexpr uint32_t kExt3CompatHasJournal   = 0x00000004U;
                constexpr uint32_t kExt4IncompatExtents    = 0x00000040U;
                constexpr uint32_t kExt4Incompat64Bit      = 0x00000080U;
                constexpr uint32_t kExt4IncompatMmp        = 0x00000100U;
                constexpr uint32_t kExt4IncompatFlexBg     = 0x00000200U;
                constexpr uint32_t kExt4IncompatEaInode    = 0x00000400U;
                constexpr uint32_t kExt4IncompatCsumSeed   = 0x00002000U;
                constexpr uint32_t kExt4IncompatLargeDir   = 0x00004000U;
                constexpr uint32_t kExt4IncompatInlineData = 0x00008000U;
                constexpr uint32_t kExt4IncompatEncrypt    = 0x00010000U;
                constexpr uint32_t kExt4IncompatMask =
                    kExt4IncompatExtents | kExt4Incompat64Bit | kExt4IncompatMmp |
                    kExt4IncompatFlexBg | kExt4IncompatEaInode | kExt4IncompatCsumSeed |
                    kExt4IncompatLargeDir | kExt4IncompatInlineData | kExt4IncompatEncrypt;

                constexpr uint32_t kExt4RoCompatHugeFile     = 0x00000008U;
                constexpr uint32_t kExt4RoCompatGdtCsum      = 0x00000010U;
                constexpr uint32_t kExt4RoCompatDirNlink     = 0x00000020U;
                constexpr uint32_t kExt4RoCompatExtraIsize   = 0x00000040U;
                constexpr uint32_t kExt4RoCompatMetadataCsum = 0x00000400U;
                constexpr uint32_t kExt4RoCompatMask =
                    kExt4RoCompatHugeFile | kExt4RoCompatGdtCsum | kExt4RoCompatDirNlink |
                    kExt4RoCompatExtraIsize | kExt4RoCompatMetadataCsum;

                if ((incompatFeatures & kExt4IncompatMask) != 0U ||
                    (roCompatFeatures & kExt4RoCompatMask) != 0U) {
                    res.format = FsFormat::Ext4;
                    res.versionDetail = "ext4";

                    // Validate real Castagnoli CRC32C superblock checksum when METADATA_CSUM (0x400) is set
                    if ((roCompatFeatures & kExt4RoCompatMetadataCsum) != 0U) {
                        res.superblockChecksumPresent = true;
                        if (bytesRead >= 0x800U) {
                            const uint8_t csumType = buffer[0x575]; // s_checksum_type (1 = EXT4_CRC32C_CHKSUM)
                            const uint32_t storedCsum = readLe32(0x7FC); // s_checksum at sb+0x3FC
                            const uint32_t computedCsum = ComputeExt4SuperblockCrc32c(buffer.data() + 0x400);
                            res.superblockChecksumStored = storedCsum;
                            res.superblockChecksumComputed = computedCsum;
                            res.superblockChecksumValid = ((csumType == 1U || csumType == 0U) &&
                                                           storedCsum == computedCsum);
                            res.corruptSuperblock = !res.superblockChecksumValid;
                            res.versionDetail = res.superblockChecksumValid
                                ? "ext4 (METADATA_CSUM CRC32C valid)"
                                : "ext4 (CORRUPT METADATA_CSUM CRC32C)";
                        } else {
                            // Truncated superblock cannot validate METADATA_CSUM
                            res.superblockChecksumValid = false;
                            res.corruptSuperblock = true;
                            res.versionDetail = "ext4 (TRUNCATED METADATA_CSUM superblock)";
                        }
                    }
                } else if ((compatFeatures & kExt3CompatHasJournal) != 0U) {
                    res.format = FsFormat::Ext3;
                    res.versionDetail = "ext3";
                } else {
                    res.format = FsFormat::Ext2;
                    res.versionDetail = "ext2";
                }
                return res;
            }
        }

        // 12. Check Linux Swap Signature at offset 4086 (0xFF6)
        if (bytesRead >= 4096) {
            if (std::memcmp(buffer.data() + 4086, "SWAPSPACE2", 10) == 0 ||
                std::memcmp(buffer.data() + 4086, "SWAP-SPACE", 10) == 0) {
                res.format = FsFormat::LinuxSwap;
                res.label = "SWAP";
                res.versionDetail = "Linux Swap";
                return res;
            }
        }

        // 13. Check ISO 9660 & UDF Volume Descriptors at sector 16 (0x8000)
        if (bytesRead >= 0x8028) {
            if (std::memcmp(buffer.data() + 0x8001, "CD001", 5) == 0) {
                res.format = FsFormat::ISO9660;
                if (bytesRead >= 0x8048) {
                    res.label = cleanLabel(reinterpret_cast<const char*>(buffer.data() + 0x8028), 32);
                }
                if (res.label.empty()) res.label = "ISO_IMAGE";
                res.versionDetail = "ISO 9660";
                return res;
            }
            if (std::memcmp(buffer.data() + 0x8001, "BEA01", 5) == 0 ||
                std::memcmp(buffer.data() + 0x8001, "NSR02", 5) == 0 ||
                std::memcmp(buffer.data() + 0x8001, "NSR03", 5) == 0) {
                res.format = FsFormat::UDF;
                res.label = "UDF_VOLUME";
                res.versionDetail = "UDF";
                return res;
            }
        }
        if (bytesRead >= 0x9006) {
            if (std::memcmp(buffer.data() + 0x9001, "NSR02", 5) == 0 ||
                std::memcmp(buffer.data() + 0x9001, "NSR03", 5) == 0) {
                res.format = FsFormat::UDF;
                res.label = "UDF_VOLUME";
                res.versionDetail = "UDF";
                return res;
            }
        }

        // 14. Check Btrfs Signature: "_BHRfS_M" at offset 0x10040 (64 KiB + 64 bytes)
        if (bytesRead >= 0x10048) {
            if (std::memcmp(buffer.data() + 0x10040, "_BHRfS_M", 8) == 0) {
                res.format = FsFormat::Btrfs;
                res.versionDetail = "Btrfs";
                if (bytesRead >= 0x1012F + 256) {
                    char labelBuf[257]{0};
                    std::memcpy(labelBuf, buffer.data() + 0x1012F, 256);
                    res.label = cleanLabel(labelBuf, 256);
                }
                if (res.label.empty()) res.label = "Btrfs";

                // Verify Castagnoli CRC32C over bytes [0x20..0xFFF] of 4 KiB superblock when populated
                if (bytesRead >= 0x11000) {
                    const uint16_t csumType = readLe16(0x100C4);
                    const uint32_t storedCsum = readLe32(0x10000);
                    if (csumType == 0U && storedCsum != 0U) {
                        const uint32_t computedCsum = ComputeCrc32c(buffer.data() + 0x10020, 0x1000U - 0x20U);
                        res.superblockChecksumPresent = true;
                        res.superblockChecksumStored = storedCsum;
                        res.superblockChecksumComputed = computedCsum;
                        res.superblockChecksumValid = (computedCsum == storedCsum);
                        res.corruptSuperblock = !res.superblockChecksumValid;
                        res.versionDetail = res.superblockChecksumValid
                            ? "Btrfs (CRC32C valid)"
                            : "Btrfs (CORRUPT CRC32C)";
                    }
                }
                return res;
            }
        }

        // 15. Check ZFS VDEV Label / Uberblock Magic
        for (size_t off = 0; bytesRead >= 8 && off <= bytesRead - 8; off += 512) {
            const uint64_t val = readLe64(off);
            const bool isUberblockLe = (val == 0x00bab10cULL);
            const bool isUberblockBe = (val == 0x0cb1ba0000000000ULL);
            const bool isUberblockMagic = isUberblockLe || isUberblockBe;
            const bool isZfsPoolStr = (std::memcmp(buffer.data() + off, "zfs_pool", 8) == 0);
            const bool isSpaVersionStr = (bytesRead >= 11 && off <= bytesRead - 11 &&
                                          std::memcmp(buffer.data() + off, "spa_version", 11) == 0);
            if (isUberblockMagic || isZfsPoolStr || isSpaVersionStr) {
                res.format = FsFormat::ZFS;
                res.label = "ZFS Pool";
                if (isUberblockMagic && bytesRead >= 16 && off <= bytesRead - 16) {
                    uint64_t ubVer = readLe64(off + 8);
                    if (isUberblockBe) {
                        ubVer = ((ubVer >> 56) & 0x00000000000000FFULL) |
                                ((ubVer >> 40) & 0x000000000000FF00ULL) |
                                ((ubVer >> 24) & 0x0000000000FF0000ULL) |
                                ((ubVer >> 8)  & 0x00000000FF000000ULL) |
                                ((ubVer << 8)  & 0x000000FF00000000ULL) |
                                ((ubVer << 24) & 0x0000FF0000000000ULL) |
                                ((ubVer << 40) & 0x00FF000000000000ULL) |
                                ((ubVer << 56) & 0xFF00000000000000ULL);
                    }
                    res.versionDetail = (ubVer > 0 && ubVer <= 5000ULL)
                        ? ("ZFS (SPA v" + std::to_string(ubVer) + ")")
                        : "ZFS";
                } else {
                    res.versionDetail = "ZFS";
                }
                return res;
            }
        }

        return res;
    }

    static FsFormat DetectFormatFromBuffer(std::span<const uint8_t> buffer, std::string* outLabel = nullptr) {
        FsProbeResult res = ProbeBuffer(buffer);
        if (outLabel) *outLabel = std::move(res.label);
        return res.format;
    }

    static FsProbeResult ProbeFile(const std::string& path, uint64_t* outTotalBytes = nullptr) {
        FsProbeResult res{};
        if (outTotalBytes) *outTotalBytes = 0;

        std::vector<uint8_t> buffer(262144, 0); // 256 KiB buffer (covers ZFS Label 0 Uberblocks at 0x20000)
        size_t bytesRead = 0;

#ifdef _WIN32
        HANDLE hFile = CreateFileA(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS,
            nullptr
        );
        if (hFile == INVALID_HANDLE_VALUE) {
            return res;
        }

        DWORD readBytes = 0;
        if (ReadFile(hFile, buffer.data(), static_cast<DWORD>(buffer.size()), &readBytes, nullptr)) {
            bytesRead = readBytes;
        }

        if (outTotalBytes) {
            LARGE_INTEGER liSize;
            if (GetFileSizeEx(hFile, &liSize)) {
                *outTotalBytes = static_cast<uint64_t>(liSize.QuadPart);
            }
        }
        CloseHandle(hFile);
#else
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec)) {
            return res;
        }
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) return res;

        file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        bytesRead = static_cast<size_t>(file.gcount());

        if (outTotalBytes) {
            file.clear();
            file.seekg(0, std::ios::end);
            const std::streampos endPos = file.tellg();
            if (endPos >= 0) {
                *outTotalBytes = static_cast<uint64_t>(endPos);
            }
        }
#endif

        if (bytesRead < 512) {
            return res;
        }

        buffer.resize(bytesRead);
        return ProbeBuffer(buffer);
    }

    static FsFormat DetectFormat(const std::string& path, std::string* outLabel = nullptr, uint64_t* outTotalBytes = nullptr) {
        FsProbeResult res = ProbeFile(path, outTotalBytes);
        if (outLabel) *outLabel = std::move(res.label);
        return res.format;
    }
};

} // namespace titanhub
