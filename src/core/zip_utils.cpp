#include "zip_utils.hpp"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <windows.h>
#include <algorithm>
#include <array>
#include <cstring>

namespace turbodm::zip {

namespace {

uint16_t ReadU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t bytePos = 0;
    uint32_t bitBuf = 0;
    int bitCount = 0;

    bool EnsureBits(int n) {
        while (bitCount < n) {
            if (bytePos >= size) return false;
            bitBuf |= static_cast<uint32_t>(data[bytePos++]) << bitCount;
            bitCount += 8;
        }
        return true;
    }

    bool ReadBits(int n, uint32_t& out) {
        if (!EnsureBits(n)) return false;
        out = bitBuf & ((1U << n) - 1U);
        bitBuf >>= n;
        bitCount -= n;
        return true;
    }

    void AlignToByte() {
        int discard = bitCount & 7;
        bitBuf >>= discard;
        bitCount -= discard;
    }

    bool ReadAlignedBytes(uint8_t* dst, size_t n) {
        AlignToByte();
        while (n > 0 && bitCount >= 8) {
            *dst++ = static_cast<uint8_t>(bitBuf & 0xFF);
            bitBuf >>= 8;
            bitCount -= 8;
            --n;
        }
        if (bytePos + n > size) return false;
        if (n > 0) {
            std::memcpy(dst, data + bytePos, n);
            bytePos += n;
        }
        return true;
    }
};

struct HuffTree {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<int> symbols;

    bool Build(const int* lengths, int numSyms) {
        count.fill(0);
        int maxLen = 0;
        for (int i = 0; i < numSyms; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits) return false;
            if (lengths[i] > 0) {
                ++count[lengths[i]];
                if (lengths[i] > maxLen) maxLen = lengths[i];
            }
        }
        if (maxLen == 0) return true;

        std::array<int, kMaxBits + 1> offsets{};
        int sum = 0;
        for (int bits = 1; bits <= kMaxBits; ++bits) {
            offsets[bits] = sum;
            sum += count[bits];
        }
        symbols.assign(sum, 0);
        for (int sym = 0; sym < numSyms; ++sym) {
            if (lengths[sym] != 0)
                symbols[offsets[lengths[sym]]++] = sym;
        }
        return true;
    }

    bool Decode(BitReader& br, int& symOut) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t bit = 0;
            if (!br.ReadBits(1, bit)) return false;
            code |= static_cast<int>(bit);
            int c = count[len];
            if (code - c < first) {
                symOut = symbols[index + (code - first)];
                return true;
            }
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

} // namespace

