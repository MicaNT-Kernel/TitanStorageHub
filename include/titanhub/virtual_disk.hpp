#pragma once

#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include "titanhub/vhd_types.hpp"
#include "titanhub/vm_disk_types.hpp"

#include <array>
#include <charconv>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <set>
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
    bool                    isLogical{false};
    uint64_t                ebrLba{0};
    std::array<uint8_t, 16> typeGuid{};
    std::array<uint8_t, 16> uniqueGuid{};
    std::string             partName;
    FsFormat                detectedFs{FsFormat::Unknown};
    std::string             fsLabel;
    std::string             fsVersionDetail;
    bool                    fsChecksumChecked{false};
    bool                    fsChecksumValid{true};
    bool                    fsSuperblockCorrupt{false};
};

struct PartitionTableInfo {
    bool                          hasMbrSignature{false};
    bool                          hasProtectiveMbr{false};
    bool                          hasHybridMbr{false};
    uint32_t                      hybridMbrPartitionCount{0};
    bool                          hasExtendedPartition{false};
    uint64_t                      extendedStartLba{0};
    uint64_t                      extendedSectorCount{0};
    uint32_t                      ebrChainDepth{0};
    bool                          ebrCycleDetected{false};
    bool                          ebrChainTruncated{false};
    bool                          ebrInvalidSignature{false};
    bool                          mbrHasOverlappingPartitions{false};
    bool                          mbrHasOutOfBoundsPartitions{false};
    bool                          mbrHasInvalidChs{false};
    bool                          gptHasOverlappingPartitions{false};
    bool                          gptHasOutOfBoundsPartitions{false};
    bool                          isGpt{false};
    bool                          gptHeaderValid{false};
    bool                          gptPrimaryHeaderPresent{false};
    bool                          gptPrimaryHeaderValid{false};
    bool                          gptPrimaryHeaderCrc32Valid{false};
    bool                          gptPrimaryEntriesCrc32Valid{false};
    bool                          gptUsedBackupFallback{false};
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
    bool                          gptBackupEntriesCrc32Valid{false};
    std::vector<std::string>      validationErrors;
    std::vector<std::string>      validationWarnings;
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

inline uint32_t ComputeCrc32Update(uint32_t runningCrc, const uint8_t* data, size_t len) noexcept {
    uint32_t crc = runningCrc;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return crc;
}

inline uint32_t ComputeCrc32(const uint8_t* data, size_t len) noexcept {
    return ~ComputeCrc32Update(0xFFFFFFFFU, data, len);
}

// ============================================================================
// Clean-Room FIPS 180-4 SHA-256 Streaming Hasher
// ============================================================================
class Sha256Hasher {
public:
    void Update(const void* data, size_t len) noexcept {
        if (!data || len == 0) return;
        const auto* bytes = static_cast<const uint8_t*>(data);
        size_t offset = 0;
        if (m_BufLen > 0) {
            const size_t need = 64U - m_BufLen;
            const size_t take = std::min(need, len);
            std::memcpy(m_Buf.data() + m_BufLen, bytes, take);
            m_BufLen += take;
            offset += take;
            if (m_BufLen == 64U) {
                ProcessBlock(m_Buf.data());
                m_TotalBits += 512ULL;
                m_BufLen = 0;
            }
        }
        while (len - offset >= 64U) {
            ProcessBlock(bytes + offset);
            m_TotalBits += 512ULL;
            offset += 64U;
        }
        if (offset < len) {
            m_BufLen = len - offset;
            std::memcpy(m_Buf.data(), bytes + offset, m_BufLen);
        }
    }

    std::array<uint8_t, 32> Finalize() noexcept {
        const uint64_t totalBits = m_TotalBits + static_cast<uint64_t>(m_BufLen) * 8ULL;
        m_Buf[m_BufLen++] = 0x80U;
        if (m_BufLen > 56U) {
            while (m_BufLen < 64U) m_Buf[m_BufLen++] = 0U;
            ProcessBlock(m_Buf.data());
            m_BufLen = 0;
        }
        while (m_BufLen < 56U) m_Buf[m_BufLen++] = 0U;
        for (int i = 7; i >= 0; --i) {
            m_Buf[56U + static_cast<size_t>(7 - i)] = static_cast<uint8_t>((totalBits >> (i * 8)) & 0xFFULL);
        }
        ProcessBlock(m_Buf.data());

        std::array<uint8_t, 32> digest{};
        for (size_t i = 0; i < 8U; ++i) {
            digest[i * 4U + 0U] = static_cast<uint8_t>((m_State[i] >> 24) & 0xFFU);
            digest[i * 4U + 1U] = static_cast<uint8_t>((m_State[i] >> 16) & 0xFFU);
            digest[i * 4U + 2U] = static_cast<uint8_t>((m_State[i] >> 8) & 0xFFU);
            digest[i * 4U + 3U] = static_cast<uint8_t>(m_State[i] & 0xFFU);
        }
        return digest;
    }

private:
    static constexpr uint32_t RotR(uint32_t x, uint32_t n) noexcept {
        return (x >> n) | (x << (32U - n));
    }

    void ProcessBlock(const uint8_t block[64]) noexcept {
        static constexpr std::array<uint32_t, 64> kK = {
            0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
            0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
            0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
            0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
            0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
            0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
            0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
            0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
        };

        std::array<uint32_t, 64> w{};
        for (size_t i = 0; i < 16U; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4U + 0U]) << 24) |
                   (static_cast<uint32_t>(block[i * 4U + 1U]) << 16) |
                   (static_cast<uint32_t>(block[i * 4U + 2U]) << 8) |
                   static_cast<uint32_t>(block[i * 4U + 3U]);
        }
        for (size_t i = 16U; i < 64U; ++i) {
            const uint32_t s0 = RotR(w[i - 15U], 7U) ^ RotR(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
            const uint32_t s1 = RotR(w[i - 2U], 17U) ^ RotR(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
            w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
        }

        uint32_t a = m_State[0], b = m_State[1], c = m_State[2], d = m_State[3];
        uint32_t e = m_State[4], f = m_State[5], g = m_State[6], h = m_State[7];
        for (size_t i = 0; i < 64U; ++i) {
            const uint32_t S1 = RotR(e, 6U) ^ RotR(e, 11U) ^ RotR(e, 25U);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = h + S1 + ch + kK[i] + w[i];
            const uint32_t S0 = RotR(a, 2U) ^ RotR(a, 13U) ^ RotR(a, 22U);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;

            h = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        m_State[0] += a; m_State[1] += b; m_State[2] += c; m_State[3] += d;
        m_State[4] += e; m_State[5] += f; m_State[6] += g; m_State[7] += h;
    }

    std::array<uint32_t, 8> m_State{
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    std::array<uint8_t, 64> m_Buf{};
    size_t                  m_BufLen{0};
    uint64_t                m_TotalBits{0};
};

inline std::array<uint8_t, 32> ComputeSha256(const void* data, size_t len) noexcept {
    Sha256Hasher h;
    h.Update(data, len);
    return h.Finalize();
}

inline std::string Sha256ToHex(const std::array<uint8_t, 32>& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(64, '0');
    for (size_t i = 0; i < 32U; ++i) {
        out[i * 2U + 0U] = kHex[(digest[i] >> 4) & 0x0FU];
        out[i * 2U + 1U] = kHex[digest[i] & 0x0FU];
    }
    return out;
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
    return v != 0 && (v & (v - 1ULL)) == 0;
}

inline bool FitsStreamOff(uint64_t off) noexcept {
    return off <= static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max());
}

inline bool FitsStreamSize(uint64_t len) noexcept {
    return len <= static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max());
}

inline bool SafeAdd(uint64_t a, uint64_t b, uint64_t& out) noexcept {
    if (a > (std::numeric_limits<uint64_t>::max() - b)) {
        return false;
    }
    out = a + b;
    return true;
}

inline bool SafeMul(uint64_t a, uint64_t b, uint64_t& out) noexcept {
    if (a != 0 && b > (std::numeric_limits<uint64_t>::max() / a)) {
        return false;
    }
    out = a * b;
    return true;
}

inline bool AlignUp(uint64_t value, uint64_t alignment, uint64_t& out) noexcept {
    if (alignment == 0) return false;
    const uint64_t rem = value % alignment;
    if (rem == 0) {
        out = value;
        return true;
    }
    return SafeAdd(value, alignment - rem, out);
}

inline bool RangesOverlapU64(uint64_t aStart, uint64_t aLen, uint64_t bStart, uint64_t bLen) noexcept {
    if (aLen == 0 || bLen == 0) return false;
    uint64_t aEnd = 0;
    uint64_t bEnd = 0;
    if (!SafeAdd(aStart, aLen, aEnd) || !SafeAdd(bStart, bLen, bEnd)) {
        return true; // Treat overflowing range conservatively as overlapping
    }
    return aStart < bEnd && bStart < aEnd;
}

inline bool IsExtendedMbrType(uint8_t sysId) noexcept {
    return sysId == 0x05U || sysId == 0x0FU || sysId == 0x85U;
}

inline bool ValidateMbrChsTuple(const uint8_t chs[3]) noexcept {
    const uint8_t head = chs[0];
    const uint8_t sec = static_cast<uint8_t>(chs[1] & 0x3FU);
    const uint16_t cyl = static_cast<uint16_t>((static_cast<uint16_t>(chs[1] & 0xC0U) << 2) | chs[2]);
    // All-zero (LBA-only / omitted CHS) is valid
    if (head == 0U && sec == 0U && cyl == 0U) return true;
    // Saturated CHS sentinels (0xFE/0xFF, 0xFF, 0xFF) are valid for >= 8 GiB / PMBR
    if ((head == 0xFEU || head == 0xFFU) && chs[1] == 0xFFU && chs[2] == 0xFFU) return true;
    // 1-based CHS sector must be in 1..63 whenever CHS is populated
    return sec >= 1U && sec <= 63U;
}

inline bool QueryFileSize(std::istream& file, uint64_t& outSize) {
    file.clear();
    file.seekg(0, std::ios::end);
    const std::streampos endPos = file.tellg();
    if (endPos < 0) {
        return false;
    }
    outSize = static_cast<uint64_t>(endPos);
    return true;
}

inline bool WriteZeroRegion(std::fstream& file, uint64_t offset, uint64_t length) {
    if (length == 0) return true;
    uint64_t endOff = 0;
    if (!SafeAdd(offset, length, endOff) || !FitsStreamOff(endOff)) {
        return false;
    }

    constexpr size_t kChunkSize = 65536U;
    std::array<char, kChunkSize> zeros{};
    file.clear();
    file.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!file) return false;

    uint64_t remaining = length;
    while (remaining > 0) {
        const size_t step = static_cast<size_t>(std::min<uint64_t>(remaining, kChunkSize));
        file.write(zeros.data(), static_cast<std::streamsize>(step));
        if (!file) return false;
        remaining -= step;
    }
    return true;
}

