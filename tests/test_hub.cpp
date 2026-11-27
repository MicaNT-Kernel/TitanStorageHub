#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include "titanhub/compression.hpp"
#include "titanhub/ipc_manager.hpp"
#include "titanhub/virtual_disk.hpp"

#include <iostream>
#include <cassert>
#include <vector>
#include <string>
#include <filesystem>
#include <fstream>
#include <random>

namespace fs = std::filesystem;

static int g_failures = 0;

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[-] ASSERTION FAILED: " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            g_failures++; \
        } else { \
            std::cout << "[+] PASSED: " << msg << "\n"; \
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

        // GPT Header at LBA 1 (offset 512)
        std::memcpy(&img[512], "EFI PART", 8);
        uint64_t partEntryLba = 2;
        uint32_t numEntries = 128;
        uint32_t entrySize = 128;
        std::memcpy(&img[512 + 72], &partEntryLba, 8);
        std::memcpy(&img[512 + 80], &numEntries, 4);
        std::memcpy(&img[512 + 84], &entrySize, 4);

        // Partition entry 0 at LBA 2 (offset 1024)
        img[1024] = 0xAF; // Non-zero Type GUID
        uint64_t firstLba = 64;
        uint64_t lastLba = 1087; // 1024 sectors
        std::memcpy(&img[1024 + 32], &firstLba, 8);
        std::memcpy(&img[1024 + 40], &lastLba, 8);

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
        std::vector<uint8_t> src(sz);
        for (size_t i = 0; i < sz; ++i) {
            src[i] = static_cast<uint8_t>('A' + i);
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

int main() {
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

    std::error_code ec;
    fs::remove_all(fs::temp_directory_path() / "titanhub_tests", ec);

    std::cout << "\n-------------------------------------------------\n";
    if (g_failures == 0) {
        std::cout << " ALL UNIT TESTS COMPLETED SUCCESSFULLY (0 ERRORS)\n";
        std::cout << "-------------------------------------------------\n";
        return 0;
    } else {
        std::cerr << " TEST SUITE FAILED WITH " << g_failures << " ERROR(S)\n";
        std::cout << "-------------------------------------------------\n";
        return 1;
    }
}
