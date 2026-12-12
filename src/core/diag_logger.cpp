#include "diag_logger.hpp"
#include "category_classifier.hpp"
#include "str_utils.hpp"
#include "video_site.hpp"
#include "win7_compat.hpp"

#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <sstream>

namespace turbodm::diag {

namespace {

std::mutex g_fileMtx;
std::string g_baseDir;
bool g_prunedSession = false;

std::string EffectiveBaseDirLocked() {
    if (g_baseDir.empty())
        g_baseDir = str::ToUtf8(win7::GetLocalAppDataTurboDir());
    return g_baseDir;
}

std::string TodayCompact() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%04u%02u%02u", st.wYear, st.wMonth, st.wDay);
    return buf;
}

void AppendFileUtf8Locked(const std::string& filePath, const std::string& text) {
    HANDLE h = CreateFileW(str::ToWide(filePath).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(h);
}

void WriteFileUtf8Locked(const std::string& filePath, const std::string& text) {
    HANDLE h = CreateFileW(str::ToWide(filePath).c_str(), GENERIC_WRITE, FILE_SHARE_READ,
        nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(h);
}

std::vector<std::string> ReadLogTailLocked(const std::string& logPath, size_t maxLines) {
    HANDLE h = CreateFileW(str::ToWide(logPath).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};

    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    DWORD toRead = static_cast<DWORD>(std::min<LONGLONG>(sz.QuadPart, 64 * 1024));
    if (sz.QuadPart > toRead) {
        LARGE_INTEGER off{};
        off.QuadPart = sz.QuadPart - toRead;
        SetFilePointerEx(h, off, nullptr, FILE_BEGIN);
    }
    std::string buf(toRead, '\0');
    DWORD got = 0;
    ReadFile(h, buf.data(), toRead, &got, nullptr);
    CloseHandle(h);
    buf.resize(got);

    auto lines = str::SplitLines(buf);
    if (lines.size() > maxLines) {
        lines.erase(lines.begin(), lines.begin() + static_cast<ptrdiff_t>(lines.size() - maxLines));
    }
    return lines;
}

void WriteLogLine(const std::string& line) {
    std::lock_guard<std::mutex> lk(g_fileMtx);
    std::string logsDir = str::PathCombineUtf8(EffectiveBaseDirLocked(), "Logs");
    win7::EnsureDirectoryRecursive(str::ToWide(logsDir));
    if (!g_prunedSession) g_prunedSession = true;
    std::string filePath = str::PathCombineUtf8(logsDir, "turbodm-" + TodayCompact() + ".log");
    AppendFileUtf8Locked(filePath, line + "\r\n");
}

std::string DescribePath(const std::string& p) {
    if (p.empty()) return "<NOT FOUND>";
    DWORD attr = GetFileAttributesW(str::ToWide(p).c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) ? (p + " (Exists=True)") : (p + " (Exists=False)");
}

} // namespace

void ConfigureBaseDirectory(const std::string& baseDirUtf8) {
    std::lock_guard<std::mutex> lk(g_fileMtx);
    g_baseDir = str::Trim(baseDirUtf8);
    g_prunedSession = false;
}

std::string GetLogsDirectory() {
    std::lock_guard<std::mutex> lk(g_fileMtx);
    return str::PathCombineUtf8(EffectiveBaseDirLocked(), "Logs");
}

std::string GetDumpsDirectory() {
    return str::PathCombineUtf8(GetLogsDirectory(), "dumps");
}

std::string GetCurrentLogFilePath() {
    return str::PathCombineUtf8(GetLogsDirectory(), "turbodm-" + TodayCompact() + ".log");
}

std::string GetLastFailureDumpPath() {
    return str::PathCombineUtf8(GetLogsDirectory(), "last-failure-dump.txt");
}

void Log(const std::string& category, const std::string& message) {
    WriteLogLine("[" + str::FormatNowIsoLocal() + "] [" + category + "] " + message);
}

void LogItem(DownloadItem* item, const std::string& category, const std::string& message) {
    if (item) {
        item->AppendDiagnostic("[" + str::FormatNowTimeOnly() + "] [" + category + "] " + message);
    }
    std::string shortId = (!item || item->id.empty()) ? "-" : item->id.substr(0, std::min<size_t>(8, item->id.size()));
    WriteLogLine("[" + str::FormatNowIsoLocal() + "] [" + category + "] [item:" + shortId + "] " + message);
}

std::string DescribeCookie(const std::string& cookie) {
    std::string trimmed = str::Trim(cookie);
    if (trimmed.empty()) return "none";
    auto parts = str::Split(trimmed, ';', true);
    return "present (len=" + std::to_string(cookie.size()) + ", keys=" + std::to_string(parts.size()) + ")";
}

std::string SanitizeCommandArgs(const std::vector<std::string>& args) {
    std::string out;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) out.push_back(' ');
        std::string a = args[i];
        if (str::StartsWithIgnoreCase(a, "Cookie:")) {
            a = "Cookie:<REDACTED len=" + std::to_string(a.size() - 7) + ">";
        } else if (str::StartsWithIgnoreCase(a, "Authorization:")) {
            a = "Authorization:<REDACTED>";
        } else if (str::StartsWithIgnoreCase(a, "Proxy-Authorization:")) {
            a = "Proxy-Authorization:<REDACTED>";
        }
        if (a.find(' ') != std::string::npos) out += "\"" + a + "\"";
        else out += a;
    }
    return out;
}

