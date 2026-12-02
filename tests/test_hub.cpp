#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include "titanhub/compression.hpp"
#include "titanhub/ipc_manager.hpp"
#include "titanhub/virtual_disk.hpp"
#include "titanhub/vdisk_session.hpp"
#include "titanhub/formatter.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <cassert>
#include <vector>
#include <string>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <thread>

namespace fs = std::filesystem;

static int g_failures = 0;
static int g_passed = 0;

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[-] ASSERTION FAILED: " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            g_failures++; \
        } else { \
            std::cout << "[+] PASSED: " << msg << "\n"; \
            g_passed++; \
        } \
    } while (0)

void TestFormatStrings() {
    std::cout << "\n=== TestFormatStrings ===\n";
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::ZFS)) == "ZFS", "ZFS name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::ReFS)) == "ReFS v3.12", "ReFS name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::NTFS)) == "NTFS", "NTFS name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::Btrfs)) == "Btrfs", "Btrfs name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::FAT32)) == "FAT32", "FAT32 name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::exFAT)) == "exFAT", "exFAT name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::Ext4)) == "ext4", "ext4 name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::Ext3)) == "ext3", "ext3 name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::Ext2)) == "ext2", "ext2 name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::XFS)) == "XFS", "XFS name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::F2FS)) == "F2FS", "F2FS name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::APFS)) == "APFS", "APFS name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::HFSPlus)) == "HFS+", "HFS+ name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::ISO9660)) == "ISO 9660", "ISO9660 name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::UDF)) == "UDF", "UDF name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::BitLocker)) == "BitLocker", "BitLocker name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::LinuxSwap)) == "Linux Swap", "Linux Swap name");
    TEST_ASSERT(std::string(titanhub::FsFormatToString(titanhub::FsFormat::Unknown)) == "Unknown", "Unknown name");

    TEST_ASSERT(std::wstring(titanhub::FsFormatToWString(titanhub::FsFormat::ZFS)) == L"ZFS", "ZFS wname");
    TEST_ASSERT(std::wstring(titanhub::FsFormatToWString(titanhub::FsFormat::Btrfs)) == L"Btrfs", "Btrfs wname");
    TEST_ASSERT(std::wstring(titanhub::FsFormatToWString(titanhub::FsFormat::Ext4)) == L"ext4", "ext4 wname");
}

void TestParseFsFormatString() {
    std::cout << "\n=== TestParseFsFormatString ===\n";
    TEST_ASSERT(titanhub::ParseFsFormatString("NTFS") == titanhub::FsFormat::NTFS, "Parse NTFS");
    TEST_ASSERT(titanhub::ParseFsFormatString("ntfs") == titanhub::FsFormat::NTFS, "Parse ntfs lowercase");
    TEST_ASSERT(titanhub::ParseFsFormatString("ReFS") == titanhub::FsFormat::ReFS, "Parse ReFS");
    TEST_ASSERT(titanhub::ParseFsFormatString("FAT32") == titanhub::FsFormat::FAT32, "Parse FAT32");
    TEST_ASSERT(titanhub::ParseFsFormatString("exFAT") == titanhub::FsFormat::exFAT, "Parse exFAT");
    TEST_ASSERT(titanhub::ParseFsFormatString("BTRFS") == titanhub::FsFormat::Btrfs, "Parse BTRFS");
    TEST_ASSERT(titanhub::ParseFsFormatString("ZFS") == titanhub::FsFormat::ZFS, "Parse ZFS");
    TEST_ASSERT(titanhub::ParseFsFormatString("EXT4") == titanhub::FsFormat::Ext4, "Parse EXT4");
    TEST_ASSERT(titanhub::ParseFsFormatString("ext4") == titanhub::FsFormat::Ext4, "Parse ext4");
    TEST_ASSERT(titanhub::ParseFsFormatString("XFS") == titanhub::FsFormat::XFS, "Parse XFS");
    TEST_ASSERT(titanhub::ParseFsFormatString("CDFS") == titanhub::FsFormat::ISO9660, "Parse CDFS");
    TEST_ASSERT(titanhub::ParseFsFormatString("UDF") == titanhub::FsFormat::UDF, "Parse UDF");
    TEST_ASSERT(titanhub::ParseFsFormatString("RandomNonexistentFS") == titanhub::FsFormat::Unknown, "Parse Unknown");
}

void TestDiskFormatDetector() {
    std::cout << "\n=== TestDiskFormatDetector ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);

    // 1. Test Btrfs
    {
        fs::path p = tempDir / "test_btrfs.img";
        std::vector<uint8_t> buf(131072, 0);
        std::memcpy(buf.data() + 0x10040, "_BHRfS_M", 8);
        const char* label = "TITAN_ROOT";
        std::memcpy(buf.data() + 0x1012F, label, std::strlen(label));

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        uint64_t outSize = 0;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel, &outSize);
        TEST_ASSERT(fmt == titanhub::FsFormat::Btrfs, "Btrfs format detection");
        TEST_ASSERT(outLabel == "TITAN_ROOT", "Btrfs label extraction");
        TEST_ASSERT(outSize == 131072, "Btrfs file size detection");
        fs::remove(p);
    }

    // 2. Test ReFS
    {
        fs::path p = tempDir / "test_refs.img";
        std::vector<uint8_t> buf(4096, 0);
        std::memcpy(buf.data() + 3, "ReFS", 4);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::ReFS, "ReFS format detection");
        TEST_ASSERT(outLabel == "Resilient Volume", "ReFS label");
        fs::remove(p);
    }

    // 3. Test NTFS
    {
        fs::path p = tempDir / "test_ntfs.img";
        std::vector<uint8_t> buf(4096, 0);
        std::memcpy(buf.data() + 3, "NTFS    ", 8);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::NTFS, "NTFS format detection");
        TEST_ASSERT(outLabel == "Local Disk", "NTFS label");
        fs::remove(p);
    }

    // 4. Test exFAT
    {
        fs::path p = tempDir / "test_exfat.img";
        std::vector<uint8_t> buf(4096, 0);
        std::memcpy(buf.data() + 3, "EXFAT   ", 8);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::exFAT, "exFAT format detection");
        TEST_ASSERT(outLabel == "EXFAT_VOLUME", "exFAT label");
        fs::remove(p);
    }

    // 5. Test FAT32
    {
        fs::path p = tempDir / "test_fat32.img";
        std::vector<uint8_t> buf(4096, 0);
        std::memcpy(buf.data() + 0x52, "FAT32   ", 8);
        std::memcpy(buf.data() + 0x47, "MY_USB_DISK", 11);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::FAT32, "FAT32 format detection");
        TEST_ASSERT(outLabel == "MY_USB_DISK", "FAT32 label");
        fs::remove(p);
    }

    // 6. Test Ext4
    {
        fs::path p = tempDir / "test_ext4.img";
        std::vector<uint8_t> buf(4096, 0);
        uint16_t magic = 0xEF53;
        std::memcpy(buf.data() + 0x438, &magic, 2);
        uint32_t incompat = 0x0040; // EXT4_FEATURE_INCOMPAT_EXTENTS
        std::memcpy(buf.data() + 0x460, &incompat, 4);
        std::memcpy(buf.data() + 0x478, "Ubuntu_Root", 11);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::Ext4, "Ext4 format detection");
        TEST_ASSERT(outLabel == "Ubuntu_Root", "Ext4 label");
        fs::remove(p);
    }

    // 7. Test XFS
    {
        fs::path p = tempDir / "test_xfs.img";
        std::vector<uint8_t> buf(4096, 0);
        std::memcpy(buf.data(), "XFSB", 4);
        std::memcpy(buf.data() + 108, "DataStore", 9);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::XFS, "XFS format detection");
        TEST_ASSERT(outLabel == "DataStore", "XFS label");
        fs::remove(p);
    }

    // 8. Test F2FS
    {
        fs::path p = tempDir / "test_f2fs.img";
        std::vector<uint8_t> buf(4096, 0);
        uint32_t magic = 0xF2F52010U;
        std::memcpy(buf.data() + 0x400, &magic, 4);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::F2FS, "F2FS format detection");
        fs::remove(p);
    }

    // 9. Test APFS
    {
        fs::path p = tempDir / "test_apfs.img";
        std::vector<uint8_t> buf(4096, 0);
        std::memcpy(buf.data() + 0x20, "NXSB", 4);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::APFS, "APFS format detection");
        fs::remove(p);
    }

    // 10. Test ISO 9660
    {
        fs::path p = tempDir / "test_iso.iso";
        std::vector<uint8_t> buf(65536, 0);
        std::memcpy(buf.data() + 0x8001, "CD001", 5);
        std::memcpy(buf.data() + 0x8028, "LINUX_INSTALLER", 15);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::ISO9660, "ISO 9660 format detection");
        TEST_ASSERT(outLabel == "LINUX_INSTALLER", "ISO 9660 label");
        fs::remove(p);
    }

    // 11. Test BitLocker
    {
        fs::path p = tempDir / "test_bitlocker.img";
        std::vector<uint8_t> buf(4096, 0);
        std::memcpy(buf.data() + 3, "-FVE-FS-", 8);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::BitLocker, "BitLocker format detection");
        fs::remove(p);
    }

    // 12. Test ZFS
    {
        fs::path p = tempDir / "test_zfs.img";
        std::vector<uint8_t> buf(4096, 0);
        std::memcpy(buf.data() + 512, "zfs_pool", 8);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        std::string outLabel;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string(), &outLabel);
        TEST_ASSERT(fmt == titanhub::FsFormat::ZFS, "ZFS format detection");
        TEST_ASSERT(outLabel == "ZFS Pool", "ZFS label");
        fs::remove(p);
    }

    // 13. Test Unknown & Missing File
    {
        fs::path p = tempDir / "test_unknown.img";
        std::vector<uint8_t> buf(4096, 0xAA);

        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(buf.data()), buf.size());
        f.close();

        auto fmt = titanhub::DiskFormatDetector::DetectFormat(p.string());
        TEST_ASSERT(fmt == titanhub::FsFormat::Unknown, "Unknown format detection");
        fs::remove(p);

        auto fmtMissing = titanhub::DiskFormatDetector::DetectFormat((tempDir / "missing.img").string());
        TEST_ASSERT(fmtMissing == titanhub::FsFormat::Unknown, "Missing file returns Unknown");
    }

    fs::remove_all(tempDir);
}

void TestCompressionRLE() {
    std::cout << "\n=== TestCompressionRLE ===\n";
    // 1. All zero buffer
    {
        std::vector<uint8_t> zeros(65536, 0);
        std::vector<uint8_t> comp;
        size_t cSize = titanhub::CompressionEngine::CompressRLE(zeros, comp);
        TEST_ASSERT(cSize == 9, "RLE all-zero size is 9 bytes");
        TEST_ASSERT(comp[0] == 0xFF, "RLE all-zero flag header");

        std::vector<uint8_t> decomp(65536, 0xCC);
        bool ok = titanhub::CompressionEngine::DecompressRLE(comp, decomp);
        TEST_ASSERT(ok, "RLE decompress success");
        TEST_ASSERT(titanhub::CompressionEngine::IsAllZero(decomp), "RLE decompressed is all zero");
    }

    // 2. Pattern data
    {
        std::vector<uint8_t> src;
        for (int i = 0; i < 50; ++i) src.push_back('A');
        for (int i = 0; i < 80; ++i) src.push_back('B');
        for (int i = 0; i < 10; ++i) src.push_back('C');

        std::vector<uint8_t> comp;
        size_t cSize = titanhub::CompressionEngine::CompressRLE(src, comp);
        TEST_ASSERT(cSize == 6, "RLE pattern compressed to 6 bytes");

        std::vector<uint8_t> decomp(src.size(), 0);
        bool ok = titanhub::CompressionEngine::DecompressRLE(comp, decomp);
        TEST_ASSERT(ok, "RLE pattern decompressed ok");
        TEST_ASSERT(decomp == src, "RLE pattern content match");
    }

    // 3. Empty buffer
    {
        std::vector<uint8_t> src;
        std::vector<uint8_t> comp;
        size_t cSize = titanhub::CompressionEngine::CompressRLE(src, comp);
        TEST_ASSERT(cSize == 0, "RLE empty input produces 0 output");
    }
}

void TestCompressionLZ4() {
    std::cout << "\n=== TestCompressionLZ4 ===\n";
    // 1. Highly compressible repetitive text
    {
        std::string phrase = "TitanStorageHub Unified Control Center for ZFS, ReFS, NTFS, and Btrfs on Windows. ";
        std::vector<uint8_t> src;
        for (int i = 0; i < 100; ++i) {
            src.insert(src.end(), phrase.begin(), phrase.end());
        }

        std::vector<uint8_t> comp;
        size_t cSize = titanhub::CompressionEngine::CompressLZ4(src, comp);
        TEST_ASSERT(cSize > 0 && cSize < src.size(), "LZ4 compressed size smaller than source");

        std::vector<uint8_t> decomp(src.size(), 0);
        bool ok = titanhub::CompressionEngine::DecompressLZ4(comp, decomp);
        TEST_ASSERT(ok, "LZ4 decompression succeeded");
        TEST_ASSERT(decomp == src, "LZ4 decompressed data equals original");
    }

    // 2. Pseudo-random data
    {
        std::vector<uint8_t> src(16384);
        std::mt19937 rng(42);
        for (auto& b : src) b = static_cast<uint8_t>(rng() & 0xFF);

        std::vector<uint8_t> comp;
        size_t cSize = titanhub::CompressionEngine::CompressLZ4(src, comp);
        TEST_ASSERT(cSize > 0, "LZ4 compressed random data");

        std::vector<uint8_t> decomp(src.size(), 0);
        bool ok = titanhub::CompressionEngine::DecompressLZ4(comp, decomp);
        TEST_ASSERT(ok, "LZ4 random decompress succeeded");
        TEST_ASSERT(decomp == src, "LZ4 random data matches");
    }
}

void TestTypesAndTelemetry() {
    std::cout << "\n=== TestTypesAndTelemetry ===\n";

    titanhub::VolumeInfo vol;
    vol.format = titanhub::FsFormat::Btrfs;
    vol.label = "DATA_POOL";
    vol.driveType = "Fixed SSD/HDD";
    vol.totalBytes = 100ULL * 1024 * 1024 * 1024;
    vol.usedBytes = 40ULL * 1024 * 1024 * 1024;
    vol.mountedDriveLetter = "T:";
    vol.activeSubvolume = "@home";
    vol.isMounted = true;
    vol.isPhysical = true;

    TEST_ASSERT(vol.format == titanhub::FsFormat::Btrfs, "VolumeInfo format");
    TEST_ASSERT(vol.driveType == "Fixed SSD/HDD", "VolumeInfo driveType");
    TEST_ASSERT(vol.mountedDriveLetter == "T:", "VolumeInfo drive letter");
    TEST_ASSERT(vol.activeSubvolume == "@home", "VolumeInfo subvolume");
    TEST_ASSERT(vol.isMounted && vol.isPhysical, "VolumeInfo flags");
}

void TestVirtualDiskVhdFixed() {
    std::cout << "\n=== TestVirtualDiskVhdFixed ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);
    fs::path vhdPath = tempDir / "test_fixed.vhd";

    constexpr uint64_t VIRTUAL_SIZE = 1048576; // 1 MB
    std::vector<uint8_t> diskData(VIRTUAL_SIZE + 512, 0);

    // 1. Create MBR partition table at sector 0
    diskData[510] = 0x55;
    diskData[511] = 0xAA;
    // Partition 1: Active, starts at sector 128 (offset 65536 = 64KB), length = 1024 sectors
    diskData[446 + 0] = 0x80; // Active
    diskData[446 + 4] = 0x83; // Linux native partition
    uint32_t startLba = 128;
    uint32_t sectorCount = 1024;
    std::memcpy(&diskData[446 + 8], &startLba, 4);
    std::memcpy(&diskData[446 + 12], &sectorCount, 4);

    // 2. Put Btrfs Superblock inside Partition 1 at offset 0x10040 (65536 + 65600 = 131136)
    const uint64_t btrfsOffset = (128 * 512) + 0x10040;
    std::memcpy(&diskData[btrfsOffset], "_BHRfS_M", 8);
    const char* label = "VHD_BTRFS";
    std::memcpy(&diskData[(128 * 512) + 0x1012F], label, std::strlen(label));

    // 3. Write VhdFooter at end of file (offset VIRTUAL_SIZE)
    auto* footer = reinterpret_cast<titanhub::vhd::VhdFooter*>(&diskData[VIRTUAL_SIZE]);
    std::memcpy(footer->cookie, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
    footer->features = titanhub::vhd::SwapBe32(0x00000002);
    footer->fileFormatVersion = titanhub::vhd::SwapBe32(0x00010000);
    footer->dataOffset = 0xFFFFFFFFFFFFFFFFULL; // Fixed disk
    footer->currentSize = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
    footer->originalSize = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
    footer->diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Fixed));

    std::ofstream out(vhdPath, std::ios::binary);
    out.write(reinterpret_cast<const char*>(diskData.data()), diskData.size());
    out.close();

    // 4. Open and Verify via IVirtualDisk
    std::string err;
    auto vdisk = titanhub::vhd::OpenVirtualDisk(vhdPath, &err);
    TEST_ASSERT(vdisk != nullptr, "OpenVirtualDisk fixed VHD succeeded");
    if (vdisk) {
        TEST_ASSERT(vdisk->GetFormat() == titanhub::vhd::VirtualDiskFormat::VhdFixed, "Format is VhdFixed");
        TEST_ASSERT(vdisk->GetVirtualSize() == VIRTUAL_SIZE, "Virtual size is 1MB");
        TEST_ASSERT(vdisk->GetSectorSize() == 512, "Sector size is 512");

        // Verify partition discovery & filesystem probe
        auto partitions = vdisk->DiscoverPartitions();
        TEST_ASSERT(partitions.size() == 1, "1 partition discovered in VHD");
        if (!partitions.empty()) {
            TEST_ASSERT(partitions[0].startSector == 128, "Partition starts at sector 128");
            TEST_ASSERT(partitions[0].detectedFs == titanhub::FsFormat::Btrfs, "Autodetected Btrfs inside VHD");
            TEST_ASSERT(partitions[0].fsLabel == "VHD_BTRFS", "Extracted Btrfs label inside VHD");
        }
    }

    vdisk.reset();
    fs::remove(vhdPath);
}

void TestVirtualDiskVhdDynamic() {
    std::cout << "\n=== TestVirtualDiskVhdDynamic ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);
    fs::path vhdPath = tempDir / "test_dynamic.vhd";

    constexpr uint64_t VIRTUAL_SIZE = 4194304; // 4 MB (2 blocks of 2MB)
    constexpr uint32_t BLOCK_SIZE = 2097152;  // 2 MB

    // Layout:
    // [0..511]: Footer
    // [512..1535]: Dynamic Header (1024 bytes)
    // [1536..2047]: BAT Table (512 bytes = 128 uint32 entries, we use 2)
    // [2048..2559]: Block 0 Sector Bitmap (512 bytes)
    // [2560..2560 + BLOCK_SIZE - 1]: Block 0 Payload Data
    // [end]: Duplicate Footer
    const uint64_t block0SectorOffset = 4; // sector 4 = offset 2048
    const uint64_t totalFileSize = 2560 + BLOCK_SIZE + 512;
    std::vector<uint8_t> fileBuf(totalFileSize, 0);

    // 1. Footer at 0
    auto* footer = reinterpret_cast<titanhub::vhd::VhdFooter*>(&fileBuf[0]);
    std::memcpy(footer->cookie, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
    footer->features = titanhub::vhd::SwapBe32(0x00000002);
    footer->fileFormatVersion = titanhub::vhd::SwapBe32(0x00010000);
    footer->dataOffset = titanhub::vhd::SwapBe64(512); // Points to Dynamic Header
    footer->currentSize = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
    footer->originalSize = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
    footer->diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Dynamic));

    // 2. Dynamic Header at 512
    auto* dyn = reinterpret_cast<titanhub::vhd::VhdDynamicHeader*>(&fileBuf[512]);
    std::memcpy(dyn->cookie, titanhub::vhd::VHD_COOKIE_DYNAMIC, 8);
    dyn->dataOffset = 0xFFFFFFFFFFFFFFFFULL;
    dyn->tableOffset = titanhub::vhd::SwapBe64(1536); // BAT offset
    dyn->headerVersion = titanhub::vhd::SwapBe32(0x00010000);
    dyn->maxTableEntries = titanhub::vhd::SwapBe32(2);
    dyn->blockSize = titanhub::vhd::SwapBe32(BLOCK_SIZE);

    // 3. BAT Table at 1536
    uint32_t* bat = reinterpret_cast<uint32_t*>(&fileBuf[1536]);
    bat[0] = titanhub::vhd::SwapBe32(static_cast<uint32_t>(block0SectorOffset)); // Block 0 allocated at sector 4
    bat[1] = 0xFFFFFFFF; // Block 1 unallocated / sparse

    // 4. Block 0 Sector Bitmap at 2048: Mark sector 0 allocated (MSB-first bit 7 = 0x80)
    fileBuf[2048] = 0x80;

    // 5. Block 0 Payload at 2560: Write a signature string
    const char* testMsg = "TITAN_DYNAMIC_VHD_BLOCK0_DATA";
    std::memcpy(&fileBuf[2560], testMsg, std::strlen(testMsg));

    // 5. Duplicate footer at end
    std::memcpy(&fileBuf[2560 + BLOCK_SIZE], footer, 512);

    std::ofstream out(vhdPath, std::ios::binary);
    out.write(reinterpret_cast<const char*>(fileBuf.data()), fileBuf.size());
    out.close();

    // Verify
    std::string err;
    auto vdisk = titanhub::vhd::OpenVirtualDisk(vhdPath, &err);
    TEST_ASSERT(vdisk != nullptr, "OpenVirtualDisk dynamic VHD succeeded");
    if (vdisk) {
        TEST_ASSERT(vdisk->GetFormat() == titanhub::vhd::VirtualDiskFormat::VhdDynamic, "Format is VhdDynamic");
        TEST_ASSERT(vdisk->GetVirtualSize() == VIRTUAL_SIZE, "Virtual size is 4MB");

        // Read from Block 0 (allocated)
        char readBuf[64]{};
        bool readOk = vdisk->ReadBytes(0, 30, readBuf);
        TEST_ASSERT(readOk, "Read allocated block succeeded");
        TEST_ASSERT(std::string(readBuf) == testMsg, "Block 0 data matches expected pattern");

        // Read from Block 1 (unallocated / sparse)
        std::vector<uint8_t> sparseBuf(1024, 0xAA);
        readOk = vdisk->ReadBytes(BLOCK_SIZE, sparseBuf.size(), sparseBuf.data());
        TEST_ASSERT(readOk, "Read unallocated sparse block succeeded");
        bool allZero = true;
        for (uint8_t b : sparseBuf) {
            if (b != 0) { allZero = false; break; }
        }
        TEST_ASSERT(allZero, "Sparse unallocated block returns pure zeros");
    }

    vdisk.reset();
    fs::remove(vhdPath);
}

void TestVirtualDiskVhdx() {
    std::cout << "\n=== TestVirtualDiskVhdx ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);
    fs::path vhdxPath = tempDir / "test_modern.vhdx";

    // VHDX Minimal layout:
    // Offset 0: VhdxFileIdentifier ("vhdxfile")
    // Offset 0x30000 (192KB): Region Table Header ("regi")
    // Region 0: BAT at 0x100000 (1MB)
    // Region 1: Metadata at 0x200000 (2MB)
    // BAT Entry 0: points to payload block at 0x300000 (3MB)
    constexpr uint64_t FILE_SIZE = 0x400000; // 4MB
    constexpr uint64_t VIRTUAL_SIZE = 16777216; // 16MB virtual disk
    constexpr uint32_t BLOCK_SIZE = 1048576; // 1MB block size
    constexpr uint32_t SECTOR_SIZE = 512;

    std::vector<uint8_t> vhdxData(FILE_SIZE, 0);

    // 1. Signature at offset 0
    std::memcpy(&vhdxData[0], titanhub::vhd::VHDX_FILE_IDENTIFIER, 8);

    // 2. Region Table Header at 0x30000
    auto* regHeader = reinterpret_cast<titanhub::vhd::VhdxRegionTableHeader*>(&vhdxData[0x30000]);
    std::memcpy(regHeader->signature, titanhub::vhd::VHDX_REGION_SIGNATURE, 4);
    regHeader->entryCount = 2;

    // Entry 0: BAT
    std::memcpy(regHeader->entries[0].guid, titanhub::vhd::VHDX_BAT_GUID, 16);
    regHeader->entries[0].fileOffset = 0x100000; // 1MB
    regHeader->entries[0].length = 65536;

    // Entry 1: Metadata
    std::memcpy(regHeader->entries[1].guid, titanhub::vhd::VHDX_METADATA_GUID, 16);
    regHeader->entries[1].fileOffset = 0x200000; // 2MB
    regHeader->entries[1].length = 65536;

    // 3. Metadata Region at 0x200000
    auto* metaHeader = reinterpret_cast<titanhub::vhd::VhdxMetadataTableHeader*>(&vhdxData[0x200000]);
    std::memcpy(metaHeader->signature, titanhub::vhd::VHDX_METADATA_SIGNATURE, 8);
    metaHeader->entryCount = 3;

    auto* metaEntries = reinterpret_cast<titanhub::vhd::VhdxMetadataEntry*>(&vhdxData[0x200000 + sizeof(titanhub::vhd::VhdxMetadataTableHeader)]);
    
    // Metadata Item 0: Virtual Disk Size (uint64_t)
    std::memcpy(metaEntries[0].itemId, titanhub::vhd::VHDX_META_DISK_SIZE_GUID, 16);
    metaEntries[0].offset = 4096;
    metaEntries[0].length = 8;
    *reinterpret_cast<uint64_t*>(&vhdxData[0x200000 + 4096]) = VIRTUAL_SIZE;

    // Metadata Item 1: Sector Size (uint32_t)
    std::memcpy(metaEntries[1].itemId, titanhub::vhd::VHDX_META_SECTOR_SIZE_GUID, 16);
    metaEntries[1].offset = 4112;
    metaEntries[1].length = 4;
    *reinterpret_cast<uint32_t*>(&vhdxData[0x200000 + 4112]) = SECTOR_SIZE;

    // Metadata Item 2: File Params (BlockSize uint32_t)
    std::memcpy(metaEntries[2].itemId, titanhub::vhd::VHDX_META_FILE_PARAMS_GUID, 16);
    metaEntries[2].offset = 4128;
    metaEntries[2].length = 8;
    *reinterpret_cast<uint32_t*>(&vhdxData[0x200000 + 4128]) = BLOCK_SIZE;

    // 4. BAT Table at 0x100000
    // Entry 0: Payload block present, FileOffsetMB = 3 (0x300000), State = 6 (VhdxBlockFullyPresent)
    uint64_t* bat = reinterpret_cast<uint64_t*>(&vhdxData[0x100000]);
    bat[0] = (3ULL << 20) | titanhub::vhd::VhdxBlockFullyPresent; // Block 0 is at 3MB
    bat[1] = titanhub::vhd::VhdxBlockZero;                        // Block 1 is sparse zero

    // 5. Write test payload in block 0 at 0x300000
    const char* vhdxPattern = "VHDX_PAYLOAD_BLOCK0_VERIFIED";
    std::memcpy(&vhdxData[0x300000], vhdxPattern, std::strlen(vhdxPattern));

    std::ofstream out(vhdxPath, std::ios::binary);
    out.write(reinterpret_cast<const char*>(vhdxData.data()), vhdxData.size());
    out.close();

    // Verify
    std::string err;
    auto vdisk = titanhub::vhd::OpenVirtualDisk(vhdxPath, &err);
    TEST_ASSERT(vdisk != nullptr, "OpenVirtualDisk VHDX succeeded");
    if (vdisk) {
        TEST_ASSERT(vdisk->GetFormat() == titanhub::vhd::VirtualDiskFormat::VhdxDynamic, "Format is VhdxDynamic");
        TEST_ASSERT(vdisk->GetVirtualSize() == VIRTUAL_SIZE, "Virtual size is 16MB");
        TEST_ASSERT(vdisk->GetSectorSize() == SECTOR_SIZE, "Sector size is 512");

        // Read from block 0
        char readBuf[64]{};
        bool readOk = vdisk->ReadBytes(0, std::strlen(vhdxPattern), readBuf);
        TEST_ASSERT(readOk, "Read VHDX block 0 succeeded");
        TEST_ASSERT(std::string(readBuf) == vhdxPattern, "VHDX block 0 data matches expected pattern");

        // Read from block 1 (sparse zero)
        std::vector<uint8_t> sparseBuf(512, 0xFF);
        readOk = vdisk->ReadBytes(BLOCK_SIZE, sparseBuf.size(), sparseBuf.data());
        TEST_ASSERT(readOk, "Read VHDX sparse block succeeded");
        bool allZero = true;
        for (uint8_t b : sparseBuf) {
            if (b != 0) { allZero = false; break; }
        }
        TEST_ASSERT(allZero, "VHDX sparse block returned pure zeros");
    }

    vdisk.reset();
    fs::remove(vhdxPath);
}