inline bool WriteExactAt(std::fstream& file, uint64_t offset, const void* data, size_t length) {
    if (length == 0) return true;
    uint64_t endOff = 0;
    if (!SafeAdd(offset, length, endOff) || !FitsStreamOff(endOff) || !FitsStreamSize(length)) {
        return false;
    }
    file.clear();
    file.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!file) return false;
    file.write(static_cast<const char*>(data), static_cast<std::streamsize>(length));
    return static_cast<bool>(file);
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
    virtual bool IsReadWrite() const noexcept { return false; }

    virtual void Close() noexcept = 0;
    virtual bool ReadBytes(uint64_t byteOffset, size_t length, void* outBuffer) = 0;
    virtual bool WriteBytes(uint64_t byteOffset, size_t length, const void* inBuffer) {
        (void)byteOffset;
        (void)length;
        (void)inBuffer;
        return false;
    }
    virtual bool Flush() { return true; }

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

    bool WriteSectors(uint64_t startSector, uint32_t count, const void* inBuffer) {
        const uint32_t sectorSize = GetSectorSize();
        if (sectorSize == 0) return false;
        if (startSector > (std::numeric_limits<uint64_t>::max() / sectorSize)) return false;
        const uint64_t length64 = static_cast<uint64_t>(count) * sectorSize;
        if (length64 > std::numeric_limits<size_t>::max()) return false;
        const uint64_t offset = startSector * sectorSize;
        return WriteBytes(offset, static_cast<size_t>(length64), inBuffer);
    }

    static constexpr uint32_t MAX_EBR_CHAIN_DEPTH = 128U;

    PartitionTableInfo InspectPartitionTable() {
        PartitionTableInfo info{};
        const uint32_t sectorSize = GetSectorSize();
        const uint64_t virtualSize = GetVirtualSize();
        if (sectorSize < 512 || sectorSize > 65536 || !detail::IsPowerOfTwo(sectorSize)) {
            return info;
        }
        const uint64_t totalSectors = virtualSize / sectorSize;
        if (totalSectors == 0) {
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

        struct RawMbrEntry {
            int      slot{0};
            uint8_t  bootFlag{0};
            uint8_t  startChs[3]{0, 0, 0};
            uint8_t  sysId{0};
            uint8_t  endChs[3]{0, 0, 0};
            uint32_t startLba{0};
            uint32_t sectorCount{0};
        };

        std::array<RawMbrEntry, 4> mbrEntries{};
        uint32_t eeCount = 0;
        uint32_t nonEeCount = 0;
        RawMbrEntry firstEe{};

        for (int i = 0; i < 4; ++i) {
            const size_t entryOffset = 446 + (static_cast<size_t>(i) * 16);
            RawMbrEntry e{};
            e.slot = i + 1;
            e.bootFlag = sector0[entryOffset + 0];
            std::memcpy(e.startChs, sector0.data() + entryOffset + 1, 3);
            e.sysId = sector0[entryOffset + 4];
            std::memcpy(e.endChs, sector0.data() + entryOffset + 5, 3);
            std::memcpy(&e.startLba, sector0.data() + entryOffset + 8, sizeof(e.startLba));
            std::memcpy(&e.sectorCount, sector0.data() + entryOffset + 12, sizeof(e.sectorCount));
            mbrEntries[static_cast<size_t>(i)] = e;

            if (e.sysId == 0xEEU) {
                if (eeCount == 0U) firstEe = e;
                ++eeCount;
                info.hasProtectiveMbr = true;
            } else if (e.sysId != 0U) {
                ++nonEeCount;
            }

            if (e.sysId != 0U) {
                if (!detail::ValidateMbrChsTuple(e.startChs) || !detail::ValidateMbrChsTuple(e.endChs)) {
                    info.mbrHasInvalidChs = true;
                    info.validationErrors.push_back(
                        "MBR slot " + std::to_string(e.slot) + " contains malformed CHS geometry (sector == 0)");
                }
            }
        }

        if (eeCount > 1U) {
            info.mbrHasOverlappingPartitions = true;
            info.validationErrors.push_back(
                "Corrupt Protective MBR: multiple 0xEE entries (" + std::to_string(eeCount) + ")");
        }
        if (eeCount > 0U && nonEeCount > 0U) {
            info.hasHybridMbr = true;
            info.hybridMbrPartitionCount = nonEeCount;
            info.validationWarnings.push_back(
                "Hybrid GPT/MBR layout detected (" + std::to_string(nonEeCount) +
                " legacy MBR partition(s) alongside 0xEE protective entry); GPT is authoritative");
        }

        // Validate 0xEE protective entry & Hybrid MBR entries against LBA bounds and overlaps
        std::vector<std::pair<uint64_t, uint64_t>> hybridMbrExtents;
        if (info.hasProtectiveMbr) {
            if (firstEe.startLba != 0U || firstEe.sectorCount != 0U) {
                if (firstEe.startLba == 0U || static_cast<uint64_t>(firstEe.startLba) >= totalSectors) {
                    info.mbrHasOutOfBoundsPartitions = true;
                    info.validationErrors.push_back(
                        "Protective MBR (0xEE) startLba is out of bounds or overlaps MBR sector 0");
                } else if (firstEe.sectorCount == 0U) {
                    info.mbrHasOutOfBoundsPartitions = true;
                    info.validationErrors.push_back("Protective MBR (0xEE) has zero sectorCount");
                } else if (firstEe.sectorCount != 0xFFFFFFFFU &&
                           static_cast<uint64_t>(firstEe.sectorCount) > totalSectors - static_cast<uint64_t>(firstEe.startLba)) {
                    info.mbrHasOutOfBoundsPartitions = true;
                    info.validationErrors.push_back(
                        "Protective MBR (0xEE) extent exceeds virtual disk capacity");
                }
            }

            if (info.hasHybridMbr) {
                const uint64_t eeSpanCount = (firstEe.sectorCount == 0xFFFFFFFFU)
                    ? ((firstEe.startLba < totalSectors) ? (totalSectors - firstEe.startLba) : 0ULL)
                    : static_cast<uint64_t>(firstEe.sectorCount);

                for (const auto& e : mbrEntries) {
                    if (e.sysId == 0U || e.sysId == 0xEEU) continue;
                    if (detail::IsExtendedMbrType(e.sysId)) {
                        info.mbrHasOverlappingPartitions = true;
                        info.validationErrors.push_back(
                            "Hybrid GPT/MBR slot " + std::to_string(e.slot) +
                            " declares an illegal Extended Partition (0x05/0x0F/0x85)");
                        continue;
                    }
                    if (e.startLba == 0U || e.sectorCount == 0U ||
                        static_cast<uint64_t>(e.startLba) >= totalSectors ||
                        static_cast<uint64_t>(e.sectorCount) > totalSectors - static_cast<uint64_t>(e.startLba)) {
                        info.mbrHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "Hybrid MBR slot " + std::to_string(e.slot) +
                            " exceeds virtual disk capacity or overlaps sector 0");
                        continue;
                    }
                    if (eeSpanCount > 0U && firstEe.startLba > 0U &&
                        detail::RangesOverlapU64(firstEe.startLba, eeSpanCount, e.startLba, e.sectorCount)) {
                        info.mbrHasOverlappingPartitions = true;
                        info.validationErrors.push_back(
                            "Hybrid MBR slot " + std::to_string(e.slot) +
                            " overlaps the 0xEE GPT protective entry");
                    }
                    for (const auto& prev : hybridMbrExtents) {
                        if (detail::RangesOverlapU64(prev.first, prev.second, e.startLba, e.sectorCount)) {
                            info.mbrHasOverlappingPartitions = true;
                            info.validationErrors.push_back(
                                "Hybrid MBR slot " + std::to_string(e.slot) +
                                " overlaps another legacy MBR partition");
                            break;
                        }
                    }
                    hybridMbrExtents.emplace_back(static_cast<uint64_t>(e.startLba),
                                                  static_cast<uint64_t>(e.sectorCount));
                }
            }
        }

        if (info.hasProtectiveMbr) {
            struct GptCandidate {
                bool                    signatureValid{false};
                uint32_t                revision{0};
                uint32_t                headerSize{0};
                uint32_t                headerCrc32Stored{0};
                uint32_t                headerCrc32Computed{0};
                bool                    headerCrc32Valid{false};
                uint64_t                currentLba{0};
                uint64_t                backupLba{0};
                uint64_t                firstUsableLba{0};
                uint64_t                lastUsableLba{0};
                std::array<uint8_t, 16> diskGuid{};
                uint64_t                partitionEntryLba{0};
                uint32_t                numEntries{0};
                uint32_t                entrySize{0};
                uint32_t                entriesCrc32Stored{0};
                uint32_t                entriesCrc32Computed{0};
                bool                    entryTableRead{false};
                bool                    entriesCrc32Valid{false};
                bool                    usableRangeValid{false};
                std::vector<uint8_t>    entryTable;
            };

            auto parseGptAtLba = [&](uint64_t headerLba, bool isBackup) -> GptCandidate {
                GptCandidate cand{};
                uint64_t hdrByteOff = 0;
                if (headerLba == 0 || headerLba >= totalSectors ||
                    !detail::SafeMul(headerLba, sectorSize, hdrByteOff)) {
                    return cand;
                }

                std::vector<uint8_t> hdr(sectorSize, 0);
                if (!ReadBytes(hdrByteOff, sectorSize, hdr.data()) ||
                    std::memcmp(hdr.data(), "EFI PART", 8) != 0) {
                    return cand;
                }

                cand.signatureValid = true;
                std::memcpy(&cand.revision, hdr.data() + 8, sizeof(cand.revision));
                std::memcpy(&cand.headerSize, hdr.data() + 12, sizeof(cand.headerSize));
                std::memcpy(&cand.headerCrc32Stored, hdr.data() + 16, sizeof(cand.headerCrc32Stored));
                std::memcpy(&cand.currentLba, hdr.data() + 24, sizeof(cand.currentLba));
                std::memcpy(&cand.backupLba, hdr.data() + 32, sizeof(cand.backupLba));
                std::memcpy(&cand.firstUsableLba, hdr.data() + 40, sizeof(cand.firstUsableLba));
                std::memcpy(&cand.lastUsableLba, hdr.data() + 48, sizeof(cand.lastUsableLba));
                std::memcpy(cand.diskGuid.data(), hdr.data() + 56, 16);
                std::memcpy(&cand.partitionEntryLba, hdr.data() + 72, sizeof(cand.partitionEntryLba));
                std::memcpy(&cand.numEntries, hdr.data() + 80, sizeof(cand.numEntries));
                std::memcpy(&cand.entrySize, hdr.data() + 84, sizeof(cand.entrySize));
                std::memcpy(&cand.entriesCrc32Stored, hdr.data() + 88, sizeof(cand.entriesCrc32Stored));

                if (cand.headerSize >= 92U && cand.headerSize <= sectorSize) {
                    std::vector<uint8_t> hdrCopy(hdr.begin(), hdr.begin() + cand.headerSize);
                    std::memset(hdrCopy.data() + 16, 0, 4); // Zero CRC32 field before computing
                    cand.headerCrc32Computed = ComputeCrc32(hdrCopy.data(), hdrCopy.size());
                    cand.headerCrc32Valid = (cand.headerCrc32Computed == cand.headerCrc32Stored);
                }

                cand.usableRangeValid = (cand.firstUsableLba == 0 && cand.lastUsableLba == 0) ||
                                        (cand.firstUsableLba >= 2ULL &&
                                         cand.firstUsableLba <= cand.lastUsableLba &&
                                         cand.lastUsableLba < totalSectors);

                if (cand.entrySize >= 128U && cand.entrySize <= 4096U &&
                    cand.numEntries > 0U && cand.numEntries <= 1024U &&
                    cand.partitionEntryLba >= 2ULL && cand.partitionEntryLba < totalSectors) {
                    uint64_t entryByteOff = 0;
                    const uint64_t tableSize64 = static_cast<uint64_t>(cand.numEntries) *
                                                 static_cast<uint64_t>(cand.entrySize);
                    const uint64_t maxEndOff = isBackup ? hdrByteOff : virtualSize;
                    if (detail::SafeMul(cand.partitionEntryLba, sectorSize, entryByteOff) &&
                        entryByteOff <= maxEndOff &&
                        tableSize64 <= (maxEndOff - entryByteOff)) {
                        cand.entryTable.assign(static_cast<size_t>(tableSize64), 0);
                        if (ReadBytes(entryByteOff, cand.entryTable.size(), cand.entryTable.data())) {
                            cand.entryTableRead = true;
                            cand.entriesCrc32Computed = ComputeCrc32(cand.entryTable.data(), cand.entryTable.size());
                            cand.entriesCrc32Valid = (cand.entriesCrc32Computed == cand.entriesCrc32Stored);
                        } else {
                            cand.entryTable.clear();
                        }
                    }
                }
                return cand;
            };

            auto populateActiveGpt = [&](const GptCandidate& active) {
                info.isGpt = true;
                info.gptHeaderValid = true;
                info.gptRevision = active.revision;
                info.gptHeaderSize = active.headerSize;
                info.gptHeaderCrc32Stored = active.headerCrc32Stored;
                info.gptHeaderCrc32Computed = active.headerCrc32Computed;
                info.gptHeaderCrc32Valid = active.headerCrc32Valid;
                info.gptCurrentLba = active.currentLba;
                info.gptBackupLba = active.backupLba;
                info.gptFirstUsableLba = active.firstUsableLba;
                info.gptLastUsableLba = active.lastUsableLba;
                info.gptDiskGuid = active.diskGuid;
                info.gptPartitionEntryLba = active.partitionEntryLba;
                info.gptNumEntries = active.numEntries;
                info.gptEntrySize = active.entrySize;
                info.gptEntriesCrc32Stored = active.entriesCrc32Stored;
                info.gptEntriesCrc32Computed = active.entriesCrc32Computed;
                info.gptEntriesCrc32Valid = active.entriesCrc32Valid;

                std::vector<std::pair<uint64_t, uint64_t>> acceptedExtents;
                uint32_t partIdx = 1;
                for (uint32_t p = 0; p < active.numEntries; ++p) {
                    const size_t entryByteOff = static_cast<size_t>(p) * static_cast<size_t>(active.entrySize);
                    const uint8_t* pEntry = active.entryTable.data() + entryByteOff;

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
                    if (lastLba < firstLba) {
                        info.gptHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "GPT entry " + std::to_string(p + 1U) + " has inverted LBA range (lastLba < firstLba)");
                        continue;
                    }

                    const uint64_t deltaLba = lastLba - firstLba;
                    if (deltaLba == std::numeric_limits<uint64_t>::max()) {
                        info.gptHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "GPT entry " + std::to_string(p + 1U) + " sectorCount overflows uint64");
                        continue;
                    }
                    const uint64_t sectorCount = deltaLba + 1ULL;
                    uint64_t startBytes = 0;
                    uint64_t lenBytes = 0;
                    uint64_t endBytes = 0;
                    if (!detail::SafeMul(firstLba, sectorSize, startBytes) ||
                        !detail::SafeMul(sectorCount, sectorSize, lenBytes) ||
                        !detail::SafeAdd(startBytes, lenBytes, endBytes)) {
                        info.gptHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "GPT entry " + std::to_string(p + 1U) + " byte bounds overflow uint64");
                        continue;
                    }

                    const bool outsideDisk = (firstLba == 0ULL || lastLba >= totalSectors || endBytes > virtualSize);
                    const bool outsideUsable = (active.firstUsableLba != 0ULL || active.lastUsableLba != 0ULL) &&
                                               (firstLba < active.firstUsableLba || lastLba > active.lastUsableLba);
                    if (outsideDisk || outsideUsable) {
                        info.gptHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "GPT partition " + std::to_string(partIdx) + " (LBA " + std::to_string(firstLba) +
                            ".." + std::to_string(lastLba) + ") exceeds usable/virtual disk bounds");
                        ++partIdx;
                        continue;
                    }

                    bool overlapsExisting = false;
                    for (const auto& prev : acceptedExtents) {
                        if (detail::RangesOverlapU64(prev.first, prev.second, firstLba, sectorCount)) {
                            overlapsExisting = true;
                            break;
                        }
                    }
                    if (overlapsExisting) {
                        info.gptHasOverlappingPartitions = true;
                        info.validationErrors.push_back(
                            "GPT partition " + std::to_string(partIdx) + " (LBA " + std::to_string(firstLba) +
                            ".." + std::to_string(lastLba) + ") overlaps an earlier GPT partition");
                        ++partIdx;
                        continue;
                    }

                    VirtualPartition vp{};
                    vp.index = partIdx++;
                    vp.startSector = firstLba;
                    vp.sectorCount = sectorCount;
                    vp.startOffsetBytes = startBytes;
                    vp.lengthBytes = lenBytes;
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
                    acceptedExtents.emplace_back(firstLba, sectorCount);
                    info.partitions.push_back(std::move(vp));
                }

                // Cross-check Hybrid MBR entries against active GPT partitions
                if (info.hasHybridMbr) {
                    for (const auto& hm : hybridMbrExtents) {
                        bool matchedGpt = false;
                        for (const auto& gp : info.partitions) {
                            if (gp.startSector == hm.first && gp.sectorCount == hm.second) {
                                matchedGpt = true;
                                break;
                            }
                        }
                        if (!matchedGpt) {
                            info.validationWarnings.push_back(
                                "Hybrid MBR entry (LBA " + std::to_string(hm.first) + ", " +
                                std::to_string(hm.second) + " sectors) does not match any GPT partition extent");
                        }
                    }
                }
            };

            // 1. Parse and validate Primary GPT Header at LBA 1
            const GptCandidate primary = parseGptAtLba(1ULL, false);
            info.gptPrimaryHeaderPresent = primary.signatureValid;
            info.gptPrimaryHeaderCrc32Valid = primary.headerCrc32Valid;
            info.gptPrimaryEntriesCrc32Valid = (primary.entryTableRead && primary.entriesCrc32Valid);

            const bool primaryValid = primary.signatureValid &&
                                      primary.headerCrc32Valid &&
                                      primary.currentLba == 1ULL &&
                                      primary.entryTableRead &&
                                      primary.entriesCrc32Valid &&
                                      primary.usableRangeValid;
            info.gptPrimaryHeaderValid = primaryValid;

            // 2. Determine Backup GPT LBA (UEFI spec mandates totalSectors - 1)
            const uint64_t canonicalBackupLba = (totalSectors >= 4ULL) ? (totalSectors - 1ULL) : 0ULL;
            if (primaryValid) {
                populateActiveGpt(primary);

                // Probe Backup GPT header & entry array for full dual-copy health telemetry
                const uint64_t backupProbeLba =
                    (primary.backupLba > 1ULL && primary.backupLba < totalSectors)
                        ? primary.backupLba
                        : canonicalBackupLba;
                if (backupProbeLba > 1ULL) {
                    const GptCandidate backup = parseGptAtLba(backupProbeLba, true);
                    info.gptBackupHeaderPresent = backup.signatureValid;
                    info.gptBackupHeaderCrc32Valid = backup.headerCrc32Valid;
                    info.gptBackupEntriesCrc32Valid = (backup.entryTableRead && backup.entriesCrc32Valid);
                }
            } else if (canonicalBackupLba > 1ULL) {
                // 3. Primary GPT (LBA 1) is corrupted -> Automatic Failover to Backup GPT at totalSectors - 1
                const GptCandidate backup = parseGptAtLba(canonicalBackupLba, true);
                info.gptBackupHeaderPresent = backup.signatureValid;
                info.gptBackupHeaderCrc32Valid = backup.headerCrc32Valid;
                info.gptBackupEntriesCrc32Valid = (backup.entryTableRead && backup.entriesCrc32Valid);

                const bool backupValid = backup.signatureValid &&
                                         backup.headerCrc32Valid &&
                                         backup.currentLba == canonicalBackupLba &&
                                         backup.entryTableRead &&
                                         backup.entriesCrc32Valid &&
                                         backup.usableRangeValid;
                if (backupValid) {
                    info.gptUsedBackupFallback = true;
                    populateActiveGpt(backup);
                } else {
                    // Both Primary and Backup GPT headers/arrays are invalid -> reject cleanly
                    info.isGpt = false;
                    info.gptHeaderValid = false;
                    info.gptHeaderSize = primary.headerSize;
                    info.gptHeaderCrc32Stored = primary.headerCrc32Stored;
                    info.gptHeaderCrc32Computed = primary.headerCrc32Computed;
                    info.gptHeaderCrc32Valid = false;
                    info.gptEntriesCrc32Stored = primary.entriesCrc32Stored;
                    info.gptEntriesCrc32Computed = primary.entriesCrc32Computed;
                    info.gptEntriesCrc32Valid = false;
                }
            }
        }

        // If not GPT (and not a Protective/Hybrid MBR), parse legacy MBR + Extended/EBR chain
        if (info.partitions.empty() && !info.isGpt && !info.hasProtectiveMbr) {
            std::vector<std::pair<uint64_t, uint64_t>> primaryExtents;
            uint32_t partIdx = 1U;
            bool foundExtended = false;
            uint64_t extBaseLba = 0;
            uint64_t extSectorCount = 0;
            uint64_t extEndLba = 0;

            for (const auto& e : mbrEntries) {
                if (e.sysId == 0U || e.sysId == 0xEEU) continue;

                if (e.sectorCount == 0U) {
                    info.mbrHasOutOfBoundsPartitions = true;
                    info.validationErrors.push_back(
                        "MBR slot " + std::to_string(e.slot) + " has non-zero type with zero sectorCount");
                    continue;
                }
                if (e.startLba == 0U) {
                    info.mbrHasOutOfBoundsPartitions = true;
                    info.validationErrors.push_back(
                        "MBR slot " + std::to_string(e.slot) + " starts at LBA 0 (overlaps MBR)");
                    continue;
                }

                const uint64_t startLba64 = static_cast<uint64_t>(e.startLba);
                const uint64_t secCount64 = static_cast<uint64_t>(e.sectorCount);
                if (startLba64 >= totalSectors || secCount64 > totalSectors - startLba64) {
                    info.mbrHasOutOfBoundsPartitions = true;
                    info.validationErrors.push_back(
                        "MBR slot " + std::to_string(e.slot) + " (LBA " + std::to_string(startLba64) +
                        ", " + std::to_string(secCount64) + " sectors) exceeds virtual disk capacity");
                    continue;
                }

                bool overlaps = false;
                for (const auto& prev : primaryExtents) {
                    if (detail::RangesOverlapU64(prev.first, prev.second, startLba64, secCount64)) {
                        overlaps = true;
                        break;
                    }
                }
                if (overlaps) {
                    info.mbrHasOverlappingPartitions = true;
                    info.validationErrors.push_back(
                        "MBR slot " + std::to_string(e.slot) + " overlaps an earlier primary/extended partition");
                    continue;
                }

                uint64_t startBytes = 0;
                uint64_t lenBytes = 0;
                uint64_t endBytes = 0;
                if (!detail::SafeMul(startLba64, sectorSize, startBytes) ||
                    !detail::SafeMul(secCount64, sectorSize, lenBytes) ||
                    !detail::SafeAdd(startBytes, lenBytes, endBytes) ||
                    endBytes > virtualSize) {
                    info.mbrHasOutOfBoundsPartitions = true;
                    info.validationErrors.push_back(
                        "MBR slot " + std::to_string(e.slot) + " byte extent overflow");
                    continue;
                }

                primaryExtents.emplace_back(startLba64, secCount64);

                if (detail::IsExtendedMbrType(e.sysId)) {
                    if (foundExtended) {
                        info.mbrHasOverlappingPartitions = true;
                        info.validationErrors.push_back(
                            "Multiple MBR Extended Partitions found (slot " + std::to_string(e.slot) + " ignored)");
                        continue;
                    }
                    foundExtended = true;
                    extBaseLba = startLba64;
                    extSectorCount = secCount64;
                    extEndLba = startLba64 + secCount64;
                    info.hasExtendedPartition = true;
                    info.extendedStartLba = extBaseLba;
                    info.extendedSectorCount = extSectorCount;
                    continue;
                }

                VirtualPartition vp{};
                vp.index = partIdx++;
                vp.startSector = startLba64;
                vp.sectorCount = secCount64;
                vp.startOffsetBytes = startBytes;
                vp.lengthBytes = lenBytes;
                vp.mbrType = e.sysId;
                vp.isGpt = false;
                vp.isLogical = false;

                ProbePartitionFilesystem(vp);
                info.partitions.push_back(std::move(vp));
            }

            // Walk Extended Boot Record (EBR) chain with strict cycle/self-loop & depth cap guards
            if (foundExtended) {
                std::set<uint64_t> visitedEbrLbas;
                std::vector<std::pair<uint64_t, uint64_t>> logicalExtents;
                uint64_t currentEbrLba = extBaseLba;
                uint32_t logicalIdx = 5U;
                std::vector<uint8_t> ebrSector(sectorSize, 0);

                while (true) {
                    if (info.ebrChainDepth >= MAX_EBR_CHAIN_DEPTH) {
                        info.ebrChainTruncated = true;
                        info.validationErrors.push_back(
                            "EBR chain exceeded maximum depth cap (" + std::to_string(MAX_EBR_CHAIN_DEPTH) + ")");
                        break;
                    }
                    if (visitedEbrLbas.find(currentEbrLba) != visitedEbrLbas.end()) {
                        info.ebrCycleDetected = true;
                        info.validationErrors.push_back(
                            "EBR chain cycle detected revisiting LBA " + std::to_string(currentEbrLba));
                        break;
                    }
                    if (currentEbrLba < extBaseLba || currentEbrLba >= extEndLba || currentEbrLba >= totalSectors) {
                        info.mbrHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "EBR sector LBA " + std::to_string(currentEbrLba) + " lies outside Extended Partition container");
                        break;
                    }

                    uint64_t ebrByteOff = 0;
                    if (!detail::SafeMul(currentEbrLba, sectorSize, ebrByteOff) ||
                        !ReadBytes(ebrByteOff, ebrSector.size(), ebrSector.data())) {
                        info.mbrHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "Failed to read EBR sector at LBA " + std::to_string(currentEbrLba));
                        break;
                    }

                    visitedEbrLbas.insert(currentEbrLba);
                    ++info.ebrChainDepth;

                    if (ebrSector[510] != 0x55U || ebrSector[511] != 0xAAU) {
                        info.ebrInvalidSignature = true;
                        info.validationErrors.push_back(
                            "Invalid EBR boot signature (0x55AA expected) at LBA " + std::to_string(currentEbrLba));
                        break;
                    }

                    // Warn if non-standard EBR slots 2 or 3 contain non-zero bytes
                    bool extraEbrSlotsNonZero = false;
                    for (size_t b = 478; b < 510; ++b) {
                        if (ebrSector[b] != 0U) {
                            extraEbrSlotsNonZero = true;
                            break;
                        }
                    }
                    if (extraEbrSlotsNonZero) {
                        info.validationWarnings.push_back(
                            "Non-zero reserved EBR slots 2/3 at LBA " + std::to_string(currentEbrLba));
                    }

                    // EBR Slot 0: Logical partition (relative to currentEbrLba)
                    const uint8_t logSysId = ebrSector[446 + 4];
                    uint32_t logRelStart = 0;
                    uint32_t logSecCount = 0;
                    std::memcpy(&logRelStart, ebrSector.data() + 446 + 8, sizeof(logRelStart));
                    std::memcpy(&logSecCount, ebrSector.data() + 446 + 12, sizeof(logSecCount));

                    if (logSysId != 0U) {
                        if (!detail::ValidateMbrChsTuple(ebrSector.data() + 446 + 1) ||
                            !detail::ValidateMbrChsTuple(ebrSector.data() + 446 + 5)) {
                            info.mbrHasInvalidChs = true;
                            info.validationErrors.push_back(
                                "EBR slot 0 at LBA " + std::to_string(currentEbrLba) + " contains malformed CHS geometry");
                        }

                        uint64_t logStartLba = 0;
                        uint64_t logEndLba = 0;
                        uint64_t logStartBytes = 0;
                        uint64_t logLenBytes = 0;
                        uint64_t logEndBytes = 0;
                        if (logSysId == 0xEEU || detail::IsExtendedMbrType(logSysId)) {
                            info.mbrHasOutOfBoundsPartitions = true;
                            info.validationErrors.push_back(
                                "EBR slot 0 at LBA " + std::to_string(currentEbrLba) +
                                " has illegal extended/protective partition type");
                        } else if (logRelStart == 0U || logSecCount == 0U ||
                                   !detail::SafeAdd(currentEbrLba, static_cast<uint64_t>(logRelStart), logStartLba) ||
                                   !detail::SafeAdd(logStartLba, static_cast<uint64_t>(logSecCount), logEndLba) ||
                                   logStartLba <= currentEbrLba ||
                                   logEndLba > extEndLba ||
                                   logEndLba > totalSectors ||
                                   !detail::SafeMul(logStartLba, sectorSize, logStartBytes) ||
                                   !detail::SafeMul(static_cast<uint64_t>(logSecCount), sectorSize, logLenBytes) ||
                                   !detail::SafeAdd(logStartBytes, logLenBytes, logEndBytes) ||
                                   logEndBytes > virtualSize) {
                            info.mbrHasOutOfBoundsPartitions = true;
                            info.validationErrors.push_back(
                                "EBR logical partition at EBR LBA " + std::to_string(currentEbrLba) +
                                " exceeds Extended Partition container or overlaps EBR sector");
                        } else {
                            bool overlaps = false;
                            for (const auto& prev : logicalExtents) {
                                if (detail::RangesOverlapU64(prev.first, prev.second, logStartLba, logSecCount)) {
                                    overlaps = true;
                                    break;
                                }
                            }
                            if (!overlaps) {
                                for (const uint64_t visEbr : visitedEbrLbas) {
                                    if (visEbr >= logStartLba && visEbr < logEndLba) {
                                        overlaps = true;
                                        break;
                                    }
                                }
                            }
                            if (overlaps) {
                                info.mbrHasOverlappingPartitions = true;
                                info.validationErrors.push_back(
                                    "EBR logical partition at LBA " + std::to_string(logStartLba) +
                                    " overlaps another logical partition or EBR sector");
                            } else {
                                VirtualPartition vp{};
                                vp.index = logicalIdx++;
                                vp.startSector = logStartLba;
                                vp.sectorCount = logSecCount;
                                vp.startOffsetBytes = logStartBytes;
                                vp.lengthBytes = logLenBytes;
                                vp.mbrType = logSysId;
                                vp.isGpt = false;
                                vp.isLogical = true;
                                vp.ebrLba = currentEbrLba;

                                ProbePartitionFilesystem(vp);
                                logicalExtents.emplace_back(logStartLba, static_cast<uint64_t>(logSecCount));
                                info.partitions.push_back(std::move(vp));
                            }
                        }
                    }

                    // EBR Slot 1: Next EBR Link (relative to extBaseLba per DOS/MBR EBR spec)
                    const uint8_t nextSysId = ebrSector[462 + 4];
                    uint32_t nextRelStart = 0;
                    uint32_t nextSecCount = 0;
                    std::memcpy(&nextRelStart, ebrSector.data() + 462 + 8, sizeof(nextRelStart));
                    std::memcpy(&nextSecCount, ebrSector.data() + 462 + 12, sizeof(nextSecCount));

                    if (nextSysId == 0U && nextRelStart == 0U && nextSecCount == 0U) {
                        break; // Clean end of EBR chain
                    }

                    if (!detail::ValidateMbrChsTuple(ebrSector.data() + 462 + 1) ||
                        !detail::ValidateMbrChsTuple(ebrSector.data() + 462 + 5)) {
                        info.mbrHasInvalidChs = true;
                        info.validationErrors.push_back(
                            "EBR link slot 1 at LBA " + std::to_string(currentEbrLba) + " contains malformed CHS geometry");
                    }

                    if (!detail::IsExtendedMbrType(nextSysId)) {
                        info.mbrHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "EBR link slot 1 at LBA " + std::to_string(currentEbrLba) +
                            " has non-extended partition type");
                        break;
                    }

                    if (nextRelStart == 0U) {
                        info.ebrCycleDetected = true;
                        info.validationErrors.push_back(
                            "EBR self-loop/cycle detected: link relStart == 0 points back to extended base LBA " +
                            std::to_string(extBaseLba));
                        break;
                    }

                    uint64_t nextEbrLba = 0;
                    if (!detail::SafeAdd(extBaseLba, static_cast<uint64_t>(nextRelStart), nextEbrLba)) {
                        info.mbrHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back("EBR next link LBA addition overflow");
                        break;
                    }

                    if (nextEbrLba == currentEbrLba || visitedEbrLbas.find(nextEbrLba) != visitedEbrLbas.end()) {
                        info.ebrCycleDetected = true;
                        info.validationErrors.push_back(
                            "EBR cycle/self-loop detected: LBA " + std::to_string(currentEbrLba) +
                            " links to visited LBA " + std::to_string(nextEbrLba));
                        break;
                    }

                    if (nextEbrLba < extBaseLba || nextEbrLba >= extEndLba || nextEbrLba >= totalSectors) {
                        info.mbrHasOutOfBoundsPartitions = true;
                        info.validationErrors.push_back(
                            "EBR next link LBA " + std::to_string(nextEbrLba) +
                            " lies outside Extended Partition container");
                        break;
                    }

                    if (nextSecCount > 0U) {
                        uint64_t nextSpanEnd = 0;
                        if (!detail::SafeAdd(nextEbrLba, static_cast<uint64_t>(nextSecCount), nextSpanEnd) ||
                            nextSpanEnd > extEndLba || nextSpanEnd > totalSectors) {
                            info.mbrHasOutOfBoundsPartitions = true;
                            info.validationErrors.push_back(
                                "EBR next link span at LBA " + std::to_string(nextEbrLba) +
                                " exceeds Extended Partition container");
                            break;
                        }
                    }

                    bool nextInsideLogical = false;
                    for (const auto& le : logicalExtents) {
                        if (nextEbrLba >= le.first && nextEbrLba < le.first + le.second) {
                            nextInsideLogical = true;
                            break;
                        }
                    }
                    if (nextInsideLogical) {
                        info.mbrHasOverlappingPartitions = true;
                        info.validationErrors.push_back(
                            "EBR next link LBA " + std::to_string(nextEbrLba) +
                            " overlaps an existing logical partition");
                        break;
                    }

                    currentEbrLba = nextEbrLba;
                }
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

        // 3. Partition table & GPT CRC32 verification (including Primary -> Backup failover, Hybrid & EBR validation)
        outReport.partitionTable = InspectPartitionTable();
        outReport.partitionTableChecked = true;
        const auto& pt = outReport.partitionTable;

        for (const auto& w : pt.validationWarnings) {
            outReport.warnings.push_back(w);
        }
        for (const auto& e : pt.validationErrors) {
            outReport.errors.push_back(e);
        }
        if (pt.mbrHasOutOfBoundsPartitions || pt.mbrHasOverlappingPartitions || pt.mbrHasInvalidChs ||
            pt.ebrCycleDetected || pt.ebrChainTruncated || pt.ebrInvalidSignature ||
            pt.gptHasOutOfBoundsPartitions || pt.gptHasOverlappingPartitions) {
            outReport.partitionBoundsValid = false;
        }

        if (pt.hasProtectiveMbr && !pt.gptHeaderValid) {
            outReport.gptCrcValid = false;
            outReport.errors.push_back(
                pt.hasHybridMbr
                    ? "Hybrid GPT/MBR detected (0xEE + legacy MBR entries), but both Primary (LBA 1) and Backup GPT headers are missing or corrupted"
                    : "Protective MBR (0xEE) present, but both Primary (LBA 1) and Backup GPT headers are missing or corrupted");
        } else if (pt.gptHeaderValid) {
            if (pt.gptUsedBackupFallback) {
                outReport.gptCrcValid = false;
                outReport.errors.push_back(
                    "Primary GPT (LBA 1) is corrupted; partition table recovered via Backup GPT failover at LBA " +
                    std::to_string(pt.gptCurrentLba));
                outReport.warnings.push_back(
                    "Backup GPT header & partition entry array CRC32 verified cleanly; repair Primary GPT at LBA 1");
            } else if (pt.gptHeaderSize < 92 || pt.gptHeaderSize > sectorSize) {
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
                if (pt.gptBackupHeaderPresent && (!pt.gptBackupHeaderCrc32Valid || !pt.gptBackupEntriesCrc32Valid)) {
                    outReport.warnings.push_back("Backup GPT header or entry array CRC32 mismatch");
                }
            }
        }

        // 4. Verify every partition's bounds, boundary sector readability, and filesystem superblock checksums
        std::vector<uint8_t> partProbe(sectorSize, 0);
        for (const auto& p : pt.partitions) {
            if (p.lengthBytes < sectorSize ||
                p.startOffsetBytes > virtualSize ||
                p.lengthBytes > virtualSize - p.startOffsetBytes) {
                outReport.partitionBoundsValid = false;
                outReport.errors.push_back("Partition " + std::to_string(p.index) + " exceeds virtual disk capacity");
                continue;
            }
            const bool okPartFirst = ReadBytes(p.startOffsetBytes, sectorSize, partProbe.data());
            const uint64_t partLastOff = p.startOffsetBytes + (p.lengthBytes - sectorSize);
            const bool okPartLast = ReadBytes(partLastOff, sectorSize, partProbe.data());
            if (!okPartFirst || !okPartLast) {
                outReport.partitionBoundsValid = false;
                outReport.errors.push_back("Partition " + std::to_string(p.index) + " boundary sector read failed");
            }
            if (p.fsSuperblockCorrupt) {
                outReport.errors.push_back(
                    "Partition " + std::to_string(p.index) + " (" + FsFormatToString(p.detectedFs) +
                    ") has a corrupted superblock checksum");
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
        // Read up to first 256 KiB of partition to detect filesystem format, label & superblock checksum
        constexpr size_t PROBE_SIZE = 262144;
        const size_t toRead = static_cast<size_t>(std::min<uint64_t>(PROBE_SIZE, part.lengthBytes));
        if (toRead < 512) return;

        std::vector<uint8_t> probeBuf(toRead, 0);
        if (ReadBytes(part.startOffsetBytes, toRead, probeBuf.data())) {
            FsProbeResult probe = DiskFormatDetector::ProbeBuffer(
                std::span<const uint8_t>(probeBuf.data(), toRead)
            );
            part.detectedFs = probe.format;
            part.fsLabel = std::move(probe.label);
            part.fsVersionDetail = std::move(probe.versionDetail);
            part.fsChecksumChecked = probe.superblockChecksumPresent;
            part.fsChecksumValid = probe.superblockChecksumValid;
            part.fsSuperblockCorrupt = probe.corruptSuperblock;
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
                                         uint64_t declaredSizeBytes = 0,
                                         bool readWrite = false) {
        auto disk = std::unique_ptr<RawDisk>(new RawDisk(path, format, baseOffsetBytes, declaredSizeBytes, readWrite));
        if (!disk->Initialize(outError)) {
            return nullptr;
        }
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return 512; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }
    bool IsReadWrite() const noexcept override { return m_ReadWrite; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            if (m_ReadWrite) {
                m_File.flush();
            }
            m_File.close();
        }
    }

    bool Flush() override {
        if (!m_File.is_open()) return false;
        if (!m_ReadWrite) return true;
        m_File.flush();
        return static_cast<bool>(m_File);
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

        uint64_t fileOffset = 0;
        uint64_t endOffset = 0;
        if (!detail::SafeAdd(m_BaseOffset, byteOffset, fileOffset) ||
            !detail::SafeAdd(fileOffset, remaining, endOffset) ||
            !detail::FitsStreamOff(endOffset) ||
            !detail::FitsStreamSize(remaining)) {
            return false;
        }

        m_File.clear();
        m_File.seekg(static_cast<std::streamoff>(fileOffset), std::ios::beg);
        if (!m_File) return false;
        m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(remaining));
        const std::streamsize got = m_File.gcount();
        if (got < static_cast<std::streamsize>(remaining)) {
            const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
            std::memset(dst + valid, 0, remaining - valid);
            m_File.clear();
        }
        return true;
    }

    bool WriteBytes(uint64_t byteOffset, size_t length, const void* inBuffer) override {
        if (!m_File.is_open() || !m_ReadWrite || inBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;
        if (length > (m_VirtualSize - byteOffset)) return false;

        uint64_t fileOffset = 0;
        uint64_t endOffset = 0;
        if (!detail::SafeAdd(m_BaseOffset, byteOffset, fileOffset) ||
            !detail::SafeAdd(fileOffset, length, endOffset) ||
            !detail::FitsStreamOff(endOffset) ||
            !detail::FitsStreamSize(length)) {
            return false;
        }

        if (!detail::WriteExactAt(m_File, fileOffset, inBuffer, length)) {
            return false;
        }
        m_File.flush();
        return static_cast<bool>(m_File);
    }

private:
    RawDisk(std::filesystem::path path, VirtualDiskFormat format, uint64_t baseOffset,
            uint64_t declaredSize, bool readWrite)
        : m_Path(std::move(path)), m_Format(format), m_BaseOffset(baseOffset),
          m_DeclaredSize(declaredSize), m_ReadWrite(readWrite) {}

    bool Initialize(std::string* outError) {
        const std::ios::openmode mode = m_ReadWrite
            ? (std::ios::binary | std::ios::in | std::ios::out)
            : (std::ios::binary | std::ios::in);
        m_File.open(m_Path, mode);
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
        uint64_t endOffset = 0;
        if (m_VirtualSize == 0 ||
            !detail::SafeAdd(m_BaseOffset, m_VirtualSize, endOffset) ||
            !detail::FitsStreamOff(endOffset)) {
            if (outError) *outError = "Raw disk extent offset/size overflow";
            return false;
        }
        if (m_DeclaredSize > 0 && m_DeclaredSize > backedBytes) {
            if (outError) *outError = "Flat disk extent declared size exceeds backing file";
            return false;
        }
        return true;
    }

    std::filesystem::path m_Path;
    std::fstream          m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::RawImage};
    uint64_t              m_BaseOffset{0};
    uint64_t              m_DeclaredSize{0};
    uint64_t              m_VirtualSize{0};
    bool                  m_ReadWrite{false};
};

