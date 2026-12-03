#pragma once

#include <vector>
#include <span>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <array>
#include <algorithm>

namespace titanhub {

class CompressionEngine {
public:
    static bool IsAllZero(std::span<const uint8_t> src) noexcept {
        const size_t u64Count = src.size() / sizeof(uint64_t);
        for (size_t i = 0; i < u64Count; ++i) {
            uint64_t word = 0;
            std::memcpy(&word, src.data() + i * sizeof(uint64_t), sizeof(word));
            if (word != 0) return false;
        }
        for (size_t i = u64Count * sizeof(uint64_t); i < src.size(); ++i) {
            if (src[i] != 0) return false;
        }
        return true;
    }

    static size_t CompressRLE(std::span<const uint8_t> src, std::vector<uint8_t>& dst) {
        dst.clear();
        if (src.empty()) return 0;

        if (IsAllZero(src)) {
            dst.push_back(0xFF);
            const uint64_t sz = src.size();
            for (size_t i = 0; i < 8; ++i) {
                dst.push_back(static_cast<uint8_t>((sz >> (i * 8)) & 0xFF));
            }
            return dst.size();
        }

        size_t i = 0;
        while (i < src.size()) {
            uint8_t val = src[i];
            size_t run = 1;
            while (i + run < src.size() && src[i + run] == val && run < 255) {
                ++run;
            }
            dst.push_back(static_cast<uint8_t>(run));
            dst.push_back(val);
            i += run;
        }
        return dst.size();
    }

    static bool DecompressRLE(std::span<const uint8_t> src, std::span<uint8_t> dst) noexcept {
        if (src.empty()) return dst.empty();
        if (src[0] == 0xFF && src.size() == 9) {
            uint64_t encodedSize = 0;
            for (size_t i = 0; i < 8; ++i) {
                encodedSize |= (static_cast<uint64_t>(src[1 + i]) << (i * 8));
            }
            if (encodedSize != dst.size()) return false;
            if (!dst.empty()) {
                std::memset(dst.data(), 0, dst.size());
            }
            return true;
        }

        if ((src.size() % 2) != 0) return false;

        size_t srcIdx = 0;
        size_t dstIdx = 0;
        while (srcIdx + 1 < src.size()) {
            const uint8_t run = src[srcIdx++];
            const uint8_t val = src[srcIdx++];
            if (run == 0 || static_cast<size_t>(run) > dst.size() - dstIdx) {
                return false;
            }
            std::memset(dst.data() + dstIdx, val, run);
            dstIdx += run;
        }
        return dstIdx == dst.size();
    }