void TestVirtualDiskVdi() {
    std::cout << "[TEST] Running TestVirtualDiskVdi...\n";
    fs::path tempDir = fs::temp_directory_path();
    fs::path vdiPath = tempDir / "test_disk.vdi";

    constexpr uint64_t VIRTUAL_SIZE = 16 * 1024 * 1024; // 16MB
    constexpr uint32_t BLOCK_SIZE   = 1024 * 1024;      // 1MB
    constexpr uint32_t TOTAL_BLOCKS = static_cast<uint32_t>(VIRTUAL_SIZE / BLOCK_SIZE); // 16 blocks
    constexpr uint32_t OFFSET_BLOCKS = 512;
    constexpr uint32_t OFFSET_DATA   = 1048576; // 1MB

    // Total file size: 1MB header/table space + 1MB for 1 allocated block = 2MB
    std::vector<uint8_t> vdiData(OFFSET_DATA + BLOCK_SIZE, 0);

    // 1. VdiHeader
    auto* hdr = reinterpret_cast<titanhub::vhd::VdiHeader*>(vdiData.data());
    std::memcpy(hdr->text, titanhub::vhd::VDI_TEXT_SIGNATURE, std::strlen(titanhub::vhd::VDI_TEXT_SIGNATURE));
    hdr->signature = titanhub::vhd::VDI_IMAGE_SIGNATURE;
    hdr->version = titanhub::vhd::VDI_VERSION_1_1;
    hdr->headerSize = sizeof(titanhub::vhd::VdiHeader);
    hdr->imageType = static_cast<uint32_t>(titanhub::vhd::VdiImageType::NormalDynamic);
    hdr->offsetBlocks = OFFSET_BLOCKS;
    hdr->offsetData = OFFSET_DATA;
    hdr->sectorSize = 512;
    hdr->diskSize = VIRTUAL_SIZE;
    hdr->blockSize = BLOCK_SIZE;
    hdr->totalBlocks = TOTAL_BLOCKS;
    hdr->allocatedBlocks = 1;

    // 2. BAT Table at OFFSET_BLOCKS (512)
    uint32_t* bat = reinterpret_cast<uint32_t*>(&vdiData[OFFSET_BLOCKS]);
    bat[0] = 0; // Block 0 is at offsetData + 0 * blockSize
    for (uint32_t i = 1; i < TOTAL_BLOCKS; ++i) {
        bat[i] = 0xFFFFFFFF; // Unallocated / sparse
    }

    // 3. Write payload in block 0
    const char* vdiPattern = "VDI_PAYLOAD_BLOCK0_VERIFIED";
    std::memcpy(&vdiData[OFFSET_DATA], vdiPattern, std::strlen(vdiPattern));

    std::ofstream out(vdiPath, std::ios::binary);
    out.write(reinterpret_cast<const char*>(vdiData.data()), vdiData.size());
    out.close();

    // Verify
    std::string err;
    auto vdisk = titanhub::vhd::OpenVirtualDisk(vdiPath, &err);
    TEST_ASSERT(vdisk != nullptr, "OpenVirtualDisk VDI succeeded");
    if (vdisk) {
        TEST_ASSERT(vdisk->GetFormat() == titanhub::vhd::VirtualDiskFormat::VdiDynamic, "Format is VdiDynamic");
        TEST_ASSERT(vdisk->GetVirtualSize() == VIRTUAL_SIZE, "Virtual size is 16MB");
        TEST_ASSERT(vdisk->GetSectorSize() == 512, "Sector size is 512");

        // Read from block 0
        char readBuf[64]{};
        bool readOk = vdisk->ReadBytes(0, std::strlen(vdiPattern), readBuf);
        TEST_ASSERT(readOk, "Read VDI block 0 succeeded");
        TEST_ASSERT(std::string(readBuf) == vdiPattern, "VDI block 0 matches pattern");

        // Read from block 1 (sparse zero)
        std::vector<uint8_t> sparseBuf(512, 0xEE);
        readOk = vdisk->ReadBytes(BLOCK_SIZE, sparseBuf.size(), sparseBuf.data());
        TEST_ASSERT(readOk, "Read VDI sparse block succeeded");
        bool allZero = true;
        for (uint8_t b : sparseBuf) {
            if (b != 0) { allZero = false; break; }
        }
        TEST_ASSERT(allZero, "VDI sparse block returned pure zeros");
    }

    vdisk.reset();
    fs::remove(vdiPath);
}

void TestVirtualDiskVmdk() {
    std::cout << "[TEST] Running TestVirtualDiskVmdk...\n";
    fs::path tempDir = fs::temp_directory_path();
    fs::path vmdkPath = tempDir / "test_disk.vmdk";

    constexpr uint64_t CAPACITY_SECTORS = 32768; // 32768 * 512 = 16MB
    constexpr uint64_t GRAIN_SIZE_SECTORS = 128; // 128 * 512 = 64KB
    constexpr uint32_t NUM_GTES = 512;
    constexpr uint64_t GD_SECTOR = 4;            // byte offset 2048
    constexpr uint64_t GT_SECTOR = 5;            // byte offset 2560
    constexpr uint64_t DATA_SECTOR = 128;        // byte offset 65536

    // Total file size: 65536 + 65536 = 131072 bytes (128KB)
    std::vector<uint8_t> vmdkData(DATA_SECTOR * 512 + GRAIN_SIZE_SECTORS * 512, 0);

    // 1. VmdkSparseHeader at sector 0
    auto* hdr = reinterpret_cast<titanhub::vhd::VmdkSparseHeader*>(vmdkData.data());
    hdr->magicNumber = titanhub::vhd::VMDK_SPARSE_MAGIC;
    hdr->version = 1;
    hdr->flags = 3;
    hdr->capacity = CAPACITY_SECTORS;
    hdr->grainSize = GRAIN_SIZE_SECTORS;
    hdr->descriptorOffset = 1;
    hdr->descriptorSize = 1;
    hdr->numGTEsPerGT = NUM_GTES;
    hdr->rgdOffset = 0;
    hdr->gdOffset = GD_SECTOR;
    hdr->overHead = 128;

    // 2. Grain Directory at sector 4 (byte offset 2048)
    uint32_t* gd = reinterpret_cast<uint32_t*>(&vmdkData[GD_SECTOR * 512]);
    gd[0] = static_cast<uint32_t>(GT_SECTOR);

    // 3. Grain Table at sector 5 (byte offset 2560)
    uint32_t* gt = reinterpret_cast<uint32_t*>(&vmdkData[GT_SECTOR * 512]);
    gt[0] = static_cast<uint32_t>(DATA_SECTOR); // Grain 0 points to sector 128
    // gt[1..511] are 0 (unallocated)

    // 4. Grain 0 data at sector 128 (byte offset 65536)
    const char* vmdkPattern = "VMDK_PAYLOAD_GRAIN0_VERIFIED";
    std::memcpy(&vmdkData[DATA_SECTOR * 512], vmdkPattern, std::strlen(vmdkPattern));

    std::ofstream out(vmdkPath, std::ios::binary);
    out.write(reinterpret_cast<const char*>(vmdkData.data()), vmdkData.size());
    out.close();

    // Verify
    std::string err;
    auto vdisk = titanhub::vhd::OpenVirtualDisk(vmdkPath, &err);
    TEST_ASSERT(vdisk != nullptr, "OpenVirtualDisk VMDK succeeded");
    if (vdisk) {
        TEST_ASSERT(vdisk->GetFormat() == titanhub::vhd::VirtualDiskFormat::VmdkSparse, "Format is VmdkSparse");
        TEST_ASSERT(vdisk->GetVirtualSize() == CAPACITY_SECTORS * 512ULL, "Virtual size is 16MB");
        TEST_ASSERT(vdisk->GetSectorSize() == 512, "Sector size is 512");

        // Read from grain 0
        char readBuf[64]{};
        bool readOk = vdisk->ReadBytes(0, std::strlen(vmdkPattern), readBuf);
        TEST_ASSERT(readOk, "Read VMDK grain 0 succeeded");
        TEST_ASSERT(std::string(readBuf) == vmdkPattern, "VMDK grain 0 matches pattern");

        // Read from grain 1 (sparse zero)
        std::vector<uint8_t> sparseBuf(512, 0xCC);
        readOk = vdisk->ReadBytes(GRAIN_SIZE_SECTORS * 512, sparseBuf.size(), sparseBuf.data());
        TEST_ASSERT(readOk, "Read VMDK sparse grain succeeded");
        bool allZero = true;
        for (uint8_t b : sparseBuf) {
            if (b != 0) { allZero = false; break; }
        }
        TEST_ASSERT(allZero, "VMDK sparse grain returned pure zeros");
    }

    vdisk.reset();
    fs::remove(vmdkPath);
}

void TestVirtualDiskQcow2() {
    std::cout << "[TEST] Running TestVirtualDiskQcow2...\n";
    fs::path tempDir = fs::temp_directory_path();
    fs::path qcow2Path = tempDir / "test_disk.qcow2";

    constexpr uint64_t VIRTUAL_SIZE = 16 * 1024 * 1024; // 16MB
    constexpr uint32_t CLUSTER_BITS = 16;               // 64KB clusters
    constexpr uint64_t CLUSTER_SIZE = 1ULL << CLUSTER_BITS; // 65536
    constexpr uint64_t L1_OFFSET    = 65536;             // byte 65536 (cluster 1)
    constexpr uint64_t L2_OFFSET    = 131072;            // byte 131072 (cluster 2)
    constexpr uint64_t DATA_OFFSET  = 196608;            // byte 196608 (cluster 3)

    // Total file size: 196608 + 65536 = 262144 bytes (256KB)
    std::vector<uint8_t> qcow2Data(DATA_OFFSET + CLUSTER_SIZE, 0);

    // 1. Qcow2Header (Big Endian)
    auto* hdr = reinterpret_cast<titanhub::vhd::Qcow2Header*>(qcow2Data.data());
    hdr->magic = titanhub::vhd::SwapBe32(titanhub::vhd::QCOW2_MAGIC);
    hdr->version = titanhub::vhd::SwapBe32(2);
    hdr->clusterBits = titanhub::vhd::SwapBe32(CLUSTER_BITS);
    hdr->size = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
    hdr->cryptMethod = 0;
    hdr->l1Size = titanhub::vhd::SwapBe32(1);
    hdr->l1TableOffset = titanhub::vhd::SwapBe64(L1_OFFSET);

    // 2. L1 Table at L1_OFFSET (65536)
    uint64_t* l1 = reinterpret_cast<uint64_t*>(&qcow2Data[L1_OFFSET]);
    l1[0] = titanhub::vhd::SwapBe64(L2_OFFSET); // Points to L2 table

    // 3. L2 Table at L2_OFFSET (131072)
    uint64_t* l2 = reinterpret_cast<uint64_t*>(&qcow2Data[L2_OFFSET]);
    l2[0] = titanhub::vhd::SwapBe64(DATA_OFFSET); // Cluster 0 points to DATA_OFFSET
    // l2[1..] are 0 (sparse unallocated cluster)

    // 4. Cluster 0 data at DATA_OFFSET (196608)
    const char* qcow2Pattern = "QCOW2_PAYLOAD_CLUSTER0_VERIFIED";
    std::memcpy(&qcow2Data[DATA_OFFSET], qcow2Pattern, std::strlen(qcow2Pattern));

    std::ofstream out(qcow2Path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(qcow2Data.data()), qcow2Data.size());
    out.close();

    // Verify
    std::string err;
    auto vdisk = titanhub::vhd::OpenVirtualDisk(qcow2Path, &err);
    TEST_ASSERT(vdisk != nullptr, "OpenVirtualDisk QCOW2 succeeded");
    if (vdisk) {
        TEST_ASSERT(vdisk->GetFormat() == titanhub::vhd::VirtualDiskFormat::Qcow2, "Format is Qcow2");
        TEST_ASSERT(vdisk->GetVirtualSize() == VIRTUAL_SIZE, "Virtual size is 16MB");
        TEST_ASSERT(vdisk->GetSectorSize() == 512, "Sector size is 512");

        // Read from cluster 0
        char readBuf[64]{};
        bool readOk = vdisk->ReadBytes(0, std::strlen(qcow2Pattern), readBuf);
        TEST_ASSERT(readOk, "Read QCOW2 cluster 0 succeeded");
        TEST_ASSERT(std::string(readBuf) == qcow2Pattern, "QCOW2 cluster 0 matches pattern");

        // Read from cluster 1 (sparse zero)
        std::vector<uint8_t> sparseBuf(512, 0xAA);
        readOk = vdisk->ReadBytes(CLUSTER_SIZE, sparseBuf.size(), sparseBuf.data());
        TEST_ASSERT(readOk, "Read QCOW2 sparse cluster succeeded");
        bool allZero = true;
        for (uint8_t b : sparseBuf) {
            if (b != 0) { allZero = false; break; }
        }
        TEST_ASSERT(allZero, "QCOW2 sparse cluster returned pure zeros");
    }

    vdisk.reset();
    fs::remove(qcow2Path);
}