// ============================================================================
// VHD Implementation (Fixed & Dynamic)
// ============================================================================
class VhdDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<VhdDisk> Open(const std::filesystem::path& path,
                                         std::string* outError = nullptr,
                                         bool readWrite = false) {
        auto disk = std::unique_ptr<VhdDisk>(new VhdDisk(path, readWrite));
        if (!disk->Initialize(outError)) {
            return nullptr;
        }
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return 512; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }
    bool IsReadWrite() const noexcept override { return m_ReadWrite; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            if (m_ReadWrite) {
                m_File.flush();
            }
            m_File.close();
        }
    }

    bool Flush() override {
        if (!m_File.is_open()) return false;
        if (!m_ReadWrite) return true;
        m_File.flush();
        return static_cast<bool>(m_File);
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
            uint64_t endOff = 0;
            if (!detail::SafeAdd(currentOffset, remaining, endOff) ||
                !detail::FitsStreamOff(endOff) ||
                !detail::FitsStreamSize(remaining)) {
                return false;
            }
            m_File.clear();
            m_File.seekg(static_cast<std::streamoff>(currentOffset), std::ios::beg);
            if (!m_File) return false;
            m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(remaining));
            const std::streamsize got = m_File.gcount();
            if (got < static_cast<std::streamsize>(remaining)) {
                const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                std::memset(dst + valid, 0, remaining - valid);
                m_File.clear();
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
                if (blockBaseOffset < 512ULL ||
                    blockBaseOffset > m_BackingFileSize ||
                    (bitmapBytesTotal + m_BlockSize) > (m_BackingFileSize - blockBaseOffset)) {
                    return false;
                }

                // Load per-block sector bitmap (MSB-first bit per 512-byte sector per Microsoft VHD spec)
                if (m_CachedBitmapBlockIdx != blockIdx) {
                    m_CachedBitmap.assign(static_cast<size_t>(bitmapBytesTotal), 0);
                    m_File.clear();
                    m_File.seekg(static_cast<std::streamoff>(blockBaseOffset), std::ios::beg);
                    if (!m_File) return false;
                    m_File.read(reinterpret_cast<char*>(m_CachedBitmap.data()), static_cast<std::streamsize>(bitmapBytesTotal));
                    if (m_File.gcount() != static_cast<std::streamsize>(bitmapBytesTotal)) {
                        m_CachedBitmapBlockIdx = std::numeric_limits<uint64_t>::max();
                        m_File.clear();
                        return false;
                    }
                    m_CachedBitmapBlockIdx = blockIdx;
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
                    uint32_t nextSec = sectorInBlock + 1U;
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
                        uint64_t dataEnd = 0;
                        if (!detail::SafeAdd(dataFileOffset, runBytes, dataEnd) ||
                            dataEnd > m_BackingFileSize ||
                            !detail::FitsStreamOff(dataEnd)) {
                            return false;
                        }
                        m_File.clear();
                        m_File.seekg(static_cast<std::streamoff>(dataFileOffset), std::ios::beg);
                        if (!m_File) return false;
                        m_File.read(reinterpret_cast<char*>(dst + blockDone), static_cast<std::streamsize>(runBytes));
                        const std::streamsize got = m_File.gcount();
                        if (got < static_cast<std::streamsize>(runBytes)) {
                            const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                            std::memset(dst + blockDone + valid, 0, runBytes - valid);
                            m_File.clear();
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

    bool WriteBytes(uint64_t byteOffset, size_t length, const void* inBuffer) override {
        if (!m_File.is_open() || !m_ReadWrite || inBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;
        if (length > (m_VirtualSize - byteOffset)) return false;

        const uint8_t* src = static_cast<const uint8_t*>(inBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;

        if (m_Format == VirtualDiskFormat::VhdFixed) {
            if (!detail::WriteExactAt(m_File, currentOffset, src, remaining)) {
                return false;
            }
            m_File.flush();
            return static_cast<bool>(m_File);
        }

        const uint64_t bitmapBytesTotal = static_cast<uint64_t>(m_BitmapSizeSectors) * 512ULL;
        const uint64_t blockTotalBytes = bitmapBytesTotal + static_cast<uint64_t>(m_BlockSize);

        while (remaining > 0) {
            const uint64_t blockIdx = currentOffset / m_BlockSize;
            const uint32_t inBlockOffset = static_cast<uint32_t>(currentOffset % m_BlockSize);
            const size_t blockChunk = std::min<size_t>(remaining, static_cast<size_t>(m_BlockSize - inBlockOffset));

            if (blockIdx >= m_Bat.size()) {
                return false;
            }

            // Grow Dynamic VHD on demand when writing into an unallocated/sparse block
            if (m_Bat[static_cast<size_t>(blockIdx)] == 0xFFFFFFFFU) {
                const uint64_t batEnd = m_BatOffset + static_cast<uint64_t>(m_Bat.size()) * sizeof(uint32_t);
                const uint64_t dynEnd = m_DynOffset + sizeof(VhdDynamicHeader);
                const uint64_t minBlockStart = std::max<uint64_t>({1536ULL, batEnd, dynEnd});
                const uint64_t rawBase = (m_HasTrailingFooter && m_BackingFileSize >= 512ULL)
                    ? (m_BackingFileSize - 512ULL)
                    : m_BackingFileSize;
                uint64_t newBlockOffset = 0;
                uint64_t newFooterOffset = 0;
                uint64_t newFileEnd = 0;
                if (!detail::AlignUp(std::max(rawBase, minBlockStart), 512ULL, newBlockOffset) ||
                    newBlockOffset < 1536ULL ||
                    (newBlockOffset / 512ULL) > 0xFFFFFFFEULL ||
                    !detail::SafeAdd(newBlockOffset, blockTotalBytes, newFooterOffset) ||
                    !detail::SafeAdd(newFooterOffset, 512ULL, newFileEnd) ||
                    !detail::FitsStreamOff(newFileEnd)) {
                    return false;
                }

                // Zero-initialize bitmap + block payload and preserve trailing VHD footer at new EOF
                if (!detail::WriteZeroRegion(m_File, newBlockOffset, blockTotalBytes)) {
                    return false;
                }
                if (!detail::WriteExactAt(m_File, newFooterOffset, &m_FooterCopy, sizeof(m_FooterCopy))) {
                    return false;
                }

                const uint32_t newBatSec = static_cast<uint32_t>(newBlockOffset / 512ULL);
                const uint32_t beBatSec = SwapBe32(newBatSec);
                if (!detail::WriteExactAt(m_File, m_BatOffset + blockIdx * 4ULL, &beBatSec, sizeof(beBatSec))) {
                    return false;
                }

                m_Bat[static_cast<size_t>(blockIdx)] = newBatSec;
                m_BackingFileSize = newFileEnd;
                m_HasTrailingFooter = true;
                m_CachedBitmap.assign(static_cast<size_t>(bitmapBytesTotal), 0);
                m_CachedBitmapBlockIdx = blockIdx;
            }

            const uint64_t blockBaseOffset = static_cast<uint64_t>(m_Bat[static_cast<size_t>(blockIdx)]) * 512ULL;
            if (blockBaseOffset < 512ULL ||
                blockBaseOffset > m_BackingFileSize ||
                blockTotalBytes > (m_BackingFileSize - blockBaseOffset)) {
                return false;
            }

            if (m_CachedBitmapBlockIdx != blockIdx) {
                m_File.flush();
                m_CachedBitmap.assign(static_cast<size_t>(bitmapBytesTotal), 0);
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(blockBaseOffset), std::ios::beg);
                if (!m_File) return false;
                m_File.read(reinterpret_cast<char*>(m_CachedBitmap.data()), static_cast<std::streamsize>(bitmapBytesTotal));
                if (m_File.gcount() != static_cast<std::streamsize>(bitmapBytesTotal)) {
                    m_CachedBitmapBlockIdx = std::numeric_limits<uint64_t>::max();
                    m_File.clear();
                    return false;
                }
                m_CachedBitmapBlockIdx = blockIdx;
            }

            auto isSectorAllocated = [&](uint32_t sec) -> bool {
                const size_t byteIdx = sec / 8U;
                const uint8_t bitMask = static_cast<uint8_t>(0x80U >> (sec % 8U));
                return byteIdx < m_CachedBitmap.size() && (m_CachedBitmap[byteIdx] & bitMask) != 0;
            };
            auto markSectorAllocated = [&](uint32_t sec) {
                const size_t byteIdx = sec / 8U;
                const uint8_t bitMask = static_cast<uint8_t>(0x80U >> (sec % 8U));
                if (byteIdx < m_CachedBitmap.size()) {
                    m_CachedBitmap[byteIdx] = static_cast<uint8_t>(m_CachedBitmap[byteIdx] | bitMask);
                }
            };

            // For any unaligned or partial start/end sector whose bitmap bit was 0, zero its full
            // 512-byte sector before writing the partial slice so untouched bytes never expose stale media.
            const uint32_t firstSec = inBlockOffset / 512U;
            const uint32_t lastSec = (inBlockOffset + static_cast<uint32_t>(blockChunk) - 1U) / 512U;
            const bool firstSecPartial = ((inBlockOffset % 512U) != 0U) || (blockChunk < 512U);
            if (firstSecPartial && !isSectorAllocated(firstSec)) {
                if (!detail::WriteZeroRegion(m_File, blockBaseOffset + bitmapBytesTotal + static_cast<uint64_t>(firstSec) * 512ULL, 512ULL)) {
                    return false;
                }
            }
            if (((inBlockOffset + static_cast<uint32_t>(blockChunk)) % 512U) != 0U &&
                lastSec != firstSec && !isSectorAllocated(lastSec)) {
                if (!detail::WriteZeroRegion(m_File, blockBaseOffset + bitmapBytesTotal + static_cast<uint64_t>(lastSec) * 512ULL, 512ULL)) {
                    return false;
                }
            }

            if (!detail::WriteExactAt(m_File, blockBaseOffset + bitmapBytesTotal + inBlockOffset, src, blockChunk)) {
                return false;
            }

            bool bitmapDirty = false;
            for (uint32_t s = firstSec; s <= lastSec; ++s) {
                if (!isSectorAllocated(s)) {
                    markSectorAllocated(s);
                    bitmapDirty = true;
                }
            }
            if (bitmapDirty) {
                if (!detail::WriteExactAt(m_File, blockBaseOffset, m_CachedBitmap.data(), m_CachedBitmap.size())) {
                    return false;
                }
            }

            src += blockChunk;
            currentOffset += blockChunk;
            remaining -= blockChunk;
        }

        m_File.flush();
        return static_cast<bool>(m_File);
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
    VhdDisk(std::filesystem::path path, bool readWrite)
        : m_Path(std::move(path)), m_ReadWrite(readWrite) {}

    bool Initialize(std::string* outError) {
        const std::ios::openmode mode = m_ReadWrite
            ? (std::ios::binary | std::ios::in | std::ios::out)
            : (std::ios::binary | std::ios::in);
        m_File.open(m_Path, mode);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < 512) {
            if (outError) *outError = "File too small to be a valid VHD (< 512 bytes)";
            return false;
        }
        m_BackingFileSize = fileSize;

        // 1. Try reading footer from end of file
        VhdFooter footer{};
        m_File.clear();
        m_File.seekg(static_cast<std::streamoff>(fileSize - 512), std::ios::beg);
        m_File.read(reinterpret_cast<char*>(&footer), 512);

        if (m_File.gcount() == 512 && std::memcmp(footer.cookie, VHD_COOKIE_FOOTER, 8) == 0) {
            m_HasTrailingFooter = true;
        } else {
            // Also check offset 0 (dynamic VHD duplicate header)
            m_File.clear();
            m_File.seekg(0, std::ios::beg);
            m_File.read(reinterpret_cast<char*>(&footer), 512);
            if (m_File.gcount() != 512 || std::memcmp(footer.cookie, VHD_COOKIE_FOOTER, 8) != 0) {
                if (outError) *outError = "Invalid VHD cookie signature ('conectix' expected)";
                return false;
            }
            m_HasTrailingFooter = false;
        }
        m_FooterCopy = footer;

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
        if (m_VirtualSize == 0 || !detail::FitsStreamOff(m_VirtualSize)) {
            if (outError) *outError = "Invalid VHD virtual size (zero or exceeds 63-bit offset range)";
            return false;
        }

        if (diskType == static_cast<uint32_t>(VhdDiskType::Fixed)) {
            if (!m_HasTrailingFooter) {
                if (outError) *outError = "Fixed VHD requires a valid trailing footer at end of file";
                return false;
            }
            if (m_VirtualSize > fileSize - 512ULL) {
                if (outError) *outError = "Fixed VHD virtual size exceeds backing file payload";
                return false;
            }
            m_Format = VirtualDiskFormat::VhdFixed;
            return true;
        }

        if (diskType == static_cast<uint32_t>(VhdDiskType::Dynamic)) {
            m_Format = VirtualDiskFormat::VhdDynamic;
            const uint64_t dynOffset = SwapBe64(footer.dataOffset);
            if (fileSize < 1536ULL || dynOffset < 512ULL ||
                dynOffset == 0xFFFFFFFFFFFFFFFFULL || dynOffset > fileSize - 1024ULL ||
                (m_HasTrailingFooter && detail::RangesOverlapU64(dynOffset, sizeof(VhdDynamicHeader), fileSize - 512ULL, 512ULL))) {
                if (outError) *outError = "Invalid dynamic VHD header offset";
                return false;
            }
            m_DynOffset = dynOffset;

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
            const uint64_t bitmapBytesTotal = static_cast<uint64_t>(m_BitmapSizeSectors) * 512ULL;
            uint64_t blockTotalBytes = 0;
            if (!detail::SafeAdd(bitmapBytesTotal, m_BlockSize, blockTotalBytes)) {
                if (outError) *outError = "Dynamic VHD block stride overflow";
                return false;
            }

            const uint64_t batOffset = SwapBe64(dyn.tableOffset);
            const uint32_t maxEntries = SwapBe32(dyn.maxTableEntries);
            constexpr uint32_t MAX_VHD_BAT_ENTRIES = 1048576U; // 4 MiB max BAT
            const uint64_t batBytes = static_cast<uint64_t>(maxEntries) * sizeof(uint32_t);
            uint64_t maxCoveredBytes = 0;
            if (maxEntries == 0 || maxEntries > MAX_VHD_BAT_ENTRIES ||
                batOffset < 512ULL || batOffset > fileSize || batBytes > fileSize - batOffset ||
                detail::RangesOverlapU64(batOffset, batBytes, dynOffset, sizeof(VhdDynamicHeader)) ||
                (m_HasTrailingFooter && detail::RangesOverlapU64(batOffset, batBytes, fileSize - 512ULL, 512ULL)) ||
                !detail::SafeMul(maxEntries, m_BlockSize, maxCoveredBytes) ||
                m_VirtualSize > maxCoveredBytes) {
                if (outError) *outError = "Corrupted VHD BAT table configuration";
                return false;
            }
            m_BatOffset = batOffset;

            m_Bat.resize(maxEntries);
            m_File.clear();
            m_File.seekg(static_cast<std::streamoff>(batOffset), std::ios::beg);
            m_File.read(reinterpret_cast<char*>(m_Bat.data()), static_cast<std::streamsize>(batBytes));
            if (m_File.gcount() != static_cast<std::streamsize>(batBytes)) {
                if (outError) *outError = "Truncated VHD BAT table";
                return false;
            }

            // Convert BAT entries from Big-Endian to Host and verify allocated offsets lie within file
            // without overlapping VHD header, dynamic header, BAT, or trailing footer
            for (auto& entry : m_Bat) {
                entry = SwapBe32(entry);
                if (entry != 0xFFFFFFFFU) {
                    const uint64_t blockBase = static_cast<uint64_t>(entry) * 512ULL;
                    if (entry == 0U || blockBase > fileSize || blockTotalBytes > (fileSize - blockBase) ||
                        detail::RangesOverlapU64(blockBase, blockTotalBytes, 0ULL, 512ULL) ||
                        detail::RangesOverlapU64(blockBase, blockTotalBytes, dynOffset, sizeof(VhdDynamicHeader)) ||
                        detail::RangesOverlapU64(blockBase, blockTotalBytes, batOffset, batBytes) ||
                        (m_HasTrailingFooter && detail::RangesOverlapU64(blockBase, blockTotalBytes, fileSize - 512ULL, 512ULL))) {
                        if (outError) *outError = "Corrupted VHD BAT entry points out of bounds or overlaps metadata";
                        return false;
                    }
                }
            }

            return true;
        }

        if (outError) *outError = "Unsupported VHD disk type: " + std::to_string(diskType);
        return false;
    }

    std::filesystem::path m_Path;
    std::fstream          m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::Unknown};
    uint64_t              m_VirtualSize{0};
    uint64_t              m_BackingFileSize{0};
    uint64_t              m_DynOffset{512};
    uint64_t              m_BatOffset{0};
    uint32_t              m_BlockSize{2097152};
    uint32_t              m_BitmapSizeSectors{1};
    bool                  m_ReadWrite{false};
    bool                  m_HasTrailingFooter{false};
    bool                  m_FooterChecksumPresent{false};
    bool                  m_FooterChecksumValid{true};
    bool                  m_DynChecksumPresent{false};
    bool                  m_DynChecksumValid{true};
    VhdFooter             m_FooterCopy{};
    std::vector<uint32_t> m_Bat;
    std::vector<uint8_t>  m_CachedBitmap;
    uint64_t              m_CachedBitmapBlockIdx{std::numeric_limits<uint64_t>::max()};
};

// ============================================================================
// VHDX Implementation (Modern Hyper-V / VirtualBox VHDX)
// ============================================================================
class VhdxDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<VhdxDisk> Open(const std::filesystem::path& path,
                                          std::string* outError = nullptr,
                                          bool readWrite = false) {
        auto disk = std::unique_ptr<VhdxDisk>(new VhdxDisk(path, readWrite));
        if (!disk->Initialize(outError)) {
            return nullptr;
        }
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return m_LogicalSectorSize; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }
    bool IsReadWrite() const noexcept override { return m_ReadWrite; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            if (m_ReadWrite) {
                m_File.flush();
            }
            m_File.close();
        }
    }

    bool Flush() override {
        if (!m_File.is_open()) return false;
        if (!m_ReadWrite) return true;
        m_File.flush();
        return static_cast<bool>(m_File);
    }

    bool VerifyContainerHeader(std::string& outNote, bool& outChecksumChecked, bool& outChecksumValid) const override {
        outChecksumChecked = m_RegionChecksumPresent || m_HeaderChecksumPresent;
        outChecksumValid = (!m_RegionChecksumPresent || m_RegionChecksumValid) &&
                           (!m_HeaderChecksumPresent || m_HeaderChecksumValid);
        if (!outChecksumValid) {
            outNote = "VHDX header or region table CRC32C checksum mismatch";
            return false;
        }
        outNote = outChecksumChecked
            ? "VHDX header/region table CRC32C checksum verified"
            : "VHDX metadata & BAT geometry validated";
        return m_VirtualSize > 0 && m_BlockSize >= 1048576U;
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
            uint64_t batEntryIndex = blockIdx;
            if (m_ChunkRatio > 0) {
                if (!detail::SafeAdd(blockIdx, blockIdx / m_ChunkRatio, batEntryIndex)) {
                    return false;
                }
            }

            if (batEntryIndex >= m_Bat.size()) {
                std::memset(dst, 0, chunk);
            } else {
                const uint64_t batEntry = m_Bat[static_cast<size_t>(batEntryIndex)];
                const uint32_t state = static_cast<uint32_t>(batEntry & 0x7ULL);
                const uint64_t fileOffsetMB = batEntry >> 20;

                if (state == VhdxBlockFullyPresent) {
                    uint64_t blockBase = 0;
                    uint64_t blockFileOffset = 0;
                    uint64_t readEnd = 0;
                    if (fileOffsetMB == 0 ||
                        !detail::SafeMul(fileOffsetMB, 1048576ULL, blockBase) ||
                        !detail::SafeAdd(blockBase, inBlockOffset, blockFileOffset) ||
                        !detail::SafeAdd(blockFileOffset, chunk, readEnd) ||
                        readEnd > m_BackingFileSize ||
                        !detail::FitsStreamOff(readEnd)) {
                        return false;
                    }
                    m_File.clear();
                    m_File.seekg(static_cast<std::streamoff>(blockFileOffset), std::ios::beg);
                    if (!m_File) return false;
                    m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(chunk));
                    const std::streamsize got = m_File.gcount();
                    if (got < static_cast<std::streamsize>(chunk)) {
                        const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                        std::memset(dst + valid, 0, chunk - valid);
                        m_File.clear();
                    }
                } else if (state == VhdxBlockNotPresent || state == VhdxBlockUndefined ||
                           state == VhdxBlockZero || state == VhdxBlockUnmapped) {
                    // Sparse / unallocated / zero block
                    std::memset(dst, 0, chunk);
                } else {
                    return false;
                }
            }

            dst += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        return true;
    }

    bool WriteBytes(uint64_t byteOffset, size_t length, const void* inBuffer) override {
        if (!m_File.is_open() || !m_ReadWrite || inBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;
        if (length > (m_VirtualSize - byteOffset)) return false;

        const uint8_t* src = static_cast<const uint8_t*>(inBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;

        while (remaining > 0) {
            const uint64_t blockIdx = currentOffset / m_BlockSize;
            const uint32_t inBlockOffset = static_cast<uint32_t>(currentOffset % m_BlockSize);
            const size_t chunk = std::min<size_t>(remaining, static_cast<size_t>(m_BlockSize - inBlockOffset));

            uint64_t batEntryIndex = blockIdx;
            if (m_ChunkRatio > 0) {
                if (!detail::SafeAdd(blockIdx, blockIdx / m_ChunkRatio, batEntryIndex)) {
                    return false;
                }
            }
            if (batEntryIndex >= m_Bat.size()) {
                return false;
            }

            uint64_t batEntry = m_Bat[static_cast<size_t>(batEntryIndex)];
            uint32_t state = static_cast<uint32_t>(batEntry & 0x7ULL);

            // Allocate a new 1 MiB-aligned payload block on demand when writing to a sparse block
            if (state != VhdxBlockFullyPresent) {
                if (state == 4U || state == 5U || state == VhdxBlockPartiallyPresent) {
                    return false;
                }
                uint64_t newBlockOff = 0;
                uint64_t newEndOff = 0;
                if (!detail::AlignUp(std::max<uint64_t>(m_BackingFileSize, 1048576ULL), 1048576ULL, newBlockOff) ||
                    !detail::SafeAdd(newBlockOff, m_BlockSize, newEndOff) ||
                    !detail::FitsStreamOff(newEndOff)) {
                    return false;
                }
                const uint64_t fileMb = newBlockOff / 1048576ULL;
                if (fileMb == 0 || fileMb >= (1ULL << 44)) {
                    return false;
                }

                if (!detail::WriteZeroRegion(m_File, newBlockOff, m_BlockSize)) {
                    return false;
                }
                batEntry = (fileMb << 20) | static_cast<uint64_t>(VhdxBlockFullyPresent);
                if (!detail::WriteExactAt(m_File, m_BatOffset + batEntryIndex * sizeof(uint64_t), &batEntry, sizeof(batEntry))) {
                    return false;
                }
                m_Bat[static_cast<size_t>(batEntryIndex)] = batEntry;
                m_BackingFileSize = newEndOff;
                state = VhdxBlockFullyPresent;
            }

            const uint64_t fileOffsetMB = batEntry >> 20;
            uint64_t blockBase = 0;
            uint64_t writeOff = 0;
            uint64_t writeEnd = 0;
            if (fileOffsetMB == 0 ||
                !detail::SafeMul(fileOffsetMB, 1048576ULL, blockBase) ||
                !detail::SafeAdd(blockBase, inBlockOffset, writeOff) ||
                !detail::SafeAdd(writeOff, chunk, writeEnd) ||
                writeEnd > m_BackingFileSize ||
                !detail::FitsStreamOff(writeEnd)) {
                return false;
            }

            if (!detail::WriteExactAt(m_File, writeOff, src, chunk)) {
                return false;
            }

            src += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        m_File.flush();
        return static_cast<bool>(m_File);
    }

private:
    VhdxDisk(std::filesystem::path path, bool readWrite)
        : m_Path(std::move(path)), m_ReadWrite(readWrite) {}

    bool Initialize(std::string* outError) {
        const std::ios::openmode mode = m_ReadWrite
            ? (std::ios::binary | std::ios::in | std::ios::out)
            : (std::ios::binary | std::ios::in);
        m_File.open(m_Path, mode);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < sizeof(VhdxFileIdentifier)) {
            if (outError) *outError = "File too small to be a valid VHDX";
            return false;
        }
        m_BackingFileSize = fileSize;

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

        // 1b. Optional VHDX Header 1/2 (0x10000 / 0x20000) CRC32C validation when populated
        for (uint64_t hdrOff : {0x10000ULL, 0x20000ULL}) {
            if (fileSize >= hdrOff + sizeof(VhdxHeader)) {
                std::vector<uint8_t> hBuf(sizeof(VhdxHeader), 0);
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(hdrOff), std::ios::beg);
                m_File.read(reinterpret_cast<char*>(hBuf.data()), static_cast<std::streamsize>(hBuf.size()));
                if (m_File.gcount() == static_cast<std::streamsize>(hBuf.size()) &&
                    std::memcmp(hBuf.data(), VHDX_HEADER_SIGNATURE, 4) == 0) {
                    uint32_t storedHdrCsum = 0;
                    std::memcpy(&storedHdrCsum, hBuf.data() + 4, sizeof(storedHdrCsum));
                    if (storedHdrCsum != 0U) {
                        m_HeaderChecksumPresent = true;
                        static constexpr uint8_t kZero4[4]{0, 0, 0, 0};
                        uint32_t crc = titanhub::ComputeCrc32cRaw(hBuf.data(), 4U, 0xFFFFFFFFU);
                        crc = titanhub::ComputeCrc32cRaw(kZero4, 4U, crc);
                        crc = titanhub::ComputeCrc32cRaw(hBuf.data() + 8U, hBuf.size() - 8U, crc);
                        if (~crc != storedHdrCsum) {
                            m_HeaderChecksumValid = false;
                        }
                    }
                }
            }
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

        // Verify VHDX Region Table Castagnoli CRC32C when checksum field is populated
        uint32_t storedRegCsum = 0;
        std::memcpy(&storedRegCsum, regionBuf.data() + 4, sizeof(storedRegCsum));
        if (storedRegCsum != 0U) {
            m_RegionChecksumPresent = true;
            if (regRead == 65536 && regionBuf.size() == 65536) {
                static constexpr uint8_t kZero4[4]{0, 0, 0, 0};
                uint32_t crc = titanhub::ComputeCrc32cRaw(regionBuf.data(), 4U, 0xFFFFFFFFU);
                crc = titanhub::ComputeCrc32cRaw(kZero4, 4U, crc);
                crc = titanhub::ComputeCrc32cRaw(regionBuf.data() + 8U, 65536U - 8U, crc);
                const uint32_t calcRegCsum = ~crc;
                m_RegionChecksumValid = (calcRegCsum == storedRegCsum);
            } else {
                m_RegionChecksumValid = false;
            }
        }

        uint32_t regEntryCount = 0;
        std::memcpy(&regEntryCount, regionBuf.data() + 8, sizeof(regEntryCount));
        const uint32_t maxRegEntries = static_cast<uint32_t>((static_cast<size_t>(regRead) - 16) / sizeof(VhdxRegionEntry));
        if (regEntryCount == 0U || regEntryCount > 2047U || regEntryCount > maxRegEntries) {
            if (outError) *outError = "Invalid VHDX region table entry count";
            return false;
        }

        uint64_t batOffset = 0;
        uint32_t batLength = 0;
        uint64_t metaOffset = 0;
        uint32_t metaLength = 0;

        for (uint32_t i = 0; i < regEntryCount; ++i) {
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
        if (metaOffset < 0x50000ULL || metaLength < sizeof(VhdxMetadataTableHeader) ||
            metaLength > MAX_VHDX_META_LENGTH ||
            metaOffset > fileSize || static_cast<uint64_t>(metaLength) > fileSize - metaOffset) {
            if (outError) *outError = "Invalid or out-of-bounds VHDX metadata region";
            return false;
        }
        if (batOffset < 0x50000ULL || batLength < sizeof(uint64_t) || (batLength % sizeof(uint64_t)) != 0 ||
            batLength > MAX_VHDX_BAT_LENGTH ||
            batOffset > fileSize || static_cast<uint64_t>(batLength) > fileSize - batOffset) {
            if (outError) *outError = "Invalid or out-of-bounds VHDX BAT region";
            return false;
        }
        if (detail::RangesOverlapU64(batOffset, batLength, metaOffset, metaLength)) {
            if (outError) *outError = "VHDX BAT and Metadata regions overlap";
            return false;
        }
        m_BatOffset = batOffset;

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
        uint32_t fileParamBits = 0;

        for (uint16_t m = 0; m < metaHeader.entryCount; ++m) {
            VhdxMetadataEntry item{};
            const size_t entryOff = sizeof(VhdxMetadataTableHeader) + static_cast<size_t>(m) * sizeof(VhdxMetadataEntry);
            std::memcpy(&item, metaBuf.data() + entryOff, sizeof(item));

            // 64-bit bounds check kills 32-bit wraparound heap over-read
            const uint64_t itemEnd = static_cast<uint64_t>(item.offset) + static_cast<uint64_t>(item.length);
            if ((item.length > 0U && item.offset < sizeof(VhdxMetadataTableHeader)) || itemEnd > metaBuf.size()) {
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
                std::memcpy(&fileParamBits, pData + 4, sizeof(fileParamBits));
            }
        }

        if ((fileParamBits & 2U) != 0U) {
            if (outError) *outError = "Differencing VHDX parent chain is not supported standalone";
            return false;
        }
        if (m_VirtualSize == 0 || !detail::FitsStreamOff(m_VirtualSize)) {
            if (outError) *outError = "Invalid VHDX virtual disk size";
            return false;
        }
        if (m_LogicalSectorSize != 512 && m_LogicalSectorSize != 4096) {
            if (outError) *outError = "Invalid VHDX logical sector size (must be 512 or 4096)";
            return false;
        }
        if ((m_VirtualSize % m_LogicalSectorSize) != 0ULL) {
            if (outError) *outError = "VHDX virtual disk size is not aligned to logical sector size";
            return false;
        }
        if (m_BlockSize < 1048576U || m_BlockSize > (256U * 1024U * 1024U) || !detail::IsPowerOfTwo(m_BlockSize)) {
            if (outError) *outError = "Invalid VHDX block size (must be power of 2 in 1 MiB..256 MiB)";
            return false;
        }

        // Calculate Chunk Ratio for VHDX: (1 << 23) * LogicalSectorSize / BlockSize
        m_ChunkRatio = ((static_cast<uint64_t>(1) << 23) * m_LogicalSectorSize) / m_BlockSize;
        if (m_ChunkRatio == 0) {
            if (outError) *outError = "Invalid VHDX chunk ratio (0)";
            return false;
        }

        // 4. Load and validate BAT (Block Allocation Table)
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

        const uint64_t stride = m_ChunkRatio + 1ULL;
        for (size_t idx = 0; idx < m_Bat.size(); ++idx) {
            // Skip sector bitmap entries interspersed every ChunkRatio payload entries
            if ((static_cast<uint64_t>(idx) % stride) == m_ChunkRatio) {
                continue;
            }
            const uint64_t entry = m_Bat[idx];
            const uint32_t state = static_cast<uint32_t>(entry & 0x7ULL);
            if (state == 4U || state == 5U || state == VhdxBlockPartiallyPresent) {
                if (outError) *outError = "Corrupted VHDX BAT entry (invalid or unsupported payload state)";
                return false;
            }
            if (state == VhdxBlockFullyPresent) {
                const uint64_t fileOffsetMB = entry >> 20;
                uint64_t blockOff = 0;
                uint64_t blockEnd = 0;
                if (fileOffsetMB == 0 ||
                    !detail::SafeMul(fileOffsetMB, 1048576ULL, blockOff) ||
                    !detail::SafeAdd(blockOff, m_BlockSize, blockEnd) ||
                    blockEnd > fileSize ||
                    !detail::FitsStreamOff(blockEnd) ||
                    detail::RangesOverlapU64(blockOff, m_BlockSize, 0ULL, 0x50000ULL) ||
                    detail::RangesOverlapU64(blockOff, m_BlockSize, batOffset, batLength) ||
                    detail::RangesOverlapU64(blockOff, m_BlockSize, metaOffset, metaLength)) {
                    if (outError) *outError = "Corrupted VHDX BAT entry points outside backing file or overlaps metadata";
                    return false;
                }
            }
        }

        m_Format = ((fileParamBits & 1U) != 0U)
            ? VirtualDiskFormat::VhdxFixed
            : VirtualDiskFormat::VhdxDynamic;
        return true;
    }

    std::filesystem::path m_Path;
    std::fstream          m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::Unknown};
    uint64_t              m_VirtualSize{0};
    uint64_t              m_BackingFileSize{0};
    uint64_t              m_BatOffset{0};
    uint32_t              m_BlockSize{33554432};
    uint32_t              m_LogicalSectorSize{512};
    uint64_t              m_ChunkRatio{0};
    bool                  m_ReadWrite{false};
    bool                  m_HeaderChecksumPresent{false};
    bool                  m_HeaderChecksumValid{true};
    bool                  m_RegionChecksumPresent{false};
    bool                  m_RegionChecksumValid{true};
    std::vector<uint64_t> m_Bat;
};

// ============================================================================
// VDI Implementation (Oracle VirtualBox VDI)
// ============================================================================
class VdiDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<VdiDisk> Open(const std::filesystem::path& path,
                                         std::string* outError = nullptr,
                                         bool readWrite = false) {
        auto disk = std::unique_ptr<VdiDisk>(new VdiDisk(path, readWrite));
        if (!disk->Initialize(outError)) return nullptr;
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return m_SectorSize; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }
    bool IsReadWrite() const noexcept override { return m_ReadWrite; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            if (m_ReadWrite) {
                m_File.flush();
            }
            m_File.close();
        }
    }

    bool Flush() override {
        if (!m_File.is_open()) return false;
        if (!m_ReadWrite) return true;
        m_File.flush();
        return static_cast<bool>(m_File);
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
                uint64_t relOff = 0;
                uint64_t blockBase = 0;
                uint64_t blockFileOffset = 0;
                uint64_t readEnd = 0;
                if (!detail::SafeMul(m_Bat[static_cast<size_t>(blockIdx)], blockStride, relOff) ||
                    !detail::SafeAdd(m_OffsetData, relOff, blockBase) ||
                    !detail::SafeAdd(blockBase, inBlockOffset, blockFileOffset) ||
                    !detail::SafeAdd(blockFileOffset, chunk, readEnd) ||
                    readEnd > m_BackingFileSize ||
                    !detail::FitsStreamOff(readEnd)) {
                    return false;
                }
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(blockFileOffset), std::ios::beg);
                if (!m_File) return false;
                m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(chunk));
                const std::streamsize got = m_File.gcount();
                if (got < static_cast<std::streamsize>(chunk)) {
                    const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                    std::memset(dst + valid, 0, chunk - valid);
                    m_File.clear();
                }
            }

            dst += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        return true;
    }

    bool WriteBytes(uint64_t byteOffset, size_t length, const void* inBuffer) override {
        if (!m_File.is_open() || !m_ReadWrite || inBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;
        if (length > (m_VirtualSize - byteOffset)) return false;

        const uint8_t* src = static_cast<const uint8_t*>(inBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;
        const uint64_t blockStride = static_cast<uint64_t>(m_BlockSize) + static_cast<uint64_t>(m_BlockExtra);

        while (remaining > 0) {
            const uint64_t blockIdx = currentOffset / m_BlockSize;
            const uint32_t inBlockOffset = static_cast<uint32_t>(currentOffset % m_BlockSize);
            const size_t chunk = std::min<size_t>(remaining, static_cast<size_t>(m_BlockSize - inBlockOffset));

            if (blockIdx >= m_Bat.size()) {
                return false;
            }

            // Allocate a new physical block on demand when writing to an unallocated VDI block
            if (m_Bat[static_cast<size_t>(blockIdx)] == 0xFFFFFFFFU ||
                m_Bat[static_cast<size_t>(blockIdx)] == 0xFFFFFFFEU) {
                if (m_AllocatedBlocks >= 0xFFFFFFFEU) {
                    return false;
                }
                const uint32_t physIdx = m_AllocatedBlocks;
                uint64_t relOff = 0;
                uint64_t physOff = 0;
                uint64_t physEnd = 0;
                if (!detail::SafeMul(physIdx, blockStride, relOff) ||
                    !detail::SafeAdd(m_OffsetData, relOff, physOff) ||
                    !detail::SafeAdd(physOff, blockStride, physEnd) ||
                    !detail::FitsStreamOff(physEnd)) {
                    return false;
                }

                if (!detail::WriteZeroRegion(m_File, physOff, blockStride)) {
                    return false;
                }
                if (!detail::WriteExactAt(m_File, static_cast<uint64_t>(m_OffsetBlocks) + blockIdx * 4ULL,
                                          &physIdx, sizeof(physIdx))) {
                    return false;
                }

                const uint32_t nextAlloc = m_AllocatedBlocks + 1U;
                if (!detail::WriteExactAt(m_File, offsetof(VdiHeader, allocatedBlocks), &nextAlloc, sizeof(nextAlloc))) {
                    return false;
                }

                m_Bat[static_cast<size_t>(blockIdx)] = physIdx;
                m_AllocatedBlocks = nextAlloc;
                m_BackingFileSize = std::max(m_BackingFileSize, physEnd);
            }

            uint64_t relOff = 0;
            uint64_t blockBase = 0;
            uint64_t writeOff = 0;
            uint64_t writeEnd = 0;
            if (!detail::SafeMul(m_Bat[static_cast<size_t>(blockIdx)], blockStride, relOff) ||
                !detail::SafeAdd(m_OffsetData, relOff, blockBase) ||
                !detail::SafeAdd(blockBase, inBlockOffset, writeOff) ||
                !detail::SafeAdd(writeOff, chunk, writeEnd) ||
                writeEnd > m_BackingFileSize ||
                !detail::FitsStreamOff(writeEnd)) {
                return false;
            }

            if (!detail::WriteExactAt(m_File, writeOff, src, chunk)) {
                return false;
            }

            src += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        m_File.flush();
        return static_cast<bool>(m_File);
    }

private:
    VdiDisk(std::filesystem::path path, bool readWrite)
        : m_Path(std::move(path)), m_ReadWrite(readWrite) {}

    bool Initialize(std::string* outError) {
        const std::ios::openmode mode = m_ReadWrite
            ? (std::ios::binary | std::ios::in | std::ios::out)
            : (std::ios::binary | std::ios::in);
        m_File.open(m_Path, mode);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open VDI file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < sizeof(VdiHeader)) {
            if (outError) *outError = "File too small to be a valid VDI";
            return false;
        }
        m_BackingFileSize = fileSize;

        VdiHeader hdr{};
        m_File.clear();
        m_File.seekg(0, std::ios::beg);
        m_File.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
        if (m_File.gcount() != static_cast<std::streamsize>(sizeof(hdr)) ||
            hdr.signature != VDI_IMAGE_SIGNATURE) {
            if (outError) *outError = "Invalid VDI image signature (0xBEDA107F expected)";
            return false;
        }

        if ((hdr.version >> 16) != 1U) {
            if (outError) *outError = "Unsupported VDI version (v1.x expected)";
            return false;
        }
        if (hdr.imageType != static_cast<uint32_t>(VdiImageType::NormalDynamic) &&
            hdr.imageType != static_cast<uint32_t>(VdiImageType::NormalFixed)) {
            if (outError) *outError = "Unsupported or invalid VDI imageType";
            return false;
        }
        if (hdr.sectorSize < 512 || hdr.sectorSize > 65536 || !detail::IsPowerOfTwo(hdr.sectorSize)) {
            if (outError) *outError = "Invalid VDI sector size (must be power of 2 in 512..65536)";
            return false;
        }
        if (hdr.blockSize < hdr.sectorSize || hdr.blockSize > (256U * 1024U * 1024U) ||
            (hdr.blockSize % hdr.sectorSize) != 0U) {
            if (outError) *outError = "Invalid VDI block size";
            return false;
        }
        if (hdr.blockExtraData > (16U * 1024U * 1024U)) {
            if (outError) *outError = "Invalid VDI blockExtraData size";
            return false;
        }
        if (hdr.diskSize == 0 || !detail::FitsStreamOff(hdr.diskSize)) {
            if (outError) *outError = "Invalid VDI virtual disk size";
            return false;
        }

        m_VirtualSize = hdr.diskSize;
        m_BlockSize = hdr.blockSize;
        m_BlockExtra = hdr.blockExtraData;
        m_OffsetBlocks = hdr.offsetBlocks;
        m_OffsetData = hdr.offsetData;
        m_SectorSize = hdr.sectorSize;
        m_AllocatedBlocks = hdr.allocatedBlocks;

        if (hdr.imageType == static_cast<uint32_t>(VdiImageType::NormalFixed)) {
            m_Format = VirtualDiskFormat::VdiFixed;
        } else {
            m_Format = VirtualDiskFormat::VdiDynamic;
        }

        constexpr uint32_t MAX_VDI_BLOCKS = 16U * 1024U * 1024U; // 64 MiB max BAT
        const uint32_t totalBlocks = hdr.totalBlocks;
        const uint64_t minBlocks = (hdr.diskSize / hdr.blockSize) + ((hdr.diskSize % hdr.blockSize) != 0ULL ? 1ULL : 0ULL);
        if (totalBlocks == 0 || totalBlocks > MAX_VDI_BLOCKS || static_cast<uint64_t>(totalBlocks) < minBlocks) {
            if (outError) *outError = "Invalid VDI totalBlocks count";
            return false;
        }

        const uint64_t batBytes = static_cast<uint64_t>(totalBlocks) * sizeof(uint32_t);
        if (hdr.offsetBlocks < sizeof(VdiHeader) ||
            static_cast<uint64_t>(hdr.offsetBlocks) > fileSize ||
            batBytes > fileSize - hdr.offsetBlocks) {
            if (outError) *outError = "Corrupted VDI block allocation table bounds";
            return false;
        }
        if (hdr.offsetData < sizeof(VdiHeader) ||
            static_cast<uint64_t>(hdr.offsetData) < static_cast<uint64_t>(hdr.offsetBlocks) + batBytes) {
            if (outError) *outError = "Corrupted VDI offsetData overlaps header or BAT";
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

        // Validate all allocated BAT entries against backing file bounds and 64-bit overflow
        const uint64_t blockStride = static_cast<uint64_t>(m_BlockSize) + static_cast<uint64_t>(m_BlockExtra);
        uint32_t maxUsedSlot = 0;
        bool hasAllocated = false;
        for (uint32_t entry : m_Bat) {
            if (entry == 0xFFFFFFFFU || entry == 0xFFFFFFFEU) {
                continue;
            }
            uint64_t relOff = 0;
            uint64_t blockBase = 0;
            uint64_t blockEnd = 0;
            if (!detail::SafeMul(entry, blockStride, relOff) ||
                !detail::SafeAdd(m_OffsetData, relOff, blockBase) ||
                !detail::SafeAdd(blockBase, blockStride, blockEnd) ||
                blockEnd > fileSize ||
                !detail::FitsStreamOff(blockEnd)) {
                if (outError) *outError = "Corrupted VDI BAT entry points outside backing file";
                return false;
            }
            if (!hasAllocated || entry > maxUsedSlot) {
                maxUsedSlot = entry;
                hasAllocated = true;
            }
        }
        if (m_AllocatedBlocks > totalBlocks) {
            if (outError) *outError = "Corrupted VDI header: allocatedBlocks exceeds totalBlocks";
            return false;
        }
        if (hasAllocated && m_AllocatedBlocks <= maxUsedSlot) {
            m_AllocatedBlocks = maxUsedSlot + 1U;
        }
        // Ensure m_AllocatedBlocks cannot point wildly beyond the backing file on sparse writes
        if (m_AllocatedBlocks > 0U) {
            uint64_t allocBytes = 0;
            uint64_t allocEnd = 0;
            if (!detail::SafeMul(m_AllocatedBlocks, blockStride, allocBytes) ||
                !detail::SafeAdd(m_OffsetData, allocBytes, allocEnd) ||
                allocEnd > fileSize) {
                m_AllocatedBlocks = hasAllocated ? (maxUsedSlot + 1U) : 0U;
            }
        }

        return true;
    }

    std::filesystem::path m_Path;
    std::fstream          m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::VdiDynamic};
    uint64_t              m_VirtualSize{0};
    uint64_t              m_BackingFileSize{0};
    uint32_t              m_BlockSize{1048576};
    uint32_t              m_BlockExtra{0};
    uint32_t              m_OffsetBlocks{512};
    uint32_t              m_OffsetData{0};
    uint32_t              m_SectorSize{512};
    uint32_t              m_AllocatedBlocks{0};
    bool                  m_ReadWrite{false};
    std::vector<uint32_t> m_Bat;
};

// ============================================================================
// VMDK Implementation (VMware VMDK Sparse)
// ============================================================================
class VmdkDisk final : public IVirtualDisk {
public:
    static std::unique_ptr<VmdkDisk> Open(const std::filesystem::path& path,
                                          std::string* outError = nullptr,
                                          bool readWrite = false) {
        auto disk = std::unique_ptr<VmdkDisk>(new VmdkDisk(path, readWrite));
        if (!disk->Initialize(outError)) return nullptr;
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return 512; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }
    bool IsReadWrite() const noexcept override { return m_ReadWrite; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            if (m_ReadWrite) {
                m_File.flush();
            }
            m_File.close();
        }
    }

    bool Flush() override {
        if (!m_File.is_open()) return false;
        if (!m_ReadWrite) return true;
        m_File.flush();
        return static_cast<bool>(m_File);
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
        const size_t gtBytes = static_cast<size_t>(m_NumGTEsPerGT) * sizeof(uint32_t);
        while (remaining > 0) {
            const uint64_t grainIdx = currentOffset / grainBytes;
            const uint64_t inGrainOffset = currentOffset % grainBytes;
            const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, grainBytes - inGrainOffset));

            const uint64_t gdIdx = grainIdx / m_NumGTEsPerGT;
            const uint64_t gtIdx = grainIdx % m_NumGTEsPerGT;

            uint32_t grainSector = 0;
            if (gdIdx < m_Gd.size() && m_Gd[static_cast<size_t>(gdIdx)] != 0) {
                const uint64_t gtOffset = static_cast<uint64_t>(m_Gd[static_cast<size_t>(gdIdx)]) * 512ULL;
                if (gtOffset < 512ULL || gtOffset > m_BackingFileSize ||
                    gtBytes > (m_BackingFileSize - gtOffset) ||
                    !detail::FitsStreamOff(gtOffset + gtBytes)) {
                    return false;
                }
                if (m_CachedGtOffset != gtOffset) {
                    m_CachedGt.assign(m_NumGTEsPerGT, 0);
                    m_File.clear();
                    m_File.seekg(static_cast<std::streamoff>(gtOffset), std::ios::beg);
                    if (!m_File) return false;
                    m_File.read(reinterpret_cast<char*>(m_CachedGt.data()), static_cast<std::streamsize>(gtBytes));
                    if (m_File.gcount() != static_cast<std::streamsize>(gtBytes)) {
                        m_CachedGt.clear();
                        m_CachedGtOffset = std::numeric_limits<uint64_t>::max();
                        m_File.clear();
                        return false;
                    }
                    m_CachedGtOffset = gtOffset;
                }
                if (gtIdx < m_CachedGt.size()) {
                    grainSector = m_CachedGt[static_cast<size_t>(gtIdx)];
                }
            }

            if (grainSector == 0) {
                std::memset(dst, 0, chunk);
            } else {
                const uint64_t grainBase = static_cast<uint64_t>(grainSector) * 512ULL;
                const uint64_t gdBytesTotal = static_cast<uint64_t>(m_Gd.size()) * sizeof(uint32_t);
                uint64_t grainFileOffset = 0;
                uint64_t readEnd = 0;
                if (grainBase < 512ULL ||
                    grainBase > m_BackingFileSize ||
                    grainBytes > (m_BackingFileSize - grainBase) ||
                    detail::RangesOverlapU64(grainBase, grainBytes, m_GdByteOffset, gdBytesTotal) ||
                    (m_CachedGtOffset != std::numeric_limits<uint64_t>::max() &&
                     detail::RangesOverlapU64(grainBase, grainBytes, m_CachedGtOffset, gtBytes)) ||
                    !detail::SafeAdd(grainBase, inGrainOffset, grainFileOffset) ||
                    !detail::SafeAdd(grainFileOffset, chunk, readEnd) ||
                    !detail::FitsStreamOff(readEnd)) {
                    return false;
                }
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(grainFileOffset), std::ios::beg);
                if (!m_File) return false;
                m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(chunk));
                const std::streamsize got = m_File.gcount();
                if (got < static_cast<std::streamsize>(chunk)) {
                    const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                    std::memset(dst + valid, 0, chunk - valid);
                    m_File.clear();
                }
            }

            dst += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        return true;
    }

    bool WriteBytes(uint64_t byteOffset, size_t length, const void* inBuffer) override {
        if (!m_File.is_open() || !m_ReadWrite || inBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;
        if (length > (m_VirtualSize - byteOffset)) return false;

        const uint8_t* src = static_cast<const uint8_t*>(inBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;
        const uint64_t grainBytes = m_GrainSizeSectors * 512ULL;
        const size_t gtBytes = static_cast<size_t>(m_NumGTEsPerGT) * sizeof(uint32_t);
        uint64_t gtPaddedBytes = 0;
        if (!detail::AlignUp(gtBytes, 512ULL, gtPaddedBytes)) {
            return false;
        }

        while (remaining > 0) {
            const uint64_t grainIdx = currentOffset / grainBytes;
            const uint64_t inGrainOffset = currentOffset % grainBytes;
            const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, grainBytes - inGrainOffset));

            const uint64_t gdIdx = grainIdx / m_NumGTEsPerGT;
            const uint64_t gtIdx = grainIdx % m_NumGTEsPerGT;
            if (gdIdx >= m_Gd.size()) {
                return false;
            }

            // Allocate a Grain Table on demand if GD slot is unallocated
            if (m_Gd[static_cast<size_t>(gdIdx)] == 0U) {
                uint64_t newGtOffset = 0;
                uint64_t newGtEnd = 0;
                if (!detail::AlignUp(std::max<uint64_t>(m_BackingFileSize, 512ULL), 512ULL, newGtOffset) ||
                    (newGtOffset / 512ULL) > 0xFFFFFFFFULL ||
                    !detail::SafeAdd(newGtOffset, gtPaddedBytes, newGtEnd) ||
                    !detail::FitsStreamOff(newGtEnd)) {
                    return false;
                }
                if (!detail::WriteZeroRegion(m_File, newGtOffset, gtPaddedBytes)) {
                    return false;
                }
                const uint32_t gtSec = static_cast<uint32_t>(newGtOffset / 512ULL);
                if (!detail::WriteExactAt(m_File, m_GdByteOffset + gdIdx * sizeof(uint32_t), &gtSec, sizeof(gtSec))) {
                    return false;
                }
                uint64_t rgdSlotEnd = 0;
                if (m_RgdByteOffset >= 512ULL &&
                    detail::SafeAdd(m_RgdByteOffset, (gdIdx + 1ULL) * sizeof(uint32_t), rgdSlotEnd) &&
                    rgdSlotEnd <= m_BackingFileSize) {
                    (void)detail::WriteExactAt(m_File, m_RgdByteOffset + gdIdx * sizeof(uint32_t), &gtSec, sizeof(gtSec));
                }

                m_Gd[static_cast<size_t>(gdIdx)] = gtSec;
                m_BackingFileSize = newGtEnd;
                m_CachedGt.assign(m_NumGTEsPerGT, 0);
                m_CachedGtOffset = newGtOffset;
            }

            const uint64_t gtOffset = static_cast<uint64_t>(m_Gd[static_cast<size_t>(gdIdx)]) * 512ULL;
            if (m_CachedGtOffset != gtOffset) {
                if (gtOffset < 512ULL || gtOffset > m_BackingFileSize || gtBytes > (m_BackingFileSize - gtOffset)) {
                    return false;
                }
                m_File.flush();
                m_CachedGt.assign(m_NumGTEsPerGT, 0);
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(gtOffset), std::ios::beg);
                if (!m_File) return false;
                m_File.read(reinterpret_cast<char*>(m_CachedGt.data()), static_cast<std::streamsize>(gtBytes));
                if (m_File.gcount() != static_cast<std::streamsize>(gtBytes)) {
                    m_CachedGt.clear();
                    m_CachedGtOffset = std::numeric_limits<uint64_t>::max();
                    m_File.clear();
                    return false;
                }
                m_CachedGtOffset = gtOffset;
            }

            uint32_t grainSector = m_CachedGt[static_cast<size_t>(gtIdx)];
            // Allocate a Data Grain on demand if GTE is 0
            if (grainSector == 0U) {
                uint64_t newGrainOff = 0;
                uint64_t newGrainEnd = 0;
                if (!detail::AlignUp(std::max<uint64_t>(m_BackingFileSize, 512ULL), 512ULL, newGrainOff) ||
                    (newGrainOff / 512ULL) > 0xFFFFFFFFULL ||
                    !detail::SafeAdd(newGrainOff, grainBytes, newGrainEnd) ||
                    !detail::FitsStreamOff(newGrainEnd)) {
                    return false;
                }
                if (!detail::WriteZeroRegion(m_File, newGrainOff, grainBytes)) {
                    return false;
                }
                grainSector = static_cast<uint32_t>(newGrainOff / 512ULL);
                if (!detail::WriteExactAt(m_File, gtOffset + gtIdx * sizeof(uint32_t), &grainSector, sizeof(grainSector))) {
                    return false;
                }
                m_CachedGt[static_cast<size_t>(gtIdx)] = grainSector;
                m_BackingFileSize = newGrainEnd;
            }

            const uint64_t grainBase = static_cast<uint64_t>(grainSector) * 512ULL;
            const uint64_t gdBytesTotal = static_cast<uint64_t>(m_Gd.size()) * sizeof(uint32_t);
            uint64_t writeOff = 0;
            uint64_t writeEnd = 0;
            if (grainBase < 512ULL ||
                grainBase > m_BackingFileSize ||
                grainBytes > (m_BackingFileSize - grainBase) ||
                detail::RangesOverlapU64(grainBase, grainBytes, m_GdByteOffset, gdBytesTotal) ||
                detail::RangesOverlapU64(grainBase, grainBytes, gtOffset, gtBytes) ||
                !detail::SafeAdd(grainBase, inGrainOffset, writeOff) ||
                !detail::SafeAdd(writeOff, chunk, writeEnd) ||
                !detail::FitsStreamOff(writeEnd)) {
                return false;
            }

            if (!detail::WriteExactAt(m_File, writeOff, src, chunk)) {
                return false;
            }

            src += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        m_File.flush();
        return static_cast<bool>(m_File);
    }

