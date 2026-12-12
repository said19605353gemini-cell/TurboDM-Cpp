#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace turbodm::zip {

// Pure C++ RFC 1951 DEFLATE decompression (no external zlib dependency)
bool InflateRaw(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& dst, size_t expectedSizeHint = 0);

// Extracts entries whose basename matches any name in targetBaseNames (case-insensitive)
// directly into destDir (flat extraction for ffmpeg.exe / ffprobe.exe).
bool ExtractMatchingBasenamesFromZip(
    const std::wstring& zipPath,
    const std::vector<std::string>& targetBaseNames,
    const std::wstring& destDir,
    std::string* errOut = nullptr);

} // namespace turbodm::zip