void TestRegressionQcow2OflagCopiedAndHardening() {
    std::cout << "\n=== TestRegressionQcow2OflagCopiedAndHardening ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);

    // 1. QCOW2 with OFLAG_COPIED (bit 63) set on both L1 and L2 entries (real QEMU images!)
    {
        fs::path qcow2Path = tempDir / "test_oflag_copied.qcow2";
        constexpr uint64_t VIRTUAL_SIZE = 16 * 1024 * 1024;
        constexpr uint32_t CLUSTER_BITS = 16; // 64 KiB
        constexpr uint64_t CLUSTER_SIZE = 1ULL << CLUSTER_BITS;
        constexpr uint64_t L1_OFFSET    = 65536;
        constexpr uint64_t L2_OFFSET    = 131072;
        constexpr uint64_t DATA_OFFSET  = 196608;

        std::vector<uint8_t> data(DATA_OFFSET + CLUSTER_SIZE, 0);
        auto* hdr = reinterpret_cast<titanhub::vhd::Qcow2Header*>(data.data());
        hdr->magic = titanhub::vhd::SwapBe32(titanhub::vhd::QCOW2_MAGIC);
        hdr->version = titanhub::vhd::SwapBe32(3);
        hdr->clusterBits = titanhub::vhd::SwapBe32(CLUSTER_BITS);
        hdr->size = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
        hdr->l1Size = titanhub::vhd::SwapBe32(1);
        hdr->l1TableOffset = titanhub::vhd::SwapBe64(L1_OFFSET);

        // Set OFLAG_COPIED (bit 63) on BOTH L1 and L2 entries!
        uint64_t l1Entry = L2_OFFSET | titanhub::vhd::QCOW2_OFLAG_COPIED;
        uint64_t l2Entry = DATA_OFFSET | titanhub::vhd::QCOW2_OFLAG_COPIED;
        uint64_t beL1 = titanhub::vhd::SwapBe64(l1Entry);
        uint64_t beL2 = titanhub::vhd::SwapBe64(l2Entry);
        std::memcpy(&data[L1_OFFSET], &beL1, sizeof(beL1));
        std::memcpy(&data[L2_OFFSET], &beL2, sizeof(beL2));

        const char* pattern = "QEMU_OFLAG_COPIED_VERIFIED_OK";
        std::memcpy(&data[DATA_OFFSET], pattern, std::strlen(pattern));

        std::ofstream out(qcow2Path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(qcow2Path, &err);
        TEST_ASSERT(vdisk != nullptr, "QCOW2 with OFLAG_COPIED opened");
        if (vdisk) {
            char readBuf[64]{};
            TEST_ASSERT(vdisk->ReadBytes(0, std::strlen(pattern), readBuf), "QCOW2 OFLAG_COPIED read succeeded");
            TEST_ASSERT(std::string(readBuf) == pattern, "QCOW2 OFLAG_COPIED payload matches");

            // Read clipped at virtual EOF, then read offset 0 again (verifies m_File.clear() EOF recovery)
            std::vector<uint8_t> tailBuf(1024, 0xCC);
            TEST_ASSERT(vdisk->ReadBytes(VIRTUAL_SIZE - 16, tailBuf.size(), tailBuf.data()), "QCOW2 clipped EOF read succeeded");
            bool tailZeroed = true;
            for (size_t i = 16; i < tailBuf.size(); ++i) {
                if (tailBuf[i] != 0) { tailZeroed = false; break; }
            }
            TEST_ASSERT(tailZeroed, "QCOW2 clipped tail zero-filled");

            std::memset(readBuf, 0, sizeof(readBuf));
            TEST_ASSERT(vdisk->ReadBytes(0, std::strlen(pattern), readBuf), "QCOW2 subsequent read after EOF succeeded");
            TEST_ASSERT(std::string(readBuf) == pattern, "QCOW2 data intact after EOF recovery");
        }
        vdisk.reset();
        fs::remove(qcow2Path);
    }

    // 2. Reject oversized l1Size DoS (32 GiB allocation attempt)
    {
        fs::path qcow2Path = tempDir / "test_bad_l1size.qcow2";
        std::vector<uint8_t> data(4096, 0);
        auto* hdr = reinterpret_cast<titanhub::vhd::Qcow2Header*>(data.data());
        hdr->magic = titanhub::vhd::SwapBe32(titanhub::vhd::QCOW2_MAGIC);
        hdr->version = titanhub::vhd::SwapBe32(3);
        hdr->clusterBits = titanhub::vhd::SwapBe32(16);
        hdr->size = titanhub::vhd::SwapBe64(1048576);
        hdr->l1Size = titanhub::vhd::SwapBe32(0xFFFFFFFFU);
        hdr->l1TableOffset = titanhub::vhd::SwapBe64(512);

        std::ofstream out(qcow2Path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(qcow2Path, &err);
        TEST_ASSERT(vdisk == nullptr, "QCOW2 rejects malicious oversized l1Size");
        fs::remove(qcow2Path);
    }

    // 3. Reject out-of-range clusterBits
    {
        fs::path qcow2Path = tempDir / "test_bad_cbits.qcow2";
        std::vector<uint8_t> data(4096, 0);
        auto* hdr = reinterpret_cast<titanhub::vhd::Qcow2Header*>(data.data());
        hdr->magic = titanhub::vhd::SwapBe32(titanhub::vhd::QCOW2_MAGIC);
        hdr->version = titanhub::vhd::SwapBe32(2);
        hdr->clusterBits = titanhub::vhd::SwapBe32(30); // Invalid (> 21)
        hdr->size = titanhub::vhd::SwapBe64(1048576);
        hdr->l1Size = titanhub::vhd::SwapBe32(0);

        std::ofstream out(qcow2Path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(qcow2Path, &err);
        TEST_ASSERT(vdisk == nullptr, "QCOW2 rejects invalid clusterBits (> 21)");
        fs::remove(qcow2Path);
    }
}

void TestRegressionDynamicVhdSectorBitmapAndHardening() {
    std::cout << "\n=== TestRegressionDynamicVhdSectorBitmapAndHardening ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);

    // 1. Allocated block with mixed sector bitmap bits: sector 0=1, sector 1=0 (stale 0xDE), sector 2=1
    {
        fs::path vhdPath = tempDir / "test_dyn_bitmap.vhd";
        constexpr uint64_t VIRTUAL_SIZE = 2097152; // 2 MiB (1 block)
        constexpr uint32_t BLOCK_SIZE = 2097152;
        const uint64_t totalFileSize = 2560 + BLOCK_SIZE + 512;
        std::vector<uint8_t> fileBuf(totalFileSize, 0);

        auto* footer = reinterpret_cast<titanhub::vhd::VhdFooter*>(&fileBuf[0]);
        std::memcpy(footer->cookie, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
        footer->features = titanhub::vhd::SwapBe32(0x00000002);
        footer->fileFormatVersion = titanhub::vhd::SwapBe32(0x00010000);
        footer->dataOffset = titanhub::vhd::SwapBe64(512);
        footer->currentSize = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
        footer->originalSize = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
        footer->diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Dynamic));

        auto* dyn = reinterpret_cast<titanhub::vhd::VhdDynamicHeader*>(&fileBuf[512]);
        std::memcpy(dyn->cookie, titanhub::vhd::VHD_COOKIE_DYNAMIC, 8);
        dyn->dataOffset = 0xFFFFFFFFFFFFFFFFULL;
        dyn->tableOffset = titanhub::vhd::SwapBe64(1536);
        dyn->headerVersion = titanhub::vhd::SwapBe32(0x00010000);
        dyn->maxTableEntries = titanhub::vhd::SwapBe32(1);
        dyn->blockSize = titanhub::vhd::SwapBe32(BLOCK_SIZE);

        uint32_t beBat0 = titanhub::vhd::SwapBe32(4); // Block 0 at sector 4 (offset 2048)
        std::memcpy(&fileBuf[1536], &beBat0, 4);

        // Bitmap at offset 2048: bit 7 (sector 0) = 1, bit 6 (sector 1) = 0, bit 5 (sector 2) = 1 -> 0xA0
        fileBuf[2048] = 0xA0;

        const char* sec0Msg = "ALLOCATED_SECTOR_0_DATA";
        const char* sec2Msg = "ALLOCATED_SECTOR_2_DATA";
        std::memcpy(&fileBuf[2560], sec0Msg, std::strlen(sec0Msg));
        std::memset(&fileBuf[2560 + 512], 0xDE, 512); // Stale unallocated sector bytes on disk!
        std::memcpy(&fileBuf[2560 + 1024], sec2Msg, std::strlen(sec2Msg));

        std::memcpy(&fileBuf[2560 + BLOCK_SIZE], footer, 512);

        std::ofstream out(vhdPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(fileBuf.data()), static_cast<std::streamsize>(fileBuf.size()));
        out.close();

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(vhdPath, &err);
        TEST_ASSERT(vdisk != nullptr, "Dynamic VHD bitmap test image opened");
        if (vdisk) {
            std::vector<uint8_t> buf(1536, 0x77);
            TEST_ASSERT(vdisk->ReadBytes(0, buf.size(), buf.data()), "Dynamic VHD multi-sector read succeeded");
            TEST_ASSERT(std::memcmp(buf.data(), sec0Msg, std::strlen(sec0Msg)) == 0, "Dynamic VHD sector 0 (bit=1) returns data");

            bool sec1AllZero = true;
            for (size_t i = 512; i < 1024; ++i) {
                if (buf[i] != 0) { sec1AllZero = false; break; }
            }
            TEST_ASSERT(sec1AllZero, "Dynamic VHD sector 1 (bit=0) zero-filled instead of returning stale 0xDE bytes");
            TEST_ASSERT(std::memcmp(buf.data() + 1024, sec2Msg, std::strlen(sec2Msg)) == 0, "Dynamic VHD sector 2 (bit=1) returns data");
        }
        vdisk.reset();
        fs::remove(vhdPath);
    }

    // 2. Reject tiny (< 1024 bytes) Dynamic VHD without unsigned fileSize - 1024 underflow
    {
        fs::path vhdPath = tempDir / "test_tiny_dyn.vhd";
        std::vector<uint8_t> fileBuf(512, 0);
        auto* footer = reinterpret_cast<titanhub::vhd::VhdFooter*>(fileBuf.data());
        std::memcpy(footer->cookie, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
        footer->dataOffset = titanhub::vhd::SwapBe64(512);
        footer->currentSize = titanhub::vhd::SwapBe64(2097152);
        footer->diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Dynamic));

        std::ofstream out(vhdPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(fileBuf.data()), static_cast<std::streamsize>(fileBuf.size()));
        out.close();

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(vhdPath, &err);
        TEST_ASSERT(vdisk == nullptr, "Dynamic VHD rejects file smaller than 1024 bytes");
        fs::remove(vhdPath);
    }
}

void TestRegressionRawDiskAndVmdkFlat() {
    std::cout << "\n=== TestRegressionRawDiskAndVmdkFlat ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);

    // 1. Raw .img open, read, EOF recovery, and partition discovery
    {
        fs::path rawPath = tempDir / "test_raw_image.img";
        constexpr uint64_t IMG_SIZE = 1048576; // 1 MiB
        std::vector<uint8_t> img(IMG_SIZE, 0);
        img[510] = 0x55;
        img[511] = 0xAA;
        img[446 + 4] = 0x0C; // FAT32 LBA
        uint32_t startLba = 64;
        uint32_t secCount = 1024;
        std::memcpy(&img[446 + 8], &startLba, 4);
        std::memcpy(&img[446 + 12], &secCount, 4);

        const size_t partOff = static_cast<size_t>(startLba) * 512;
        std::memcpy(&img[partOff + 0x52], "FAT32   ", 8);
        std::memcpy(&img[partOff + 0x47], "RAW_FAT32  ", 11);

        std::ofstream out(rawPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(img.data()), static_cast<std::streamsize>(img.size()));
        out.close();

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(rawPath, &err);
        TEST_ASSERT(vdisk != nullptr, "RawDisk .img opened via OpenVirtualDisk");
        if (vdisk) {
            TEST_ASSERT(vdisk->GetFormat() == titanhub::vhd::VirtualDiskFormat::RawImage, "RawDisk format is RawImage");
            TEST_ASSERT(vdisk->GetVirtualSize() == IMG_SIZE, "RawDisk virtual size matches file size");

            // Clip read past EOF then verify subsequent read succeeds
            std::vector<uint8_t> clipBuf(1024, 0xFF);
            TEST_ASSERT(vdisk->ReadBytes(IMG_SIZE - 32, clipBuf.size(), clipBuf.data()), "RawDisk clipped read succeeded");
            TEST_ASSERT(clipBuf[32] == 0 && clipBuf[1023] == 0, "RawDisk clipped tail zero-filled");

            auto parts = vdisk->DiscoverPartitions();
            TEST_ASSERT(parts.size() == 1, "RawDisk discovered 1 MBR partition");
            if (!parts.empty()) {
                TEST_ASSERT(parts[0].detectedFs == titanhub::FsFormat::FAT32, "RawDisk detected FAT32 partition");
                TEST_ASSERT(parts[0].fsLabel == "RAW_FAT32", "RawDisk extracted FAT32 label");
            }
        }
        vdisk.reset();
        fs::remove(rawPath);
    }

    // 2. VMDK Flat text descriptor + backing flat file
    {
        fs::path descPath = tempDir / "test_flat_disk.vmdk";
        fs::path flatPath = tempDir / "test_flat_disk-flat.vmdk";

        constexpr uint64_t SECTORS = 2048; // 1 MiB
        std::vector<uint8_t> flatData(SECTORS * 512, 0);
        const char* flatPattern = "VMDK_FLAT_EXTENT_VERIFIED";
        std::memcpy(flatData.data() + 1024, flatPattern, std::strlen(flatPattern));

        {
            std::ofstream out(flatPath, std::ios::binary);
            out.write(reinterpret_cast<const char*>(flatData.data()), static_cast<std::streamsize>(flatData.size()));
        }
        {
            std::ofstream out(descPath, std::ios::binary);
            out << "# Disk DescriptorFile\n"
                << "version=1\n"
                << "CID=fffffffe\n"
                << "parentCID=ffffffff\n"
                << "createType=\"monolithicFlat\"\n\n"
                << "# Extent description\n"
                << "RW " << SECTORS << " FLAT \"test_flat_disk-flat.vmdk\" 0\n";
        }

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(descPath, &err);
        TEST_ASSERT(vdisk != nullptr, "VMDK flat text descriptor opened");
        if (vdisk) {
            TEST_ASSERT(vdisk->GetFormat() == titanhub::vhd::VirtualDiskFormat::VmdkFlat, "Format is VmdkFlat");
            TEST_ASSERT(vdisk->GetVirtualSize() == SECTORS * 512, "VmdkFlat virtual size matches descriptor");
            char buf[64]{};
            TEST_ASSERT(vdisk->ReadBytes(1024, std::strlen(flatPattern), buf), "VmdkFlat read succeeded");
            TEST_ASSERT(std::string(buf) == flatPattern, "VmdkFlat payload matches backing file");
        }
        vdisk.reset();
        fs::remove(descPath);
        fs::remove(flatPath);

        // Path traversal in VMDK descriptor must be rejected
        fs::path evilDescPath = tempDir / "test_evil_flat.vmdk";
        {
            std::ofstream out(evilDescPath, std::ios::binary);
            out << "# Disk DescriptorFile\n"
                << "RW 2048 FLAT \"../evil.raw\" 0\n";
        }
        auto evilDisk = titanhub::vhd::OpenVirtualDisk(evilDescPath, &err);
        TEST_ASSERT(evilDisk == nullptr, "VMDK flat descriptor rejects path traversal (..)");
        fs::remove(evilDescPath);
    }
}

void TestRegressionGptValidAndMaliciousOverflow() {
    std::cout << "\n=== TestRegressionGptValidAndMaliciousOverflow ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);

    // 1. Valid GPT partition table + Ext4 filesystem detection
    {
        fs::path gptPath = tempDir / "test_valid_gpt.raw";
        constexpr uint64_t IMG_SIZE = 1048576; // 1 MiB
        std::vector<uint8_t> img(IMG_SIZE, 0);

        // Protective MBR (sysId = 0xEE)
        img[510] = 0x55;
        img[511] = 0xAA;
        img[446 + 4] = 0xEE;

        // GPT Header at LBA 1 (offset 512) with valid UEFI CRC32
        std::memcpy(&img[512], "EFI PART", 8);
        uint32_t rev = 0x00010000U;
        uint32_t hdrSize = 92U;
        uint64_t currentLba = 1ULL;
        uint64_t backupLba = (IMG_SIZE / 512ULL) - 1ULL;
        uint64_t firstUsable = 34ULL;
        uint64_t lastUsable = (IMG_SIZE / 512ULL) - 34ULL;
        uint64_t partEntryLba = 2;
        uint32_t numEntries = 128;
        uint32_t entrySize = 128;
        std::memcpy(&img[512 + 8], &rev, 4);
        std::memcpy(&img[512 + 12], &hdrSize, 4);
        std::memcpy(&img[512 + 24], &currentLba, 8);
        std::memcpy(&img[512 + 32], &backupLba, 8);
        std::memcpy(&img[512 + 40], &firstUsable, 8);
        std::memcpy(&img[512 + 48], &lastUsable, 8);
        std::memcpy(&img[512 + 72], &partEntryLba, 8);
        std::memcpy(&img[512 + 80], &numEntries, 4);
        std::memcpy(&img[512 + 84], &entrySize, 4);

        // Partition entry 0 at LBA 2 (offset 1024)
        img[1024] = 0xAF; // Non-zero Type GUID
        uint64_t firstLba = 64;
        uint64_t lastLba = 1087; // 1024 sectors
        std::memcpy(&img[1024 + 32], &firstLba, 8);
        std::memcpy(&img[1024 + 40], &lastLba, 8);

        const uint32_t entriesCrc = titanhub::vhd::ComputeCrc32(&img[1024], static_cast<size_t>(numEntries) * entrySize);
        std::memcpy(&img[512 + 88], &entriesCrc, 4);
        std::memset(&img[512 + 16], 0, 4);
        const uint32_t hdrCrc = titanhub::vhd::ComputeCrc32(&img[512], hdrSize);
        std::memcpy(&img[512 + 16], &hdrCrc, 4);

        // Ext4 superblock inside partition 1
        const size_t partOff = static_cast<size_t>(firstLba) * 512;
        uint16_t extMagic = 0xEF53;
        uint32_t incompat = 0x0040;
        std::memcpy(&img[partOff + 0x438], &extMagic, 2);
        std::memcpy(&img[partOff + 0x460], &incompat, 4);
        std::memcpy(&img[partOff + 0x478], "GPT_EXT4", 8);

        std::ofstream out(gptPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(img.data()), static_cast<std::streamsize>(img.size()));
        out.close();

        auto vdisk = titanhub::vhd::OpenVirtualDisk(gptPath);
        TEST_ASSERT(vdisk != nullptr, "Valid GPT .raw disk opened");
        if (vdisk) {
            auto parts = vdisk->DiscoverPartitions();
            TEST_ASSERT(parts.size() == 1, "Valid GPT discovered 1 partition");
            if (!parts.empty()) {
                TEST_ASSERT(parts[0].isGpt, "Partition marked as GPT");
                TEST_ASSERT(parts[0].startSector == 64 && parts[0].sectorCount == 1024, "GPT LBA range matches");
                TEST_ASSERT(parts[0].detectedFs == titanhub::FsFormat::Ext4, "GPT partition detected Ext4");
                TEST_ASSERT(parts[0].fsLabel == "GPT_EXT4", "GPT partition label extracted");
            }
        }
        vdisk.reset();
        fs::remove(gptPath);
    }

    // 2. Malicious GPT with sizeofPartitionEntry * numPartitionEntries 32-bit overflow
    {
        fs::path gptPath = tempDir / "test_malicious_gpt.raw";
        std::vector<uint8_t> img(65536, 0);
        img[510] = 0x55;
        img[511] = 0xAA;
        img[446 + 4] = 0xEE;

        std::memcpy(&img[512], "EFI PART", 8);
        uint64_t partEntryLba = 2;
        uint32_t numEntries = 128;
        uint32_t maliciousEntrySize = 0x02000080U; // 128 * 0x02000080 wraps 32-bit to 0x4000!
        std::memcpy(&img[512 + 72], &partEntryLba, 8);
        std::memcpy(&img[512 + 80], &numEntries, 4);
        std::memcpy(&img[512 + 84], &maliciousEntrySize, 4);

        std::ofstream out(gptPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(img.data()), static_cast<std::streamsize>(img.size()));
        out.close();

        auto vdisk = titanhub::vhd::OpenVirtualDisk(gptPath);
        TEST_ASSERT(vdisk != nullptr, "Malicious GPT image opened as RawDisk");
        if (vdisk) {
            auto parts = vdisk->DiscoverPartitions();
            TEST_ASSERT(parts.empty(), "Malicious GPT sizeofPartitionEntry overflow rejected cleanly");
        }
        vdisk.reset();
        fs::remove(gptPath);
    }
}

void TestRegressionVhdxMetadataWraparoundAndHardening() {
    std::cout << "\n=== TestRegressionVhdxMetadataWraparoundAndHardening ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);

    // VHDX with 32-bit metadata wraparound: offset=0xFFFFFFF0 + length=0x20 wraps to 0x10 in 32-bit!
    {
        fs::path vhdxPath = tempDir / "test_wrap_meta.vhdx";
        constexpr uint64_t FILE_SIZE = 0x300000;
        std::vector<uint8_t> vhdxData(FILE_SIZE, 0);

        std::memcpy(&vhdxData[0], titanhub::vhd::VHDX_FILE_IDENTIFIER, 8);
        auto* regHeader = reinterpret_cast<titanhub::vhd::VhdxRegionTableHeader*>(&vhdxData[0x30000]);
        std::memcpy(regHeader->signature, titanhub::vhd::VHDX_REGION_SIGNATURE, 4);
        regHeader->entryCount = 2;

        std::memcpy(regHeader->entries[0].guid, titanhub::vhd::VHDX_BAT_GUID, 16);
        regHeader->entries[0].fileOffset = 0x100000;
        regHeader->entries[0].length = 65536;

        std::memcpy(regHeader->entries[1].guid, titanhub::vhd::VHDX_METADATA_GUID, 16);
        regHeader->entries[1].fileOffset = 0x200000;
        regHeader->entries[1].length = 65536;

        auto* metaHeader = reinterpret_cast<titanhub::vhd::VhdxMetadataTableHeader*>(&vhdxData[0x200000]);
        std::memcpy(metaHeader->signature, titanhub::vhd::VHDX_METADATA_SIGNATURE, 8);
        metaHeader->entryCount = 1;

        auto* metaEntries = reinterpret_cast<titanhub::vhd::VhdxMetadataEntry*>(
            &vhdxData[0x200000 + sizeof(titanhub::vhd::VhdxMetadataTableHeader)]
        );
        std::memcpy(metaEntries[0].itemId, titanhub::vhd::VHDX_META_DISK_SIZE_GUID, 16);
        metaEntries[0].offset = 0xFFFFFFF0U;
        metaEntries[0].length = 0x00000020U; // 32-bit sum == 0x10 <= 65536, 64-bit sum == 0x100000010 > 65536!

        std::ofstream out(vhdxPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(vhdxData.data()), static_cast<std::streamsize>(vhdxData.size()));
        out.close();

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(vhdxPath, &err);
        TEST_ASSERT(vdisk == nullptr, "VHDX rejects 32-bit metadata offset+length wraparound");
        fs::remove(vhdxPath);
    }

    // VHDX with invalid logicalSectorSize / non-power-of-2 blockSize
    {
        fs::path vhdxPath = tempDir / "test_bad_geom.vhdx";
        constexpr uint64_t FILE_SIZE = 0x300000;
        std::vector<uint8_t> vhdxData(FILE_SIZE, 0);

        std::memcpy(&vhdxData[0], titanhub::vhd::VHDX_FILE_IDENTIFIER, 8);
        auto* regHeader = reinterpret_cast<titanhub::vhd::VhdxRegionTableHeader*>(&vhdxData[0x30000]);
        std::memcpy(regHeader->signature, titanhub::vhd::VHDX_REGION_SIGNATURE, 4);
        regHeader->entryCount = 2;

        std::memcpy(regHeader->entries[0].guid, titanhub::vhd::VHDX_BAT_GUID, 16);
        regHeader->entries[0].fileOffset = 0x100000;
        regHeader->entries[0].length = 65536;

        std::memcpy(regHeader->entries[1].guid, titanhub::vhd::VHDX_METADATA_GUID, 16);
        regHeader->entries[1].fileOffset = 0x200000;
        regHeader->entries[1].length = 65536;

        auto* metaHeader = reinterpret_cast<titanhub::vhd::VhdxMetadataTableHeader*>(&vhdxData[0x200000]);
        std::memcpy(metaHeader->signature, titanhub::vhd::VHDX_METADATA_SIGNATURE, 8);
        metaHeader->entryCount = 3;

        auto* metaEntries = reinterpret_cast<titanhub::vhd::VhdxMetadataEntry*>(
            &vhdxData[0x200000 + sizeof(titanhub::vhd::VhdxMetadataTableHeader)]
        );
        std::memcpy(metaEntries[0].itemId, titanhub::vhd::VHDX_META_DISK_SIZE_GUID, 16);
        metaEntries[0].offset = 4096;
        metaEntries[0].length = 8;
        uint64_t vsz = 16777216;
        std::memcpy(&vhdxData[0x200000 + 4096], &vsz, 8);

        std::memcpy(metaEntries[1].itemId, titanhub::vhd::VHDX_META_SECTOR_SIZE_GUID, 16);
        metaEntries[1].offset = 4112;
        metaEntries[1].length = 4;
        uint32_t badSectorSize = 1234; // Invalid! Must be 512 or 4096
        std::memcpy(&vhdxData[0x200000 + 4112], &badSectorSize, 4);

        std::memcpy(metaEntries[2].itemId, titanhub::vhd::VHDX_META_FILE_PARAMS_GUID, 16);
        metaEntries[2].offset = 4128;
        metaEntries[2].length = 8;
        uint32_t badBlockSize = 3000000; // Non-power-of-2!
        std::memcpy(&vhdxData[0x200000 + 4128], &badBlockSize, 4);

        std::ofstream out(vhdxPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(vhdxData.data()), static_cast<std::streamsize>(vhdxData.size()));
        out.close();

        std::string err;
        auto vdisk = titanhub::vhd::OpenVirtualDisk(vhdxPath, &err);
        TEST_ASSERT(vdisk == nullptr, "VHDX rejects invalid sectorSize and non-power-of-2 blockSize");
        fs::remove(vhdxPath);
    }
}

void TestRegressionVdiAndVmdkHardening() {
    std::cout << "\n=== TestRegressionVdiAndVmdkHardening ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);

    // 1. VDI invalid sectorSize (non-power-of-2 / < 512) and huge totalBlocks
    {
        fs::path vdiPath = tempDir / "test_bad_vdi.vdi";
        std::vector<uint8_t> data(4096, 0);
        auto* hdr = reinterpret_cast<titanhub::vhd::VdiHeader*>(data.data());
        hdr->signature = titanhub::vhd::VDI_IMAGE_SIGNATURE;
        hdr->version = titanhub::vhd::VDI_VERSION_1_1;
        hdr->sectorSize = 300; // Invalid!
        hdr->blockSize = 1048576;
        hdr->diskSize = 16777216;
        hdr->totalBlocks = 0xFFFFFFFFU;
        hdr->offsetBlocks = 512;

        std::ofstream out(vdiPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();

        std::string err;
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(vdiPath, &err) == nullptr, "VDI rejects invalid sectorSize and oversized totalBlocks");
        fs::remove(vdiPath);
    }

    // 2. VMDK Sparse capacity overflow (* 512) and huge numGTEsPerGT
    {
        fs::path vmdkPath = tempDir / "test_bad_vmdk.vmdk";
        std::vector<uint8_t> data(4096, 0);
        auto* hdr = reinterpret_cast<titanhub::vhd::VmdkSparseHeader*>(data.data());
        hdr->magicNumber = titanhub::vhd::VMDK_SPARSE_MAGIC;
        hdr->version = 1;
        hdr->capacity = 0x0100000000000000ULL; // Overflows * 512!
        hdr->grainSize = 128;
        hdr->numGTEsPerGT = 0xFFFFFFFFU;
        hdr->gdOffset = 4;

        std::ofstream out(vmdkPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.close();

        std::string err;
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(vmdkPath, &err) == nullptr, "VMDK rejects capacity*512 overflow and huge numGTEsPerGT");
        fs::remove(vmdkPath);
    }
}

void TestRegressionDetectorBoundsAndZfs256K() {
    std::cout << "\n=== TestRegressionDetectorBoundsAndZfs256K ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests";
    fs::create_directories(tempDir);

    // 1. Btrfs short-buffer (exact 0x10048 bytes: magic present, label field truncated!)
    {
        std::vector<uint8_t> shortBtrfs(0x10048, 0);
        std::memcpy(shortBtrfs.data() + 0x10040, "_BHRfS_M", 8);
        std::string label;
        auto fmt = titanhub::DiskFormatDetector::DetectFormatFromBuffer(shortBtrfs, &label);
        TEST_ASSERT(fmt == titanhub::FsFormat::Btrfs, "Btrfs detected safely in short 0x10048-byte buffer");
        TEST_ASSERT(label == "Btrfs", "Btrfs short-buffer falls back to default label without heap over-read");
    }

    // 2. ZFS spa_version boundary (buffer ends at off + 8, must NOT read 11 bytes!)
    {
        std::vector<uint8_t> edgeBuf(512 + 8, 0);
        std::memcpy(edgeBuf.data() + 512, "spa_vers", 8);
        std::string label;
        auto fmt = titanhub::DiskFormatDetector::DetectFormatFromBuffer(edgeBuf, &label);
        TEST_ASSERT(fmt == titanhub::FsFormat::Unknown, "spa_version boundary check avoids 3-byte over-read");
    }

    // 3. ZFS Label 0 Uberblock at 0x20000 (128 KiB) via DetectFormat (256 KiB probe!)
    {
        fs::path zfsPath = tempDir / "test_zfs_uberblock_128k.img";
        std::vector<uint8_t> zfsBuf(262144, 0);
        uint64_t uberMagic = 0x00bab10cULL;
        std::memcpy(zfsBuf.data() + 0x20000, &uberMagic, sizeof(uberMagic));

        std::ofstream out(zfsPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(zfsBuf.data()), static_cast<std::streamsize>(zfsBuf.size()));
        out.close();

        std::string label;
        uint64_t totalBytes = 0;
        auto fmt = titanhub::DiskFormatDetector::DetectFormat(zfsPath.string(), &label, &totalBytes);
        TEST_ASSERT(fmt == titanhub::FsFormat::ZFS, "ZFS Label 0 Uberblock at 0x20000 detected via 256 KiB probe");
        TEST_ASSERT(label == "ZFS Pool", "ZFS Label 0 Uberblock label matches");
        TEST_ASSERT(totalBytes == 262144, "ZFS 256 KiB file size matches");
        fs::remove(zfsPath);
    }
}

void TestRegressionCompressionLz4AndRle() {
    std::cout << "\n=== TestRegressionCompressionLz4AndRle ===\n";

    // 1. LZ4 tiny inputs (< 12 bytes and boundary sizes 1..16)
    bool allTinyOk = true;
    for (size_t sz = 1; sz <= 16; ++sz) {
        std::vector<uint8_t> src;
        src.reserve(sz);
        for (size_t i = 0; i < sz; ++i) {
            src.push_back(static_cast<uint8_t>('A' + i));
        }
        std::vector<uint8_t> comp;
        size_t cSize = titanhub::CompressionEngine::CompressLZ4(src, comp);
        std::vector<uint8_t> decomp(sz, 0);
        if (cSize == 0 || !titanhub::CompressionEngine::DecompressLZ4(comp, decomp) || decomp != src) {
            allTinyOk = false;
            break;
        }
    }
    TEST_ASSERT(allTinyOk, "LZ4 tiny inputs (1..16 bytes) compress and decompress cleanly with zero UB");

    // 2. LZ4 trailing literals preservation on all-identical buffer
    {
        std::vector<uint8_t> src(128, 0x5A);
        std::vector<uint8_t> comp;
        size_t cSize = titanhub::CompressionEngine::CompressLZ4(src, comp);
        std::vector<uint8_t> decomp(src.size(), 0);
        TEST_ASSERT(cSize > 0 && titanhub::CompressionEngine::DecompressLZ4(comp, decomp) && decomp == src,
                    "LZ4 identical-byte stream preserves trailing literals and round-trips");
    }

    // 3. LZ4 corrupt offset == 0 and offset > (op - dst) rejected before pointer subtraction
    {
        std::vector<uint8_t> badZeroOffset = {0x10, 'A', 0x00, 0x00}; // 1 lit 'A', match offset=0
        std::vector<uint8_t> out(16, 0);
        TEST_ASSERT(!titanhub::CompressionEngine::DecompressLZ4(badZeroOffset, out),
                    "LZ4 rejects offset == 0");

        std::vector<uint8_t> badLargeOffset = {0x10, 'A', 0xF4, 0x01}; // 1 lit 'A', match offset=500 > 1
        TEST_ASSERT(!titanhub::CompressionEngine::DecompressLZ4(badLargeOffset, out),
                    "LZ4 rejects offset > (op - dst) safely without pointer underflow");
    }

    // 4. RLE bounds validation
    {
        std::vector<uint8_t> oddRle = {5, 'A', 3};
        std::vector<uint8_t> dst(8, 0);
        TEST_ASSERT(!titanhub::CompressionEngine::DecompressRLE(oddRle, dst), "RLE rejects odd-length stream");

        std::vector<uint8_t> zeroRunRle = {0, 'A'};
        TEST_ASSERT(!titanhub::CompressionEngine::DecompressRLE(zeroRunRle, dst), "RLE rejects run == 0");

        std::vector<uint8_t> overflowRle = {20, 'A'};
        TEST_ASSERT(!titanhub::CompressionEngine::DecompressRLE(overflowRle, dst), "RLE rejects run exceeding dst size");
    }
}

void TestRegressionIpcProtocolAndJsonParser() {
    std::cout << "\n=== TestRegressionIpcProtocolAndJsonParser ===\n";

    // 1. TitanZFS IPC magic and command safety (NEVER cmd 6 = IpcCmdZpoolDestroy!)
    const auto* zfsSpec = titanhub::MultiEngineIpcManager::FindServiceSpec(titanhub::FsFormat::ZFS);
    TEST_ASSERT(zfsSpec != nullptr, "TitanZFS IPC spec found");
    if (zfsSpec) {
        TEST_ASSERT(zfsSpec->magic == 0x5A46534950433031ULL, "TitanZFS magic is ZFSIPC01 (0x5A46534950433031ULL)");
        TEST_ASSERT(zfsSpec->cmdServiceStatus == 13 && zfsSpec->cmdServiceStatus != 6, "TitanZFS ServiceStatus is 13 (NEVER 6)");
        TEST_ASSERT(zfsSpec->cmdMount == 11, "TitanZFS Mount command is 11");
        TEST_ASSERT(zfsSpec->cmdUnmount == 12, "TitanZFS Unmount command is 12");
        TEST_ASSERT(zfsSpec->cmdListMounts == 7, "TitanZFS ListMounts command is 7");
    }

    // 2. TitanReFS / TitanNTFS '|' delimiter and Ext2/Ext3 support
    const auto* refsSpec = titanhub::MultiEngineIpcManager::FindServiceSpec(titanhub::FsFormat::ReFS);
    const auto* ntfsSpec = titanhub::MultiEngineIpcManager::FindServiceSpec(titanhub::FsFormat::NTFS);
    TEST_ASSERT(refsSpec != nullptr && refsSpec->argDelimiter == '|', "TitanReFS uses '|' delimiter");
    TEST_ASSERT(ntfsSpec != nullptr && ntfsSpec->argDelimiter == '|', "TitanNTFS uses '|' delimiter");
    if (refsSpec) {
        std::string payload = titanhub::MultiEngineIpcManager::BuildMountPayload(*refsSpec, "\\\\.\\PhysicalDrive2", "R:", "rw");
        TEST_ASSERT(payload == "\\\\.\\PhysicalDrive2|R:|rw", "TitanReFS BuildMountPayload uses '|' delimiter");
    }

    const auto* ext2Spec = titanhub::MultiEngineIpcManager::FindServiceSpec(titanhub::FsFormat::Ext2);
    const auto* ext3Spec = titanhub::MultiEngineIpcManager::FindServiceSpec(titanhub::FsFormat::Ext3);
    const auto* ext4Spec = titanhub::MultiEngineIpcManager::FindServiceSpec(titanhub::FsFormat::Ext4);
    TEST_ASSERT(ext2Spec != nullptr && ext3Spec != nullptr && ext2Spec == ext4Spec && ext3Spec == ext4Spec,
                "Ext2 and Ext3 resolve cleanly to TitanExt IPC service");

    // 3. Plain-text OK and JSON response handling
    TEST_ASSERT(titanhub::MultiEngineIpcManager::IsMountSuccessResponse("{\"status\":\"mounted\"}"), "JSON mounted accepted");
    TEST_ASSERT(titanhub::MultiEngineIpcManager::IsMountSuccessResponse("OK"), "Plain-text OK accepted for mount");
    TEST_ASSERT(titanhub::MultiEngineIpcManager::IsMountSuccessResponse("OK: mounted R:"), "Plain-text OK: accepted for mount");
    TEST_ASSERT(!titanhub::MultiEngineIpcManager::IsMountSuccessResponse("ERR: busy"), "Error text rejected for mount");
    TEST_ASSERT(titanhub::MultiEngineIpcManager::IsUnmountSuccessResponse("{\"status\":\"unmounted\"}"), "JSON unmounted accepted");
    TEST_ASSERT(titanhub::MultiEngineIpcManager::IsUnmountSuccessResponse("OK|unmounted"), "Plain-text OK| accepted for unmount");

    // 4. JSON mount parser per-object boundary clamping & npos safety
    {
        std::string json =
            "{\"mounts\":["
            "{\"drive\":\"R:\",\"device\":\"C:\\\\refs.img\",\"totalBytes\":1048576},"
            "{\"drive\":\"B:\",\"device\":\"\\\\.\\PhysicalDrive1\",\"subvol\":\"@home\",\"totalBytes\":2097152}"
            "]}";
        std::vector<titanhub::VolumeInfo> mounts;
        titanhub::MultiEngineIpcManager::ParseMountsJson(json, titanhub::FsFormat::Btrfs, mounts);
        TEST_ASSERT(mounts.size() == 2, "JSON parser extracted both mount objects");
        if (mounts.size() == 2) {
            TEST_ASSERT(mounts[0].mountedDriveLetter == "R:" && mounts[0].activeSubvolume.empty(),
                        "Object 0 does not steal subvol from Object 1 (per-object boundary clamped)");
            TEST_ASSERT(mounts[0].totalBytes == 1048576, "Object 0 totalBytes parsed");
            TEST_ASSERT(mounts[1].mountedDriveLetter == "B:" && mounts[1].activeSubvolume == "@home",
                        "Object 1 subvol parsed cleanly");
            TEST_ASSERT(mounts[1].totalBytes == 2097152, "Object 1 totalBytes parsed");
        }

        // Truncated/malformed JSON must not throw or crash
        std::vector<titanhub::VolumeInfo> badMounts;
        titanhub::MultiEngineIpcManager::ParseMountsJson("{\"mounts\":[{\"drive\":\"Z:", titanhub::FsFormat::ZFS, badMounts);
        TEST_ASSERT(badMounts.empty(), "Truncated JSON handled safely without out_of_range");
    }
}

namespace {

struct GoldenPartitionSpec {
    titanhub::FsFormat      expectedFs;
    std::string             expectedLabel;
    std::string             gptName;
    std::array<uint8_t, 16> typeGuid;
    std::array<uint8_t, 16> uniqueGuid;
    uint64_t                firstLba;
    uint64_t                sectorCount;
};

std::vector<uint8_t> BuildGoldenGpt7FsRawDisk(std::vector<GoldenPartitionSpec>& outSpecs) {
    constexpr uint64_t TOTAL_BYTES   = 4ULL * 1024ULL * 1024ULL; // 4 MiB = 8192 sectors
    constexpr uint32_t SECTOR_SIZE   = 512U;
    constexpr uint64_t TOTAL_SECTORS = TOTAL_BYTES / SECTOR_SIZE; // 8192
    constexpr uint32_t NUM_ENTRIES   = 128U;
    constexpr uint32_t ENTRY_SIZE    = 128U;
    constexpr uint64_t PART_SECTORS  = 512ULL; // 256 KiB per partition (fits ZFS 128 KiB Uberblock!)

    std::vector<uint8_t> disk(TOTAL_BYTES, 0);

    // 1. Protective MBR at LBA 0
    disk[510] = 0x55;
    disk[511] = 0xAA;
    disk[446 + 4] = 0xEE;
    uint32_t pmbrStart = 1U;
    uint32_t pmbrLen = static_cast<uint32_t>(TOTAL_SECTORS - 1ULL);
    std::memcpy(&disk[446 + 8], &pmbrStart, 4);
    std::memcpy(&disk[446 + 12], &pmbrLen, 4);

    // Standard GPT Type GUIDs (mixed-endian on disk)
    const std::array<uint8_t, 16> kLinuxFsGuid = {
        0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47, 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4
    };
    const std::array<uint8_t, 16> kMsBasicDataGuid = {
        0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7
    };
    const std::array<uint8_t, 16> kZfsGuid = {
        0xC3, 0x8C, 0x89, 0x6A, 0xD2, 0x1D, 0xB2, 0x11, 0x99, 0xA6, 0x08, 0x00, 0x20, 0x73, 0x66, 0x31
    };

    outSpecs = {
        {titanhub::FsFormat::Ext4,  "TITAN_EXT4",      "TitanExt4",  kLinuxFsGuid,     {0x11,0x01,0,0,0,0,0,0,0,0,0,0,0,0,0,0x01},   64, PART_SECTORS},
        {titanhub::FsFormat::XFS,   "TITAN_XFS",       "TitanXFS",   kLinuxFsGuid,     {0x22,0x02,0,0,0,0,0,0,0,0,0,0,0,0,0,0x02},  576, PART_SECTORS},
        {titanhub::FsFormat::F2FS,  "TITAN_F2FS",      "TitanF2FS",  kLinuxFsGuid,     {0x33,0x03,0,0,0,0,0,0,0,0,0,0,0,0,0,0x03}, 1088, PART_SECTORS},
        {titanhub::FsFormat::NTFS,  "Local Disk",      "TitanNTFS",  kMsBasicDataGuid, {0x44,0x04,0,0,0,0,0,0,0,0,0,0,0,0,0,0x04}, 1600, PART_SECTORS},
        {titanhub::FsFormat::Btrfs, "TITAN_BTRFS",     "TitanBtrfs", kLinuxFsGuid,     {0x55,0x05,0,0,0,0,0,0,0,0,0,0,0,0,0,0x05}, 2112, PART_SECTORS},
        {titanhub::FsFormat::ReFS,  "Resilient Volume","TitanReFS",  kMsBasicDataGuid, {0x66,0x06,0,0,0,0,0,0,0,0,0,0,0,0,0,0x06}, 2624, PART_SECTORS},
        {titanhub::FsFormat::ZFS,   "ZFS Pool",        "TitanZFS",   kZfsGuid,         {0x77,0x07,0,0,0,0,0,0,0,0,0,0,0,0,0,0x07}, 3136, PART_SECTORS}
    };

    // 2. Populate GPT Partition Entry Array (LBA 2..33 = 16384 bytes)
    std::vector<uint8_t> entryArray(static_cast<size_t>(NUM_ENTRIES) * ENTRY_SIZE, 0);
    for (size_t idx = 0; idx < outSpecs.size(); ++idx) {
        const auto& sp = outSpecs[idx];
        uint8_t* ent = entryArray.data() + idx * ENTRY_SIZE;
        std::memcpy(ent + 0, sp.typeGuid.data(), 16);
        std::memcpy(ent + 16, sp.uniqueGuid.data(), 16);
        const uint64_t firstLba = sp.firstLba;
        const uint64_t lastLba = sp.firstLba + sp.sectorCount - 1ULL;
        std::memcpy(ent + 32, &firstLba, 8);
        std::memcpy(ent + 40, &lastLba, 8);
        for (size_t c = 0; c < std::min<size_t>(sp.gptName.size(), 36); ++c) {
            uint16_t u16 = static_cast<unsigned char>(sp.gptName[c]);
            std::memcpy(ent + 56 + c * 2, &u16, 2);
        }

        // Write genuine filesystem superblock inside partition
        const size_t base = static_cast<size_t>(sp.firstLba * SECTOR_SIZE);
        switch (sp.expectedFs) {
            case titanhub::FsFormat::Ext4: {
                uint16_t magic = 0xEF53U;
                uint32_t compat = 0x0004U;
                uint32_t incompat = 0x0040U;
                std::memcpy(&disk[base + 0x438], &magic, 2);
                std::memcpy(&disk[base + 0x45C], &compat, 4);
                std::memcpy(&disk[base + 0x460], &incompat, 4);
                std::memcpy(&disk[base + 0x478], sp.expectedLabel.data(), sp.expectedLabel.size());
                break;
            }
            case titanhub::FsFormat::XFS: {
                std::memcpy(&disk[base + 0], "XFSB", 4);
                std::memcpy(&disk[base + 108], sp.expectedLabel.data(), sp.expectedLabel.size());
                break;
            }
            case titanhub::FsFormat::F2FS: {
                uint32_t magic = 0xF2F52010U;
                std::memcpy(&disk[base + 0x400], &magic, 4);
                for (size_t c = 0; c < sp.expectedLabel.size(); ++c) {
                    uint16_t u16 = static_cast<unsigned char>(sp.expectedLabel[c]);
                    std::memcpy(&disk[base + 0x47C + c * 2], &u16, 2);
                }
                break;
            }
            case titanhub::FsFormat::NTFS: {
                disk[base + 0] = 0xEB; disk[base + 1] = 0x52; disk[base + 2] = 0x90;
                std::memcpy(&disk[base + 3], "NTFS    ", 8);
                disk[base + 510] = 0x55; disk[base + 511] = 0xAA;
                break;
            }
            case titanhub::FsFormat::Btrfs: {
                std::memcpy(&disk[base + 0x10040], "_BHRfS_M", 8);
                std::memcpy(&disk[base + 0x1012F], sp.expectedLabel.data(), sp.expectedLabel.size());
                break;
            }
            case titanhub::FsFormat::ReFS: {
                std::memcpy(&disk[base + 3], "ReFS", 4);
                disk[base + 510] = 0x55; disk[base + 511] = 0xAA;
                break;
            }
            case titanhub::FsFormat::ZFS: {
                std::memcpy(&disk[base + 0x4000], "spa_version", 11);
                uint64_t uberMagic = 0x00bab10cULL;
                std::memcpy(&disk[base + 0x20000], &uberMagic, 8);
                break;
            }
            default:
                break;
        }

        // Plant unique end-of-partition sentinel bytes for bit-for-bit verification across full partition
        for (size_t b = 0; b < 64; ++b) {
            disk[base + 0x3F000 + b] = static_cast<uint8_t>((idx * 37 + b * 13 + 0x5A) & 0xFF);
        }
    }

    const uint32_t entriesCrc32 = titanhub::vhd::ComputeCrc32(entryArray.data(), entryArray.size());
    std::memcpy(&disk[2 * SECTOR_SIZE], entryArray.data(), entryArray.size());
    // Backup entry array at LBA (TOTAL_SECTORS - 33) = 8159
    std::memcpy(&disk[(TOTAL_SECTORS - 33ULL) * SECTOR_SIZE], entryArray.data(), entryArray.size());

    // 3. Write Primary GPT Header at LBA 1 with valid IEEE 802.3 CRC32
    auto writeGptHeader = [&](uint64_t currentLba, uint64_t backupLba, uint64_t partEntryLba) {
        uint8_t* hdr = &disk[currentLba * SECTOR_SIZE];
        std::memcpy(hdr + 0, "EFI PART", 8);
        uint32_t rev = 0x00010000U;
        uint32_t hdrSize = 92U;
        uint64_t firstUsable = 34ULL;
        uint64_t lastUsable = TOTAL_SECTORS - 34ULL;
        const std::array<uint8_t, 16> diskGuid = {
            0x01,0x23,0x45,0x67,0x89,0xAB,0xCD,0xEF,0xFE,0xDC,0xBA,0x98,0x76,0x54,0x32,0x10
        };
        std::memcpy(hdr + 8, &rev, 4);
        std::memcpy(hdr + 12, &hdrSize, 4);
        std::memset(hdr + 16, 0, 4);
        std::memcpy(hdr + 24, &currentLba, 8);
        std::memcpy(hdr + 32, &backupLba, 8);
        std::memcpy(hdr + 40, &firstUsable, 8);
        std::memcpy(hdr + 48, &lastUsable, 8);
        std::memcpy(hdr + 56, diskGuid.data(), 16);
        std::memcpy(hdr + 72, &partEntryLba, 8);
        std::memcpy(hdr + 80, &NUM_ENTRIES, 4);
        std::memcpy(hdr + 84, &ENTRY_SIZE, 4);
        std::memcpy(hdr + 88, &entriesCrc32, 4);
        const uint32_t hdrCrc32 = titanhub::vhd::ComputeCrc32(hdr, hdrSize);
        std::memcpy(hdr + 16, &hdrCrc32, 4);
    };

    writeGptHeader(1ULL, TOTAL_SECTORS - 1ULL, 2ULL);
    writeGptHeader(TOTAL_SECTORS - 1ULL, 1ULL, TOTAL_SECTORS - 33ULL);
    return disk;
}

void WriteBytesToFile(const fs::path& p, const std::vector<uint8_t>& data) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    out.close();
}

fs::path WrapAsVhdFixed(const fs::path& dir, const std::vector<uint8_t>& raw) {
    fs::path p = dir / "golden_fixed.vhd";
    std::vector<uint8_t> buf(raw.size() + 512, 0);
    std::memcpy(buf.data(), raw.data(), raw.size());
    auto* ftr = reinterpret_cast<titanhub::vhd::VhdFooter*>(&buf[raw.size()]);
    std::memcpy(ftr->cookie, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
    ftr->features = titanhub::vhd::SwapBe32(0x00000002U);
    ftr->fileFormatVersion = titanhub::vhd::SwapBe32(0x00010000U);
    ftr->dataOffset = 0xFFFFFFFFFFFFFFFFULL;
    ftr->originalSize = titanhub::vhd::SwapBe64(raw.size());
    ftr->currentSize = titanhub::vhd::SwapBe64(raw.size());
    ftr->diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Fixed));
    const uint32_t csum = titanhub::vhd::ComputeVhdChecksum(
        reinterpret_cast<const uint8_t*>(ftr), sizeof(*ftr), offsetof(titanhub::vhd::VhdFooter, checksum));
    ftr->checksum = titanhub::vhd::SwapBe32(csum);
    WriteBytesToFile(p, buf);
    return p;
}