private:
    VmdkDisk(std::filesystem::path path, bool readWrite)
        : m_Path(std::move(path)), m_ReadWrite(readWrite) {}

    bool Initialize(std::string* outError) {
        const std::ios::openmode mode = m_ReadWrite
            ? (std::ios::binary | std::ios::in | std::ios::out)
            : (std::ios::binary | std::ios::in);
        m_File.open(m_Path, mode);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open VMDK file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < sizeof(VmdkSparseHeader)) {
            if (outError) *outError = "File too small to be a valid VMDK sparse extent";
            return false;
        }
        m_BackingFileSize = fileSize;

        VmdkSparseHeader hdr{};
        m_File.clear();
        m_File.seekg(0, std::ios::beg);
        m_File.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
        if (m_File.gcount() != static_cast<std::streamsize>(sizeof(hdr)) ||
            hdr.magicNumber != VMDK_SPARSE_MAGIC) {
            if (outError) *outError = "Invalid VMDK sparse magic (0x564d444b expected)";
            return false;
        }

        if (hdr.version == 0U || hdr.version > 3U) {
            if (outError) *outError = "Unsupported VMDK sparse version (expected 1..3)";
            return false;
        }
        if (hdr.compressAlgorithm != 0U) {
            if (outError) *outError = "Compressed VMDK streamOptimized extents are not supported";
            return false;
        }

        if (hdr.capacity == 0 || !detail::SafeMul(hdr.capacity, 512ULL, m_VirtualSize) ||
            !detail::FitsStreamOff(m_VirtualSize)) {
            if (outError) *outError = "Invalid VMDK capacity (overflow or zero)";
            return false;
        }

        constexpr uint64_t MAX_VMDK_GRAIN_SECTORS = (256ULL * 1024ULL * 1024ULL) / 512ULL; // 256 MiB max grain
        constexpr uint32_t MAX_VMDK_GTES_PER_GT   = 65536U;
        constexpr uint64_t MAX_VMDK_GTS           = 4ULL * 1024ULL * 1024ULL; // 16 MiB max GD

        m_GrainSizeSectors = hdr.grainSize;
        if (m_GrainSizeSectors == 0 || m_GrainSizeSectors > MAX_VMDK_GRAIN_SECTORS ||
            !detail::IsPowerOfTwo(m_GrainSizeSectors)) {
            if (outError) *outError = "Invalid VMDK grain size (must be power of 2)";
            return false;
        }

        m_NumGTEsPerGT = hdr.numGTEsPerGT;
        if (m_NumGTEsPerGT == 0 || m_NumGTEsPerGT > MAX_VMDK_GTES_PER_GT ||
            !detail::IsPowerOfTwo(m_NumGTEsPerGT)) {
            if (outError) *outError = "Invalid VMDK numGTEsPerGT (must be power of 2)";
            return false;
        }

        m_Format = VirtualDiskFormat::VmdkSparse;

        const uint64_t totalGrains = (hdr.capacity / m_GrainSizeSectors) +
                                     ((hdr.capacity % m_GrainSizeSectors) != 0 ? 1ULL : 0ULL);
        const uint64_t totalGTs = (totalGrains / m_NumGTEsPerGT) +
                                  ((totalGrains % m_NumGTEsPerGT) != 0 ? 1ULL : 0ULL);
        if (totalGTs == 0 || totalGTs > MAX_VMDK_GTS) {
            if (outError) *outError = "VMDK grain directory exceeds safety limit";
            return false;
        }

        if (hdr.gdOffset == 0 || hdr.gdOffset == 0xFFFFFFFFFFFFFFFFULL ||
            !detail::SafeMul(hdr.gdOffset, 512ULL, m_GdByteOffset)) {
            if (outError) *outError = "Invalid VMDK grain directory offset";
            return false;
        }
        const uint64_t gdBytes = totalGTs * sizeof(uint32_t);
        if (m_GdByteOffset < 512ULL || m_GdByteOffset > fileSize || gdBytes > fileSize - m_GdByteOffset) {
            if (outError) *outError = "VMDK grain directory out of file bounds";
            return false;
        }

        if (hdr.rgdOffset > 0 && hdr.rgdOffset < (std::numeric_limits<uint64_t>::max() / 512ULL)) {
            const uint64_t rgdOff = hdr.rgdOffset * 512ULL;
            if (rgdOff >= 512ULL && rgdOff <= fileSize && gdBytes <= (fileSize - rgdOff) &&
                !detail::RangesOverlapU64(rgdOff, gdBytes, m_GdByteOffset, gdBytes)) {
                m_RgdByteOffset = rgdOff;
            }
        }

        m_Gd.resize(static_cast<size_t>(totalGTs));
        m_File.clear();
        m_File.seekg(static_cast<std::streamoff>(m_GdByteOffset), std::ios::beg);
        m_File.read(reinterpret_cast<char*>(m_Gd.data()), static_cast<std::streamsize>(gdBytes));
        if (m_File.gcount() != static_cast<std::streamsize>(gdBytes)) {
            if (outError) *outError = "Truncated VMDK grain directory";
            return false;
        }

        // Validate all allocated Grain Directory entries against file bounds & GD overlap
        const uint64_t gtBytes = static_cast<uint64_t>(m_NumGTEsPerGT) * sizeof(uint32_t);
        for (uint32_t gtSec : m_Gd) {
            if (gtSec == 0U) continue;
            const uint64_t gtOff = static_cast<uint64_t>(gtSec) * 512ULL;
            if (gtOff < 512ULL || gtOff > fileSize || gtBytes > (fileSize - gtOff) ||
                detail::RangesOverlapU64(gtOff, gtBytes, m_GdByteOffset, gdBytes)) {
                if (outError) *outError = "Corrupted VMDK grain directory entry points outside backing file or overlaps GD";
                return false;
            }
        }

        return true;
    }

    std::filesystem::path m_Path;
    std::fstream          m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::VmdkSparse};
    uint64_t              m_VirtualSize{0};
    uint64_t              m_BackingFileSize{0};
    uint64_t              m_GdByteOffset{0};
    uint64_t              m_RgdByteOffset{0};
    uint64_t              m_GrainSizeSectors{128};
    uint32_t              m_NumGTEsPerGT{512};
    bool                  m_ReadWrite{false};
    std::vector<uint32_t> m_Gd;
    std::vector<uint32_t> m_CachedGt;
    uint64_t              m_CachedGtOffset{std::numeric_limits<uint64_t>::max()};
};

