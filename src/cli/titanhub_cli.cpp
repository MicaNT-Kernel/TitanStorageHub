// ============================================================================
// titanhub_cli - Cross-Platform Universal Storage Hub Command-Line Utility
// Supports: --help, --version, inspect <image>, status, verify <image>
// ============================================================================

#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include "titanhub/ipc_manager.hpp"
#include "titanhub/virtual_disk.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr const char* kCliVersion = "1.0.0";

std::string JsonEscape(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string FormatBytesHuman(uint64_t bytes) {
    char buf[64]{};
    if (bytes >= (1ULL << 30)) {
        std::snprintf(buf, sizeof(buf), "%.2f GiB (%llu B)",
                      static_cast<double>(bytes) / static_cast<double>(1ULL << 30),
                      static_cast<unsigned long long>(bytes));
    } else if (bytes >= (1ULL << 20)) {
        std::snprintf(buf, sizeof(buf), "%.2f MiB (%llu B)",
                      static_cast<double>(bytes) / static_cast<double>(1ULL << 20),
                      static_cast<unsigned long long>(bytes));
    } else if (bytes >= (1ULL << 10)) {
        std::snprintf(buf, sizeof(buf), "%.2f KiB (%llu B)",
                      static_cast<double>(bytes) / static_cast<double>(1ULL << 10),
                      static_cast<unsigned long long>(bytes));
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return std::string(buf);
}

std::string Hex32(uint32_t v) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%08X", v);
    return std::string(buf);
}

std::string Hex64(uint64_t v) {
    char buf[24]{};
    std::snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(v));
    return std::string(buf);
}

void PrintUsage() {
    std::cout
        << "Titan Storage Hub CLI (titanhub_cli) v" << kCliVersion << "\n"
        << "Cross-platform virtual disk inspector, verifier, and multi-daemon status tool.\n\n"
        << "Usage:\n"
        << "  titanhub_cli --help | -h\n"
        << "  titanhub_cli --version | -v\n"
        << "  titanhub_cli inspect <image> [--json]\n"
        << "  titanhub_cli status [--json]\n"
        << "  titanhub_cli verify <image> [--json]\n\n"
        << "Commands:\n"
        << "  inspect <image>   Auto-detect container (VHD/VHDX/VDI/VMDK/QCOW2/Raw),\n"
        << "                    print geometry, MBR/GPT partition table (LBA ranges & GUIDs),\n"
        << "                    and identify filesystem signatures (ZFS, Btrfs, ReFS, NTFS,\n"
        << "                    ext2/3/4, XFS, F2FS, FAT32, exFAT, APFS, ISO9660, etc.).\n"
        << "  status            Probe all 7 local Titan daemon services without blocking.\n"
        << "  verify <image>    Validate container headers/checksums, Primary & Backup GPT CRC32,\n"
        << "                    partition bounds, boundary sectors, and EOF stream recovery.\n";
}

void PrintVersion() {
    std::cout << "titanhub_cli " << kCliVersion << " (Titan Storage Hub Universal CLI";
#ifdef _WIN32
    std::cout << ", Windows";
#else
    std::cout << ", POSIX";
#endif
    std::cout << ")\n";
}