fs::path WrapAsVhdDynamic(const fs::path& dir, const std::vector<uint8_t>& raw) {
    fs::path p = dir / "golden_dynamic.vhd";
    constexpr uint32_t BLOCK_SIZE = 2U * 1024U * 1024U; // 2 MiB
    constexpr uint32_t BITMAP_BYTES = 512U;
    const uint32_t numBlocks = static_cast<uint32_t>(raw.size() / BLOCK_SIZE);
    const size_t blockStride = BITMAP_BYTES + BLOCK_SIZE;
    const size_t dataStart = 2048U; // sector 4
    std::vector<uint8_t> buf(dataStart + static_cast<size_t>(numBlocks) * blockStride + 512U, 0);

    auto* ftr = reinterpret_cast<titanhub::vhd::VhdFooter*>(&buf[0]);
    std::memcpy(ftr->cookie, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
    ftr->features = titanhub::vhd::SwapBe32(0x00000002U);
    ftr->fileFormatVersion = titanhub::vhd::SwapBe32(0x00010000U);
    ftr->dataOffset = titanhub::vhd::SwapBe64(512ULL);
    ftr->originalSize = titanhub::vhd::SwapBe64(raw.size());
    ftr->currentSize = titanhub::vhd::SwapBe64(raw.size());
    ftr->diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Dynamic));
    const uint32_t fCsum = titanhub::vhd::ComputeVhdChecksum(
        reinterpret_cast<const uint8_t*>(ftr), sizeof(*ftr), offsetof(titanhub::vhd::VhdFooter, checksum));
    ftr->checksum = titanhub::vhd::SwapBe32(fCsum);

    auto* dyn = reinterpret_cast<titanhub::vhd::VhdDynamicHeader*>(&buf[512]);
    std::memcpy(dyn->cookie, titanhub::vhd::VHD_COOKIE_DYNAMIC, 8);
    dyn->dataOffset = 0xFFFFFFFFFFFFFFFFULL;
    dyn->tableOffset = titanhub::vhd::SwapBe64(1536ULL);
    dyn->headerVersion = titanhub::vhd::SwapBe32(0x00010000U);
    dyn->maxTableEntries = titanhub::vhd::SwapBe32(numBlocks);
    dyn->blockSize = titanhub::vhd::SwapBe32(BLOCK_SIZE);
    const uint32_t dCsum = titanhub::vhd::ComputeVhdChecksum(
        reinterpret_cast<const uint8_t*>(dyn), sizeof(*dyn), offsetof(titanhub::vhd::VhdDynamicHeader, checksum));
    dyn->checksum = titanhub::vhd::SwapBe32(dCsum);

    for (uint32_t b = 0; b < numBlocks; ++b) {
        const size_t blkOff = dataStart + static_cast<size_t>(b) * blockStride;
        const uint32_t beSector = titanhub::vhd::SwapBe32(static_cast<uint32_t>(blkOff / 512U));
        std::memcpy(&buf[1536 + static_cast<size_t>(b) * 4U], &beSector, 4);
        std::memset(&buf[blkOff], 0xFF, BITMAP_BYTES); // All sectors allocated
        std::memcpy(&buf[blkOff + BITMAP_BYTES], &raw[static_cast<size_t>(b) * BLOCK_SIZE], BLOCK_SIZE);
    }

    std::memcpy(&buf[dataStart + static_cast<size_t>(numBlocks) * blockStride], ftr, 512);
    WriteBytesToFile(p, buf);
    return p;
}

fs::path WrapAsVhdx(const fs::path& dir, const std::vector<uint8_t>& raw) {
    fs::path p = dir / "golden.vhdx";
    constexpr uint32_t BLOCK_SIZE = 1048576U; // 1 MiB
    const uint32_t numBlocks = static_cast<uint32_t>(raw.size() / BLOCK_SIZE);
    const size_t payloadBase = 0x300000U; // 3 MiB
    std::vector<uint8_t> buf(payloadBase + raw.size(), 0);

    std::memcpy(&buf[0], titanhub::vhd::VHDX_FILE_IDENTIFIER, 8);
    auto* reg = reinterpret_cast<titanhub::vhd::VhdxRegionTableHeader*>(&buf[0x30000]);
    std::memcpy(reg->signature, titanhub::vhd::VHDX_REGION_SIGNATURE, 4);
    reg->entryCount = 2;
    std::memcpy(reg->entries[0].guid, titanhub::vhd::VHDX_BAT_GUID, 16);
    reg->entries[0].fileOffset = 0x100000ULL;
    reg->entries[0].length = 65536U;
    std::memcpy(reg->entries[1].guid, titanhub::vhd::VHDX_METADATA_GUID, 16);
    reg->entries[1].fileOffset = 0x200000ULL;
    reg->entries[1].length = 65536U;

    auto* metaHdr = reinterpret_cast<titanhub::vhd::VhdxMetadataTableHeader*>(&buf[0x200000]);
    std::memcpy(metaHdr->signature, titanhub::vhd::VHDX_METADATA_SIGNATURE, 8);
    metaHdr->entryCount = 3;
    auto* entries = reinterpret_cast<titanhub::vhd::VhdxMetadataEntry*>(
        &buf[0x200000 + sizeof(titanhub::vhd::VhdxMetadataTableHeader)]);
    uint64_t vsz = raw.size();
    uint32_t secSz = 512U;
    uint32_t blkSz = BLOCK_SIZE;
    std::memcpy(entries[0].itemId, titanhub::vhd::VHDX_META_DISK_SIZE_GUID, 16);
    entries[0].offset = 4096; entries[0].length = 8;
    std::memcpy(&buf[0x200000 + 4096], &vsz, 8);
    std::memcpy(entries[1].itemId, titanhub::vhd::VHDX_META_SECTOR_SIZE_GUID, 16);
    entries[1].offset = 4112; entries[1].length = 4;
    std::memcpy(&buf[0x200000 + 4112], &secSz, 4);
    std::memcpy(entries[2].itemId, titanhub::vhd::VHDX_META_FILE_PARAMS_GUID, 16);
    entries[2].offset = 4128; entries[2].length = 8;
    std::memcpy(&buf[0x200000 + 4128], &blkSz, 4);

    for (uint32_t b = 0; b < numBlocks; ++b) {
        const uint64_t fileMb = 3ULL + b;
        const uint64_t batVal = (fileMb << 20) | titanhub::vhd::VhdxBlockFullyPresent;
        std::memcpy(&buf[0x100000 + static_cast<size_t>(b) * 8U], &batVal, 8);
        std::memcpy(&buf[payloadBase + static_cast<size_t>(b) * BLOCK_SIZE],
                    &raw[static_cast<size_t>(b) * BLOCK_SIZE], BLOCK_SIZE);
    }

    WriteBytesToFile(p, buf);
    return p;
}

fs::path WrapAsVdi(const fs::path& dir, const std::vector<uint8_t>& raw) {
    fs::path p = dir / "golden.vdi";
    constexpr uint32_t BLOCK_SIZE = 1048576U; // 1 MiB
    constexpr uint32_t OFFSET_BLOCKS = 512U;
    constexpr uint32_t OFFSET_DATA = 1048576U;
    const uint32_t numBlocks = static_cast<uint32_t>(raw.size() / BLOCK_SIZE);

    std::vector<uint8_t> buf(OFFSET_DATA + raw.size(), 0);
    auto* hdr = reinterpret_cast<titanhub::vhd::VdiHeader*>(buf.data());
    std::memcpy(hdr->text, titanhub::vhd::VDI_TEXT_SIGNATURE, std::strlen(titanhub::vhd::VDI_TEXT_SIGNATURE));
    hdr->signature = titanhub::vhd::VDI_IMAGE_SIGNATURE;
    hdr->version = titanhub::vhd::VDI_VERSION_1_1;
    hdr->headerSize = sizeof(titanhub::vhd::VdiHeader);
    hdr->imageType = static_cast<uint32_t>(titanhub::vhd::VdiImageType::NormalDynamic);
    hdr->offsetBlocks = OFFSET_BLOCKS;
    hdr->offsetData = OFFSET_DATA;
    hdr->sectorSize = 512U;
    hdr->diskSize = raw.size();
    hdr->blockSize = BLOCK_SIZE;
    hdr->totalBlocks = numBlocks;
    hdr->allocatedBlocks = numBlocks;

    for (uint32_t b = 0; b < numBlocks; ++b) {
        std::memcpy(&buf[OFFSET_BLOCKS + static_cast<size_t>(b) * 4U], &b, 4);
        std::memcpy(&buf[OFFSET_DATA + static_cast<size_t>(b) * BLOCK_SIZE],
                    &raw[static_cast<size_t>(b) * BLOCK_SIZE], BLOCK_SIZE);
    }
    WriteBytesToFile(p, buf);
    return p;
}

fs::path WrapAsVmdkSparse(const fs::path& dir, const std::vector<uint8_t>& raw) {
    fs::path p = dir / "golden_sparse.vmdk";
    constexpr uint64_t GRAIN_SECTORS = 128ULL; // 64 KiB
    constexpr uint64_t GRAIN_BYTES = GRAIN_SECTORS * 512ULL;
    constexpr uint32_t NUM_GTES = 512U;
    constexpr uint64_t GD_SECTOR = 4ULL;
    constexpr uint64_t GT_SECTOR = 8ULL;
    constexpr uint64_t DATA_SECTOR = 128ULL;
    const uint64_t numGrains = raw.size() / GRAIN_BYTES;

    std::vector<uint8_t> buf(static_cast<size_t>(DATA_SECTOR * 512ULL) + raw.size(), 0);
    auto* hdr = reinterpret_cast<titanhub::vhd::VmdkSparseHeader*>(buf.data());
    hdr->magicNumber = titanhub::vhd::VMDK_SPARSE_MAGIC;
    hdr->version = 1U;
    hdr->flags = 3U;
    hdr->capacity = raw.size() / 512ULL;
    hdr->grainSize = GRAIN_SECTORS;
    hdr->numGTEsPerGT = NUM_GTES;
    hdr->gdOffset = GD_SECTOR;
    hdr->overHead = DATA_SECTOR;

    uint32_t gtSec32 = static_cast<uint32_t>(GT_SECTOR);
    std::memcpy(&buf[GD_SECTOR * 512ULL], &gtSec32, 4);

    for (uint64_t g = 0; g < numGrains; ++g) {
        const uint32_t grainSec = static_cast<uint32_t>(DATA_SECTOR + g * GRAIN_SECTORS);
        std::memcpy(&buf[GT_SECTOR * 512ULL + g * 4ULL], &grainSec, 4);
        std::memcpy(&buf[static_cast<size_t>(grainSec) * 512ULL],
                    &raw[static_cast<size_t>(g * GRAIN_BYTES)], static_cast<size_t>(GRAIN_BYTES));
    }
    WriteBytesToFile(p, buf);
    return p;
}

