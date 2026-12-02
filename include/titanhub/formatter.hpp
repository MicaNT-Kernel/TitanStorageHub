#pragma once

#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include "titanhub/vhd_types.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace titanhub {

// ============================================================================
// Clean-Room Disk Image Formatter
// Safely initializes raw disk images (.img/.raw) with valid on-disk superblocks
// across all 7 Titan filesystems + FAT32 / exFAT.
// ============================================================================
class VolumeFormatter {
public:
    static constexpr uint64_t MIN_IMAGE_SIZE_MB = 1ULL;
    static constexpr uint64_t MAX_IMAGE_SIZE_MB = 16384ULL; // 16 GiB safety cap

    static bool IsBlockedDevicePath(const std::filesystem::path& targetPath) {
        const std::string s = targetPath.string();
        if (s.empty()) return true;
        if (s.rfind("\\\\.\\", 0) == 0 || s.rfind("\\\\?\\", 0) == 0) return true;
        if (s.rfind("/dev/", 0) == 0) return true;
        for (const auto& part : targetPath) {
            if (part == "..") return true;
        }
        return false;
    }

    static bool FormatImage(const std::filesystem::path& targetPath,
                            FsFormat format,
                            const std::string& label,
                            uint64_t sizeMB,
                            std::string& outError) {
        outError.clear();

        if (IsBlockedDevicePath(targetPath)) {
            outError = "Refusing to format raw physical device or unsafe path directly. Choose a disk image file (.img/.raw).";
            return false;
        }
        if (sizeMB < MIN_IMAGE_SIZE_MB || sizeMB > MAX_IMAGE_SIZE_MB) {
            outError = "Image size must be between 1 MB and 16384 MB.";
            return false;
        }

        const uint64_t totalBytes = sizeMB * 1024ULL * 1024ULL;
        const uint64_t totalSectors = totalBytes / 512ULL;

        // Allocate clean 256 KiB header region (covers ZFS Label 0 Uberblock at 0x20000 and Btrfs at 0x10040)
        std::vector<uint8_t> header(262144, 0);
        const std::string safeLabel = label.empty() ? "TITAN_VOL" : label;

        switch (format) {
            case FsFormat::Btrfs: {
                // Btrfs primary superblock at 0x10000; magic "_BHRfS_M" at 0x10040; label at 0x1012F
                std::memcpy(header.data() + 0x10040, "_BHRfS_M", 8);
                uint64_t bytenr = 0x10000ULL;
                std::memcpy(header.data() + 0x10030, &bytenr, sizeof(bytenr));
                std::memcpy(header.data() + 0x10070, &totalBytes, sizeof(totalBytes));
                uint32_t sectorSize = 4096U;
                uint32_t nodeSize = 16384U;
                std::memcpy(header.data() + 0x10090, &sectorSize, sizeof(sectorSize));
                std::memcpy(header.data() + 0x10094, &nodeSize, sizeof(nodeSize));
                uint16_t csumType = 0U; // BTRFS_CSUM_TYPE_CRC32 (Castagnoli CRC32C)
                std::memcpy(header.data() + 0x100C4, &csumType, sizeof(csumType));
                const size_t copyLen = std::min<size_t>(safeLabel.size(), 255);
                std::memcpy(header.data() + 0x1012F, safeLabel.data(), copyLen);
                const uint32_t sbCsum = ComputeCrc32c(header.data() + 0x10020, 0x1000U - 0x20U);
                std::memcpy(header.data() + 0x10000, &sbCsum, sizeof(sbCsum));
                break;
            }
            case FsFormat::ReFS: {
                header[0] = 0x00; header[1] = 0x00; header[2] = 0x00;
                std::memcpy(header.data() + 3, "ReFS", 4);
                std::memcpy(header.data() + 0x18, "FSRS", 4);
                std::memcpy(header.data() + 0x20, &totalSectors, sizeof(totalSectors));
                uint32_t bps = 512U;
                uint32_t spc = 8U;
                std::memcpy(header.data() + 0x28, &bps, sizeof(bps));
                std::memcpy(header.data() + 0x2C, &spc, sizeof(spc));
                header[0x30] = 3U;  // ReFS major version 3
                header[0x31] = 12U; // ReFS minor version 12
                header[510] = 0x55;
                header[511] = 0xAA;
                break;
            }
            case FsFormat::NTFS: {
                header[0] = 0xEB; header[1] = 0x52; header[2] = 0x90;
                std::memcpy(header.data() + 3, "NTFS    ", 8);
                uint16_t bps = 512U;
                std::memcpy(header.data() + 0x0B, &bps, sizeof(bps));
                header[0x0D] = 8; // sectors per cluster (4 KiB)
                header[0x15] = 0xF8; // fixed disk media descriptor
                std::memcpy(header.data() + 0x28, &totalSectors, sizeof(totalSectors));
                header[510] = 0x55;
                header[511] = 0xAA;
                break;
            }
            case FsFormat::ZFS: {
                // ZFS VDEV Label 0: nvlist marker at 0x4000, Uberblock magic 0x00bab10c at 0x20000
                std::memcpy(header.data() + 0x4000, "spa_version", 11);
                uint64_t uberMagic = 0x00bab10cULL;
                uint64_t uberVersion = 5000ULL;
                uint64_t uberTxg = 1ULL;
                std::memcpy(header.data() + 0x20000, &uberMagic, sizeof(uberMagic));
                std::memcpy(header.data() + 0x20008, &uberVersion, sizeof(uberVersion));
                std::memcpy(header.data() + 0x20010, &uberTxg, sizeof(uberTxg));
                break;
            }
            case FsFormat::FAT32: {
                header[0] = 0xEB; header[1] = 0x58; header[2] = 0x90;
                std::memcpy(header.data() + 3, "MSWIN4.1", 8);
                uint16_t bps = 512U;
                std::memcpy(header.data() + 0x0B, &bps, sizeof(bps));
                header[0x0D] = 8; // sectors per cluster
                uint32_t totSec32 = static_cast<uint32_t>(std::min<uint64_t>(totalSectors, 0xFFFFFFFFULL));
                std::memcpy(header.data() + 0x20, &totSec32, sizeof(totSec32));
                char fatLabel[11];
                std::memset(fatLabel, ' ', sizeof(fatLabel));
                for (size_t i = 0; i < std::min<size_t>(safeLabel.size(), 11); ++i) {
                    fatLabel[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(safeLabel[i])));
                }
                std::memcpy(header.data() + 0x47, fatLabel, 11);
                std::memcpy(header.data() + 0x52, "FAT32   ", 8);
                header[510] = 0x55;
                header[511] = 0xAA;
                break;
            }
            case FsFormat::exFAT: {
                header[0] = 0xEB; header[1] = 0x76; header[2] = 0x90;
                std::memcpy(header.data() + 3, "EXFAT   ", 8);
                std::memcpy(header.data() + 0x48, &totalSectors, sizeof(totalSectors));
                header[0x6C] = 9; // 512-byte sector shift
                header[0x6D] = 3; // 8 sectors/cluster shift
                header[510] = 0x55;
                header[511] = 0xAA;
                break;
            }
            case FsFormat::Ext4:
            case FsFormat::Ext3:
            case FsFormat::Ext2: {
                // Ext superblock at offset 0x400 (1024 bytes)
                const uint32_t blocks4k = static_cast<uint32_t>(std::min<uint64_t>(totalBytes / 4096ULL, 0xFFFFFFFFULL));
                uint32_t inodeCount = std::max<uint32_t>(128U, blocks4k / 4U);
                uint32_t logBlockSize = 2U; // 4096 bytes
                uint16_t extMagic = 0xEF53U;
                uint32_t compat = (format == FsFormat::Ext2) ? 0U : 0x0004U; // HAS_JOURNAL
                uint32_t incompat = (format == FsFormat::Ext4) ? 0x0040U : 0U; // EXTENTS
                uint32_t roCompat = (format == FsFormat::Ext4) ? 0x0400U : 0U; // METADATA_CSUM

                std::memcpy(header.data() + 0x400, &inodeCount, sizeof(inodeCount));
                std::memcpy(header.data() + 0x404, &blocks4k, sizeof(blocks4k));
                std::memcpy(header.data() + 0x418, &logBlockSize, sizeof(logBlockSize));
                std::memcpy(header.data() + 0x438, &extMagic, sizeof(extMagic));
                std::memcpy(header.data() + 0x45C, &compat, sizeof(compat));
                std::memcpy(header.data() + 0x460, &incompat, sizeof(incompat));
                std::memcpy(header.data() + 0x464, &roCompat, sizeof(roCompat));
                const size_t copyLen = std::min<size_t>(safeLabel.size(), 16);
                std::memcpy(header.data() + 0x478, safeLabel.data(), copyLen);
                if (format == FsFormat::Ext4) {
                    header[0x575] = 1U; // EXT4_CRC32C_CHKSUM
                    const uint32_t sbCsum = ComputeExt4SuperblockCrc32c(header.data() + 0x400);
                    std::memcpy(header.data() + 0x7FC, &sbCsum, sizeof(sbCsum));
                }
                break;
            }
            case FsFormat::XFS: {
                // XFS v5 superblock at offset 0 (Big-Endian) with Castagnoli CRC32C at 0xE0
                std::memcpy(header.data() + 0, "XFSB", 4);
                const uint32_t blkSizeBe = vhd::SwapBe32(4096U);
                const uint64_t dblocksBe = vhd::SwapBe64(totalBytes / 4096ULL);
                const uint16_t verNumBe = vhd::SwapBe16(0xB4A5U); // XFS v5 (low nibble == 5)
                const uint16_t sectSizeBe = vhd::SwapBe16(512U);
                std::memcpy(header.data() + 4, &blkSizeBe, sizeof(blkSizeBe));
                std::memcpy(header.data() + 8, &dblocksBe, sizeof(dblocksBe));
                std::memcpy(header.data() + 100, &verNumBe, sizeof(verNumBe));
                std::memcpy(header.data() + 102, &sectSizeBe, sizeof(sectSizeBe));
                const size_t copyLen = std::min<size_t>(safeLabel.size(), 12);
                std::memcpy(header.data() + 108, safeLabel.data(), copyLen);
                std::memset(header.data() + 0xE0, 0, 4);
                const uint32_t xfsCrcBe = vhd::SwapBe32(ComputeCrc32c(header.data(), 512U));
                std::memcpy(header.data() + 0xE0, &xfsCrcBe, sizeof(xfsCrcBe));
                break;
            }
            case FsFormat::F2FS: {
                // F2FS superblock at offset 0x400 (1024 bytes, Little-Endian)
                uint32_t f2fsMagic = 0xF2F52010U;
                uint16_t majorVer = 1U;
                uint16_t minorVer = 16U;
                uint32_t logSectorSize = 9U;       // 512 bytes
                uint32_t logSectorsPerBlock = 3U;  // 8 sectors = 4 KiB
                uint32_t logBlockSize = 12U;       // 4096 bytes
                std::memcpy(header.data() + 0x400, &f2fsMagic, sizeof(f2fsMagic));
                std::memcpy(header.data() + 0x404, &majorVer, sizeof(majorVer));
                std::memcpy(header.data() + 0x406, &minorVer, sizeof(minorVer));
                std::memcpy(header.data() + 0x408, &logSectorSize, sizeof(logSectorSize));
                std::memcpy(header.data() + 0x40C, &logSectorsPerBlock, sizeof(logSectorsPerBlock));
                std::memcpy(header.data() + 0x410, &logBlockSize, sizeof(logBlockSize));
                const size_t maxChars = std::min<size_t>(safeLabel.size(), 255);
                for (size_t i = 0; i < maxChars; ++i) {
                    uint16_t ch = static_cast<unsigned char>(safeLabel[i]);
                    std::memcpy(header.data() + 0x47C + i * 2, &ch, sizeof(ch));
                }
                break;
            }
            default:
                outError = "Unsupported filesystem format selected for image initialization.";
                return false;
        }

        std::error_code ec;
        if (targetPath.has_parent_path()) {
            std::filesystem::create_directories(targetPath.parent_path(), ec);
        }

        std::ofstream out(targetPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            outError = "Failed to create output image file: " + targetPath.string();
            return false;
        }

        out.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
        if (!out.good()) {
            outError = "Failed writing superblock header to " + targetPath.string();
            return false;
        }

        // Extend file cleanly to exact totalBytes size
        if (totalBytes > header.size()) {
            out.seekp(static_cast<std::streamoff>(totalBytes - 1ULL), std::ios::beg);
            char zero = 0;
            out.write(&zero, 1);
        }
        out.flush();
        if (!out.good()) {
            outError = "Failed finalizing image capacity for " + targetPath.string();
            return false;
        }
        out.close();

        // Immediate verification via DiskFormatDetector (including superblock CRC32C when present)
        const FsProbeResult verified = DiskFormatDetector::ProbeFile(targetPath.string());
        if (verified.format != format || verified.corruptSuperblock) {
            outError = "Post-format signature/checksum verification failed (expected " +
                       std::string(FsFormatToString(format)) + ", detected " +
                       std::string(FsFormatToString(verified.format)) + ").";
            return false;
        }

        return true;
    }
};

} // namespace titanhub