// ============================================================================
// QCOW2 Implementation (QEMU Copy-On-Write v2/v3)
// ============================================================================
class Qcow2Disk final : public IVirtualDisk {
public:
    static std::unique_ptr<Qcow2Disk> Open(const std::filesystem::path& path,
                                           std::string* outError = nullptr,
                                           bool readWrite = false) {
        auto disk = std::unique_ptr<Qcow2Disk>(new Qcow2Disk(path, readWrite));
        if (!disk->Initialize(outError)) return nullptr;
        return disk;
    }

    VirtualDiskFormat GetFormat() const noexcept override { return m_Format; }
    uint64_t GetVirtualSize() const noexcept override { return m_VirtualSize; }
    uint32_t GetSectorSize() const noexcept override { return 512; }
    const std::filesystem::path& GetPath() const noexcept override { return m_Path; }
    bool IsReadWrite() const noexcept override { return m_ReadWrite; }

    void Close() noexcept override {
        if (m_File.is_open()) {
            if (m_ReadWrite) {
                m_File.flush();
            }
            m_File.close();
        }
    }

    bool Flush() override {
        if (!m_File.is_open()) return false;
        if (!m_ReadWrite) return true;
        m_File.flush();
        return static_cast<bool>(m_File);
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
        const uint64_t l2Entries = 1ULL << (m_ClusterBits - 3U);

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
                    if (l2TableOffset < clusterSize ||
                        (l2TableOffset % clusterSize) != 0ULL ||
                        l2TableOffset > m_BackingFileSize ||
                        clusterSize > (m_BackingFileSize - l2TableOffset)) {
                        return false;
                    }
                    if (m_CachedL2Offset != l2TableOffset) {
                        const uint64_t l2Bytes = l2Entries * sizeof(uint64_t);
                        m_CachedL2.assign(static_cast<size_t>(l2Entries), 0);
                        m_File.clear();
                        m_File.seekg(static_cast<std::streamoff>(l2TableOffset), std::ios::beg);
                        if (!m_File) return false;
                        m_File.read(reinterpret_cast<char*>(m_CachedL2.data()), static_cast<std::streamsize>(l2Bytes));
                        if (m_File.gcount() != static_cast<std::streamsize>(l2Bytes)) {
                            m_CachedL2.clear();
                            m_CachedL2Offset = std::numeric_limits<uint64_t>::max();
                            m_File.clear();
                            return false;
                        }
                        for (auto& entry : m_CachedL2) {
                            entry = SwapBe64(entry);
                        }
                        m_CachedL2Offset = l2TableOffset;
                    }
                    if (l2Idx < m_CachedL2.size()) {
                        const uint64_t l2Entry = m_CachedL2[static_cast<size_t>(l2Idx)];
                        if ((l2Entry & QCOW2_OFLAG_COMPRESSED) != 0ULL) {
                            // Compressed clusters cannot be silently returned as zero
                            return false;
                        }
                        if ((l2Entry & 0x3F000000000001FEULL) != 0ULL) {
                            // Reserved bits set in standard L2 entry -> corrupt table
                            return false;
                        }
                        if ((l2Entry & QCOW2_OFLAG_ZERO) == 0ULL) {
                            clusterOffset = l2Entry & QCOW2_L2_OFFSET_MASK;
                        }
                    }
                }
            }

            if (clusterOffset == 0) {
                std::memset(dst, 0, chunk);
            } else {
                const uint64_t l1BytesTotal = static_cast<uint64_t>(m_L1Table.size()) * sizeof(uint64_t);
                uint64_t fileOffset = 0;
                uint64_t readEnd = 0;
                if (clusterOffset < clusterSize ||
                    (clusterOffset % clusterSize) != 0ULL ||
                    clusterOffset > m_BackingFileSize ||
                    clusterSize > (m_BackingFileSize - clusterOffset) ||
                    (l1BytesTotal > 0ULL && detail::RangesOverlapU64(clusterOffset, clusterSize, m_L1Offset, l1BytesTotal)) ||
                    (m_CachedL2Offset != std::numeric_limits<uint64_t>::max() &&
                     detail::RangesOverlapU64(clusterOffset, clusterSize, m_CachedL2Offset, clusterSize)) ||
                    !detail::SafeAdd(clusterOffset, inClusterOffset, fileOffset) ||
                    !detail::SafeAdd(fileOffset, chunk, readEnd) ||
                    !detail::FitsStreamOff(readEnd)) {
                    return false;
                }
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(fileOffset), std::ios::beg);
                if (!m_File) return false;
                m_File.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(chunk));
                const std::streamsize got = m_File.gcount();
                if (got < static_cast<std::streamsize>(chunk)) {
                    const size_t valid = got > 0 ? static_cast<size_t>(got) : 0;
                    std::memset(dst + valid, 0, chunk - valid);
                    m_File.clear();
                }
            }

            dst += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        return true;
    }

    bool WriteBytes(uint64_t byteOffset, size_t length, const void* inBuffer) override {
        if (!m_File.is_open() || !m_ReadWrite || inBuffer == nullptr) return false;
        if (byteOffset >= m_VirtualSize) return false;
        if (length == 0) return true;
        if (length > (m_VirtualSize - byteOffset)) return false;

        const uint8_t* src = static_cast<const uint8_t*>(inBuffer);
        size_t remaining = length;
        uint64_t currentOffset = byteOffset;
        const uint64_t clusterSize = 1ULL << m_ClusterBits;
        const uint64_t l2Entries = 1ULL << (m_ClusterBits - 3U);

        while (remaining > 0) {
            const uint64_t clusterIdx = currentOffset / clusterSize;
            const uint32_t inClusterOffset = static_cast<uint32_t>(currentOffset % clusterSize);
            const size_t chunk = std::min<size_t>(remaining, static_cast<size_t>(clusterSize - inClusterOffset));

            const uint64_t l1Idx = clusterIdx / l2Entries;
            const uint64_t l2Idx = clusterIdx % l2Entries;

            // Grow L1 table if write reaches beyond current L1 entries
            if (l1Idx >= m_L1Table.size()) {
                constexpr uint64_t MAX_QCOW2_L1_ENTRIES = 16ULL * 1024ULL * 1024ULL;
                const uint64_t newL1Size = l1Idx + 1ULL;
                if (newL1Size > MAX_QCOW2_L1_ENTRIES) {
                    return false;
                }
                const uint64_t newL1Bytes = newL1Size * sizeof(uint64_t);
                uint64_t newL1AllocBytes = 0;
                uint64_t newL1Offset = 0;
                uint64_t newEnd = 0;
                if (!detail::AlignUp(newL1Bytes, clusterSize, newL1AllocBytes) ||
                    !detail::AlignUp(std::max<uint64_t>(m_BackingFileSize, clusterSize), clusterSize, newL1Offset) ||
                    !detail::SafeAdd(newL1Offset, newL1AllocBytes, newEnd) ||
                    !detail::FitsStreamOff(newEnd)) {
                    return false;
                }
                if (!detail::WriteZeroRegion(m_File, newL1Offset, newL1AllocBytes)) {
                    return false;
                }
                std::vector<uint64_t> beL1(static_cast<size_t>(newL1Size), 0);
                for (size_t i = 0; i < m_L1Table.size(); ++i) {
                    beL1[i] = SwapBe64(m_L1Table[i]);
                }
                if (!detail::WriteExactAt(m_File, newL1Offset, beL1.data(), static_cast<size_t>(newL1Bytes))) {
                    return false;
                }
                const uint32_t beSize = SwapBe32(static_cast<uint32_t>(newL1Size));
                const uint64_t beOff = SwapBe64(newL1Offset);
                if (!detail::WriteExactAt(m_File, offsetof(Qcow2Header, l1Size), &beSize, sizeof(beSize)) ||
                    !detail::WriteExactAt(m_File, offsetof(Qcow2Header, l1TableOffset), &beOff, sizeof(beOff))) {
                    return false;
                }
                m_L1Table.resize(static_cast<size_t>(newL1Size), 0);
                m_L1Offset = newL1Offset;
                m_BackingFileSize = newEnd;
            }

            uint64_t l2TableOffset = m_L1Table[static_cast<size_t>(l1Idx)] & QCOW2_L1_OFFSET_MASK;
            // Allocate L2 table cluster on demand
            if (l2TableOffset == 0ULL) {
                uint64_t newL2Offset = 0;
                uint64_t newEnd = 0;
                if (!detail::AlignUp(std::max<uint64_t>(m_BackingFileSize, clusterSize), clusterSize, newL2Offset) ||
                    !detail::SafeAdd(newL2Offset, clusterSize, newEnd) ||
                    !detail::FitsStreamOff(newEnd)) {
                    return false;
                }
                if (!detail::WriteZeroRegion(m_File, newL2Offset, clusterSize)) {
                    return false;
                }
                const uint64_t l1Val = newL2Offset | QCOW2_OFLAG_COPIED;
                const uint64_t beL1Val = SwapBe64(l1Val);
                if (!detail::WriteExactAt(m_File, m_L1Offset + l1Idx * sizeof(uint64_t), &beL1Val, sizeof(beL1Val))) {
                    return false;
                }
                m_L1Table[static_cast<size_t>(l1Idx)] = l1Val;
                m_BackingFileSize = newEnd;
                l2TableOffset = newL2Offset;
                m_CachedL2.assign(static_cast<size_t>(l2Entries), 0);
                m_CachedL2Offset = l2TableOffset;
            } else if (m_CachedL2Offset != l2TableOffset) {
                const uint64_t l2Bytes = l2Entries * sizeof(uint64_t);
                if (l2TableOffset < clusterSize ||
                    (l2TableOffset % clusterSize) != 0ULL ||
                    l2TableOffset > m_BackingFileSize ||
                    clusterSize > (m_BackingFileSize - l2TableOffset)) {
                    return false;
                }
                m_File.flush();
                m_CachedL2.assign(static_cast<size_t>(l2Entries), 0);
                m_File.clear();
                m_File.seekg(static_cast<std::streamoff>(l2TableOffset), std::ios::beg);
                if (!m_File) return false;
                m_File.read(reinterpret_cast<char*>(m_CachedL2.data()), static_cast<std::streamsize>(l2Bytes));
                if (m_File.gcount() != static_cast<std::streamsize>(l2Bytes)) {
                    m_CachedL2.clear();
                    m_CachedL2Offset = std::numeric_limits<uint64_t>::max();
                    m_File.clear();
                    return false;
                }
                for (auto& entry : m_CachedL2) {
                    entry = SwapBe64(entry);
                }
                m_CachedL2Offset = l2TableOffset;
            }

            const uint64_t l2Entry = m_CachedL2[static_cast<size_t>(l2Idx)];
            if ((l2Entry & QCOW2_OFLAG_COMPRESSED) != 0ULL ||
                (l2Entry & 0x3F000000000001FEULL) != 0ULL) {
                return false;
            }

            uint64_t clusterOffset = ((l2Entry & QCOW2_OFLAG_ZERO) == 0ULL)
                ? (l2Entry & QCOW2_L2_OFFSET_MASK)
                : 0ULL;

            // Allocate data cluster on demand
            if (clusterOffset == 0ULL) {
                uint64_t newClusterOff = 0;
                uint64_t newEnd = 0;
                if (!detail::AlignUp(std::max<uint64_t>(m_BackingFileSize, clusterSize), clusterSize, newClusterOff) ||
                    !detail::SafeAdd(newClusterOff, clusterSize, newEnd) ||
                    !detail::FitsStreamOff(newEnd)) {
                    return false;
                }
                if (!detail::WriteZeroRegion(m_File, newClusterOff, clusterSize)) {
                    return false;
                }
                const uint64_t l2Val = newClusterOff | QCOW2_OFLAG_COPIED;
                const uint64_t beL2Val = SwapBe64(l2Val);
                if (!detail::WriteExactAt(m_File, l2TableOffset + l2Idx * sizeof(uint64_t), &beL2Val, sizeof(beL2Val))) {
                    return false;
                }
                m_CachedL2[static_cast<size_t>(l2Idx)] = l2Val;
                m_BackingFileSize = newEnd;
                clusterOffset = newClusterOff;
            }

            const uint64_t l1BytesTotal = static_cast<uint64_t>(m_L1Table.size()) * sizeof(uint64_t);
            uint64_t writeOff = 0;
            uint64_t writeEnd = 0;
            if (clusterOffset < clusterSize ||
                (clusterOffset % clusterSize) != 0ULL ||
                clusterOffset > m_BackingFileSize ||
                clusterSize > (m_BackingFileSize - clusterOffset) ||
                (l1BytesTotal > 0ULL && detail::RangesOverlapU64(clusterOffset, clusterSize, m_L1Offset, l1BytesTotal)) ||
                detail::RangesOverlapU64(clusterOffset, clusterSize, l2TableOffset, clusterSize) ||
                !detail::SafeAdd(clusterOffset, inClusterOffset, writeOff) ||
                !detail::SafeAdd(writeOff, chunk, writeEnd) ||
                !detail::FitsStreamOff(writeEnd)) {
                return false;
            }

            if (!detail::WriteExactAt(m_File, writeOff, src, chunk)) {
                return false;
            }

            src += chunk;
            currentOffset += chunk;
            remaining -= chunk;
        }

        m_File.flush();
        return static_cast<bool>(m_File);
    }