fs::path WrapAsQcow2(const fs::path& dir, const std::vector<uint8_t>& raw) {
    fs::path p = dir / "golden.qcow2";
    constexpr uint32_t CLUSTER_BITS = 16U; // 64 KiB
    constexpr uint64_t CLUSTER_SIZE = 1ULL << CLUSTER_BITS;
    constexpr uint64_t L1_OFFSET = CLUSTER_SIZE;
    constexpr uint64_t L2_OFFSET = 2ULL * CLUSTER_SIZE;
    constexpr uint64_t DATA_OFFSET = 3ULL * CLUSTER_SIZE;
    const uint64_t numClusters = raw.size() / CLUSTER_SIZE;

    std::vector<uint8_t> buf(static_cast<size_t>(DATA_OFFSET) + raw.size(), 0);
    auto* hdr = reinterpret_cast<titanhub::vhd::Qcow2Header*>(buf.data());
    hdr->magic = titanhub::vhd::SwapBe32(titanhub::vhd::QCOW2_MAGIC);
    hdr->version = titanhub::vhd::SwapBe32(3U);
    hdr->clusterBits = titanhub::vhd::SwapBe32(CLUSTER_BITS);
    hdr->size = titanhub::vhd::SwapBe64(raw.size());
    hdr->l1Size = titanhub::vhd::SwapBe32(1U);
    hdr->l1TableOffset = titanhub::vhd::SwapBe64(L1_OFFSET);

    const uint64_t l1Be = titanhub::vhd::SwapBe64(L2_OFFSET | titanhub::vhd::QCOW2_OFLAG_COPIED);
    std::memcpy(&buf[L1_OFFSET], &l1Be, 8);

    for (uint64_t c = 0; c < numClusters; ++c) {
        const uint64_t cOff = DATA_OFFSET + c * CLUSTER_SIZE;
        const uint64_t l2Be = titanhub::vhd::SwapBe64(cOff | titanhub::vhd::QCOW2_OFLAG_COPIED);
        std::memcpy(&buf[L2_OFFSET + c * 8ULL], &l2Be, 8);
        std::memcpy(&buf[cOff], &raw[static_cast<size_t>(c * CLUSTER_SIZE)], static_cast<size_t>(CLUSTER_SIZE));
    }
    WriteBytesToFile(p, buf);
    return p;
}

} // namespace

void TestGoldenMultiPartitionGptAcrossAllContainers() {
    std::cout << "\n=== TestGoldenMultiPartitionGptAcrossAllContainers ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests" / "golden";
    fs::create_directories(tempDir);

    std::vector<GoldenPartitionSpec> specs;
    const std::vector<uint8_t> rawDisk = BuildGoldenGpt7FsRawDisk(specs);

    fs::path rawPath = tempDir / "golden.raw";
    WriteBytesToFile(rawPath, rawDisk);
    fs::path vhdFixedPath = WrapAsVhdFixed(tempDir, rawDisk);
    fs::path vhdDynPath = WrapAsVhdDynamic(tempDir, rawDisk);
    fs::path vhdxPath = WrapAsVhdx(tempDir, rawDisk);
    fs::path vdiPath = WrapAsVdi(tempDir, rawDisk);
    fs::path vmdkPath = WrapAsVmdkSparse(tempDir, rawDisk);
    fs::path qcow2Path = WrapAsQcow2(tempDir, rawDisk);

    struct ContainerCase {
        const char* name;
        fs::path path;
        titanhub::vhd::VirtualDiskFormat expectedFmt;
    };
    const std::vector<ContainerCase> cases = {
        {"RawDisk",     rawPath,      titanhub::vhd::VirtualDiskFormat::RawImage},
        {"VHD Fixed",   vhdFixedPath, titanhub::vhd::VirtualDiskFormat::VhdFixed},
        {"VHD Dynamic", vhdDynPath,   titanhub::vhd::VirtualDiskFormat::VhdDynamic},
        {"VHDX",        vhdxPath,     titanhub::vhd::VirtualDiskFormat::VhdxDynamic},
        {"VDI",         vdiPath,      titanhub::vhd::VirtualDiskFormat::VdiDynamic},
        {"VMDK Sparse", vmdkPath,     titanhub::vhd::VirtualDiskFormat::VmdkSparse},
        {"QCOW2 v3",    qcow2Path,    titanhub::vhd::VirtualDiskFormat::Qcow2}
    };

    for (const auto& c : cases) {
        std::string err;
        auto disk = titanhub::vhd::OpenVirtualDisk(c.path, &err);
        TEST_ASSERT(disk != nullptr, std::string(c.name) + " golden container opened");
        if (!disk) continue;

        TEST_ASSERT(disk->GetFormat() == c.expectedFmt, std::string(c.name) + " container format matches");
        TEST_ASSERT(disk->GetVirtualSize() == rawDisk.size(), std::string(c.name) + " virtual capacity matches 4 MiB");

        titanhub::vhd::DiskIntegrityReport rep{};
        const bool verified = disk->VerifyIntegrity(rep);
        TEST_ASSERT(verified && rep.overallValid, std::string(c.name) + " VerifyIntegrity passed 100%");
        TEST_ASSERT(rep.partitionTable.isGpt && rep.partitionTable.gptHeaderCrc32Valid && rep.partitionTable.gptEntriesCrc32Valid,
                    std::string(c.name) + " Primary GPT Header & Entries CRC32 valid");
        TEST_ASSERT(rep.partitionTable.gptBackupHeaderPresent && rep.partitionTable.gptBackupHeaderCrc32Valid,
                    std::string(c.name) + " Backup GPT Header CRC32 valid");
        TEST_ASSERT(rep.boundaryReadsValid && rep.eofRecoveryValid,
                    std::string(c.name) + " boundary sector reads and EOF recovery valid");

        const auto& parts = rep.partitionTable.partitions;
        TEST_ASSERT(parts.size() == 7, std::string(c.name) + " discovered all 7 Titan FS partitions");
        if (parts.size() == 7) {
            bool allMatchBitForBit = true;
            for (size_t i = 0; i < 7; ++i) {
                const auto& p = parts[i];
                const auto& sp = specs[i];
                if (p.startSector != sp.firstLba || p.sectorCount != sp.sectorCount ||
                    p.typeGuid != sp.typeGuid || p.uniqueGuid != sp.uniqueGuid ||
                    p.partName != sp.gptName || p.detectedFs != sp.expectedFs ||
                    p.fsLabel != sp.expectedLabel) {
                    allMatchBitForBit = false;
                    std::cerr << "  [Mismatch in " << c.name << " part " << (i + 1)
                              << ": expected fs=" << titanhub::FsFormatToString(sp.expectedFs)
                              << " got=" << titanhub::FsFormatToString(p.detectedFs)
                              << ", expected label=" << sp.expectedLabel << " got=" << p.fsLabel << "]\n";
                    break;
                }
                std::vector<uint8_t> partBuf(static_cast<size_t>(p.lengthBytes), 0);
                if (!disk->ReadBytes(p.startOffsetBytes, partBuf.size(), partBuf.data()) ||
                    std::memcmp(partBuf.data(), rawDisk.data() + p.startOffsetBytes, partBuf.size()) != 0) {
                    allMatchBitForBit = false;
                    std::cerr << "  [Bit-for-bit mismatch in " << c.name << " part " << (i + 1) << "]\n";
                    break;
                }
            }
            TEST_ASSERT(allMatchBitForBit, std::string(c.name) + " all 7 partitions (Ext4/XFS/F2FS/NTFS/Btrfs/ReFS/ZFS) match metadata & bit-for-bit data");
        }
    }

    fs::remove_all(tempDir);
}

void TestPersistentVirtualDiskSessionManagerAndFormatter() {
    std::cout << "\n=== TestPersistentVirtualDiskSessionManagerAndFormatter ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests" / "sessions";
    fs::create_directories(tempDir);

    // 1. Test VolumeFormatter across all 7 Titan FS types + FAT32 + exFAT
    const std::vector<std::pair<titanhub::FsFormat, std::string>> fmtCases = {
        {titanhub::FsFormat::ZFS,   "ZFS_FMT"},
        {titanhub::FsFormat::Btrfs, "BTRFS_FMT"},
        {titanhub::FsFormat::ReFS,  "REFS_FMT"},
        {titanhub::FsFormat::NTFS,  "NTFS_FMT"},
        {titanhub::FsFormat::Ext4,  "EXT4_FMT"},
        {titanhub::FsFormat::XFS,   "XFS_FMT"},
        {titanhub::FsFormat::F2FS,  "F2FS_FMT"},
        {titanhub::FsFormat::FAT32, "FAT32_FMT"},
        {titanhub::FsFormat::exFAT, "EXFAT_FMT"}
    };

    for (const auto& [fmt, lbl] : fmtCases) {
        fs::path imgPath = tempDir / (lbl + ".img");
        std::string err;
        const bool ok = titanhub::VolumeFormatter::FormatImage(imgPath, fmt, lbl, 1, err);
        TEST_ASSERT(ok, "VolumeFormatter created & verified " + std::string(titanhub::FsFormatToString(fmt)));
        std::string detLabel;
        const auto detFmt = titanhub::DiskFormatDetector::DetectFormat(imgPath.string(), &detLabel);
        TEST_ASSERT(detFmt == fmt, "DiskFormatDetector verified formatted " + std::string(titanhub::FsFormatToString(fmt)));
        fs::remove(imgPath);
    }

    // Safety guard: refuse physical devices and path traversal
    std::string blockErr;
    TEST_ASSERT(!titanhub::VolumeFormatter::FormatImage("\\\\.\\PhysicalDrive0", titanhub::FsFormat::NTFS, "NO", 1, blockErr),
                "VolumeFormatter blocks raw \\\\.\\PhysicalDrive0");
    TEST_ASSERT(!titanhub::VolumeFormatter::FormatImage("/dev/sda", titanhub::FsFormat::Ext4, "NO", 1, blockErr),
                "VolumeFormatter blocks /dev/sda");
    TEST_ASSERT(!titanhub::VolumeFormatter::FormatImage("../escape.img", titanhub::FsFormat::Btrfs, "NO", 1, blockErr),
                "VolumeFormatter blocks parent traversal (..)");

    // 2. Test persistent VirtualDiskSessionManager lifecycle
    std::vector<GoldenPartitionSpec> specs;
    const std::vector<uint8_t> rawDisk = BuildGoldenGpt7FsRawDisk(specs);
    fs::path vhdPath = WrapAsVhdFixed(tempDir, rawDisk);
    fs::path qcowPath = WrapAsQcow2(tempDir, rawDisk);

    titanhub::VirtualDiskSessionManager mgr;
    titanhub::VirtualDiskSessionSummary sum1{}, sum2{};
    std::string err;
    TEST_ASSERT(mgr.AttachDisk(vhdPath, {"C:", "D:"}, sum1, err), "SessionManager attached VHD persistently");
    TEST_ASSERT(mgr.AttachDisk(qcowPath, {"C:", "D:"}, sum2, err), "SessionManager attached QCOW2 persistently");
    TEST_ASSERT(mgr.SessionCount() == 2, "SessionManager keeps both IVirtualDisk handles alive");
    TEST_ASSERT(sum1.volumes.size() == 7 && sum2.volumes.size() == 7, "SessionManager exposed all 7 partitions per container");

    // Verify open handles remain readable AFTER AttachDisk returned
    std::vector<uint8_t> sec0Vhd(512, 0), sec0Qcow(512, 0);
    TEST_ASSERT(mgr.ReadSessionBytes(sum1.sessionId, 0, 512, sec0Vhd.data()) &&
                std::memcmp(sec0Vhd.data(), rawDisk.data(), 512) == 0,
                "Persistent VHD session reads sector 0 accurately after attach");
    TEST_ASSERT(mgr.ReadSessionBytes(sum2.sessionId, 0, 512, sec0Qcow.data()) &&
                std::memcmp(sec0Qcow.data(), rawDisk.data(), 512) == 0,
                "Persistent QCOW2 session reads sector 0 accurately after attach");

    // Verify all drive letters assigned across both sessions are unique
    auto allVols = mgr.GetMountedVolumes();
    std::set<std::string> uniqueDrives;
    for (const auto& v : allVols) uniqueDrives.insert(v.mountedDriveLetter);
    TEST_ASSERT(uniqueDrives.size() == allVols.size(), "SessionManager assigned distinct drive letters across all volumes");

    auto verifyReports = mgr.VerifyAllSessions();
    TEST_ASSERT(verifyReports.size() == 2 && verifyReports[0].second.overallValid && verifyReports[1].second.overallValid,
                "VerifyAllSessions passed on both live sessions");

    TEST_ASSERT(mgr.DetachSession(sum1.sessionId) && mgr.SessionCount() == 1, "Detaching session 1 leaves session 2 open");
    TEST_ASSERT(!mgr.ReadSessionBytes(sum1.sessionId, 0, 512, sec0Vhd.data()), "Detached session 1 is no longer readable");
    TEST_ASSERT(mgr.ReadSessionBytes(sum2.sessionId, 0, 512, sec0Qcow.data()), "Session 2 still readable after session 1 detach");
    mgr.DetachAll();
    TEST_ASSERT(mgr.SessionCount() == 0, "DetachAll closed all remaining virtual disk handles");

    fs::remove_all(tempDir);
}

void TestAll7DaemonsIpcProtocolAndLoopback() {
    std::cout << "\n=== TestAll7DaemonsIpcProtocolAndLoopback ===\n";

    // 1. Enforce strict 1 MiB cap matching all 7 daemons
    TEST_ASSERT(titanhub::MultiEngineIpcManager::MAX_IPC_PAYLOAD_BYTES == 1048576U,
                "IPC strict payload cap is exactly 1 MiB (1048576 bytes)");

    // 2. Verify all 7 daemon specs, magics, endpoints, and ZERO command collisions
    const auto& specs = titanhub::MultiEngineIpcManager::GetServiceSpecs();
    TEST_ASSERT(specs.size() == 7, "All 7 Titan daemons registered in ServiceIpcSpecs");

    std::set<uint64_t> seenMagics;
    std::set<std::wstring> seenPipes;
    std::set<std::string> seenSockets;
    for (const auto& s : specs) {
        TEST_ASSERT(seenMagics.insert(s.magic).second, std::string(s.name) + " has unique 64-bit IPC magic");
        TEST_ASSERT(seenPipes.insert(s.pipeName).second, std::string(s.name) + " has unique Windows Named Pipe");
        TEST_ASSERT(seenSockets.insert(s.unixSocketPath).second, std::string(s.name) + " has unique POSIX Unix socket");
        TEST_ASSERT(s.protocolVersion == 1U, std::string(s.name) + " protocolVersion == 1");

        // Ensure no command enum collisions among status/list/mount/unmount/scrub/snapshot
        std::set<uint32_t> coreCmds;
        TEST_ASSERT(coreCmds.insert(s.cmdServiceStatus).second, std::string(s.name) + " cmdServiceStatus unique");
        TEST_ASSERT(coreCmds.insert(s.cmdListMounts).second, std::string(s.name) + " cmdListMounts unique");
        TEST_ASSERT(coreCmds.insert(s.cmdMount).second, std::string(s.name) + " cmdMount unique");
        TEST_ASSERT(coreCmds.insert(s.cmdUnmount).second, std::string(s.name) + " cmdUnmount unique");
        if (s.cmdScrub != titanhub::MultiEngineIpcManager::CMD_UNSUPPORTED) {
            TEST_ASSERT(coreCmds.insert(s.cmdScrub).second, std::string(s.name) + " cmdScrub unique");
        }
        if (s.cmdSnapshot != titanhub::MultiEngineIpcManager::CMD_UNSUPPORTED) {
            TEST_ASSERT(coreCmds.insert(s.cmdSnapshot).second, std::string(s.name) + " cmdSnapshot unique");
        }

        // TitanZFS specific safety check: NEVER send cmd 6 (IpcCmdZpoolDestroy)
        if (s.format == titanhub::FsFormat::ZFS) {
            TEST_ASSERT(s.cmdPing != 6 && s.cmdServiceStatus != 6 && s.cmdListMounts != 6 &&
                        s.cmdMount != 6 && s.cmdUnmount != 6 && s.cmdScrub != 6 && s.cmdSnapshot != 6,
                        "TitanZFS never maps any hub command to destructive cmd 6 (ZpoolDestroy)");
        }

        // Wire frame encode/decode round-trip per daemon magic
        std::vector<uint8_t> reqFrame;
        TEST_ASSERT(titanhub::MultiEngineIpcManager::EncodeRequestFrame(s.magic, s.cmdServiceStatus, "ping_payload", reqFrame),
                    std::string(s.name) + " EncodeRequestFrame succeeded");
        uint32_t decCmd = 0;
        std::string decPayload;
        TEST_ASSERT(titanhub::MultiEngineIpcManager::DecodeRequestFrame(reqFrame, s.magic, decCmd, decPayload) &&
                    decCmd == s.cmdServiceStatus && decPayload == "ping_payload",
                    std::string(s.name) + " DecodeRequestFrame round-trip exact");
        TEST_ASSERT(!titanhub::MultiEngineIpcManager::DecodeRequestFrame(reqFrame, s.magic ^ 1ULL, decCmd, decPayload),
                    std::string(s.name) + " DecodeRequestFrame rejects wrong magic");
    }

    // 3. Reject oversized (> 1 MiB) payloads on encode and decode
    {
        std::string overPayload(titanhub::MultiEngineIpcManager::MAX_IPC_PAYLOAD_BYTES + 1U, 'X');
        std::vector<uint8_t> frame;
        TEST_ASSERT(!titanhub::MultiEngineIpcManager::EncodeRequestFrame(0x5A46534950433031ULL, 13, overPayload, frame),
                    "EncodeRequestFrame rejects payload > 1 MiB");
        TEST_ASSERT(!titanhub::MultiEngineIpcManager::EncodeResponseFrame(0x5A46534950433031ULL, 0, overPayload, frame),
                    "EncodeResponseFrame rejects payload > 1 MiB");

        titanhub::IpcResponseHeader badHdr{0x5A46534950433031ULL, 0, titanhub::MultiEngineIpcManager::MAX_IPC_PAYLOAD_BYTES + 1U};
        std::vector<uint8_t> badFrame(sizeof(badHdr));
        std::memcpy(badFrame.data(), &badHdr, sizeof(badHdr));
        uint32_t st = 0;
        std::string out;
        TEST_ASSERT(!titanhub::MultiEngineIpcManager::DecodeResponseFrame(badFrame, 0x5A46534950433031ULL, st, out),
                    "DecodeResponseFrame rejects payloadLength > 1 MiB");
    }

    // 4. Verify plain-text & JSON parsers across all 7 daemons' real response strings
    {
        TEST_ASSERT(titanhub::MultiEngineIpcManager::ParseServiceMountCount("{\"status\":\"running\",\"mountCount\":3}") == 3,
                    "ParseServiceMountCount parses JSON mountCount");
        TEST_ASSERT(titanhub::MultiEngineIpcManager::ParseServiceMountCount("Status: Active\nMounted Volumes: 2\n") == 2,
                    "ParseServiceMountCount parses ReFS/NTFS Mounted Volumes");
        TEST_ASSERT(titanhub::MultiEngineIpcManager::ParseServiceMountCount("TitanZFS Service: RUNNING\nActive Mounts: 4\n") == 4,
                    "ParseServiceMountCount parses TitanZFS Active Mounts");

        TEST_ASSERT(titanhub::MultiEngineIpcManager::IsMountSuccessResponse("Mounted 'tank/data' to Z:"),
                    "TitanZFS 'Mounted ...' response accepted");
        TEST_ASSERT(titanhub::MultiEngineIpcManager::IsUnmountSuccessResponse("Unmounted 'tank/data'"),
                    "TitanZFS 'Unmounted ...' response accepted");
        TEST_ASSERT(titanhub::MultiEngineIpcManager::IsMountSuccessResponse("Mounted C:\\refs.img to R:"),
                    "TitanReFS/NTFS 'Mounted ...' response accepted");

        // ReFS/NTFS plain-text mounts
        std::vector<titanhub::VolumeInfo> refsMounts;
        titanhub::MultiEngineIpcManager::ParseMountsResponse("R: -> C:\\Storage\\refs.img\n", titanhub::FsFormat::ReFS, refsMounts);
        TEST_ASSERT(refsMounts.size() == 1 && refsMounts[0].mountedDriveLetter == "R:" && refsMounts[0].path == "C:\\Storage\\refs.img",
                    "ParseMountsResponse parses TitanReFS/NTFS arrow list");

        // TitanZFS zfs list mounts + subvolumes/snapshots
        const std::string zfsListOut =
            "NAME                  USED  AVAIL  REFER  MOUNTPOINT\n"
            "tank/data             256K  64.0M  256K   Z:\n"
            "tank/data@snap1       0B    -      256K   -\n";
        std::vector<titanhub::VolumeInfo> zfsMounts;
        titanhub::MultiEngineIpcManager::ParseMountsResponse(zfsListOut, titanhub::FsFormat::ZFS, zfsMounts);
        TEST_ASSERT(zfsMounts.size() == 1 && zfsMounts[0].mountedDriveLetter == "Z:" && zfsMounts[0].activeSubvolume == "tank/data",
                    "ParseMountsResponse parses TitanZFS mounted dataset table");

        std::vector<titanhub::SubvolSnapshotEntry> zfsEntries;
        titanhub::MultiEngineIpcManager::ParseSubvolumesResponse(zfsListOut, titanhub::FsFormat::ZFS, zfsEntries);
        TEST_ASSERT(zfsEntries.size() == 2 && !zfsEntries[0].isSnapshot && zfsEntries[1].isSnapshot && zfsEntries[1].name == "tank/data@snap1",
                    "ParseSubvolumesResponse parses TitanZFS datasets & snapshots");

        std::vector<titanhub::SubvolSnapshotEntry> btrfsEntries;
        titanhub::MultiEngineIpcManager::ParseSubvolumesResponse(
            "{\"subvolumes\":[{\"drive\":\"B:\",\"id\":256,\"name\":\"@home\",\"isSnapshot\":false},{\"drive\":\"B:\",\"id\":257,\"name\":\"@home_snap\",\"isSnapshot\":true}]}",
            titanhub::FsFormat::Btrfs, btrfsEntries);
        TEST_ASSERT(btrfsEntries.size() == 2 && btrfsEntries[0].id == 256 && btrfsEntries[1].isSnapshot,
                    "ParseSubvolumesResponse parses TitanBtrfs JSON subvolumes");
    }

    // 5. Live Loopback Transport Test (Windows OVERLAPPED Named Pipe / POSIX Unix Socket)
    {
        constexpr uint64_t TEST_MAGIC = 0x5A46534950433031ULL;
#ifdef _WIN32
        const std::wstring testPipe = L"\\\\.\\pipe\\titanhub_loopback_test_" + std::to_wstring(GetCurrentProcessId());
        std::atomic<bool> ready{false};
        std::thread srv([&]() {
            for (int iter = 0; iter < 4; ++iter) {
                HANDLE hPipe = CreateNamedPipeW(
                    testPipe.c_str(),
                    PIPE_ACCESS_DUPLEX,
                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                    1, 65536, 65536, 1000, nullptr);
                if (hPipe == INVALID_HANDLE_VALUE) break;
                ready.store(true, std::memory_order_release);
                if (ConnectNamedPipe(hPipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
                    titanhub::IpcRequestHeader req{};
                    DWORD nr = 0;
                    if (ReadFile(hPipe, &req, sizeof(req), &nr, nullptr) && nr == sizeof(req)) {
                        std::string body(req.payloadLength, '\0');
                        if (req.payloadLength > 0) {
                            ReadFile(hPipe, body.data(), req.payloadLength, &nr, nullptr);
                        }
                        if (iter == 0) {
                            std::string rep = "ECHO:" + body;
                            titanhub::IpcResponseHeader rh{TEST_MAGIC, 0, static_cast<uint32_t>(rep.size())};
                            DWORD nw = 0;
                            WriteFile(hPipe, &rh, sizeof(rh), &nw, nullptr);
                            WriteFile(hPipe, rep.data(), static_cast<DWORD>(rep.size()), &nw, nullptr);
                        } else if (iter == 1) {
                            std::string rep = "ERR_DENIED";
                            titanhub::IpcResponseHeader rh{TEST_MAGIC, 7, static_cast<uint32_t>(rep.size())};
                            DWORD nw = 0;
                            WriteFile(hPipe, &rh, sizeof(rh), &nw, nullptr);
                            WriteFile(hPipe, rep.data(), static_cast<DWORD>(rep.size()), &nw, nullptr);
                        } else if (iter == 2) {
                            // Oversized payload header (> 1 MiB)
                            titanhub::IpcResponseHeader rh{TEST_MAGIC, 0, titanhub::MultiEngineIpcManager::MAX_IPC_PAYLOAD_BYTES + 16U};
                            DWORD nw = 0;
                            WriteFile(hPipe, &rh, sizeof(rh), &nw, nullptr);
                        } else if (iter == 3) {
                            // Deliberately stall to test OVERLAPPED client bounded timeout
                            std::this_thread::sleep_for(std::chrono::milliseconds(350));
                        }
                        FlushFileBuffers(hPipe);
                    }
                    DisconnectNamedPipe(hPipe);
                }
                CloseHandle(hPipe);
            }
        });

        while (!ready.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        std::string resp;
        uint32_t statusCode = 99;
        TEST_ASSERT(titanhub::MultiEngineIpcManager::SendPipeCommand(testPipe, TEST_MAGIC, 13, "hello", resp, 1000, &statusCode) &&
                    statusCode == 0 && resp == "ECHO:hello",
                    "Win32 OVERLAPPED Named Pipe loopback round-trip succeeded");

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        TEST_ASSERT(titanhub::MultiEngineIpcManager::SendPipeCommand(testPipe, TEST_MAGIC, 11, "x", resp, 1000, &statusCode) &&
                    statusCode == 7 && resp == "ERR_DENIED",
                    "Win32 OVERLAPPED Named Pipe propagates non-zero daemon statusCode");

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        TEST_ASSERT(!titanhub::MultiEngineIpcManager::SendPipeCommand(testPipe, TEST_MAGIC, 13, "", resp, 1000, &statusCode),
                    "Win32 OVERLAPPED Named Pipe rejects > 1 MiB response header");

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const auto t0 = std::chrono::steady_clock::now();
        const bool stallOk = titanhub::MultiEngineIpcManager::SendPipeCommand(testPipe, TEST_MAGIC, 13, "", resp, 100, &statusCode);
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        TEST_ASSERT(!stallOk && elapsedMs < 320, "Win32 OVERLAPPED Named Pipe enforces bounded timeout cleanly");

        srv.join();
#else
        const std::string sockPath = "/tmp/titanhub_loopback_test_" + std::to_string(::getpid()) + ".sock";
        ::unlink(sockPath.c_str());
        int listenFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        TEST_ASSERT(listenFd >= 0, "POSIX loopback AF_UNIX socket created");
        if (listenFd >= 0) {
            struct sockaddr_un addr{};
            addr.sun_family = AF_UNIX;
            std::strncpy(addr.sun_path, sockPath.c_str(), sizeof(addr.sun_path) - 1);
            const bool bound = (::bind(listenFd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0 &&
                                ::listen(listenFd, 4) == 0);
            TEST_ASSERT(bound, "POSIX loopback AF_UNIX socket listening");
            if (bound) {
                std::thread srv([listenFd]() {
                    for (int iter = 0; iter < 4; ++iter) {
                        int cfd = ::accept(listenFd, nullptr, nullptr);
                        if (cfd < 0) break;
                        titanhub::IpcRequestHeader req{};
                        if (::read(cfd, &req, sizeof(req)) == static_cast<ssize_t>(sizeof(req))) {
                            std::string body(req.payloadLength, '\0');
                            if (req.payloadLength > 0) {
                                const ssize_t nr = ::read(cfd, body.data(), req.payloadLength);
                                (void)nr;
                            }
                            if (iter == 0) {
                                std::string rep = "ECHO:" + body;
                                titanhub::IpcResponseHeader rh{TEST_MAGIC, 0, static_cast<uint32_t>(rep.size())};
                                const ssize_t w1 = ::write(cfd, &rh, sizeof(rh));
                                const ssize_t w2 = ::write(cfd, rep.data(), rep.size());
                                (void)w1; (void)w2;
                            } else if (iter == 1) {
                                std::string rep = "ERR_DENIED";
                                titanhub::IpcResponseHeader rh{TEST_MAGIC, 7, static_cast<uint32_t>(rep.size())};
                                const ssize_t w1 = ::write(cfd, &rh, sizeof(rh));
                                const ssize_t w2 = ::write(cfd, rep.data(), rep.size());
                                (void)w1; (void)w2;
                            } else if (iter == 2) {
                                titanhub::IpcResponseHeader rh{TEST_MAGIC, 0, titanhub::MultiEngineIpcManager::MAX_IPC_PAYLOAD_BYTES + 16U};
                                const ssize_t w1 = ::write(cfd, &rh, sizeof(rh));
                                (void)w1;
                            } else if (iter == 3) {
                                std::this_thread::sleep_for(std::chrono::milliseconds(350));
                            }
                        }
                        ::close(cfd);
                    }
                });

                std::string resp;
                uint32_t statusCode = 99;
                TEST_ASSERT(titanhub::MultiEngineIpcManager::SendUnixCommand(sockPath.c_str(), TEST_MAGIC, 13, "hello", resp, 1000, &statusCode) &&
                            statusCode == 0 && resp == "ECHO:hello",
                            "POSIX AF_UNIX loopback round-trip succeeded");
                TEST_ASSERT(titanhub::MultiEngineIpcManager::SendUnixCommand(sockPath.c_str(), TEST_MAGIC, 11, "x", resp, 1000, &statusCode) &&
                            statusCode == 7 && resp == "ERR_DENIED",
                            "POSIX AF_UNIX propagates non-zero daemon statusCode");
                TEST_ASSERT(!titanhub::MultiEngineIpcManager::SendUnixCommand(sockPath.c_str(), TEST_MAGIC, 13, "", resp, 1000, &statusCode),
                            "POSIX AF_UNIX rejects > 1 MiB response header");

                const auto t0 = std::chrono::steady_clock::now();
                const bool stallOk = titanhub::MultiEngineIpcManager::SendUnixCommand(sockPath.c_str(), TEST_MAGIC, 13, "", resp, 100, &statusCode);
                const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
                TEST_ASSERT(!stallOk && elapsedMs < 320, "POSIX AF_UNIX enforces bounded timeout cleanly");

                srv.join();
            }
            ::close(listenFd);
            ::unlink(sockPath.c_str());
        }
#endif
    }
}

void TestMalformedAndFuzzBoundaryInputs() {
    std::cout << "\n=== TestMalformedAndFuzzBoundaryInputs ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests" / "fuzz";
    fs::create_directories(tempDir);

    // 1. Zero-byte files across all 6 container extensions
    for (const char* ext : {".raw", ".vhd", ".vhdx", ".vdi", ".vmdk", ".qcow2"}) {
        fs::path p = tempDir / (std::string("zero") + ext);
        WriteBytesToFile(p, {});
        std::string err;
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p, &err) == nullptr,
                    std::string("Zero-byte ") + ext + " rejected cleanly");
    }

    // 2. Truncated files at boundary lengths
    for (size_t sz : {1U, 4U, 8U, 64U, 511U}) {
        std::vector<uint8_t> trunc(sz, 0x42);
        for (const char* ext : {".vhd", ".vhdx", ".vdi", ".vmdk", ".qcow2"}) {
            fs::path p = tempDir / ("trunc_" + std::to_string(sz) + ext);
            WriteBytesToFile(p, trunc);
            TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p) == nullptr,
                        "Truncated (" + std::to_string(sz) + "B) " + ext + " rejected cleanly");
        }
    }

    // 3. Corrupted GPT Header CRC32 and Corrupted Entries CRC32 detected by VerifyIntegrity
    {
        std::vector<GoldenPartitionSpec> specs;
        std::vector<uint8_t> badGptHdr = BuildGoldenGpt7FsRawDisk(specs);
        badGptHdr[512 + 16] ^= 0xFF; // Corrupt header CRC32
        fs::path p1 = tempDir / "corrupt_gpt_hdr.raw";
        WriteBytesToFile(p1, badGptHdr);
        auto d1 = titanhub::vhd::OpenVirtualDisk(p1);
        titanhub::vhd::DiskIntegrityReport rep1{};
        TEST_ASSERT(d1 != nullptr && !d1->VerifyIntegrity(rep1) && !rep1.gptCrcValid,
                    "VerifyIntegrity detects corrupted GPT Header CRC32");

        std::vector<uint8_t> badGptEnt = BuildGoldenGpt7FsRawDisk(specs);
        badGptEnt[512 + 88] ^= 0x55; // Corrupt entries CRC32
        fs::path p2 = tempDir / "corrupt_gpt_ent.raw";
        WriteBytesToFile(p2, badGptEnt);
        auto d2 = titanhub::vhd::OpenVirtualDisk(p2);
        titanhub::vhd::DiskIntegrityReport rep2{};
        TEST_ASSERT(d2 != nullptr && !d2->VerifyIntegrity(rep2) && !rep2.gptCrcValid,
                    "VerifyIntegrity detects corrupted GPT Entries CRC32");

        // Partition extending past virtual disk capacity (with valid Primary GPT CRCs so bounds check is isolated)
        std::vector<uint8_t> oobPart = BuildGoldenGpt7FsRawDisk(specs);
        uint64_t hugeLastLba = 999999ULL;
        std::memcpy(&oobPart[1024 + 40], &hugeLastLba, 8);
        const uint32_t oobEntriesCrc = titanhub::vhd::ComputeCrc32(&oobPart[1024], 128U * 128U);
        std::memcpy(&oobPart[512 + 88], &oobEntriesCrc, 4);
        std::memset(&oobPart[512 + 16], 0, 4);
        const uint32_t oobHdrCrc = titanhub::vhd::ComputeCrc32(&oobPart[512], 92U);
        std::memcpy(&oobPart[512 + 16], &oobHdrCrc, 4);
        fs::path p3 = tempDir / "oob_part_gpt.raw";
        WriteBytesToFile(p3, oobPart);
        auto d3 = titanhub::vhd::OpenVirtualDisk(p3);
        titanhub::vhd::DiskIntegrityReport rep3{};
        TEST_ASSERT(d3 != nullptr && !d3->VerifyIntegrity(rep3) && !rep3.partitionBoundsValid,
                    "VerifyIntegrity detects partition exceeding virtual disk capacity");
    }

    // 4. Corrupted VHD Footer Checksum detected by VerifyIntegrity
    {
        std::vector<GoldenPartitionSpec> specs;
        const auto raw = BuildGoldenGpt7FsRawDisk(specs);
        fs::path vhdPath = WrapAsVhdFixed(tempDir, raw);
        {
            std::fstream f(vhdPath, std::ios::binary | std::ios::in | std::ios::out);
            f.seekp(static_cast<std::streamoff>(raw.size() + offsetof(titanhub::vhd::VhdFooter, checksum)), std::ios::beg);
            char bad[4] = {0x12, 0x34, 0x56, 0x78};
            f.write(bad, 4);
        }
        auto d = titanhub::vhd::OpenVirtualDisk(vhdPath);
        titanhub::vhd::DiskIntegrityReport rep{};
        TEST_ASSERT(d != nullptr && !d->VerifyIntegrity(rep) && !rep.containerChecksumValid,
                    "VerifyIntegrity detects corrupted VHD footer checksum");
    }

    // 5. Out-of-bounds ReadBytes safety (UINT64_MAX, exact EOF, zero length)
    {
        fs::path p = tempDir / "oob_read.raw";
        std::vector<uint8_t> raw(4096, 0x5A);
        WriteBytesToFile(p, raw);
        auto d = titanhub::vhd::OpenVirtualDisk(p);
        TEST_ASSERT(d != nullptr, "RawDisk for OOB read test opened");
        if (d) {
            uint8_t buf[64]{};
            TEST_ASSERT(!d->ReadBytes(4096, 16, buf), "ReadBytes at exact EOF rejected");
            TEST_ASSERT(!d->ReadBytes(std::numeric_limits<uint64_t>::max(), 16, buf), "ReadBytes at UINT64_MAX rejected");
            TEST_ASSERT(d->ReadBytes(0, 0, buf), "ReadBytes with zero length succeeds safely");
            TEST_ASSERT(!d->ReadBytes(0, 16, nullptr), "ReadBytes with nullptr buffer rejected");
        }
    }

    // 6. Deterministic mutation fuzz loop over headers & DiskFormatDetector (zero crashes / UB)
    {
        std::mt19937 rng(20261130U);
        const std::vector<std::string> exts = {".vhd", ".vhdx", ".vdi", ".vmdk", ".qcow2", ".raw"};
        bool fuzzSurvived = true;
        for (int iter = 0; iter < 60; ++iter) {
            const size_t sz = (rng() % 4096U) + 1U;
            std::vector<uint8_t> blob(sz);
            for (auto& b : blob) b = static_cast<uint8_t>(rng() & 0xFFU);

            // Inject real container magics occasionally to stress deep parser branches
            if (iter % 6 == 0 && sz >= 512) {
                std::memcpy(blob.data() + sz - 512, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
            } else if (iter % 6 == 1 && sz >= 8) {
                std::memcpy(blob.data(), titanhub::vhd::VHDX_FILE_IDENTIFIER, 8);
            } else if (iter % 6 == 2 && sz >= 0x44) {
                uint32_t sig = titanhub::vhd::VDI_IMAGE_SIGNATURE;
                std::memcpy(blob.data() + 0x40, &sig, 4);
            } else if (iter % 6 == 3 && sz >= 4) {
                uint32_t sig = titanhub::vhd::VMDK_SPARSE_MAGIC;
                std::memcpy(blob.data(), &sig, 4);
            } else if (iter % 6 == 4 && sz >= 4) {
                uint32_t sig = titanhub::vhd::SwapBe32(titanhub::vhd::QCOW2_MAGIC);
                std::memcpy(blob.data(), &sig, 4);
            }

            std::string label;
            (void)titanhub::DiskFormatDetector::DetectFormatFromBuffer(blob, &label);

            fs::path fp = tempDir / ("fuzz_" + std::to_string(iter) + exts[static_cast<size_t>(iter) % exts.size()]);
            WriteBytesToFile(fp, blob);
            auto d = titanhub::vhd::OpenVirtualDisk(fp);
            if (d) {
                titanhub::vhd::DiskIntegrityReport rep{};
                (void)d->VerifyIntegrity(rep);
            }
            d.reset();
            fs::remove(fp);
        }
        TEST_ASSERT(fuzzSurvived, "Deterministic 60-iteration container & detector fuzz loop passed cleanly");
    }

    fs::remove_all(tempDir);
}