int CmdStatus(bool asJson) {
    std::vector<titanhub::ServiceTelemetry> services;
    titanhub::MultiEngineIpcManager::PollServices(services, 100);

    if (asJson) {
        std::cout << "{\"services\":[";
        for (size_t i = 0; i < services.size(); ++i) {
            const auto& s = services[i];
            if (i > 0) std::cout << ",";
            std::cout << "{"
                      << "\"name\":\"" << JsonEscape(s.name) << "\","
                      << "\"serviceId\":\"" << JsonEscape(s.serviceId) << "\","
                      << "\"endpoint\":\"" << JsonEscape(s.pipeName) << "\","
                      << "\"magic\":\"" << Hex64(s.magic) << "\","
                      << "\"protocolVersion\":" << s.protocolVersion << ","
                      << "\"installed\":" << (s.isInstalled ? "true" : "false") << ","
                      << "\"running\":" << (s.isRunning ? "true" : "false") << ","
                      << "\"mountCount\":" << s.mountCount
                      << "}";
        }
        std::cout << "]}\n";
        return 0;
    }

    std::cout << "Titan Storage Hub — Local Multi-Daemon Service Status\n";
    std::cout << "================================================================================\n";
    std::cout << std::left
              << std::setw(13) << "SERVICE"
              << std::setw(11) << "INSTALLED"
              << std::setw(10) << "STATE"
              << std::setw(8)  << "MOUNTS"
              << std::setw(20) << "MAGIC"
              << "ENDPOINT\n";
    std::cout << "--------------------------------------------------------------------------------\n";

    size_t runningCount = 0;
    for (const auto& s : services) {
        if (s.isRunning) ++runningCount;
        std::cout << std::left
                  << std::setw(13) << s.name
                  << std::setw(11) << (s.isInstalled ? "yes" : "no")
                  << std::setw(10) << (s.isRunning ? "RUNNING" : "OFFLINE")
                  << std::setw(8)  << s.mountCount
                  << std::setw(20) << Hex64(s.magic)
                  << s.pipeName << "\n";
    }
    std::cout << "--------------------------------------------------------------------------------\n";
    std::cout << "Active Daemons: " << runningCount << " / " << services.size() << "\n";
    return 0;
}