private:
    Qcow2Disk(std::filesystem::path path, bool readWrite)
        : m_Path(std::move(path)), m_ReadWrite(readWrite) {}

    bool Initialize(std::string* outError) {
        const std::ios::openmode mode = m_ReadWrite
            ? (std::ios::binary | std::ios::in | std::ios::out)
            : (std::ios::binary | std::ios::in);
        m_File.open(m_Path, mode);
        if (!m_File.is_open()) {
            if (outError) *outError = "Failed to open QCOW2 file: " + m_Path.string();
            return false;
        }

        uint64_t fileSize = 0;
        if (!detail::QueryFileSize(m_File, fileSize) || fileSize < sizeof(Qcow2Header)) {
            if (outError) *outError = "File too small to be a valid QCOW2 image";
            return false;
        }
        m_BackingFileSize = fileSize;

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

        if (version == 3U && fileSize >= 104ULL) {
            uint8_t v3Ext[32]{};
            m_File.clear();
            m_File.seekg(72, std::ios::beg);
            m_File.read(reinterpret_cast<char*>(v3Ext), sizeof(v3Ext));
            if (m_File.gcount() == static_cast<std::streamsize>(sizeof(v3Ext))) {
                uint64_t beIncompat = 0;
                uint32_t beHdrLen = 0;
                std::memcpy(&beIncompat, v3Ext + 0, sizeof(beIncompat));
                std::memcpy(&beHdrLen, v3Ext + 28, sizeof(beHdrLen));
                const uint64_t incompat = SwapBe64(beIncompat);
                const uint32_t hdrLen = SwapBe32(beHdrLen);
                if (hdrLen >= 104U && (incompat & ~0x3ULL) != 0ULL) {
                    if (outError) *outError = "Unsupported QCOW2 v3 incompatible features";
                    return false;
                }
            }
        }

        const uint32_t cryptMethod = SwapBe32(hdr.cryptMethod);
        if (cryptMethod != 0U) {
            if (outError) *outError = "Encrypted QCOW2 images are not supported";
            return false;
        }

        const uint32_t nbSnapshots = SwapBe32(hdr.nbSnapshots);
        if (m_ReadWrite && nbSnapshots > 0U) {
            if (outError) *outError = "Read-write mode is unsupported on QCOW2 images containing internal snapshots";
            return false;
        }

        const uint64_t backingOff = SwapBe64(hdr.backingFileOffset);
        const uint32_t backingSz = SwapBe32(hdr.backingFileSize);
        if (backingSz > 0U) {
            uint64_t backingEnd = 0;
            if (backingSz > 65536U ||
                backingOff < sizeof(Qcow2Header) ||
                !detail::SafeAdd(backingOff, backingSz, backingEnd) ||
                backingEnd > fileSize) {
                if (outError) *outError = "Corrupted QCOW2 backing file descriptor bounds";
                return false;
            }
        }

        m_ClusterBits = SwapBe32(hdr.clusterBits);
        if (m_ClusterBits < 9 || m_ClusterBits > 21) {
            if (outError) *outError = "Invalid QCOW2 clusterBits (must be 9..21)";
            return false;
        }
        const uint64_t clusterSize = 1ULL << m_ClusterBits;

        m_VirtualSize = SwapBe64(hdr.size);
        if (m_VirtualSize == 0 || !detail::FitsStreamOff(m_VirtualSize)) {
            if (outError) *outError = "Invalid QCOW2 virtual size (zero or exceeds 63-bit offset range)";
            return false;
        }

        const uint32_t l1Size = SwapBe32(hdr.l1Size);
        const uint64_t l1Offset = SwapBe64(hdr.l1TableOffset);

        constexpr uint32_t MAX_QCOW2_L1_ENTRIES = 16U * 1024U * 1024U; // 128 MiB cap (prevents 32 GiB DoS)
        if (l1Size > MAX_QCOW2_L1_ENTRIES) {
            if (outError) *outError = "QCOW2 L1 table size exceeds safety limit";
            return false;
        }

        if (l1Size > 0) {
            const uint64_t l1Bytes = static_cast<uint64_t>(l1Size) * sizeof(uint64_t);
            if (l1Offset < clusterSize || (l1Offset % clusterSize) != 0ULL ||
                l1Offset > fileSize || l1Bytes > fileSize - l1Offset) {
                if (outError) *outError = "QCOW2 L1 table offset/size misaligned or out of file bounds";
                return false;
            }
            m_L1Offset = l1Offset;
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
                // Reserved bits 56..62 and low 9 bits must be zero per QCOW2 spec
                if ((entry & 0x7F000000000001FFULL) != 0ULL) {
                    if (outError) *outError = "Corrupted QCOW2 L1 entry (non-zero reserved bits)";
                    return false;
                }
                const uint64_t l2Off = entry & QCOW2_L1_OFFSET_MASK;
                if (l2Off != 0ULL) {
                    if (l2Off < clusterSize || (l2Off % clusterSize) != 0ULL ||
                        l2Off > fileSize || clusterSize > (fileSize - l2Off) ||
                        detail::RangesOverlapU64(l2Off, clusterSize, l1Offset, l1Bytes) ||
                        !detail::FitsStreamOff(l2Off + clusterSize)) {
                        if (outError) *outError = "Corrupted QCOW2 L1 entry points outside file, overlaps L1, or misaligned";
                        return false;
                    }
                }
            }
        }

        m_Format = VirtualDiskFormat::Qcow2;
        return true;
    }

    std::filesystem::path m_Path;
    std::fstream          m_File;
    VirtualDiskFormat     m_Format{VirtualDiskFormat::Qcow2};
    uint64_t              m_VirtualSize{0};
    uint64_t              m_BackingFileSize{0};
    uint64_t              m_L1Offset{0};
    uint32_t              m_ClusterBits{16};
    bool                  m_ReadWrite{false};
    std::vector<uint64_t> m_L1Table;
    std::vector<uint64_t> m_CachedL2;
    uint64_t              m_CachedL2Offset{std::numeric_limits<uint64_t>::max()};
};