void TestWave8GptBackupFailoverAndDoubleCorruption() {
    std::cout << "\n=== TestWave8GptBackupFailoverAndDoubleCorruption ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests" / "wave8_gpt";
    fs::create_directories(tempDir);

    std::vector<GoldenPartitionSpec> specs;
    const std::vector<uint8_t> goldenRaw = BuildGoldenGpt7FsRawDisk(specs);
    constexpr uint32_t SECTOR_SIZE = 512U;
    const uint64_t totalSectors = goldenRaw.size() / SECTOR_SIZE;
    const uint64_t backupHdrOff = (totalSectors - 1ULL) * SECTOR_SIZE;
    const uint64_t backupEntOff = (totalSectors - 33ULL) * SECTOR_SIZE;

    auto verifyAll7Recovered = [&](titanhub::vhd::IVirtualDisk& disk, const std::string& label) {
        const auto pt = disk.InspectPartitionTable();
        TEST_ASSERT(pt.isGpt && pt.gptHeaderValid, label + ": GPT active via Backup failover");
        TEST_ASSERT(pt.gptUsedBackupFallback && !pt.gptPrimaryHeaderValid,
                    label + ": gptUsedBackupFallback=true and gptPrimaryHeaderValid=false");
        TEST_ASSERT(pt.gptBackupHeaderPresent && pt.gptBackupHeaderCrc32Valid && pt.gptBackupEntriesCrc32Valid,
                    label + ": Backup GPT header & entry array CRC32 verified");
        TEST_ASSERT(pt.gptCurrentLba == totalSectors - 1ULL,
                    label + ": active GPT currentLba equals totalSectors - 1");
        TEST_ASSERT(pt.partitions.size() == 7, label + ": recovered all 7 partitions");
        bool exactMatch = (pt.partitions.size() == 7);
        for (size_t i = 0; i < pt.partitions.size() && exactMatch; ++i) {
            const auto& p = pt.partitions[i];
            const auto& sp = specs[i];
            if (p.startSector != sp.firstLba || p.sectorCount != sp.sectorCount ||
                p.typeGuid != sp.typeGuid || p.uniqueGuid != sp.uniqueGuid ||
                p.partName != sp.gptName || p.detectedFs != sp.expectedFs ||
                p.fsLabel != sp.expectedLabel) {
                exactMatch = false;
            }
        }
        TEST_ASSERT(exactMatch, label + ": all 7 recovered partitions match GUIDs, LBAs, FS & labels exactly");

        titanhub::vhd::DiskIntegrityReport rep{};
        TEST_ASSERT(!disk.VerifyIntegrity(rep) && !rep.gptCrcValid && rep.partitionBoundsValid,
                    label + ": VerifyIntegrity flags Primary LBA 1 damage while verifying recovered bounds");
    };

    // 1. Primary GPT LBA 1 signature corrupted -> automatic Backup GPT failover
    {
        std::vector<uint8_t> img = goldenRaw;
        std::memcpy(&img[512], "CORRUPT!", 8);
        fs::path p = tempDir / "gpt_bad_primary_sig.raw";
        WriteBytesToFile(p, img);
        auto disk = titanhub::vhd::OpenVirtualDisk(p);
        TEST_ASSERT(disk != nullptr, "Primary-sig-corrupted raw disk opened");
        if (disk) verifyAll7Recovered(*disk, "PrimarySigCorrupt-Raw");
    }

    // 2. Primary GPT LBA 1 Header CRC32 corrupted -> automatic Backup GPT failover
    {
        std::vector<uint8_t> img = goldenRaw;
        img[512 + 16] ^= 0xA5U;
        fs::path p = tempDir / "gpt_bad_primary_crc.raw";
        WriteBytesToFile(p, img);
        auto disk = titanhub::vhd::OpenVirtualDisk(p);
        TEST_ASSERT(disk != nullptr, "Primary-CRC-corrupted raw disk opened");
        if (disk) verifyAll7Recovered(*disk, "PrimaryCrcCorrupt-Raw");
    }

    // 3. Primary GPT Partition Entry Array (LBA 2) corrupted -> automatic Backup GPT failover
    {
        std::vector<uint8_t> img = goldenRaw;
        img[1024 + 5] ^= 0xFFU;
        fs::path p = tempDir / "gpt_bad_primary_entries.raw";
        WriteBytesToFile(p, img);
        auto disk = titanhub::vhd::OpenVirtualDisk(p);
        TEST_ASSERT(disk != nullptr, "Primary-entries-corrupted raw disk opened");
        if (disk) verifyAll7Recovered(*disk, "PrimaryEntriesCorrupt-Raw");
    }

    // 4. Backup GPT failover inside QCOW2 v3 and VHDX containers
    {
        std::vector<uint8_t> badPrimary = goldenRaw;
        std::memset(&badPrimary[512], 0x00, 512); // Wipe entire Primary GPT sector at LBA 1
        fs::path qcowPath = WrapAsQcow2(tempDir, badPrimary);
        auto qDisk = titanhub::vhd::OpenVirtualDisk(qcowPath);
        TEST_ASSERT(qDisk != nullptr, "QCOW2 with wiped Primary LBA 1 opened");
        if (qDisk) verifyAll7Recovered(*qDisk, "PrimaryWiped-QCOW2");

        fs::path vhdxPath = WrapAsVhdx(tempDir, badPrimary);
        auto xDisk = titanhub::vhd::OpenVirtualDisk(vhdxPath);
        TEST_ASSERT(xDisk != nullptr, "VHDX with wiped Primary LBA 1 opened");
        if (xDisk) verifyAll7Recovered(*xDisk, "PrimaryWiped-VHDX");
    }

    // 5. Double corruption: BOTH Primary & Backup signatures corrupted -> rejected cleanly
    {
        std::vector<uint8_t> img = goldenRaw;
        std::memcpy(&img[512], "BADPRI01", 8);
        std::memcpy(&img[static_cast<size_t>(backupHdrOff)], "BADBAK01", 8);
        fs::path p = tempDir / "gpt_double_bad_sig.raw";
        WriteBytesToFile(p, img);
        auto disk = titanhub::vhd::OpenVirtualDisk(p);
        TEST_ASSERT(disk != nullptr, "Double-bad-signature raw disk opened");
        if (disk) {
            const auto pt = disk->InspectPartitionTable();
            TEST_ASSERT(!pt.isGpt && !pt.gptHeaderValid && !pt.gptUsedBackupFallback && pt.partitions.empty(),
                        "Double-corrupted GPT signatures rejected with 0 partitions");
            titanhub::vhd::DiskIntegrityReport rep{};
            TEST_ASSERT(!disk->VerifyIntegrity(rep) && !rep.gptCrcValid,
                        "VerifyIntegrity rejects double-corrupted GPT signatures");
        }
    }

    // 6. Double corruption: BOTH Primary & Backup Header CRC32s corrupted -> rejected cleanly
    {
        std::vector<uint8_t> img = goldenRaw;
        img[512 + 16] ^= 0xFFU;
        img[static_cast<size_t>(backupHdrOff) + 16] ^= 0xFFU;
        fs::path p = tempDir / "gpt_double_bad_crc.raw";
        WriteBytesToFile(p, img);
        auto disk = titanhub::vhd::OpenVirtualDisk(p);
        TEST_ASSERT(disk != nullptr, "Double-bad-CRC raw disk opened");
        if (disk) {
            const auto pt = disk->InspectPartitionTable();
            TEST_ASSERT(!pt.isGpt && !pt.gptHeaderValid && !pt.gptUsedBackupFallback && pt.partitions.empty(),
                        "Double-corrupted GPT header CRC32s rejected with 0 partitions");
            titanhub::vhd::DiskIntegrityReport rep{};
            TEST_ASSERT(!disk->VerifyIntegrity(rep) && !rep.gptCrcValid,
                        "VerifyIntegrity rejects double-corrupted GPT header CRC32s");
        }
    }

    // 7. Primary corrupted + Backup header valid BUT Backup entry array corrupted -> rejected cleanly
    {
        std::vector<uint8_t> img = goldenRaw;
        std::memset(&img[512], 0, 512);
        img[static_cast<size_t>(backupEntOff) + 17] ^= 0x5AU;
        fs::path p = tempDir / "gpt_primary_bad_backup_entries_bad.raw";
        WriteBytesToFile(p, img);
        auto disk = titanhub::vhd::OpenVirtualDisk(p);
        TEST_ASSERT(disk != nullptr, "Primary-bad + backup-entries-bad raw disk opened");
        if (disk) {
            const auto pt = disk->InspectPartitionTable();
            TEST_ASSERT(!pt.isGpt && !pt.gptHeaderValid && !pt.gptBackupEntriesCrc32Valid && pt.partitions.empty(),
                        "Corrupted Backup GPT entry array CRC32 rejected cleanly");
        }
    }

    fs::remove_all(tempDir);
}