std::string BuildItemDumpText(const DownloadItem& item, const AppSettings& settings, const std::string& reason) {
    auto os = win7::GetRealOsVersion();
    std::string ytDlp = VideoSiteService::FindYtDlpExecutable(settings);
    std::string ffmpeg = VideoSiteService::FindFfmpegExecutable(settings);
    std::string js = VideoSiteService::FindJsRuntimeSpec();

    std::ostringstream sb;
    sb << "================================================================================\r\n";
    sb << "TURBODM C++ PINPOINT HATA / TANI DOKUMU (DIAGNOSTIC DUMP)\r\n";
    sb << "================================================================================\r\n";
    sb << "GeneratedLocal   : " << str::FormatNowIsoLocal() << "\r\n";
    sb << "Reason           : " << (reason.empty() ? (item.status == DownloadStatus::Error ? "DownloadError" : "ManualSnapshot") : reason) << "\r\n\r\n";

    sb << "--- [1] ORTAM & ARACLAR (ENVIRONMENT & TOOLS) ---\r\n";
    sb << "AppVersion       : " << win7::kAppVersion << " (C++20 Native Win32)\r\n";
    sb << "OS               : " << str::ToUtf8(os.description) << "\r\n";
    sb << "ProcessPath      : " << str::ToUtf8(win7::GetExecutablePath()) << "\r\n";
    sb << "ToolsDirectory   : " << VideoSiteService::GetToolsDirectory() << "\r\n";
    sb << "LogsDirectory    : " << GetLogsDirectory() << "\r\n";
    sb << "yt-dlp           : " << DescribePath(ytDlp) << "\r\n";
    sb << "ffmpeg           : " << DescribePath(ffmpeg) << "\r\n";
    sb << "JS Runtime       : " << (js.empty() ? "<NONE FOUND>" : js) << "\r\n";
    sb << "ConnectTimeout   : " << settings.connectTimeoutSeconds << "s | MaxRetries: " << settings.maxRetries << "\r\n\r\n";

    sb << "--- [2] INDIRME OGESI DURUMU (ITEM STATE) ---\r\n";
    sb << "Id               : " << item.id << "\r\n";
    sb << "Status           : " << classify::StatusName(item.status) << "\r\n";
    sb << "TransientDetail  : " << (item.transientStatusDetail.empty() ? "<none>" : item.transientStatusDetail) << "\r\n";
    sb << "ErrorMessage     : " << (item.errorMessage.empty() ? "<none>" : item.errorMessage) << "\r\n";
    sb << "Url              : " << item.url << "\r\n";
    sb << "FinalUrl         : " << (item.finalUrl.empty() ? "<same>" : item.finalUrl) << "\r\n";
    sb << "FileName         : " << item.fileName << "\r\n";
    sb << "SaveDirectory    : " << item.saveDirectory << "\r\n";
    sb << "DestinationPath  : " << DescribePath(item.DestinationPath()) << "\r\n";
    sb << "TempPartPath     : " << DescribePath(item.tempPartPath) << "\r\n";
    sb << "IsVideoPage      : " << (item.isVideoPage ? "true" : "false")
       << " | IsHlsStream: " << (item.isHlsStream ? "true" : "false")
       << " | AudioOnly: " << (item.audioOnly ? "true" : "false") << "\r\n";
    sb << "Progress         : " << item.downloadedBytes << " / " << item.totalBytes << " bytes (" << item.ProgressPercent() << "%)\r\n";
    sb << "IsResumable      : " << (item.isResumable ? "true" : "false")
       << " | MaxConnections: " << item.maxConnections << " | SpeedLimit: " << item.speedLimitBytesPerSec << "\r\n";
    sb << "CookieHeader     : " << DescribeCookie(item.cookieHeader) << "\r\n\r\n";

    sb << "--- [3] SEGMENT TABLOSU ---\r\n";
    if (item.segments.empty()) {
        sb << "<no segments>\r\n";
    } else {
        size_t lim = std::min<size_t>(64, item.segments.size());
        for (size_t i = 0; i < lim; ++i) {
            const auto& s = item.segments[i];
            sb << "  #" << s.index << " Range=[" << s.startByte << ".." << s.endByte
               << "] Downloaded=" << s.downloadedBytes
               << " Status=" << classify::SegmentStatusName(s.status)
               << " Err=" << (s.lastError.empty() ? "-" : s.lastError) << "\r\n";
        }
    }
    sb << "\r\n--- [4] ISLEM ADIM LOGU (ITEM DIAGNOSTIC TRACE) ---\r\n";
    if (item.diagnosticTrace.empty()) {
        sb << "<no item trace entries>\r\n";
    } else {
        for (const auto& line : item.diagnosticTrace) sb << line << "\r\n";
    }
    sb << "\r\n--- [5] GENEL LOG SONU ---\r\n";
    {
        std::lock_guard<std::mutex> lk(g_fileMtx);
        std::string curLog = str::PathCombineUtf8(str::PathCombineUtf8(EffectiveBaseDirLocked(), "Logs"),
            "turbodm-" + TodayCompact() + ".log");
        for (const auto& t : ReadLogTailLocked(curLog, 50))
            sb << t << "\r\n";
    }
    return sb.str();
}

std::string WriteFailureDump(DownloadItem& item, const AppSettings& settings, const std::string& reason) {
    std::string text = BuildItemDumpText(item, settings, reason);
    std::string shortId = item.id.empty() ? "unknown" : item.id.substr(0, std::min<size_t>(8, item.id.size()));
    std::string fname = "fail_" + str::FormatNowCompactStamp() + "_" + shortId + ".txt";

    std::lock_guard<std::mutex> lk(g_fileMtx);
    std::string logsDir = str::PathCombineUtf8(EffectiveBaseDirLocked(), "Logs");
    std::string dumpsDir = str::PathCombineUtf8(logsDir, "dumps");
    win7::EnsureDirectoryRecursive(str::ToWide(dumpsDir));

    std::string fullPath = str::PathCombineUtf8(dumpsDir, fname);
    WriteFileUtf8Locked(fullPath, text);
    WriteFileUtf8Locked(str::PathCombineUtf8(logsDir, "last-failure-dump.txt"), text);
    item.lastDumpPath = fullPath;
    return fullPath;
}

} // namespace turbodm::diag