int CmdInspect(const std::filesystem::path& imagePath, bool asJson) {
    std::string err;
    auto disk = titanhub::vhd::OpenVirtualDisk(imagePath, &err);
    if (!disk) {
        if (asJson) {
            std::cout << "{\"ok\":false,\"error\":\"" << JsonEscape(err) << "\"}\n";
        } else {
            std::cerr << "Error: Failed to open disk image '" << imagePath.string() << "': " << err << "\n";
        }
        return 1;
    }

    std::error_code ec;
    const uint64_t rawBackingSize = std::filesystem::file_size(imagePath, ec);
    const uint64_t backingSize = ec ? 0ULL : rawBackingSize;
    const uint64_t virtualSize = disk->GetVirtualSize();
    const uint32_t sectorSize = disk->GetSectorSize();
    const uint64_t totalSectors = (sectorSize > 0) ? (virtualSize / sectorSize) : 0;
    const auto pt = disk->InspectPartitionTable();

    titanhub::FsFormat rawFs = titanhub::FsFormat::Unknown;
    std::string rawLabel;
    if (pt.partitions.empty()) {
        const size_t probeSize = static_cast<size_t>(std::min<uint64_t>(262144ULL, virtualSize));
        if (probeSize >= 512) {
            std::vector<uint8_t> buf(probeSize, 0);
            if (disk->ReadBytes(0, probeSize, buf.data())) {
                rawFs = titanhub::DiskFormatDetector::DetectFormatFromBuffer(buf, &rawLabel);
            }
        }
    }

    const std::string scheme = pt.isGpt
        ? (pt.hasHybridMbr ? "Hybrid GPT/MBR" : "GPT")
        : (pt.hasMbrSignature && pt.hasExtendedPartition
               ? "MBR (Extended/EBR)"
               : (pt.hasMbrSignature && !pt.partitions.empty() ? "MBR" : "None/Raw"));

    if (asJson) {
        std::cout << "{"
                  << "\"ok\":true,"
                  << "\"path\":\"" << JsonEscape(imagePath.string()) << "\","
                  << "\"containerFormat\":\"" << JsonEscape(titanhub::vhd::VirtualDiskFormatToString(disk->GetFormat())) << "\","
                  << "\"backingFileBytes\":" << backingSize << ","
                  << "\"virtualSizeBytes\":" << virtualSize << ","
                  << "\"sectorSize\":" << sectorSize << ","
                  << "\"totalSectors\":" << totalSectors << ","
                  << "\"partitionScheme\":\"" << scheme << "\",";
        if (pt.isGpt) {
            std::cout << "\"gpt\":{"
                      << "\"diskGuid\":\"" << titanhub::vhd::FormatGuid(pt.gptDiskGuid) << "\","
                      << "\"currentLba\":" << pt.gptCurrentLba << ","
                      << "\"backupLba\":" << pt.gptBackupLba << ","
                      << "\"firstUsableLba\":" << pt.gptFirstUsableLba << ","
                      << "\"lastUsableLba\":" << pt.gptLastUsableLba << ","
                      << "\"usedBackupFallback\":" << (pt.gptUsedBackupFallback ? "true" : "false") << ","
                      << "\"headerCrc32Valid\":" << (pt.gptHeaderCrc32Valid ? "true" : "false") << ","
                      << "\"entriesCrc32Valid\":" << (pt.gptEntriesCrc32Valid ? "true" : "false")
                      << "},";
        }
        if (pt.partitions.empty()) {
            std::cout << "\"rawFilesystem\":\"" << JsonEscape(titanhub::FsFormatToString(rawFs)) << "\","
                      << "\"rawLabel\":\"" << JsonEscape(rawLabel) << "\",";
        }
        std::cout << "\"partitions\":[";
        for (size_t i = 0; i < pt.partitions.size(); ++i) {
            const auto& p = pt.partitions[i];
            if (i > 0) std::cout << ",";
            std::cout << "{"
                      << "\"index\":" << p.index << ","
                      << "\"scheme\":\"" << (p.isGpt ? "GPT" : "MBR") << "\","
                      << "\"startLba\":" << p.startSector << ","
                      << "\"lastLba\":" << (p.sectorCount > 0 ? (p.startSector + p.sectorCount - 1ULL) : p.startSector) << ","
                      << "\"sectorCount\":" << p.sectorCount << ","
                      << "\"offsetBytes\":" << p.startOffsetBytes << ","
                      << "\"sizeBytes\":" << p.lengthBytes << ",";
            if (p.isGpt) {
                std::cout << "\"typeGuid\":\"" << titanhub::vhd::FormatGuid(p.typeGuid) << "\","
                          << "\"uniqueGuid\":\"" << titanhub::vhd::FormatGuid(p.uniqueGuid) << "\","
                          << "\"name\":\"" << JsonEscape(p.partName) << "\",";
            } else {
                std::cout << "\"mbrType\":" << static_cast<unsigned>(p.mbrType) << ","
                          << "\"isLogical\":" << (p.isLogical ? "true" : "false") << ",";
            }
            std::cout << "\"filesystem\":\"" << JsonEscape(titanhub::FsFormatToString(p.detectedFs)) << "\","
                      << "\"label\":\"" << JsonEscape(p.fsLabel) << "\""
                      << "}";
        }
        std::cout << "]}\n";
        return 0;
    }

    std::cout << "Titan Storage Hub — Disk Image Inspection\n";
    std::cout << "================================================================================\n";
    std::cout << "Image Path      : " << imagePath.string() << "\n";
    std::cout << "Container Format: " << titanhub::vhd::VirtualDiskFormatToString(disk->GetFormat()) << "\n";
    std::cout << "Backing Size    : " << FormatBytesHuman(backingSize) << "\n";
    std::cout << "Virtual Capacity: " << FormatBytesHuman(virtualSize) << "\n";
    std::cout << "Geometry        : " << totalSectors << " sectors x " << sectorSize << " bytes/sector\n";
    std::cout << "Partition Scheme: " << scheme << "\n";

    if (pt.isGpt) {
        std::cout << "GPT Disk GUID   : " << titanhub::vhd::FormatGuid(pt.gptDiskGuid) << "\n";
        if (pt.gptUsedBackupFallback) {
            std::cout << "GPT Source      : BACKUP FAILOVER (Primary LBA 1 corrupted; recovered from LBA "
                      << pt.gptCurrentLba << ")\n";
        }
        std::cout << "GPT Usable LBAs : " << pt.gptFirstUsableLba << " .. " << pt.gptLastUsableLba
                  << " (Current LBA=" << pt.gptCurrentLba << ", Backup LBA=" << pt.gptBackupLba << ")\n";
        std::cout << "GPT Header CRC32: " << Hex32(pt.gptHeaderCrc32Stored)
                  << " [" << (pt.gptHeaderCrc32Valid ? "VALID" : ("MISMATCH, computed " + Hex32(pt.gptHeaderCrc32Computed))) << "]\n";
        std::cout << "GPT Array CRC32 : " << Hex32(pt.gptEntriesCrc32Stored)
                  << " [" << (pt.gptEntriesCrc32Valid ? "VALID" : ("MISMATCH, computed " + Hex32(pt.gptEntriesCrc32Computed))) << "]\n";
    }

    std::cout << "--------------------------------------------------------------------------------\n";
    if (pt.partitions.empty()) {
        std::cout << "Partitions      : 0 (Unpartitioned / Direct Volume)\n";
        std::cout << "Raw Filesystem  : " << titanhub::FsFormatToString(rawFs);
        if (!rawLabel.empty()) {
            std::cout << " (Label: \"" << rawLabel << "\")";
        }
        std::cout << "\n";
    } else {
        std::cout << "Partitions (" << pt.partitions.size() << "):\n";
        for (const auto& p : pt.partitions) {
            const uint64_t lastLba = (p.sectorCount > 0) ? (p.startSector + p.sectorCount - 1ULL) : p.startSector;
            std::cout << "  [" << p.index << "] "
                      << (p.isGpt ? "GPT" : (p.isLogical ? "MBR-EBR" : "MBR"))
                      << " | LBA " << p.startSector << " .. " << lastLba
                      << " (" << p.sectorCount << " sectors, " << FormatBytesHuman(p.lengthBytes) << ")\n";
            if (p.isGpt) {
                std::cout << "      Type GUID  : " << titanhub::vhd::FormatGuid(p.typeGuid) << "\n";
                std::cout << "      Unique GUID: " << titanhub::vhd::FormatGuid(p.uniqueGuid) << "\n";
                if (!p.partName.empty()) {
                    std::cout << "      Part Name  : " << p.partName << "\n";
                }
            } else {
                char typeHex[16]{};
                std::snprintf(typeHex, sizeof(typeHex), "0x%02X", static_cast<unsigned>(p.mbrType));
                std::cout << "      MBR Type   : " << typeHex << "\n";
            }
            std::cout << "      Filesystem : " << titanhub::FsFormatToString(p.detectedFs);
            if (!p.fsLabel.empty()) {
                std::cout << " | Label: \"" << p.fsLabel << "\"";
            }
            std::cout << "\n";
        }
    }
    return 0;
}