void TestWave8CastagnoliCrc32cAndDeepFsDetector() {
    std::cout << "\n=== TestWave8CastagnoliCrc32cAndDeepFsDetector ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests" / "wave8_fs";
    fs::create_directories(tempDir);

    // 1. Verify RFC 3720 Castagnoli CRC32C test vector ("123456789" -> 0xE3069283)
    {
        const uint8_t vec[9] = {'1','2','3','4','5','6','7','8','9'};
        const uint32_t csum = titanhub::ComputeCrc32c(vec, 9);
        const uint32_t rawCsum = titanhub::ComputeCrc32cRaw(vec, 9, 0xFFFFFFFFU);
        TEST_ASSERT(csum == 0xE3069283U, "RFC 3720 Castagnoli CRC32C(\"123456789\") == 0xE3069283");
        TEST_ASSERT(rawCsum == 0x1CF96D7CU, "Linux raw crc32c_le(~0, \"123456789\") == 0x1CF96D7C");
    }

    // 2. Ext2 vs Ext3 vs Ext4 feature flag distinction + Castagnoli CRC32C METADATA_CSUM validation
    {
        // Ext2 (no journal, no extents, no metadata_csum)
        std::vector<uint8_t> ext2Buf(4096, 0);
        uint16_t magic = 0xEF53U;
        std::memcpy(ext2Buf.data() + 0x438, &magic, 2);
        std::memcpy(ext2Buf.data() + 0x478, "LEGACY_EXT2", 11);
        auto r2 = titanhub::DiskFormatDetector::ProbeBuffer(ext2Buf);
        TEST_ASSERT(r2.format == titanhub::FsFormat::Ext2 && r2.label == "LEGACY_EXT2" && !r2.corruptSuperblock,
                    "Ext2 distinguished cleanly from Ext3/Ext4");

        // Ext3 (HAS_JOURNAL = 0x0004 only)
        std::vector<uint8_t> ext3Buf = ext2Buf;
        uint32_t compatJournal = 0x0004U;
        std::memcpy(ext3Buf.data() + 0x45C, &compatJournal, 4);
        std::memcpy(ext3Buf.data() + 0x478, "JOURNAL_EXT3", 12);
        auto r3 = titanhub::DiskFormatDetector::ProbeBuffer(ext3Buf);
        TEST_ASSERT(r3.format == titanhub::FsFormat::Ext3 && r3.label == "JOURNAL_EXT3" && !r3.corruptSuperblock,
                    "Ext3 (HAS_JOURNAL) distinguished cleanly from Ext2/Ext4");

        // Ext4 with METADATA_CSUM (0x0400) + EXTENTS (0x0040) + valid Castagnoli CRC32C
        std::vector<uint8_t> ext4Valid(4096, 0);
        uint32_t incompatExtents = 0x0040U;
        uint32_t roCompatCsum = 0x0400U;
        std::memcpy(ext4Valid.data() + 0x438, &magic, 2);
        std::memcpy(ext4Valid.data() + 0x45C, &compatJournal, 4);
        std::memcpy(ext4Valid.data() + 0x460, &incompatExtents, 4);
        std::memcpy(ext4Valid.data() + 0x464, &roCompatCsum, 4);
        std::memcpy(ext4Valid.data() + 0x478, "EXT4_CSUM_OK", 12);
        ext4Valid[0x575] = 1U; // EXT4_CRC32C_CHKSUM
        const uint32_t validCsum = titanhub::ComputeExt4SuperblockCrc32c(ext4Valid.data() + 0x400);
        std::memcpy(ext4Valid.data() + 0x7FC, &validCsum, 4);

        auto r4Valid = titanhub::DiskFormatDetector::ProbeBuffer(ext4Valid);
        TEST_ASSERT(r4Valid.format == titanhub::FsFormat::Ext4 && r4Valid.label == "EXT4_CSUM_OK",
                    "Ext4 with METADATA_CSUM detected accurately");
        TEST_ASSERT(r4Valid.superblockChecksumPresent && r4Valid.superblockChecksumValid && !r4Valid.corruptSuperblock &&
                    r4Valid.superblockChecksumStored == validCsum && r4Valid.superblockChecksumComputed == validCsum,
                    "Ext4 METADATA_CSUM Castagnoli CRC32C verified bit-for-bit");

        // Ext4 with METADATA_CSUM ONLY (incompat = 0) still classifies as Ext4
        std::vector<uint8_t> ext4RoOnly = ext4Valid;
        uint32_t zero = 0U;
        std::memcpy(ext4RoOnly.data() + 0x460, &zero, 4);
        const uint32_t roOnlyCsum = titanhub::ComputeExt4SuperblockCrc32c(ext4RoOnly.data() + 0x400);
        std::memcpy(ext4RoOnly.data() + 0x7FC, &roOnlyCsum, 4);
        auto r4RoOnly = titanhub::DiskFormatDetector::ProbeBuffer(ext4RoOnly);
        TEST_ASSERT(r4RoOnly.format == titanhub::FsFormat::Ext4 && r4RoOnly.superblockChecksumValid && !r4RoOnly.corruptSuperblock,
                    "Ext4 classified via ro_compat METADATA_CSUM (0x400) even without EXTENTS bit");

        // Corrupt 1 bit inside Ext4 superblock with METADATA_CSUM set -> flagged as corrupt!
        std::vector<uint8_t> ext4Corrupt = ext4Valid;
        ext4Corrupt[0x478] ^= 0x01U;
        auto r4Corrupt = titanhub::DiskFormatDetector::ProbeBuffer(ext4Corrupt);
        TEST_ASSERT(r4Corrupt.format == titanhub::FsFormat::Ext4 &&
                    r4Corrupt.superblockChecksumPresent &&
                    !r4Corrupt.superblockChecksumValid &&
                    r4Corrupt.corruptSuperblock,
                    "Ext4 METADATA_CSUM flags 1-bit superblock corruption via Castagnoli CRC32C mismatch");

        // Invalid s_checksum_type (not 0 or 1) flagged as corrupt
        std::vector<uint8_t> ext4BadType = ext4Valid;
        ext4BadType[0x575] = 9U;
        const uint32_t badTypeCsum = titanhub::ComputeExt4SuperblockCrc32c(ext4BadType.data() + 0x400);
        std::memcpy(ext4BadType.data() + 0x7FC, &badTypeCsum, 4);
        auto r4BadType = titanhub::DiskFormatDetector::ProbeBuffer(ext4BadType);
        TEST_ASSERT(r4BadType.format == titanhub::FsFormat::Ext4 && r4BadType.corruptSuperblock,
                    "Ext4 METADATA_CSUM flags unknown s_checksum_type as corrupt");

        // Truncated buffer (< 0x800) with METADATA_CSUM set flagged as corrupt cleanly (zero over-read)
        std::vector<uint8_t> ext4Trunc(ext4Valid.begin(), ext4Valid.begin() + 0x600);
        auto r4Trunc = titanhub::DiskFormatDetector::ProbeBuffer(ext4Trunc);
        TEST_ASSERT(r4Trunc.format == titanhub::FsFormat::Ext4 && r4Trunc.corruptSuperblock,
                    "Ext4 truncated METADATA_CSUM superblock flagged cleanly without OOB read");

        // Verify IVirtualDisk::VerifyIntegrity catches corrupt Ext4 METADATA_CSUM inside a GPT partition
        std::vector<GoldenPartitionSpec> specs;
        std::vector<uint8_t> gptImg = BuildGoldenGpt7FsRawDisk(specs);
        const size_t ext4Base = static_cast<size_t>(specs[0].firstLba * 512ULL);
        std::memcpy(gptImg.data() + ext4Base + 0x464, &roCompatCsum, 4);
        gptImg[ext4Base + 0x575] = 1U;
        uint32_t bogusCsum = 0xDEADBEEFU;
        std::memcpy(gptImg.data() + ext4Base + 0x7FC, &bogusCsum, 4);
        fs::path corruptPartDisk = tempDir / "gpt_corrupt_ext4_csum.raw";
        WriteBytesToFile(corruptPartDisk, gptImg);
        auto d = titanhub::vhd::OpenVirtualDisk(corruptPartDisk);
        titanhub::vhd::DiskIntegrityReport rep{};
        TEST_ASSERT(d != nullptr && !d->VerifyIntegrity(rep) &&
                    !rep.partitionTable.partitions.empty() &&
                    rep.partitionTable.partitions[0].fsSuperblockCorrupt,
                    "VerifyIntegrity flags corrupt Ext4 METADATA_CSUM superblock inside GPT partition");
    }

    // 3. Deep validation of NTFS 3.1, ReFS 3.x, Btrfs (CRC32C), ZFS (SPA v5000), XFS v5 (CRC32C), F2FS
    {
        // NTFS 3.1 with complete BPB
        std::vector<uint8_t> ntfs(4096, 0);
        ntfs[0] = 0xEB; ntfs[1] = 0x52; ntfs[2] = 0x90;
        std::memcpy(ntfs.data() + 3, "NTFS    ", 8);
        uint16_t bps = 512U;
        uint64_t totSec = 65536ULL;
        std::memcpy(ntfs.data() + 0x0B, &bps, 2);
        ntfs[0x0D] = 8U;
        std::memcpy(ntfs.data() + 0x28, &totSec, 8);
        ntfs[510] = 0x55; ntfs[511] = 0xAA;
        auto rNtfs = titanhub::DiskFormatDetector::ProbeBuffer(ntfs);
        TEST_ASSERT(rNtfs.format == titanhub::FsFormat::NTFS && rNtfs.versionDetail == "NTFS 3.1",
                    "NTFS 3.1 BPB detection verified");

        // ReFS 3.12
        std::vector<uint8_t> refs(4096, 0);
        std::memcpy(refs.data() + 3, "ReFS", 4);
        std::memcpy(refs.data() + 0x18, "FSRS", 4);
        refs[0x30] = 3U; refs[0x31] = 12U;
        refs[510] = 0x55; refs[511] = 0xAA;
        auto rRefs = titanhub::DiskFormatDetector::ProbeBuffer(refs);
        TEST_ASSERT(rRefs.format == titanhub::FsFormat::ReFS && rRefs.versionDetail == "ReFS 3.12",
                    "ReFS 3.12 version detection verified");

        // Btrfs valid & corrupt Castagnoli CRC32C
        std::vector<uint8_t> btrfs(0x12000, 0);
        std::memcpy(btrfs.data() + 0x10040, "_BHRfS_M", 8);
        std::memcpy(btrfs.data() + 0x1012F, "BTRFS_CSUM", 10);
        uint16_t btrfsCsumType = 0U;
        std::memcpy(btrfs.data() + 0x100C4, &btrfsCsumType, 2);
        const uint32_t btrfsCsum = titanhub::ComputeCrc32c(btrfs.data() + 0x10020, 0x1000U - 0x20U);
        std::memcpy(btrfs.data() + 0x10000, &btrfsCsum, 4);
        auto rBtrfsOk = titanhub::DiskFormatDetector::ProbeBuffer(btrfs);
        TEST_ASSERT(rBtrfsOk.format == titanhub::FsFormat::Btrfs && rBtrfsOk.label == "BTRFS_CSUM" &&
                    rBtrfsOk.superblockChecksumPresent && rBtrfsOk.superblockChecksumValid && !rBtrfsOk.corruptSuperblock,
                    "Btrfs superblock Castagnoli CRC32C valid detection verified");
        btrfs[0x1012F] ^= 0x02U;
        auto rBtrfsBad = titanhub::DiskFormatDetector::ProbeBuffer(btrfs);
        TEST_ASSERT(rBtrfsBad.format == titanhub::FsFormat::Btrfs && rBtrfsBad.corruptSuperblock,
                    "Btrfs corrupt superblock CRC32C flagged cleanly");

        // ZFS SPA v5000 Uberblock
        std::vector<uint8_t> zfs(262144, 0);
        uint64_t uberMagic = 0x00bab10cULL;
        uint64_t uberVer = 5000ULL;
        std::memcpy(zfs.data() + 0x20000, &uberMagic, 8);
        std::memcpy(zfs.data() + 0x20008, &uberVer, 8);
        auto rZfs = titanhub::DiskFormatDetector::ProbeBuffer(zfs);
        TEST_ASSERT(rZfs.format == titanhub::FsFormat::ZFS && rZfs.versionDetail == "ZFS (SPA v5000)",
                    "ZFS SPA v5000 Uberblock detection verified");

        // XFS v5 valid & corrupt Castagnoli CRC32C
        std::vector<uint8_t> xfs(4096, 0);
        std::memcpy(xfs.data(), "XFSB", 4);
        uint16_t ver5Be = titanhub::vhd::SwapBe16(0xB4A5U);
        uint16_t secBe = titanhub::vhd::SwapBe16(512U);
        std::memcpy(xfs.data() + 100, &ver5Be, 2);
        std::memcpy(xfs.data() + 102, &secBe, 2);
        std::memcpy(xfs.data() + 108, "XFS_V5_VOL", 10);
        const uint32_t xfsCrcBe = titanhub::vhd::SwapBe32(titanhub::ComputeCrc32c(xfs.data(), 512U));
        std::memcpy(xfs.data() + 0xE0, &xfsCrcBe, 4);
        auto rXfsOk = titanhub::DiskFormatDetector::ProbeBuffer(xfs);
        TEST_ASSERT(rXfsOk.format == titanhub::FsFormat::XFS && rXfsOk.versionDetail == "XFS v5" &&
                    rXfsOk.label == "XFS_V5_VOL" && rXfsOk.superblockChecksumPresent &&
                    rXfsOk.superblockChecksumValid && !rXfsOk.corruptSuperblock,
                    "XFS v5 superblock Castagnoli CRC32C valid detection verified");
        xfs[108] ^= 0x04U;
        auto rXfsBad = titanhub::DiskFormatDetector::ProbeBuffer(xfs);
        TEST_ASSERT(rXfsBad.format == titanhub::FsFormat::XFS && rXfsBad.corruptSuperblock,
                    "XFS v5 corrupt superblock CRC32C flagged cleanly");

        // F2FS primary (0x400) and backup superblock failover (0x1400)
        std::vector<uint8_t> f2fs(8192, 0);
        uint32_t f2fsMagic = 0xF2F52010U;
        uint16_t f2fsMaj = 1U, f2fsMin = 16U;
        std::memcpy(f2fs.data() + 0x400, &f2fsMagic, 4);
        std::memcpy(f2fs.data() + 0x404, &f2fsMaj, 2);
        std::memcpy(f2fs.data() + 0x406, &f2fsMin, 2);
        const char* f2Lbl = "FLASH_FS";
        for (size_t i = 0; i < std::strlen(f2Lbl); ++i) {
            uint16_t ch = static_cast<unsigned char>(f2Lbl[i]);
            std::memcpy(f2fs.data() + 0x47C + i * 2, &ch, 2);
        }
        auto rF2fs = titanhub::DiskFormatDetector::ProbeBuffer(f2fs);
        TEST_ASSERT(rF2fs.format == titanhub::FsFormat::F2FS && rF2fs.versionDetail == "F2FS v1.16" &&
                    rF2fs.label == "FLASH_FS",
                    "F2FS primary superblock version & UTF-16LE label verified");

        // Wipe primary F2FS superblock at 0x400, place backup at 0x1400
        std::vector<uint8_t> f2fsBak(8192, 0);
        std::memcpy(f2fsBak.data() + 0x1400, f2fs.data() + 0x400, 1024);
        auto rF2fsBak = titanhub::DiskFormatDetector::ProbeBuffer(f2fsBak);
        TEST_ASSERT(rF2fsBak.format == titanhub::FsFormat::F2FS && rF2fsBak.label == "FLASH_FS",
                    "F2FS backup superblock (0x1400) fallback detection verified");
    }

    fs::remove_all(tempDir);
}

void TestWave8ContainerMalformedOverflowAndCorruptionSuite() {
    std::cout << "\n=== TestWave8ContainerMalformedOverflowAndCorruptionSuite ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests" / "wave8_malformed";
    fs::create_directories(tempDir);
    std::string err;

    // --- 1. QCOW2 malformed/overflow/corrupt-table cases ---
    {
        auto makeQcow2Hdr = [](uint64_t vsize, uint32_t cbits, uint32_t crypt, uint32_t l1Sz, uint64_t l1Off) {
            std::vector<uint8_t> d(262144, 0);
            titanhub::vhd::Qcow2Header h{};
            h.magic = titanhub::vhd::SwapBe32(titanhub::vhd::QCOW2_MAGIC);
            h.version = titanhub::vhd::SwapBe32(3U);
            h.clusterBits = titanhub::vhd::SwapBe32(cbits);
            h.size = titanhub::vhd::SwapBe64(vsize);
            h.cryptMethod = titanhub::vhd::SwapBe32(crypt);
            h.l1Size = titanhub::vhd::SwapBe32(l1Sz);
            h.l1TableOffset = titanhub::vhd::SwapBe64(l1Off);
            std::memcpy(d.data(), &h, sizeof(h));
            return d;
        };

        // 1a. Zero virtual size
        fs::path p1 = tempDir / "qcow2_zero_sz.qcow2";
        WriteBytesToFile(p1, makeQcow2Hdr(0ULL, 16U, 0U, 0U, 0ULL));
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p1, &err) == nullptr, "QCOW2 rejects zero virtual size");

        // 1b. UINT64_MAX virtual size (> INT64_MAX)
        fs::path p2 = tempDir / "qcow2_huge_sz.qcow2";
        WriteBytesToFile(p2, makeQcow2Hdr(0xFFFFFFFFFFFFFFFFULL, 16U, 0U, 0U, 0ULL));
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p2, &err) == nullptr, "QCOW2 rejects > INT64_MAX virtual size");

        // 1c. Encrypted QCOW2
        fs::path p3 = tempDir / "qcow2_crypt.qcow2";
        WriteBytesToFile(p3, makeQcow2Hdr(1048576ULL, 16U, 1U, 0U, 0ULL));
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p3, &err) == nullptr, "QCOW2 rejects unsupported cryptMethod");

        // 1d. Unaligned L1 table offset
        fs::path p4 = tempDir / "qcow2_unaligned_l1.qcow2";
        WriteBytesToFile(p4, makeQcow2Hdr(1048576ULL, 16U, 0U, 1U, 512ULL));
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p4, &err) == nullptr, "QCOW2 rejects cluster-unaligned L1 offset");

        // 1e. Reserved bits in L1 entry
        fs::path p5 = tempDir / "qcow2_l1_reserved.qcow2";
        auto d5 = makeQcow2Hdr(1048576ULL, 16U, 0U, 1U, 65536ULL);
        uint64_t badL1 = titanhub::vhd::SwapBe64(131072ULL | (1ULL << 60));
        std::memcpy(d5.data() + 65536, &badL1, 8);
        WriteBytesToFile(p5, d5);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p5, &err) == nullptr, "QCOW2 rejects non-zero reserved bits in L1 entry");

        // 1f. Out-of-bounds L1 entry pointing past EOF
        fs::path p6 = tempDir / "qcow2_l1_oob.qcow2";
        auto d6 = makeQcow2Hdr(1048576ULL, 16U, 0U, 1U, 65536ULL);
        uint64_t oobL1 = titanhub::vhd::SwapBe64(0x10000000ULL | titanhub::vhd::QCOW2_OFLAG_COPIED);
        std::memcpy(d6.data() + 65536, &oobL1, 8);
        WriteBytesToFile(p6, d6);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p6, &err) == nullptr, "QCOW2 rejects out-of-bounds L1 entry");

        // 1g. Corrupt L2 entry pointing past EOF & compressed L2 cluster -> ReadBytes fails cleanly
        fs::path p7 = tempDir / "qcow2_l2_corrupt.qcow2";
        auto d7 = makeQcow2Hdr(1048576ULL, 16U, 0U, 1U, 65536ULL);
        uint64_t okL1 = titanhub::vhd::SwapBe64(131072ULL | titanhub::vhd::QCOW2_OFLAG_COPIED);
        std::memcpy(d7.data() + 65536, &okL1, 8);
        uint64_t oobL2 = titanhub::vhd::SwapBe64(0x10000000ULL | titanhub::vhd::QCOW2_OFLAG_COPIED);
        uint64_t compL2 = titanhub::vhd::SwapBe64(196608ULL | titanhub::vhd::QCOW2_OFLAG_COMPRESSED);
        std::memcpy(d7.data() + 131072, &oobL2, 8);
        std::memcpy(d7.data() + 131072 + 8, &compL2, 8);
        WriteBytesToFile(p7, d7);
        auto disk7 = titanhub::vhd::OpenVirtualDisk(p7, &err);
        TEST_ASSERT(disk7 != nullptr, "QCOW2 with lazy L2 opened cleanly");
        if (disk7) {
            uint8_t buf[64]{};
            TEST_ASSERT(!disk7->ReadBytes(0, sizeof(buf), buf), "QCOW2 ReadBytes rejects OOB L2 cluster cleanly");
            TEST_ASSERT(!disk7->ReadBytes(65536, sizeof(buf), buf), "QCOW2 ReadBytes rejects unsupported compressed cluster cleanly");
        }
    }

    // --- 2. VHDX malformed/overflow/corrupt-BAT cases ---
    {
        auto makeMinimalVhdx = []() {
            std::vector<uint8_t> d(0x400000, 0);
            std::memcpy(d.data(), titanhub::vhd::VHDX_FILE_IDENTIFIER, 8);
            std::memcpy(d.data() + 0x30000, titanhub::vhd::VHDX_REGION_SIGNATURE, 4);
            uint32_t regCount = 2U;
            std::memcpy(d.data() + 0x30008, &regCount, 4);

            titanhub::vhd::VhdxRegionEntry e0{};
            std::memcpy(e0.guid, titanhub::vhd::VHDX_BAT_GUID, 16);
            e0.fileOffset = 0x100000ULL; e0.length = 65536U;
            std::memcpy(d.data() + 0x30010, &e0, sizeof(e0));

            titanhub::vhd::VhdxRegionEntry e1{};
            std::memcpy(e1.guid, titanhub::vhd::VHDX_METADATA_GUID, 16);
            e1.fileOffset = 0x200000ULL; e1.length = 65536U;
            std::memcpy(d.data() + 0x30010 + sizeof(e0), &e1, sizeof(e1));

            titanhub::vhd::VhdxMetadataTableHeader mh{};
            std::memcpy(mh.signature, titanhub::vhd::VHDX_METADATA_SIGNATURE, 8);
            mh.entryCount = 3U;
            std::memcpy(d.data() + 0x200000, &mh, sizeof(mh));

            titanhub::vhd::VhdxMetadataEntry m0{}, m1{}, m2{};
            std::memcpy(m0.itemId, titanhub::vhd::VHDX_META_DISK_SIZE_GUID, 16); m0.offset = 4096; m0.length = 8;
            std::memcpy(m1.itemId, titanhub::vhd::VHDX_META_SECTOR_SIZE_GUID, 16); m1.offset = 4112; m1.length = 4;
            std::memcpy(m2.itemId, titanhub::vhd::VHDX_META_FILE_PARAMS_GUID, 16); m2.offset = 4128; m2.length = 8;
            std::memcpy(d.data() + 0x200000 + 32, &m0, 32);
            std::memcpy(d.data() + 0x200000 + 64, &m1, 32);
            std::memcpy(d.data() + 0x200000 + 96, &m2, 32);

            uint64_t vsz = 4ULL * 1048576ULL;
            uint32_t ssz = 512U;
            uint32_t bsz = 1048576U;
            std::memcpy(d.data() + 0x200000 + 4096, &vsz, 8);
            std::memcpy(d.data() + 0x200000 + 4112, &ssz, 4);
            std::memcpy(d.data() + 0x200000 + 4128, &bsz, 4);
            return d;
        };

        // 2a. Oversized regEntryCount
        auto v1 = makeMinimalVhdx();
        uint32_t hugeRegCount = 99999U;
        std::memcpy(v1.data() + 0x30008, &hugeRegCount, 4);
        fs::path pv1 = tempDir / "vhdx_huge_regcnt.vhdx";
        WriteBytesToFile(pv1, v1);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pv1, &err) == nullptr, "VHDX rejects oversized regEntryCount");

        // 2b. Reserved BAT payload state (5)
        auto v2 = makeMinimalVhdx();
        uint64_t badState = 5ULL;
        std::memcpy(v2.data() + 0x100000, &badState, 8);
        fs::path pv2 = tempDir / "vhdx_bad_bat_state.vhdx";
        WriteBytesToFile(pv2, v2);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pv2, &err) == nullptr, "VHDX rejects reserved BAT payload state");

        // 2c. BAT entry FileOffsetMB overflow / OOB
        auto v3 = makeMinimalVhdx();
        uint64_t oobBat = (0x00000FFFFFFFFFFFULL << 20) | titanhub::vhd::VhdxBlockFullyPresent;
        std::memcpy(v3.data() + 0x100000, &oobBat, 8);
        fs::path pv3 = tempDir / "vhdx_oob_bat.vhdx";
        WriteBytesToFile(pv3, v3);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pv3, &err) == nullptr, "VHDX rejects overflowing/OOB BAT FileOffsetMB");

        // 2d. Differencing VHDX HasParent flag rejected standalone
        auto v4 = makeMinimalVhdx();
        uint32_t hasParent = 2U;
        std::memcpy(v4.data() + 0x200000 + 4132, &hasParent, 4);
        fs::path pv4 = tempDir / "vhdx_has_parent.vhdx";
        WriteBytesToFile(pv4, v4);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pv4, &err) == nullptr, "VHDX rejects standalone differencing HasParent disk");

        // 2e. Bad VHDX Region Table CRC32C detected by VerifyIntegrity
        auto v5 = makeMinimalVhdx();
        uint32_t badRegCsum = 0x12345678U;
        std::memcpy(v5.data() + 0x30004, &badRegCsum, 4);
        fs::path pv5 = tempDir / "vhdx_bad_reg_crc.vhdx";
        WriteBytesToFile(pv5, v5);
        auto d5 = titanhub::vhd::OpenVirtualDisk(pv5, &err);
        titanhub::vhd::DiskIntegrityReport rep5{};
        TEST_ASSERT(d5 != nullptr && !d5->VerifyIntegrity(rep5) && !rep5.containerChecksumValid,
                    "VHDX VerifyIntegrity catches corrupted region table CRC32C");
    }

    // --- 3. VHD Fixed & Dynamic malformed/overflow/corrupt-BAT cases ---
    {
        // 3a. Fixed VHD with currentSize > fileSize - 512 (16 EiB on 512B file)
        std::vector<uint8_t> f1(1024, 0);
        titanhub::vhd::VhdFooter ftr{};
        std::memcpy(ftr.cookie, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
        ftr.dataOffset = 0xFFFFFFFFFFFFFFFFULL;
        ftr.currentSize = titanhub::vhd::SwapBe64(1048576ULL);
        ftr.diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Fixed));
        std::memcpy(f1.data() + 512, &ftr, sizeof(ftr));
        fs::path pf1 = tempDir / "vhd_fixed_oob.vhd";
        WriteBytesToFile(pf1, f1);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pf1, &err) == nullptr,
                    "VHD Fixed rejects currentSize exceeding backing file payload");

        // 3b. Dynamic VHD with corrupt BAT entry pointing past EOF
        std::vector<uint8_t> d1(4096, 0);
        ftr.dataOffset = titanhub::vhd::SwapBe64(512ULL);
        ftr.currentSize = titanhub::vhd::SwapBe64(65536ULL);
        ftr.diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Dynamic));
        std::memcpy(d1.data(), &ftr, sizeof(ftr));
        std::memcpy(d1.data() + 3584, &ftr, sizeof(ftr));
        titanhub::vhd::VhdDynamicHeader dyn{};
        std::memcpy(dyn.cookie, titanhub::vhd::VHD_COOKIE_DYNAMIC, 8);
        dyn.dataOffset = 0xFFFFFFFFFFFFFFFFULL;
        dyn.tableOffset = titanhub::vhd::SwapBe64(1536ULL);
        dyn.headerVersion = titanhub::vhd::SwapBe32(0x00010000U);
        dyn.maxTableEntries = titanhub::vhd::SwapBe32(1U);
        dyn.blockSize = titanhub::vhd::SwapBe32(65536U);
        std::memcpy(d1.data() + 512, &dyn, sizeof(dyn));
        uint32_t oobBatSec = titanhub::vhd::SwapBe32(99999U);
        std::memcpy(d1.data() + 1536, &oobBatSec, 4);
        fs::path pd1 = tempDir / "vhd_dyn_oob_bat.vhd";
        WriteBytesToFile(pd1, d1);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pd1, &err) == nullptr,
                    "VHD Dynamic rejects BAT entry pointing outside backing file");

        // 3c. Dynamic VHD with BAT entry == 0 (overlapping header at offset 0)
        uint32_t zeroBatSec = 0U;
        std::memcpy(d1.data() + 1536, &zeroBatSec, 4);
        fs::path pd2 = tempDir / "vhd_dyn_zero_bat.vhd";
        WriteBytesToFile(pd2, d1);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pd2, &err) == nullptr,
                    "VHD Dynamic rejects BAT entry overlapping sector 0 header");
    }

    // --- 4. VDI malformed/overflow/corrupt-BAT cases ---
    {
        std::vector<uint8_t> d(8192, 0);
        titanhub::vhd::VdiHeader hdr{};
        hdr.signature = titanhub::vhd::VDI_IMAGE_SIGNATURE;
        hdr.version = titanhub::vhd::VDI_VERSION_1_1;
        hdr.headerSize = sizeof(hdr);
        hdr.imageType = static_cast<uint32_t>(titanhub::vhd::VdiImageType::NormalDynamic);
        hdr.offsetBlocks = 512U;
        hdr.offsetData = 4096U;
        hdr.sectorSize = 512U;
        hdr.diskSize = 65536ULL;
        hdr.blockSize = 65536U;
        hdr.totalBlocks = 1U;
        std::memcpy(d.data(), &hdr, sizeof(hdr));
        uint32_t hugeSlot = 0xFFFFFFFDU;
        std::memcpy(d.data() + 512, &hugeSlot, 4);
        fs::path p1 = tempDir / "vdi_oob_bat.vdi";
        WriteBytesToFile(p1, d);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p1, &err) == nullptr,
                    "VDI rejects overflowing/OOB BAT slot 0xFFFFFFFD");

        // offsetData overlapping BAT
        hdr.offsetData = 512U;
        std::memcpy(d.data(), &hdr, sizeof(hdr));
        uint32_t sparseSlot = 0xFFFFFFFFU;
        std::memcpy(d.data() + 512, &sparseSlot, 4);
        fs::path p2 = tempDir / "vdi_overlap_data.vdi";
        WriteBytesToFile(p2, d);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p2, &err) == nullptr,
                    "VDI rejects offsetData overlapping BAT");

        // Unsupported imageType
        hdr.offsetData = 4096U;
        hdr.imageType = 99U;
        std::memcpy(d.data(), &hdr, sizeof(hdr));
        fs::path p3 = tempDir / "vdi_bad_type.vdi";
        WriteBytesToFile(p3, d);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(p3, &err) == nullptr,
                    "VDI rejects invalid imageType");
    }

    // --- 5. VMDK malformed/overflow/corrupt-GD/GT cases ---
    {
        auto makeVmdk = []() {
            std::vector<uint8_t> d(16384, 0);
            titanhub::vhd::VmdkSparseHeader h{};
            h.magicNumber = titanhub::vhd::VMDK_SPARSE_MAGIC;
            h.version = 1U;
            h.capacity = 256ULL;
            h.grainSize = 8ULL;
            h.numGTEsPerGT = 8U;
            h.gdOffset = 4ULL;
            std::memcpy(d.data(), &h, sizeof(h));
            return d;
        };

        // 5a. gdOffset == 0
        auto m1 = makeVmdk();
        uint64_t zero64 = 0ULL;
        std::memcpy(m1.data() + offsetof(titanhub::vhd::VmdkSparseHeader, gdOffset), &zero64, 8);
        fs::path pm1 = tempDir / "vmdk_zero_gd.vmdk";
        WriteBytesToFile(pm1, m1);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pm1, &err) == nullptr, "VMDK rejects gdOffset == 0");

        // 5b. compressAlgorithm == 1 (deflate unsupported)
        auto m2 = makeVmdk();
        uint16_t deflateAlg = 1U;
        std::memcpy(m2.data() + offsetof(titanhub::vhd::VmdkSparseHeader, compressAlgorithm), &deflateAlg, 2);
        fs::path pm2 = tempDir / "vmdk_compressed.vmdk";
        WriteBytesToFile(pm2, m2);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pm2, &err) == nullptr, "VMDK rejects unsupported compressAlgorithm");

        // 5c. Non-power-of-2 grainSize
        auto m3 = makeVmdk();
        uint64_t badGrain = 100ULL;
        std::memcpy(m3.data() + offsetof(titanhub::vhd::VmdkSparseHeader, grainSize), &badGrain, 8);
        fs::path pm3 = tempDir / "vmdk_bad_grain.vmdk";
        WriteBytesToFile(pm3, m3);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pm3, &err) == nullptr, "VMDK rejects non-power-of-2 grainSize");

        // 5d. Corrupt GD pointing past EOF
        auto m4 = makeVmdk();
        uint32_t oobGt = 999999U;
        std::memcpy(m4.data() + 4 * 512, &oobGt, 4);
        fs::path pm4 = tempDir / "vmdk_oob_gd.vmdk";
        WriteBytesToFile(pm4, m4);
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pm4, &err) == nullptr, "VMDK rejects GD entry pointing past EOF");

        // 5e. Corrupt GT entry pointing past EOF -> ReadBytes rejects cleanly
        auto m5 = makeVmdk();
        uint32_t okGt = 6U;
        uint32_t oobGrain = 999999U;
        std::memcpy(m5.data() + 4 * 512, &okGt, 4);
        std::memcpy(m5.data() + 6 * 512, &oobGrain, 4);
        fs::path pm5 = tempDir / "vmdk_oob_gt.vmdk";
        WriteBytesToFile(pm5, m5);
        auto vm5 = titanhub::vhd::OpenVirtualDisk(pm5, &err);
        TEST_ASSERT(vm5 != nullptr, "VMDK with lazy GT opened cleanly");
        if (vm5) {
            uint8_t buf[64]{};
            TEST_ASSERT(!vm5->ReadBytes(0, sizeof(buf), buf), "VMDK ReadBytes rejects OOB GT grain cleanly");
        }

        // 5f. VMDK Flat descriptor offset + sectors 64-bit overflow
        fs::path pm6 = tempDir / "vmdk_flat_overflow.vmdk";
        {
            std::ofstream out(pm6, std::ios::binary);
            out << "# Disk DescriptorFile\n"
                << "RW 36028797018963960 FLAT \"dummy.raw\" 36028797018963960\n";
        }
        TEST_ASSERT(titanhub::vhd::OpenVirtualDisk(pm6, &err) == nullptr,
                    "VMDK flat descriptor rejects offset + sectors overflow");
    }

    // --- 6. RawDisk boundary & read-only write guard ---
    {
        fs::path rawP = tempDir / "raw_bounds.raw";
        WriteBytesToFile(rawP, std::vector<uint8_t>(4096, 0x33));
        TEST_ASSERT(titanhub::vhd::RawDisk::Open(rawP, &err, titanhub::vhd::VirtualDiskFormat::RawImage, 4096, 512) == nullptr,
                    "RawDisk rejects baseOffset >= fileSize");
        TEST_ASSERT(titanhub::vhd::RawDisk::Open(rawP, &err, titanhub::vhd::VirtualDiskFormat::RawImage, 1024, 4096) == nullptr,
                    "RawDisk rejects declaredSize exceeding remaining backing file");
        auto ro = titanhub::vhd::OpenVirtualDisk(rawP, &err, false);
        uint8_t data[16]{1, 2, 3};
        TEST_ASSERT(ro != nullptr && !ro->IsReadWrite() && !ro->WriteBytes(0, sizeof(data), data),
                    "RawDisk opened read-only rejects WriteBytes cleanly");
        ro.reset();
        auto rw = titanhub::vhd::OpenVirtualDisk(rawP, &err, true);
        TEST_ASSERT(rw != nullptr && rw->IsReadWrite() && !rw->WriteBytes(4090, sizeof(data), data),
                    "RawDisk read-write rejects WriteBytes crossing virtual EOF");
    }

    fs::remove_all(tempDir);
}