bool InflateRaw(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& dst, size_t expectedSizeHint) {
    dst.clear();
    if (expectedSizeHint > 0 && expectedSizeHint < (1ULL << 30))
        dst.reserve(expectedSizeHint);

    static constexpr int kLenBase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static constexpr int kLenExtra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static constexpr int kDistBase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static constexpr int kDistExtra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static constexpr int kClOrder[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    BitReader br{ src, srcLen };
    uint32_t bfinal = 0;

    do {
        uint32_t btype = 0;
        if (!br.ReadBits(1, bfinal) || !br.ReadBits(2, btype))
            return false;

        if (btype == 0) {
            uint8_t hdr[4]{};
            if (!br.ReadAlignedBytes(hdr, 4)) return false;
            uint16_t len = ReadU16(hdr);
            uint16_t nlen = ReadU16(hdr + 2);
            if (static_cast<uint16_t>(len ^ 0xFFFF) != nlen) return false;
            size_t oldSize = dst.size();
            dst.resize(oldSize + len);
            if (!br.ReadAlignedBytes(dst.data() + oldSize, len)) return false;
        } else if (btype == 1 || btype == 2) {
            HuffTree litTree, distTree;
            if (btype == 1) {
                std::array<int, 288> litLens{};
                std::array<int, 32> distLens{};
                for (int i = 0; i <= 143; ++i) litLens[i] = 8;
                for (int i = 144; i <= 255; ++i) litLens[i] = 9;
                for (int i = 256; i <= 279; ++i) litLens[i] = 7;
                for (int i = 280; i <= 287; ++i) litLens[i] = 8;
                distLens.fill(5);
                if (!litTree.Build(litLens.data(), 288) || !distTree.Build(distLens.data(), 32))
                    return false;
            } else {
                uint32_t hlitRaw = 0, hdistRaw = 0, hclenRaw = 0;
                if (!br.ReadBits(5, hlitRaw) || !br.ReadBits(5, hdistRaw) || !br.ReadBits(4, hclenRaw))
                    return false;
                int hlit = static_cast<int>(hlitRaw) + 257;
                int hdist = static_cast<int>(hdistRaw) + 1;
                int hclen = static_cast<int>(hclenRaw) + 4;
                if (hlit > 286 || hdist > 30) return false;

                std::array<int, 19> clLens{};
                for (int i = 0; i < hclen; ++i) {
                    uint32_t v = 0;
                    if (!br.ReadBits(3, v)) return false;
                    clLens[kClOrder[i]] = static_cast<int>(v);
                }
                HuffTree clTree;
                if (!clTree.Build(clLens.data(), 19)) return false;

                std::vector<int> combined(hlit + hdist, 0);
                int idx = 0;
                while (idx < hlit + hdist) {
                    int sym = 0;
                    if (!clTree.Decode(br, sym)) return false;
                    if (sym < 16) {
                        combined[idx++] = sym;
                    } else {
                        int rep = 0;
                        int val = 0;
                        uint32_t extra = 0;
                        if (sym == 16) {
                            if (idx == 0 || !br.ReadBits(2, extra)) return false;
                            val = combined[idx - 1];
                            rep = 3 + static_cast<int>(extra);
                        } else if (sym == 17) {
                            if (!br.ReadBits(3, extra)) return false;
                            rep = 3 + static_cast<int>(extra);
                        } else if (sym == 18) {
                            if (!br.ReadBits(7, extra)) return false;
                            rep = 11 + static_cast<int>(extra);
                        } else {
                            return false;
                        }
                        if (idx + rep > hlit + hdist) return false;
                        for (int r = 0; r < rep; ++r) combined[idx++] = val;
                    }
                }
                if (!litTree.Build(combined.data(), hlit) || !distTree.Build(combined.data() + hlit, hdist))
                    return false;
            }

            while (true) {
                int sym = 0;
                if (!litTree.Decode(br, sym)) return false;
                if (sym < 256) {
                    dst.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int lenIdx = sym - 257;
                    if (lenIdx < 0 || lenIdx >= 29) return false;
                    uint32_t extraL = 0;
                    if (kLenExtra[lenIdx] > 0 && !br.ReadBits(kLenExtra[lenIdx], extraL))
                        return false;
                    int matchLen = kLenBase[lenIdx] + static_cast<int>(extraL);

                    int distSym = 0;
                    if (!distTree.Decode(br, distSym)) return false;
                    if (distSym < 0 || distSym >= 30) return false;
                    uint32_t extraD = 0;
                    if (kDistExtra[distSym] > 0 && !br.ReadBits(kDistExtra[distSym], extraD))
                        return false;
                    size_t dist = static_cast<size_t>(kDistBase[distSym]) + extraD;
                    if (dist == 0 || dist > dst.size()) return false;

                    for (int k = 0; k < matchLen; ++k) {
                        uint8_t b = dst[dst.size() - dist];
                        dst.push_back(b);
                    }
                }
            }
        } else {
            return false;
        }
    } while (!bfinal);

    return true;
}

bool ExtractMatchingBasenamesFromZip(
    const std::wstring& zipPath,
    const std::vector<std::string>& targetBaseNames,
    const std::wstring& destDir,
    std::string* errOut) {

    auto setErr = [&](const std::string& msg) {
        if (errOut) *errOut = msg;
        return false;
    };

    HANDLE hFile = CreateFileW(zipPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE)
        return setErr("ZIP dosyasi acilamadi.");

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < 22) {
        CloseHandle(hFile);
        return setErr("Gecersiz ZIP boyutu.");
    }

    auto readAt = [&](uint64_t offset, uint8_t* buf, DWORD len) -> bool {
        LARGE_INTEGER li{};
        li.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) return false;
        DWORD total = 0;
        while (total < len) {
            DWORD got = 0;
            if (!ReadFile(hFile, buf + total, len - total, &got, nullptr) || got == 0) return false;
            total += got;
        }
        return true;
    };

    // Locate End of Central Directory (last 64KB + 22 bytes)
    uint64_t tailSize = static_cast<uint64_t>(std::min<LONGLONG>(fileSize.QuadPart, 65536 + 22));
    uint64_t tailOff = static_cast<uint64_t>(fileSize.QuadPart) - tailSize;
    std::vector<uint8_t> tail(static_cast<size_t>(tailSize));
    if (!readAt(tailOff, tail.data(), static_cast<DWORD>(tailSize))) {
        CloseHandle(hFile);
        return setErr("ZIP sonu okunamadi.");
    }

    int eocdPos = -1;
    for (int i = static_cast<int>(tailSize) - 22; i >= 0; --i) {
        if (tail[i] == 0x50 && tail[i + 1] == 0x4B && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
            eocdPos = i;
            break;
        }
    }
    if (eocdPos < 0) {
        CloseHandle(hFile);
        return setErr("ZIP merkez dizini bulunamadi.");
    }

    uint32_t cdSize = ReadU32(tail.data() + eocdPos + 12);
    uint32_t cdOff = ReadU32(tail.data() + eocdPos + 16);
    if (static_cast<uint64_t>(cdOff) + cdSize > static_cast<uint64_t>(fileSize.QuadPart)) {
        CloseHandle(hFile);
        return setErr("ZIP merkez dizini bozuk.");
    }

    std::vector<uint8_t> cd(cdSize);
    if (!readAt(cdOff, cd.data(), cdSize)) {
        CloseHandle(hFile);
        return setErr("ZIP merkez dizini okunamadi.");
    }

    win7::EnsureDirectoryRecursive(destDir);
    int extractedCount = 0;

    size_t pos = 0;
    while (pos + 46 <= cd.size()) {
        if (ReadU32(cd.data() + pos) != 0x02014B50) break;
        uint16_t method = ReadU16(cd.data() + pos + 10);
        uint32_t compSize = ReadU32(cd.data() + pos + 20);
        uint32_t uncompSize = ReadU32(cd.data() + pos + 24);
        uint16_t nameLen = ReadU16(cd.data() + pos + 28);
        uint16_t extraLen = ReadU16(cd.data() + pos + 30);
        uint16_t commentLen = ReadU16(cd.data() + pos + 32);
        uint32_t localOff = ReadU32(cd.data() + pos + 42);

        if (pos + 46 + nameLen > cd.size()) break;
        std::string fullName(reinterpret_cast<const char*>(cd.data() + pos + 46), nameLen);
        pos += 46 + nameLen + extraLen + commentLen;

        std::string baseName = str::GetFileNameFromPath(fullName);
        bool wanted = false;
        for (const auto& t : targetBaseNames) {
            if (str::EqualsIgnoreCase(baseName, t)) {
                wanted = true;
                break;
            }
        }
        if (!wanted) continue;

        uint8_t lfh[30]{};
        if (!readAt(localOff, lfh, 30) || ReadU32(lfh) != 0x04034B50) {
            CloseHandle(hFile);
            return setErr("ZIP yerel dosya basligi bozuk.");
        }
        uint16_t lNameLen = ReadU16(lfh + 26);
        uint16_t lExtraLen = ReadU16(lfh + 28);
        uint64_t dataOff = static_cast<uint64_t>(localOff) + 30 + lNameLen + lExtraLen;

        std::vector<uint8_t> raw(compSize);
        if (compSize > 0 && !readAt(dataOff, raw.data(), compSize)) {
            CloseHandle(hFile);
            return setErr("ZIP dosya verisi okunamadi.");
        }

        std::vector<uint8_t> plain;
        if (method == 0) {
            plain = std::move(raw);
        } else if (method == 8) {
            if (!InflateRaw(raw.data(), raw.size(), plain, uncompSize)) {
                CloseHandle(hFile);
                return setErr("ZIP deflate acma hatasi (" + baseName + ").");
            }
        } else {
            CloseHandle(hFile);
            return setErr("Desteklenmeyen ZIP sikistirma yontemi: " + std::to_string(method));
        }

        std::wstring dstPath = str::ToWide(str::PathCombineUtf8(str::ToUtf8(destDir), baseName));
        std::wstring tmpPath = dstPath + L".tmp";
        HANDLE hOut = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hOut == INVALID_HANDLE_VALUE) {
            CloseHandle(hFile);
            return setErr("Hedef dosya olusturulamadi: " + baseName);
        }
        size_t writtenTotal = 0;
        bool writeOk = true;
        while (writtenTotal < plain.size()) {
            DWORD chunk = static_cast<DWORD>(std::min<size_t>(plain.size() - writtenTotal, 4 * 1024 * 1024));
            DWORD got = 0;
            if (!WriteFile(hOut, plain.data() + writtenTotal, chunk, &got, nullptr) || got == 0) {
                writeOk = false;
                break;
            }
            writtenTotal += got;
        }
        CloseHandle(hOut);
        if (!writeOk || !MoveFileExW(tmpPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tmpPath.c_str());
            CloseHandle(hFile);
            return setErr("Dosya yazilamadi: " + baseName);
        }
        ++extractedCount;
    }

    CloseHandle(hFile);
    if (extractedCount == 0)
        return setErr("ZIP icinde beklenen calistirilabilir dosyalar bulunamadi.");
    return true;
}

} // namespace turbodm::zip
