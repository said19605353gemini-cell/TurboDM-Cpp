#pragma once

#include "models.hpp"
#include <string>

namespace turbodm::classify {

DownloadCategory Classify(const std::string& fileName, const std::string& contentType = "");
std::string GetExtensionForMime(const std::string& contentType);
std::string SanitizeFileName(const std::string& name);
std::string MakeUniqueFilePath(const std::string& directory, const std::string& fileName);

std::string FormatBytes(int64_t bytes);
std::string FormatSpeed(double bytesPerSec);
std::string FormatDurationSeconds(int64_t seconds);

std::string StatusName(DownloadStatus s, AppLanguage lang = AppLanguage::Turkish);
std::string SegmentStatusName(SegmentStatus s, AppLanguage lang = AppLanguage::Turkish);
std::string CategoryName(DownloadCategory c, AppLanguage lang = AppLanguage::Turkish);

} // namespace turbodm::classify
