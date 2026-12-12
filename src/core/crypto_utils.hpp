#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace turbodm::crypto {

struct FileChecksums {
    bool ok = false;
    std::string md5;
    std::string sha256;
};

std::string NewUuidHex();

FileChecksums ComputeFileChecksums(const std::wstring& filePath, const std::atomic<bool>* cancel = nullptr);

bool DecryptAes128CbcPkcs7(
    const std::vector<uint8_t>& cipher,
    const std::vector<uint8_t>& key16,
    const std::vector<uint8_t>& iv16,
    std::vector<uint8_t>& plainOut);

} // namespace turbodm::crypto
