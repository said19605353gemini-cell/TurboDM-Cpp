#pragma once

#include "models.hpp"
#include <string>
#include <vector>

namespace turbodm::diag {

void ConfigureBaseDirectory(const std::string& baseDirUtf8);
std::string GetLogsDirectory();
std::string GetDumpsDirectory();
std::string GetCurrentLogFilePath();
std::string GetLastFailureDumpPath();

void Log(const std::string& category, const std::string& message);
void LogItem(DownloadItem* item, const std::string& category, const std::string& message);

std::string DescribeCookie(const std::string& cookie);
std::string SanitizeCommandArgs(const std::vector<std::string>& args);

std::string BuildItemDumpText(
    const DownloadItem& item,
    const AppSettings& settings,
    const std::string& reason = "");

std::string WriteFailureDump(
    DownloadItem& item,
    const AppSettings& settings,
    const std::string& reason = "");

} // namespace turbodm::diag