int CmdVerify(const std::filesystem::path& imagePath, bool asJson) {
    std::string err;
    auto disk = titanhub::vhd::OpenVirtualDisk(imagePath, &err);
    if (!disk) {
        if (asJson) {
            std::cout << "{\"ok\":false,\"valid\":false,\"error\":\"" << JsonEscape(err) << "\"}\n";
        } else {
            std::cerr << "[FAIL] Cannot open container '" << imagePath.string() << "': " << err << "\n";
        }
        return 1;
    }

    titanhub::vhd::DiskIntegrityReport rep{};
    const bool valid = disk->VerifyIntegrity(rep);

    if (asJson) {
        std::cout << "{"
                  << "\"ok\":true,"
                  << "\"valid\":" << (valid ? "true" : "false") << ","
                  << "\"path\":\"" << JsonEscape(imagePath.string()) << "\","
                  << "\"containerFormat\":\"" << JsonEscape(titanhub::vhd::VirtualDiskFormatToString(disk->GetFormat())) << "\","
                  << "\"containerHeaderValid\":" << (rep.containerHeaderValid ? "true" : "false") << ","
                  << "\"containerChecksumValid\":" << (rep.containerChecksumValid ? "true" : "false") << ","
                  << "\"boundaryReadsValid\":" << (rep.boundaryReadsValid ? "true" : "false") << ","
                  << "\"eofRecoveryValid\":" << (rep.eofRecoveryValid ? "true" : "false") << ","
                  << "\"gptCrcValid\":" << (rep.gptCrcValid ? "true" : "false") << ","
                  << "\"partitionBoundsValid\":" << (rep.partitionBoundsValid ? "true" : "false") << ","
                  << "\"partitionCount\":" << rep.partitionTable.partitions.size() << ","
                  << "\"errors\":[";
        for (size_t i = 0; i < rep.errors.size(); ++i) {
            if (i > 0) std::cout << ",";
            std::cout << "\"" << JsonEscape(rep.errors[i]) << "\"";
        }
        std::cout << "],\"warnings\":[";
        for (size_t i = 0; i < rep.warnings.size(); ++i) {
            if (i > 0) std::cout << ",";
            std::cout << "\"" << JsonEscape(rep.warnings[i]) << "\"";
        }
        std::cout << "]}\n";
        return valid ? 0 : 1;
    }

    std::cout << "Titan Storage Hub — Disk Image Integrity Verification\n";
    std::cout << "================================================================================\n";
    std::cout << "Image Path         : " << imagePath.string() << "\n";
    std::cout << "Container Format   : " << titanhub::vhd::VirtualDiskFormatToString(disk->GetFormat()) << "\n";
    std::cout << "Container Header   : " << (rep.containerHeaderValid ? "PASS" : "FAIL")
              << " (" << rep.containerNote << ")\n";
    std::cout << "Boundary Sectors   : " << (rep.boundaryReadsValid ? "PASS" : "FAIL") << "\n";
    std::cout << "EOF Clip Recovery  : " << (rep.eofRecoveryValid ? "PASS" : "FAIL") << "\n";
    if (rep.partitionTable.isGpt) {
        std::cout << "GPT Header CRC32   : " << (rep.partitionTable.gptHeaderCrc32Valid ? "PASS" : "FAIL")
                  << " (" << Hex32(rep.partitionTable.gptHeaderCrc32Stored) << ")\n";
        std::cout << "GPT Entries CRC32  : " << (rep.partitionTable.gptEntriesCrc32Valid ? "PASS" : "FAIL")
                  << " (" << Hex32(rep.partitionTable.gptEntriesCrc32Stored) << ")\n";
        if (rep.partitionTable.gptBackupHeaderPresent) {
            std::cout << "Backup GPT CRC32   : " << (rep.partitionTable.gptBackupHeaderCrc32Valid ? "PASS" : "WARN") << "\n";
        }
    } else {
        std::cout << "Partition Table    : " << (rep.partitionTable.hasMbrSignature ? "MBR" : "None/Raw")
                  << " (" << rep.partitionTable.partitions.size() << " partition(s))\n";
    }
    std::cout << "Partition Bounds   : " << (rep.partitionBoundsValid ? "PASS" : "FAIL")
              << " (" << rep.partitionTable.partitions.size() << " checked)\n";

    for (const auto& w : rep.warnings) {
        std::cout << "[WARN] " << w << "\n";
    }
    for (const auto& e : rep.errors) {
        std::cout << "[FAIL] " << e << "\n";
    }
    std::cout << "--------------------------------------------------------------------------------\n";
    std::cout << "OVERALL VERDICT    : " << (valid ? "PASS" : "FAIL") << "\n";
    return valid ? 0 : 1;
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) {
        PrintUsage();
        return 0;
    }

    const std::string cmd = argv[1];
    bool asJson = false;
    std::vector<std::string> positional;
    for (int i = 2; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--json") {
            asJson = true;
        } else if (arg == "--help" || arg == "-h") {
            PrintUsage();
            return 0;
        } else {
            positional.emplace_back(arg);
        }
    }

    if (cmd == "--help" || cmd == "-h" || cmd == "help" || cmd == "/?") {
        PrintUsage();
        return 0;
    }
    if (cmd == "--version" || cmd == "-v" || cmd == "version") {
        PrintVersion();
        return 0;
    }
    if (cmd == "status") {
        return CmdStatus(asJson);
    }
    if (cmd == "inspect") {
        if (positional.empty()) {
            std::cerr << "Error: 'inspect' requires an <image> path.\n";
            return 2;
        }
        return CmdInspect(std::filesystem::path(positional[0]), asJson);
    }
    if (cmd == "verify") {
        if (positional.empty()) {
            std::cerr << "Error: 'verify' requires an <image> path.\n";
            return 2;
        }
        return CmdVerify(std::filesystem::path(positional[0]), asJson);
    }

    std::cerr << "Error: Unknown command '" << cmd << "'. Run 'titanhub_cli --help' for usage.\n";
    return 2;
}