namespace detail {

inline std::unique_ptr<IVirtualDisk> TryOpenVmdkFlatDescriptor(const std::filesystem::path& descriptorPath,
                                                               const std::string& content,
                                                               std::string* outError,
                                                               bool readWrite = false) {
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
        if (readWrite && access == "RDONLY") {
            if (outError) *outError = "Cannot open RDONLY VMDK flat extent for writing";
            return nullptr;
        }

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

        uint64_t totalEndSectors = 0;
        if (!SafeAdd(offsetSectors, sectors, totalEndSectors) ||
            totalEndSectors > (std::numeric_limits<uint64_t>::max() / 512ULL)) {
            if (outError) *outError = "VMDK flat extent offset + length overflow";
            return nullptr;
        }

        const std::filesystem::path flatPath = descriptorPath.parent_path() / std::filesystem::path(extentRel);
        if (!std::filesystem::exists(flatPath)) {
            if (outError) *outError = "VMDK flat extent file not found: " + flatPath.string();
            return nullptr;
        }

        return RawDisk::Open(flatPath, outError, VirtualDiskFormat::VmdkFlat,
                             offsetSectors * 512ULL, sectors * 512ULL, readWrite);
    }

    if (outError) *outError = "No valid FLAT extent found in VMDK descriptor";
    return nullptr;
}

} // namespace detail

// ============================================================================
// Factory: OpenVirtualDisk
// ============================================================================
inline std::unique_ptr<IVirtualDisk> OpenVirtualDisk(const std::filesystem::path& path,
                                                     std::string* outError = nullptr,
                                                     bool readWrite = false) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || std::filesystem::is_directory(path, ec)) {
        if (outError) *outError = "File not found or is a directory: " + path.string();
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
                return Qcow2Disk::Open(path, outError, readWrite);
            }

            // 2. Check VMDK Sparse ("KDMV" = 0x564d444b)
            if (magic32 == VMDK_SPARSE_MAGIC) {
                f.close();
                return VmdkDisk::Open(path, outError, readWrite);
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
            return VdiDisk::Open(path, outError, readWrite);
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
            return VhdxDisk::Open(path, outError, readWrite);
        }
    }

    // 5. Check VHD (footer at end of file or offset 0)
    if (sz >= 512) {
        f.clear();
        f.seekg(static_cast<std::streamoff>(sz - 512), std::ios::beg);
        f.read(sig, 8);
        if (f.gcount() == 8 && std::memcmp(sig, VHD_COOKIE_FOOTER, 8) == 0) {
            f.close();
            return VhdDisk::Open(path, outError, readWrite);
        }

        f.clear();
        f.seekg(0, std::ios::beg);
        f.read(sig, 8);
        if (f.gcount() == 8 && std::memcmp(sig, VHD_COOKIE_FOOTER, 8) == 0) {
            f.close();
            return VhdDisk::Open(path, outError, readWrite);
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
                return detail::TryOpenVmdkFlatDescriptor(path, text, outError, readWrite);
            }
        }
    }

    // 7. Check Raw Disk Image (.img / .raw)
    if (ext == ".img" || ext == ".raw") {
        f.close();
        return RawDisk::Open(path, outError, VirtualDiskFormat::RawImage, 0, 0, readWrite);
    }

    if (outError) *outError = "Unsupported virtual disk format or unrecognized signature.";
    return nullptr;
}

