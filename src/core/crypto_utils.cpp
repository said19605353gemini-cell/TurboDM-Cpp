#include "crypto_utils.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <cstdio>

namespace turbodm::crypto {

namespace {

std::string BytesToHexLower(const uint8_t* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

} // namespace

std::string NewUuidHex() {
    uint8_t buf[16]{};
    if (BCryptGenRandom(nullptr, buf, sizeof(buf), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        ULONGLONG t = GetTickCount64();
        LARGE_INTEGER qpc{};
        QueryPerformanceCounter(&qpc);
        memcpy(buf, &t, 8);
        memcpy(buf + 8, &qpc.QuadPart, 8);
    }
    buf[6] = (buf[6] & 0x0F) | 0x40;
    buf[8] = (buf[8] & 0x3F) | 0x80;
    return BytesToHexLower(buf, sizeof(buf));
}

FileChecksums ComputeFileChecksums(const std::wstring& filePath, const std::atomic<bool>* cancel) {
    FileChecksums res;
    HANDLE hFile = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return res;

    BCRYPT_ALG_HANDLE hMd5Alg = nullptr, hShaAlg = nullptr;
    BCRYPT_HASH_HANDLE hMd5 = nullptr, hSha = nullptr;
    DWORD md5ObjLen = 0, shaObjLen = 0, md5Len = 0, shaLen = 0, cbData = 0;

    auto cleanup = [&]() {
        if (hMd5) BCryptDestroyHash(hMd5);
        if (hSha) BCryptDestroyHash(hSha);
        if (hMd5Alg) BCryptCloseAlgorithmProvider(hMd5Alg, 0);
        if (hShaAlg) BCryptCloseAlgorithmProvider(hShaAlg, 0);
        CloseHandle(hFile);
    };

    if (BCryptOpenAlgorithmProvider(&hMd5Alg, BCRYPT_MD5_ALGORITHM, nullptr, 0) != 0 ||
        BCryptOpenAlgorithmProvider(&hShaAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        cleanup();
        return res;
    }

    if (BCryptGetProperty(hMd5Alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&md5ObjLen), sizeof(md5ObjLen), &cbData, 0) != 0 ||
        BCryptGetProperty(hMd5Alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&md5Len), sizeof(md5Len), &cbData, 0) != 0 ||
        BCryptGetProperty(hShaAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&shaObjLen), sizeof(shaObjLen), &cbData, 0) != 0 ||
        BCryptGetProperty(hShaAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&shaLen), sizeof(shaLen), &cbData, 0) != 0) {
        cleanup();
        return res;
    }

    std::vector<uint8_t> md5Obj(md5ObjLen), shaObj(shaObjLen);
    if (BCryptCreateHash(hMd5Alg, &hMd5, md5Obj.data(), md5ObjLen, nullptr, 0, 0) != 0 ||
        BCryptCreateHash(hShaAlg, &hSha, shaObj.data(), shaObjLen, nullptr, 0, 0) != 0) {
        cleanup();
        return res;
    }

    std::vector<uint8_t> buf(128 * 1024);
    DWORD bytesRead = 0;
    while (ReadFile(hFile, buf.data(), static_cast<DWORD>(buf.size()), &bytesRead, nullptr) && bytesRead > 0) {
        if (cancel && cancel->load()) {
            cleanup();
            return res;
        }
        BCryptHashData(hMd5, buf.data(), bytesRead, 0);
        BCryptHashData(hSha, buf.data(), bytesRead, 0);
    }

    std::vector<uint8_t> md5Digest(md5Len), shaDigest(shaLen);
    if (BCryptFinishHash(hMd5, md5Digest.data(), md5Len, 0) == 0 &&
        BCryptFinishHash(hSha, shaDigest.data(), shaLen, 0) == 0) {
        res.md5 = BytesToHexLower(md5Digest.data(), md5Digest.size());
        res.sha256 = BytesToHexLower(shaDigest.data(), shaDigest.size());
        res.ok = true;
    }

    cleanup();
    return res;
}

bool DecryptAes128CbcPkcs7(
    const std::vector<uint8_t>& cipher,
    const std::vector<uint8_t>& key16,
    const std::vector<uint8_t>& iv16,
    std::vector<uint8_t>& plainOut) {
    if (key16.size() != 16 || iv16.size() != 16) return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    DWORD keyObjLen = 0, cbData = 0;

    auto cleanup = [&]() {
        if (hKey) BCryptDestroyKey(hKey);
        if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
    };

    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) {
        cleanup();
        return false;
    }

    if (BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE,
            reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
            sizeof(BCRYPT_CHAIN_MODE_CBC), 0) != 0) {
        cleanup();
        return false;
    }

    if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&keyObjLen), sizeof(keyObjLen), &cbData, 0) != 0) {
        cleanup();
        return false;
    }

    std::vector<uint8_t> keyObj(keyObjLen);
    if (BCryptGenerateSymmetricKey(hAlg, &hKey, keyObj.data(), keyObjLen,
            const_cast<PUCHAR>(key16.data()), static_cast<ULONG>(key16.size()), 0) != 0) {
        cleanup();
        return false;
    }

    std::vector<uint8_t> ivCopy = iv16;
    ULONG plainLen = 0;
    if (BCryptDecrypt(hKey,
            const_cast<PUCHAR>(cipher.data()), static_cast<ULONG>(cipher.size()),
            nullptr, ivCopy.data(), static_cast<ULONG>(ivCopy.size()),
            nullptr, 0, &plainLen, BCRYPT_BLOCK_PADDING) != 0) {
        cleanup();
        return false;
    }

    plainOut.resize(plainLen);
    ivCopy = iv16;
    ULONG actualLen = 0;
    bool ok = (BCryptDecrypt(hKey,
        const_cast<PUCHAR>(cipher.data()), static_cast<ULONG>(cipher.size()),
        nullptr, ivCopy.data(), static_cast<ULONG>(ivCopy.size()),
        plainOut.data(), plainLen, &actualLen, BCRYPT_BLOCK_PADDING) == 0);
    if (ok) plainOut.resize(actualLen);
    cleanup();
    return ok;
}

} // namespace turbodm::crypto