void TestWave8DynamicGrowingMultiClusterReadWriteIntegrity() {
    std::cout << "\n=== TestWave8DynamicGrowingMultiClusterReadWriteIntegrity ===\n";
    fs::path tempDir = fs::temp_directory_path() / "titanhub_tests" / "wave8_dyn_rw";
    fs::create_directories(tempDir);

    auto makePattern = [](size_t len, uint32_t seed) {
        std::vector<uint8_t> out(len);
        std::mt19937 rng(seed);
        for (auto& b : out) b = static_cast<uint8_t>((rng() & 0xFFU) | 1U); // non-zero bytes so sparse zeros stand out
        return out;
    };

    auto verifyFullDiskMatch = [&](const fs::path& path, const std::vector<uint8_t>& expected, const std::string& name) {
        std::string err;
        auto ro = titanhub::vhd::OpenVirtualDisk(path, &err, false);
        TEST_ASSERT(ro != nullptr, name + ": reopened read-only after growing writes");
        if (!ro) return;
        titanhub::vhd::DiskIntegrityReport rep{};
        TEST_ASSERT(ro->VerifyIntegrity(rep) && rep.overallValid, name + ": VerifyIntegrity passed after growing writes");
        std::vector<uint8_t> actual(expected.size(), 0xEE);
        TEST_ASSERT(ro->ReadBytes(0, actual.size(), actual.data()), name + ": full-disk readback succeeded");
        TEST_ASSERT(actual == expected, name + ": bit-for-bit match across written multi-block spans and sparse zero holes");
    };

    // 1. QCOW2 dynamic growing across L1 table growth, multiple L2 tables, and 137+ clusters
    {
        fs::path p = tempDir / "growing_l1l2.qcow2";
        constexpr uint32_t CLUSTER_BITS = 9U; // 512B clusters -> 64 L2 entries/table -> 32 KiB per L1 entry
        constexpr uint64_t CLUSTER_SIZE = 1ULL << CLUSTER_BITS;
        constexpr uint64_t VIRTUAL_SIZE = 128ULL * 1024ULL; // 128 KiB = 4 L1 entries = 256 clusters

        std::vector<uint8_t> initBuf(2 * CLUSTER_SIZE, 0); // cluster 0 = header, cluster 1 = initial 1-entry L1
        titanhub::vhd::Qcow2Header h{};
        h.magic = titanhub::vhd::SwapBe32(titanhub::vhd::QCOW2_MAGIC);
        h.version = titanhub::vhd::SwapBe32(3U);
        h.clusterBits = titanhub::vhd::SwapBe32(CLUSTER_BITS);
        h.size = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
        h.l1Size = titanhub::vhd::SwapBe32(1U); // Starts with 1 L1 entry -> forces dynamic L1 growth to 4 entries!
        h.l1TableOffset = titanhub::vhd::SwapBe64(CLUSTER_SIZE);
        std::memcpy(initBuf.data(), &h, sizeof(h));
        WriteBytesToFile(p, initBuf);

        std::string err;
        auto disk = titanhub::vhd::OpenVirtualDisk(p, &err, true);
        TEST_ASSERT(disk != nullptr && disk->IsReadWrite(), "QCOW2 opened read-write for dynamic L1/L2 growth");
        std::vector<uint8_t> expected(VIRTUAL_SIZE, 0);
        if (disk) {
            const auto spanA = makePattern(70000U, 0x101U); // offset 300..70300 crosses L1[0]->L1[1]->L1[2]
            const auto spanB = makePattern(2700U, 0x202U);  // offset 125000..127700 inside L1[3]
            TEST_ASSERT(disk->WriteBytes(300, spanA.size(), spanA.data()), "QCOW2 multi-L1/L2 unaligned write A succeeded");
            TEST_ASSERT(disk->WriteBytes(125000, spanB.size(), spanB.data()), "QCOW2 L1[3] unaligned write B succeeded");
            TEST_ASSERT(!disk->WriteBytes(VIRTUAL_SIZE - 10, 32, spanB.data()), "QCOW2 rejects write crossing virtual EOF");
            std::memcpy(expected.data() + 300, spanA.data(), spanA.size());
            std::memcpy(expected.data() + 125000, spanB.data(), spanB.size());
            disk->Close();
        }
        verifyFullDiskMatch(p, expected, "QCOW2 Growing L1/L2");
    }

    // 2. VHD Dynamic growing across BAT boundaries + partial-sector bitmap enforcement
    {
        fs::path p = tempDir / "growing_bat.vhd";
        constexpr uint32_t BLOCK_SIZE = 65536U; // 64 KiB (128 sectors -> 1 bitmap sector)
        constexpr uint64_t VIRTUAL_SIZE = 256ULL * 1024ULL; // 4 blocks
        std::vector<uint8_t> initBuf(2560, 0); // [0..511] hdr, [512..1535] dyn, [1536..2047] BAT, [2048..2559] footer

        titanhub::vhd::VhdFooter ftr{};
        std::memcpy(ftr.cookie, titanhub::vhd::VHD_COOKIE_FOOTER, 8);
        ftr.features = titanhub::vhd::SwapBe32(0x00000002U);
        ftr.fileFormatVersion = titanhub::vhd::SwapBe32(0x00010000U);
        ftr.dataOffset = titanhub::vhd::SwapBe64(512ULL);
        ftr.originalSize = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
        ftr.currentSize = titanhub::vhd::SwapBe64(VIRTUAL_SIZE);
        ftr.diskType = titanhub::vhd::SwapBe32(static_cast<uint32_t>(titanhub::vhd::VhdDiskType::Dynamic));
        const uint32_t fCsum = titanhub::vhd::ComputeVhdChecksum(
            reinterpret_cast<const uint8_t*>(&ftr), sizeof(ftr), offsetof(titanhub::vhd::VhdFooter, checksum));
        ftr.checksum = titanhub::vhd::SwapBe32(fCsum);
        std::memcpy(initBuf.data(), &ftr, sizeof(ftr));
        std::memcpy(initBuf.data() + 2048, &ftr, sizeof(ftr));

        titanhub::vhd::VhdDynamicHeader dyn{};
        std::memcpy(dyn.cookie, titanhub::vhd::VHD_COOKIE_DYNAMIC, 8);
        dyn.dataOffset = 0xFFFFFFFFFFFFFFFFULL;
        dyn.tableOffset = titanhub::vhd::SwapBe64(1536ULL);
        dyn.headerVersion = titanhub::vhd::SwapBe32(0x00010000U);
        dyn.maxTableEntries = titanhub::vhd::SwapBe32(4U);
        dyn.blockSize = titanhub::vhd::SwapBe32(BLOCK_SIZE);
        const uint32_t dCsum = titanhub::vhd::ComputeVhdChecksum(
            reinterpret_cast<const uint8_t*>(&dyn), sizeof(dyn), offsetof(titanhub::vhd::VhdDynamicHeader, checksum));
        dyn.checksum = titanhub::vhd::SwapBe32(dCsum);
        std::memcpy(initBuf.data() + 512, &dyn, sizeof(dyn));
        std::memset(initBuf.data() + 1536, 0xFF, 16); // All 4 BAT blocks initially sparse
        WriteBytesToFile(p, initBuf);

        std::string err;
        auto disk = titanhub::vhd::OpenVirtualDisk(p, &err, true);
        TEST_ASSERT(disk != nullptr && disk->IsReadWrite(), "VHD Dynamic opened read-write for BAT growth");
        std::vector<uint8_t> expected(VIRTUAL_SIZE, 0);
        if (disk) {
            const auto spanA = makePattern(100000U, 0x303U); // offset 30000..130000 spans block 0 -> block 1 -> block 2
            const auto spanB = makePattern(77U, 0x404U);     // aligned partial sector at start of block 3
            TEST_ASSERT(disk->WriteBytes(30000, spanA.size(), spanA.data()), "VHD Dynamic multi-BAT unaligned write succeeded");
            TEST_ASSERT(disk->WriteBytes(196608, spanB.size(), spanB.data()), "VHD Dynamic partial-sector write succeeded");
            std::memcpy(expected.data() + 30000, spanA.data(), spanA.size());
            std::memcpy(expected.data() + 196608, spanB.data(), spanB.size());
            disk->Close();
        }
        verifyFullDiskMatch(p, expected, "VHD Dynamic Growing BAT");
    }

    // 3. VHDX Dynamic growing across 1 MiB BAT boundaries with verified Region Table CRC32C
    {
        fs::path p = tempDir / "growing_bat.vhdx";
        constexpr uint32_t BLOCK_SIZE = 1048576U; // 1 MiB
        constexpr uint64_t VIRTUAL_SIZE = 4ULL * 1048576ULL; // 4 MiB
        std::vector<uint8_t> initBuf(0x300000, 0); // Header + Region + BAT (1 MiB) + Metadata (2 MiB)

        std::memcpy(initBuf.data(), titanhub::vhd::VHDX_FILE_IDENTIFIER, 8);
        std::memcpy(initBuf.data() + 0x30000, titanhub::vhd::VHDX_REGION_SIGNATURE, 4);
        uint32_t regCnt = 2U;
        std::memcpy(initBuf.data() + 0x30008, &regCnt, 4);
        titanhub::vhd::VhdxRegionEntry e0{}, e1{};
        std::memcpy(e0.guid, titanhub::vhd::VHDX_BAT_GUID, 16); e0.fileOffset = 0x100000ULL; e0.length = 65536U;
        std::memcpy(e1.guid, titanhub::vhd::VHDX_METADATA_GUID, 16); e1.fileOffset = 0x200000ULL; e1.length = 65536U;
        std::memcpy(initBuf.data() + 0x30010, &e0, sizeof(e0));
        std::memcpy(initBuf.data() + 0x30010 + sizeof(e0), &e1, sizeof(e1));
        const uint32_t regCsum = titanhub::ComputeCrc32c(initBuf.data() + 0x30000, 65536U);
        std::memcpy(initBuf.data() + 0x30004, &regCsum, 4);

        titanhub::vhd::VhdxMetadataTableHeader mh{};
        std::memcpy(mh.signature, titanhub::vhd::VHDX_METADATA_SIGNATURE, 8);
        mh.entryCount = 3U;
        std::memcpy(initBuf.data() + 0x200000, &mh, sizeof(mh));
        titanhub::vhd::VhdxMetadataEntry m0{}, m1{}, m2{};
        std::memcpy(m0.itemId, titanhub::vhd::VHDX_META_DISK_SIZE_GUID, 16); m0.offset = 4096; m0.length = 8;
        std::memcpy(m1.itemId, titanhub::vhd::VHDX_META_SECTOR_SIZE_GUID, 16); m1.offset = 4112; m1.length = 4;
        std::memcpy(m2.itemId, titanhub::vhd::VHDX_META_FILE_PARAMS_GUID, 16); m2.offset = 4128; m2.length = 8;
        std::memcpy(initBuf.data() + 0x200000 + 32, &m0, 32);
        std::memcpy(initBuf.data() + 0x200000 + 64, &m1, 32);
        std::memcpy(initBuf.data() + 0x200000 + 96, &m2, 32);
        uint64_t vsz = VIRTUAL_SIZE;
        uint32_t ssz = 512U, bsz = BLOCK_SIZE;
        std::memcpy(initBuf.data() + 0x200000 + 4096, &vsz, 8);
        std::memcpy(initBuf.data() + 0x200000 + 4112, &ssz, 4);
        std::memcpy(initBuf.data() + 0x200000 + 4128, &bsz, 4);
        WriteBytesToFile(p, initBuf);

        std::string err;
        auto disk = titanhub::vhd::OpenVirtualDisk(p, &err, true);
        TEST_ASSERT(disk != nullptr && disk->IsReadWrite(), "VHDX Dynamic opened read-write for BAT growth");
        std::vector<uint8_t> expected(VIRTUAL_SIZE, 0);
        if (disk) {
            const auto spanA = makePattern(1600000U, 0x505U); // offset 700000..2300000 crosses block 0 -> 1 -> 2
            TEST_ASSERT(disk->WriteBytes(700000, spanA.size(), spanA.data()), "VHDX multi-BAT unaligned write succeeded");
            std::memcpy(expected.data() + 700000, spanA.data(), spanA.size());
            disk->Close();
        }
        verifyFullDiskMatch(p, expected, "VHDX Dynamic Growing BAT");
    }

    // 4. VDI Dynamic growing across BAT boundaries
    {
        fs::path p = tempDir / "growing_bat.vdi";
        constexpr uint32_t BLOCK_SIZE = 65536U;
        constexpr uint64_t VIRTUAL_SIZE = 256ULL * 1024ULL;
        std::vector<uint8_t> initBuf(4096, 0);
        titanhub::vhd::VdiHeader hdr{};
        std::memcpy(hdr.text, titanhub::vhd::VDI_TEXT_SIGNATURE, std::strlen(titanhub::vhd::VDI_TEXT_SIGNATURE));
        hdr.signature = titanhub::vhd::VDI_IMAGE_SIGNATURE;
        hdr.version = titanhub::vhd::VDI_VERSION_1_1;
        hdr.headerSize = sizeof(hdr);
        hdr.imageType = static_cast<uint32_t>(titanhub::vhd::VdiImageType::NormalDynamic);
        hdr.offsetBlocks = 512U;
        hdr.offsetData = 4096U;
        hdr.sectorSize = 512U;
        hdr.diskSize = VIRTUAL_SIZE;
        hdr.blockSize = BLOCK_SIZE;
        hdr.totalBlocks = 4U;
        hdr.allocatedBlocks = 0U;
        std::memcpy(initBuf.data(), &hdr, sizeof(hdr));
        std::memset(initBuf.data() + 512, 0xFF, 16);
        WriteBytesToFile(p, initBuf);

        std::string err;
        auto disk = titanhub::vhd::OpenVirtualDisk(p, &err, true);
        TEST_ASSERT(disk != nullptr && disk->IsReadWrite(), "VDI Dynamic opened read-write for BAT growth");
        std::vector<uint8_t> expected(VIRTUAL_SIZE, 0);
        if (disk) {
            const auto spanA = makePattern(110000U, 0x606U); // block 0 -> 1 -> 2
            const auto spanB = makePattern(500U, 0x707U);    // block 3
            TEST_ASSERT(disk->WriteBytes(25000, spanA.size(), spanA.data()), "VDI multi-BAT unaligned write A succeeded");
            TEST_ASSERT(disk->WriteBytes(250000, spanB.size(), spanB.data()), "VDI block 3 write B succeeded");
            std::memcpy(expected.data() + 25000, spanA.data(), spanA.size());
            std::memcpy(expected.data() + 250000, spanB.data(), spanB.size());
            disk->Close();
        }
        verifyFullDiskMatch(p, expected, "VDI Dynamic Growing BAT");
    }

    // 5. VMDK Sparse growing across Grain AND Grain Directory / Grain Table boundaries
    {
        fs::path p = tempDir / "growing_gdgt.vmdk";
        constexpr uint64_t CAPACITY_SECTORS = 256ULL; // 128 KiB
        constexpr uint64_t GRAIN_SECTORS = 8ULL;      // 4 KiB per grain
        constexpr uint32_t NUM_GTES = 8U;             // 32 KiB per Grain Table -> 4 Grain Tables in GD!
        std::vector<uint8_t> initBuf(4096, 0);        // Sector 0 = header, Sector 4 = GD (all 0s initially)

        titanhub::vhd::VmdkSparseHeader hdr{};
        hdr.magicNumber = titanhub::vhd::VMDK_SPARSE_MAGIC;
        hdr.version = 1U;
        hdr.flags = 3U;
        hdr.capacity = CAPACITY_SECTORS;
        hdr.grainSize = GRAIN_SECTORS;
        hdr.numGTEsPerGT = NUM_GTES;
        hdr.gdOffset = 4ULL;
        hdr.overHead = 8ULL;
        std::memcpy(initBuf.data(), &hdr, sizeof(hdr));
        WriteBytesToFile(p, initBuf);

        std::string err;
        auto disk = titanhub::vhd::OpenVirtualDisk(p, &err, true);
        TEST_ASSERT(disk != nullptr && disk->IsReadWrite(), "VMDK Sparse opened read-write for GD/GT growth");
        std::vector<uint8_t> expected(CAPACITY_SECTORS * 512ULL, 0);
        if (disk) {
            const auto spanA = makePattern(72000U, 0x808U); // offset 1000..73000 crosses GT0 -> GT1 -> GT2
            const auto spanB = makePattern(1500U, 0x909U);  // offset 120000..121500 inside GT3
            TEST_ASSERT(disk->WriteBytes(1000, spanA.size(), spanA.data()), "VMDK multi-GD/GT unaligned write A succeeded");
            TEST_ASSERT(disk->WriteBytes(120000, spanB.size(), spanB.data()), "VMDK GT3 unaligned write B succeeded");
            std::memcpy(expected.data() + 1000, spanA.data(), spanA.size());
            std::memcpy(expected.data() + 120000, spanB.data(), spanB.size());
            disk->Close();
        }
        verifyFullDiskMatch(p, expected, "VMDK Sparse Growing GD/GT");
    }

    // 6. RawDisk unaligned multi-sector write & sector-level WriteSectors/ReadSectors round-trip
    {
        fs::path p = tempDir / "rw_unaligned.raw";
        std::vector<uint8_t> expected(65536, 0);
        WriteBytesToFile(p, expected);

        std::string err;
        auto disk = titanhub::vhd::OpenVirtualDisk(p, &err, true);
        TEST_ASSERT(disk != nullptr && disk->IsReadWrite(), "RawDisk opened read-write");
        if (disk) {
            const auto spanA = makePattern(12345U, 0xA0AU);
            const auto secSpan = makePattern(2048U, 0xB0BU);
            TEST_ASSERT(disk->WriteBytes(777, spanA.size(), spanA.data()), "RawDisk unaligned WriteBytes succeeded");
            TEST_ASSERT(disk->WriteSectors(100, 4, secSpan.data()), "RawDisk WriteSectors succeeded");
            std::memcpy(expected.data() + 777, spanA.data(), spanA.size());
            std::memcpy(expected.data() + 100 * 512, secSpan.data(), secSpan.size());
            disk->Close();
        }
        verifyFullDiskMatch(p, expected, "RawDisk Unaligned RW");
    }

    fs::remove_all(tempDir);
}

int main(int argc, char* argv[]) {
    if (argc == 3 && std::string(argv[1]) == "--write-golden-dir") {
        fs::path outDir(argv[2]);
        fs::create_directories(outDir);
        std::vector<GoldenPartitionSpec> specs;
        const auto raw = BuildGoldenGpt7FsRawDisk(specs);
        WriteBytesToFile(outDir / "golden.raw", raw);
        (void)WrapAsVhdFixed(outDir, raw);
        (void)WrapAsVhdDynamic(outDir, raw);
        (void)WrapAsVhdx(outDir, raw);
        (void)WrapAsVdi(outDir, raw);
        (void)WrapAsVmdkSparse(outDir, raw);
        (void)WrapAsQcow2(outDir, raw);
        return 0;
    }

    std::cout << "=================================================\n";
    std::cout << "       Titan Storage Hub Unit Test Battery       \n";
    std::cout << "=================================================\n";

    TestFormatStrings();
    TestParseFsFormatString();
    TestDiskFormatDetector();
    TestCompressionRLE();
    TestCompressionLZ4();
    TestTypesAndTelemetry();
    TestVirtualDiskVhdFixed();
    TestVirtualDiskVhdDynamic();
    TestVirtualDiskVhdx();
    TestVirtualDiskVdi();
    TestVirtualDiskVmdk();
    TestVirtualDiskQcow2();
    TestRegressionQcow2OflagCopiedAndHardening();
    TestRegressionDynamicVhdSectorBitmapAndHardening();
    TestRegressionRawDiskAndVmdkFlat();
    TestRegressionGptValidAndMaliciousOverflow();
    TestRegressionVhdxMetadataWraparoundAndHardening();
    TestRegressionVdiAndVmdkHardening();
    TestRegressionDetectorBoundsAndZfs256K();
    TestRegressionCompressionLz4AndRle();
    TestRegressionIpcProtocolAndJsonParser();
    TestGoldenMultiPartitionGptAcrossAllContainers();
    TestPersistentVirtualDiskSessionManagerAndFormatter();
    TestAll7DaemonsIpcProtocolAndLoopback();
    TestMalformedAndFuzzBoundaryInputs();
    TestWave8GptBackupFailoverAndDoubleCorruption();
    TestWave8CastagnoliCrc32cAndDeepFsDetector();
    TestWave8ContainerMalformedOverflowAndCorruptionSuite();
    TestWave8DynamicGrowingMultiClusterReadWriteIntegrity();

    std::error_code ec;
    fs::remove_all(fs::temp_directory_path() / "titanhub_tests", ec);

    std::cout << "\n-------------------------------------------------\n";
    if (g_failures == 0) {
        std::cout << " ALL UNIT TESTS COMPLETED SUCCESSFULLY (" << g_passed << " PASSED, 0 ERRORS)\n";
        std::cout << "-------------------------------------------------\n";
        return 0;
    } else {
        std::cerr << " TEST SUITE FAILED WITH " << g_failures << " ERROR(S) (" << g_passed << " PASSED)\n";
        std::cout << "-------------------------------------------------\n";
        return 1;
    }
}