// ============================================================================
// Virtual Disk Streaming Hasher, Creator & Multi-Container Converter
// ============================================================================
inline bool HashVirtualDisk(IVirtualDisk& disk,
                            std::array<uint8_t, 32>& outSha256,
                            uint32_t& outCrc32) {
    outSha256.fill(0);
    outCrc32 = 0U;
    const uint64_t totalSize = disk.GetVirtualSize();
    if (totalSize == 0ULL) return false;

    Sha256Hasher sha;
    uint32_t crc = 0xFFFFFFFFU;
    std::vector<uint8_t> buf(65536U, 0);
    uint64_t offset = 0;
    while (offset < totalSize) {
        const size_t chunk = static_cast<size_t>(std::min<uint64_t>(buf.size(), totalSize - offset));
        if (!disk.ReadBytes(offset, chunk, buf.data())) {
            return false;
        }
        sha.Update(buf.data(), chunk);
        crc = ComputeCrc32Update(crc, buf.data(), chunk);
        offset += chunk;
    }
    outSha256 = sha.Finalize();
    outCrc32 = ~crc;
    return true;
}

inline bool CreateEmptyVirtualDisk(const std::filesystem::path& path,
                                   VirtualDiskFormat format,
                                   uint64_t virtualSizeBytes,
                                   std::string* outError = nullptr,
                                   uint32_t blockOrClusterSize = 0U) {
    if (virtualSizeBytes == 0ULL || (virtualSizeBytes % 512ULL) != 0ULL ||
        !detail::FitsStreamOff(virtualSizeBytes)) {
        if (outError) *outError = "virtualSizeBytes must be a non-zero multiple of 512 bytes";
        return false;
    }

    auto writeAll = [&](const std::vector<uint8_t>& bytes) -> bool {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            if (outError) *outError = "Failed to create virtual disk file: " + path.string();
            return false;
        }
        if (!bytes.empty()) {
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        out.flush();
        if (!out.good()) {
            if (outError) *outError = "Failed writing initial container headers: " + path.string();
            return false;
        }
        return true;
    };

    switch (format) {
        case VirtualDiskFormat::RawImage: {
            std::fstream out(path, std::ios::binary | std::ios::out | std::ios::trunc);
            if (!out.is_open()) {
                if (outError) *outError = "Failed to create raw disk image: " + path.string();
                return false;
            }
            if (!detail::WriteZeroRegion(out, 0ULL, virtualSizeBytes)) {
                if (outError) *outError = "Failed zero-initializing raw disk image";
                return false;
            }
            out.flush();
            return static_cast<bool>(out);
        }

        case VirtualDiskFormat::VhdFixed: {
            std::fstream out(path, std::ios::binary | std::ios::out | std::ios::trunc);
            if (!out.is_open()) {
                if (outError) *outError = "Failed to create Fixed VHD: " + path.string();
                return false;
            }
            if (!detail::WriteZeroRegion(out, 0ULL, virtualSizeBytes)) {
                if (outError) *outError = "Failed zero-initializing Fixed VHD payload";
                return false;
            }
            VhdFooter ftr{};
            std::memcpy(ftr.cookie, VHD_COOKIE_FOOTER, 8);
            ftr.features = SwapBe32(0x00000002U);
            ftr.fileFormatVersion = SwapBe32(0x00010000U);
            ftr.dataOffset = 0xFFFFFFFFFFFFFFFFULL;
            ftr.originalSize = SwapBe64(virtualSizeBytes);
            ftr.currentSize = SwapBe64(virtualSizeBytes);
            ftr.diskType = SwapBe32(static_cast<uint32_t>(VhdDiskType::Fixed));
            const uint32_t csum = ComputeVhdChecksum(
                reinterpret_cast<const uint8_t*>(&ftr), sizeof(ftr), offsetof(VhdFooter, checksum));
            ftr.checksum = SwapBe32(csum);
            if (!detail::WriteExactAt(out, virtualSizeBytes, &ftr, sizeof(ftr))) {
                if (outError) *outError = "Failed writing Fixed VHD footer";
                return false;
            }
            out.flush();
            return static_cast<bool>(out);
        }

        case VirtualDiskFormat::VhdDynamic: {
            const uint32_t blockSize = (blockOrClusterSize != 0U) ? blockOrClusterSize : (2U * 1024U * 1024U);
            if (blockSize < 512U || blockSize > (256U * 1024U * 1024U) || !detail::IsPowerOfTwo(blockSize)) {
                if (outError) *outError = "Invalid Dynamic VHD blockSize";
                return false;
            }
            const uint64_t numBlocks64 = (virtualSizeBytes + blockSize - 1ULL) / blockSize;
            if (numBlocks64 == 0ULL || numBlocks64 > 1048576ULL) {
                if (outError) *outError = "Dynamic VHD block count out of supported range";
                return false;
            }
            const uint32_t numBlocks = static_cast<uint32_t>(numBlocks64);
            uint64_t batPaddedBytes = 0;
            if (!detail::AlignUp(static_cast<uint64_t>(numBlocks) * sizeof(uint32_t), 512ULL, batPaddedBytes)) {
                return false;
            }
            const uint64_t footerOff = 1536ULL + batPaddedBytes;
            std::vector<uint8_t> initBuf(static_cast<size_t>(footerOff + 512ULL), 0);

            VhdFooter ftr{};
            std::memcpy(ftr.cookie, VHD_COOKIE_FOOTER, 8);
            ftr.features = SwapBe32(0x00000002U);
            ftr.fileFormatVersion = SwapBe32(0x00010000U);
            ftr.dataOffset = SwapBe64(512ULL);
            ftr.originalSize = SwapBe64(virtualSizeBytes);
            ftr.currentSize = SwapBe64(virtualSizeBytes);
            ftr.diskType = SwapBe32(static_cast<uint32_t>(VhdDiskType::Dynamic));
            const uint32_t fCsum = ComputeVhdChecksum(
                reinterpret_cast<const uint8_t*>(&ftr), sizeof(ftr), offsetof(VhdFooter, checksum));
            ftr.checksum = SwapBe32(fCsum);
            std::memcpy(initBuf.data(), &ftr, sizeof(ftr));
            std::memcpy(initBuf.data() + footerOff, &ftr, sizeof(ftr));

            VhdDynamicHeader dyn{};
            std::memcpy(dyn.cookie, VHD_COOKIE_DYNAMIC, 8);
            dyn.dataOffset = 0xFFFFFFFFFFFFFFFFULL;
            dyn.tableOffset = SwapBe64(1536ULL);
            dyn.headerVersion = SwapBe32(0x00010000U);
            dyn.maxTableEntries = SwapBe32(numBlocks);
            dyn.blockSize = SwapBe32(blockSize);
            const uint32_t dCsum = ComputeVhdChecksum(
                reinterpret_cast<const uint8_t*>(&dyn), sizeof(dyn), offsetof(VhdDynamicHeader, checksum));
            dyn.checksum = SwapBe32(dCsum);
            std::memcpy(initBuf.data() + 512, &dyn, sizeof(dyn));
            std::memset(initBuf.data() + 1536, 0xFF, static_cast<size_t>(batPaddedBytes));
            return writeAll(initBuf);
        }

        case VirtualDiskFormat::VhdxDynamic: {
            const uint32_t blockSize = (blockOrClusterSize != 0U) ? blockOrClusterSize : (1024U * 1024U);
            if (blockSize < 1048576U || blockSize > (256U * 1024U * 1024U) || !detail::IsPowerOfTwo(blockSize)) {
                if (outError) *outError = "Invalid VHDX blockSize (must be power of 2 in 1 MiB..256 MiB)";
                return false;
            }
            const uint32_t sectorSize = 512U;
            const uint64_t chunkRatio = ((1ULL << 23) * sectorSize) / blockSize;
            const uint64_t payloadBlocks = (virtualSizeBytes + blockSize - 1ULL) / blockSize;
            const uint64_t totalBatEntries = payloadBlocks + (payloadBlocks / chunkRatio) + 1ULL;
            uint64_t batLen64 = 0;
            if (!detail::AlignUp(totalBatEntries * sizeof(uint64_t), 65536ULL, batLen64) ||
                batLen64 > (1024ULL * 1024ULL)) {
                if (outError) *outError = "VHDX BAT length exceeds clean-room creator limit";
                return false;
            }

            std::vector<uint8_t> initBuf(0x300000U, 0); // [0..1M) headers/reg, [1M..2M) BAT, [2M..3M) metadata
            std::memcpy(initBuf.data(), VHDX_FILE_IDENTIFIER, 8);

            // VHDX Header 1 (0x10000) and Header 2 (0x20000) with valid Castagnoli CRC32C
            auto writeVhdxHdr = [&](size_t off, uint64_t seq) {
                VhdxHeader h{};
                std::memcpy(h.signature, VHDX_HEADER_SIGNATURE, 4);
                h.sequenceNumber = seq;
                h.version = 1U;
                h.logVersion = 0U;
                h.logLength = 0U;
                h.logOffset = 0ULL;
                std::memcpy(initBuf.data() + off, &h, sizeof(h));
                const uint32_t csum = titanhub::ComputeCrc32c(initBuf.data() + off, sizeof(h));
                std::memcpy(initBuf.data() + off + 4, &csum, sizeof(csum));
            };
            writeVhdxHdr(0x10000U, 1ULL);
            writeVhdxHdr(0x20000U, 2ULL);

            // Region Table 1 (0x30000) & Region Table 2 (0x40000) with valid Castagnoli CRC32C
            auto writeRegionTable = [&](size_t off) {
                std::memcpy(initBuf.data() + off, VHDX_REGION_SIGNATURE, 4);
                const uint32_t regCnt = 2U;
                std::memcpy(initBuf.data() + off + 8, &regCnt, sizeof(regCnt));
                VhdxRegionEntry e0{}, e1{};
                std::memcpy(e0.guid, VHDX_BAT_GUID, 16);
                e0.fileOffset = 0x100000ULL;
                e0.length = static_cast<uint32_t>(batLen64);
                e0.required = 1U;
                std::memcpy(e1.guid, VHDX_METADATA_GUID, 16);
                e1.fileOffset = 0x200000ULL;
                e1.length = 65536U;
                e1.required = 1U;
                std::memcpy(initBuf.data() + off + 16, &e0, sizeof(e0));
                std::memcpy(initBuf.data() + off + 16 + sizeof(e0), &e1, sizeof(e1));
                const uint32_t regCsum = titanhub::ComputeCrc32c(initBuf.data() + off, 65536U);
                std::memcpy(initBuf.data() + off + 4, &regCsum, sizeof(regCsum));
            };
            writeRegionTable(0x30000U);
            writeRegionTable(0x40000U);

            // Metadata Region at 0x200000
            VhdxMetadataTableHeader mh{};
            std::memcpy(mh.signature, VHDX_METADATA_SIGNATURE, 8);
            mh.entryCount = 3U;
            std::memcpy(initBuf.data() + 0x200000U, &mh, sizeof(mh));

            VhdxMetadataEntry m0{}, m1{}, m2{};
            std::memcpy(m0.itemId, VHDX_META_DISK_SIZE_GUID, 16); m0.offset = 4096U; m0.length = 8U; m0.isVirtualDisk = 1U; m0.isRequired = 1U;
            std::memcpy(m1.itemId, VHDX_META_SECTOR_SIZE_GUID, 16); m1.offset = 4112U; m1.length = 4U; m1.isVirtualDisk = 1U; m1.isRequired = 1U;
            std::memcpy(m2.itemId, VHDX_META_FILE_PARAMS_GUID, 16); m2.offset = 4128U; m2.length = 8U; m2.isRequired = 1U;
            std::memcpy(initBuf.data() + 0x200000U + 32U, &m0, sizeof(m0));
            std::memcpy(initBuf.data() + 0x200000U + 64U, &m1, sizeof(m1));
            std::memcpy(initBuf.data() + 0x200000U + 96U, &m2, sizeof(m2));

            const uint32_t fileParamBits = 0U; // Dynamic
            std::memcpy(initBuf.data() + 0x200000U + 4096U, &virtualSizeBytes, sizeof(virtualSizeBytes));
            std::memcpy(initBuf.data() + 0x200000U + 4112U, &sectorSize, sizeof(sectorSize));
            std::memcpy(initBuf.data() + 0x200000U + 4128U, &blockSize, sizeof(blockSize));
            std::memcpy(initBuf.data() + 0x200000U + 4132U, &fileParamBits, sizeof(fileParamBits));
            return writeAll(initBuf);
        }

        case VirtualDiskFormat::VdiDynamic: {
            const uint32_t blockSize = (blockOrClusterSize != 0U) ? blockOrClusterSize : (1024U * 1024U);
            if (blockSize < 512U || blockSize > (256U * 1024U * 1024U) || (blockSize % 512U) != 0U) {
                if (outError) *outError = "Invalid VDI blockSize";
                return false;
            }
            const uint64_t totalBlocks64 = (virtualSizeBytes + blockSize - 1ULL) / blockSize;
            if (totalBlocks64 == 0ULL || totalBlocks64 > (16ULL * 1024ULL * 1024ULL)) {
                if (outError) *outError = "VDI totalBlocks out of range";
                return false;
            }
            const uint32_t totalBlocks = static_cast<uint32_t>(totalBlocks64);
            const uint64_t batBytes = static_cast<uint64_t>(totalBlocks) * sizeof(uint32_t);
            uint64_t offsetData64 = 0;
            if (!detail::AlignUp(512ULL + batBytes, 4096ULL, offsetData64) || offsetData64 > 0xFFFFFFFFULL) {
                return false;
            }
            std::vector<uint8_t> initBuf(static_cast<size_t>(offsetData64), 0);

            VdiHeader hdr{};
            std::memcpy(hdr.text, VDI_TEXT_SIGNATURE, std::strlen(VDI_TEXT_SIGNATURE));
            hdr.signature = VDI_IMAGE_SIGNATURE;
            hdr.version = VDI_VERSION_1_1;
            hdr.headerSize = sizeof(hdr);
            hdr.imageType = static_cast<uint32_t>(VdiImageType::NormalDynamic);
            hdr.offsetBlocks = 512U;
            hdr.offsetData = static_cast<uint32_t>(offsetData64);
            hdr.sectorSize = 512U;
            hdr.diskSize = virtualSizeBytes;
            hdr.blockSize = blockSize;
            hdr.totalBlocks = totalBlocks;
            hdr.allocatedBlocks = 0U;
            std::memcpy(initBuf.data(), &hdr, sizeof(hdr));
            std::memset(initBuf.data() + 512U, 0xFF, static_cast<size_t>(batBytes));
            return writeAll(initBuf);
        }

        case VirtualDiskFormat::VmdkSparse: {
            const uint32_t grainBytes = (blockOrClusterSize != 0U) ? blockOrClusterSize : (64U * 1024U);
            if (grainBytes < 512U || (grainBytes % 512U) != 0U || !detail::IsPowerOfTwo(grainBytes / 512U)) {
                if (outError) *outError = "Invalid VMDK grain size";
                return false;
            }
            const uint64_t capacitySectors = virtualSizeBytes / 512ULL;
            const uint64_t grainSectors = grainBytes / 512ULL;
            const uint32_t numGtes = (grainBytes <= 8192U) ? 8U : 512U;
            const uint64_t totalGrains = (capacitySectors + grainSectors - 1ULL) / grainSectors;
            const uint64_t totalGts = (totalGrains + numGtes - 1ULL) / numGtes;
            uint64_t gdPaddedBytes = 0;
            if (!detail::AlignUp(totalGts * sizeof(uint32_t), 512ULL, gdPaddedBytes)) {
                return false;
            }
            const uint64_t gdSector = 4ULL;
            const uint64_t initBytes = (gdSector * 512ULL) + gdPaddedBytes;
            std::vector<uint8_t> initBuf(static_cast<size_t>(initBytes), 0);

            VmdkSparseHeader hdr{};
            hdr.magicNumber = VMDK_SPARSE_MAGIC;
            hdr.version = 1U;
            hdr.flags = 3U;
            hdr.capacity = capacitySectors;
            hdr.grainSize = grainSectors;
            hdr.numGTEsPerGT = numGtes;
            hdr.gdOffset = gdSector;
            hdr.overHead = initBytes / 512ULL;
            hdr.singleEndLineChar = '\n';
            hdr.nonEndLineChar = ' ';
            hdr.doubleEndLineChar1 = '\r';
            hdr.doubleEndLineChar2 = '\n';
            std::memcpy(initBuf.data(), &hdr, sizeof(hdr));
            return writeAll(initBuf);
        }

        case VirtualDiskFormat::Qcow2: {
            const uint32_t clusterSize = (blockOrClusterSize != 0U) ? blockOrClusterSize : (64U * 1024U);
            if (clusterSize < 512U || clusterSize > (2U * 1024U * 1024U) || !detail::IsPowerOfTwo(clusterSize)) {
                if (outError) *outError = "Invalid QCOW2 cluster size";
                return false;
            }
            uint32_t clusterBits = 0;
            uint32_t tmp = clusterSize;
            while (tmp > 1U) { tmp >>= 1U; ++clusterBits; }

            std::vector<uint8_t> initBuf(static_cast<size_t>(clusterSize) * 2U, 0);
            Qcow2Header hdr{};
            hdr.magic = SwapBe32(QCOW2_MAGIC);
            hdr.version = SwapBe32(3U);
            hdr.clusterBits = SwapBe32(clusterBits);
            hdr.size = SwapBe64(virtualSizeBytes);
            hdr.cryptMethod = 0U;
            hdr.l1Size = SwapBe32(1U);
            hdr.l1TableOffset = SwapBe64(static_cast<uint64_t>(clusterSize));
            std::memcpy(initBuf.data(), &hdr, sizeof(hdr));
            return writeAll(initBuf);
        }

        default:
            if (outError) *outError = "Unsupported target VirtualDiskFormat for creation";
            return false;
    }
}

inline bool ConvertVirtualDisk(const std::filesystem::path& srcPath,
                               const std::filesystem::path& dstPath,
                               VirtualDiskFormat dstFormat,
                               std::string* outError = nullptr,
                               uint32_t dstBlockOrClusterSize = 0U) {
    auto src = OpenVirtualDisk(srcPath, outError, false);
    if (!src) return false;

    const uint64_t virtualSize = src->GetVirtualSize();
    if (!CreateEmptyVirtualDisk(dstPath, dstFormat, virtualSize, outError, dstBlockOrClusterSize)) {
        return false;
    }

    auto dst = OpenVirtualDisk(dstPath, outError, true);
    if (!dst) return false;

    const bool preserveSparseHoles =
        (dstFormat == VirtualDiskFormat::VhdDynamic ||
         dstFormat == VirtualDiskFormat::VhdxDynamic ||
         dstFormat == VirtualDiskFormat::VdiDynamic ||
         dstFormat == VirtualDiskFormat::VmdkSparse ||
         dstFormat == VirtualDiskFormat::Qcow2);

    constexpr size_t kChunkBytes = 65536U;
    std::vector<uint8_t> buf(kChunkBytes, 0);
    uint64_t offset = 0;
    while (offset < virtualSize) {
        const size_t step = static_cast<size_t>(std::min<uint64_t>(kChunkBytes, virtualSize - offset));
        if (!src->ReadBytes(offset, step, buf.data())) {
            if (outError) *outError = "ReadBytes failed during virtual disk conversion";
            return false;
        }
        bool isAllZero = false;
        if (preserveSparseHoles) {
            isAllZero = true;
            for (size_t i = 0; i < step; ++i) {
                if (buf[i] != 0U) { isAllZero = false; break; }
            }
        }
        if (!isAllZero) {
            if (!dst->WriteBytes(offset, step, buf.data())) {
                if (outError) *outError = "WriteBytes failed during virtual disk conversion";
                return false;
            }
        }
        offset += step;
    }

    if (!dst->Flush()) {
        if (outError) *outError = "Flush failed after virtual disk conversion";
        return false;
    }
    dst->Close();
    src->Close();
    return true;
}

} // namespace titanhub::vhd