    static size_t CompressLZ4(std::span<const uint8_t> src, std::vector<uint8_t>& dst) {
        dst.clear();
        const size_t srcSize = src.size();
        if (srcSize == 0) return 0;

        dst.reserve(srcSize + (srcSize / 255) + 16);

        auto emitTrailingLiterals = [&](const uint8_t* start, size_t litLen) {
            if (litLen == 0) return;
            uint8_t token = static_cast<uint8_t>(std::min(litLen, size_t(15)) << 4);
            dst.push_back(token);
            if (litLen >= 15) {
                size_t rem = litLen - 15;
                while (rem >= 255) {
                    dst.push_back(255);
                    rem -= 255;
                }
                dst.push_back(static_cast<uint8_t>(rem));
            }
            dst.insert(dst.end(), start, start + litLen);
        };

        // Guard against pointer underflow (ipEnd - 12) and emit small inputs safely as literals
        if (srcSize < 13) {
            emitTrailingLiterals(src.data(), srcSize);
            return dst.size();
        }

        constexpr size_t HASH_BITS = 12;
        constexpr size_t HASH_SIZE = 1 << HASH_BITS;
        std::array<ptrdiff_t, HASH_SIZE> hashTable{};
        hashTable.fill(-1);

        auto hash4 = [](const uint8_t* p) noexcept -> uint32_t {
            uint32_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            return (v * 2654435761U) >> (32 - HASH_BITS);
        };

        const uint8_t* const srcBase = src.data();
        const uint8_t* ip = srcBase;
        const uint8_t* const ipEnd = srcBase + srcSize;
        const uint8_t* const mflimit = ipEnd - 12;
        const uint8_t* const matchlimit = ipEnd - 5;
        const uint8_t* anchor = ip;

        while (ip < mflimit) {
            const uint32_t h = hash4(ip);
            const ptrdiff_t matchPos = hashTable[h];
            hashTable[h] = ip - srcBase;

            if (matchPos >= 0) {
                const uint8_t* match = srcBase + matchPos;
                const ptrdiff_t diff = ip - match;
                if (diff > 0 && diff <= 65535 && std::memcmp(ip, match, 4) == 0) {
                    const size_t litLen = static_cast<size_t>(ip - anchor);
                    size_t matchLen = 4;
                    while (ip + matchLen < matchlimit && ip[matchLen] == match[matchLen]) {
                        ++matchLen;
                    }

                    const uint16_t offset = static_cast<uint16_t>(diff);
                    const uint8_t token = static_cast<uint8_t>(
                        (std::min(litLen, size_t(15)) << 4) |
                        (std::min(matchLen - 4, size_t(15)))
                    );
                    dst.push_back(token);

                    if (litLen >= 15) {
                        size_t rem = litLen - 15;
                        while (rem >= 255) {
                            dst.push_back(255);
                            rem -= 255;
                        }
                        dst.push_back(static_cast<uint8_t>(rem));
                    }

                    dst.insert(dst.end(), anchor, anchor + litLen);

                    dst.push_back(static_cast<uint8_t>(offset & 0xFF));
                    dst.push_back(static_cast<uint8_t>((offset >> 8) & 0xFF));

                    if (matchLen - 4 >= 15) {
                        size_t rem = (matchLen - 4) - 15;
                        while (rem >= 255) {
                            dst.push_back(255);
                            rem -= 255;
                        }
                        dst.push_back(static_cast<uint8_t>(rem));
                    }

                    ip += matchLen;
                    anchor = ip;
                    continue;
                }
            }
            ip += 1;
        }

        emitTrailingLiterals(anchor, static_cast<size_t>(ipEnd - anchor));
        return dst.size();
    }

    static bool DecompressLZ4(std::span<const uint8_t> src, std::span<uint8_t> dst) noexcept {
        if (src.empty()) return dst.empty();

        const uint8_t* ip = src.data();
        const uint8_t* const ipEnd = ip + src.size();
        uint8_t* const dstBase = dst.data();
        uint8_t* op = dstBase;
        uint8_t* const opEnd = op + dst.size();

        while (ip < ipEnd) {
            const uint8_t token = *ip++;
            size_t litLen = (token >> 4) & 0x0F;
            if (litLen == 15) {
                uint8_t s = 0;
                do {
                    if (ip >= ipEnd) return false;
                    s = *ip++;
                    const size_t opRem = static_cast<size_t>(opEnd - op);
                    if (static_cast<size_t>(s) > opRem || litLen > opRem - static_cast<size_t>(s)) return false;
                    litLen += s;
                } while (s == 255);
            }

            if (litLen > static_cast<size_t>(opEnd - op) || litLen > static_cast<size_t>(ipEnd - ip)) {
                return false;
            }
            if (litLen > 0) {
                std::memcpy(op, ip, litLen);
                op += litLen;
                ip += litLen;
            }

            if (ip >= ipEnd) break;

            if (static_cast<size_t>(ipEnd - ip) < 2) return false;
            const uint16_t offset = static_cast<uint16_t>(
                static_cast<uint16_t>(ip[0]) | (static_cast<uint16_t>(ip[1]) << 8)
            );
            ip += 2;

            // Validate offset BEFORE forming (op - offset) to prevent pointer-underflow UB
            if (offset == 0 || offset > static_cast<size_t>(op - dstBase)) {
                return false;
            }

            size_t matchLen = static_cast<size_t>(token & 0x0F) + 4;
            if (matchLen == 19) {
                uint8_t s = 0;
                do {
                    if (ip >= ipEnd) return false;
                    s = *ip++;
                    const size_t opRem = static_cast<size_t>(opEnd - op);
                    if (static_cast<size_t>(s) > opRem || matchLen > opRem - static_cast<size_t>(s)) return false;
                    matchLen += s;
                } while (s == 255);
            }

            if (matchLen > static_cast<size_t>(opEnd - op)) return false;

            const uint8_t* match = op - offset;
            for (size_t i = 0; i < matchLen; ++i) {
                op[i] = match[i];
            }
            op += matchLen;
        }

        return op == opEnd;
    }
};

} // namespace titanhub
