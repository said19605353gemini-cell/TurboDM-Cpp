#pragma once

#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace turbodm {

enum class DownloadStatus {
    Queued = 0,
    Probing,
    Downloading,
    Merging,
    Paused,
    Completed,
    Error
};

enum class DownloadCategory {
    All = 0,
    Compressed,
    Documents,
    Music,
    Programs,
    Video,
    Other
};

enum class SegmentStatus {
    Pending = 0,
    Connecting,
    Downloading,
    Completed,
    Paused,
    Error
};

enum class DuplicateFileRule {
    AutoRename = 0,
    Overwrite,
    Ask
};

enum class PostCompletionAction {
    None = 0,
    OpenFile,
    OpenFolder,
    ExitApp,
    SleepSystem,
    ShutdownSystem
};

enum class ProxyMode {
    System = 0,
    None,
    Manual
};

enum class AppTheme {
    Dark = 0,
    Light
};

enum class AppLanguage {
    Turkish = 0,
    English
};

struct SegmentInfo {
    int index = 0;
    int64_t startByte = 0;
    int64_t endByte = -1; // -1 for open-ended single stream
    int64_t downloadedBytes = 0;
    SegmentStatus status = SegmentStatus::Pending;
    double speedBytesPerSec = 0.0;
    std::string lastError;

    int64_t TotalLength() const {
        return endByte >= startByte ? (endByte - startByte + 1) : -1;
    }

    int64_t CurrentOffset() const {
        return startByte + downloadedBytes;
    }

    int64_t RemainingBytes() const {
        if (endByte >= startByte) {
            int64_t rem = TotalLength() - downloadedBytes;
            return rem > 0 ? rem : 0;
        }
        return INT64_MAX;
    }

    double ProgressPercent() const {
        int64_t tot = TotalLength();
        if (tot <= 0) return 0.0;
        double pct = static_cast<double>(downloadedBytes) / static_cast<double>(tot) * 100.0;
        return std::clamp(pct, 0.0, 100.0);
    }
};

struct HlsVariantInfo {
    std::string url;
    int64_t bandwidth = 0;
    std::string resolution;
    std::string codecs;

    std::string DisplayName() const {
        if (resolution.empty()) return std::to_string(bandwidth / 1000) + " kbps";
        return resolution + " (" + std::to_string(bandwidth / 1000) + " kbps)";
    }
};

struct VideoFormatInfo {
    std::string formatSelector;
    std::string directUrl;
    std::string extension = "mp4";
    std::string resolution;
    int height = 0;
    int64_t estimatedBytes = -1;
    bool isAudioOnly = false;
    bool requiresFfmpeg = false;
    std::string displayName;
};

struct UrlProbeResult {
    bool success = false;
    std::string requestedUrl;
    std::string finalUrl;
    std::string fileName = "download.bin";
    int64_t totalBytes = -1;
    bool isResumable = false;
    std::string contentType;
    std::string etag;
    std::string lastModified;
    bool isHlsPlaylist = false;
    std::vector<HlsVariantInfo> hlsVariants;
    bool isVideoPage = false;
    std::string videoTitle;
    std::vector<VideoFormatInfo> videoFormats;
    bool videoToolsMissing = false;
    std::string errorMessage;
    int httpStatusCode = 0;
};

struct DownloadItem {
    std::string id;
    std::string url;
    std::string finalUrl;
    std::string fileName = "download.bin";
    std::string saveDirectory;
    std::string tempPartPath;
    DownloadCategory category = DownloadCategory::Other;

    int64_t totalBytes = -1;
    int64_t downloadedBytes = 0;
    DownloadStatus status = DownloadStatus::Queued;
    bool isResumable = false;
    int maxConnections = 8;
    int64_t speedLimitBytesPerSec = 0;

    std::string referer;
    std::string userAgent;
    std::string cookieHeader;
    std::map<std::string, std::string> customHeaders;

    std::string queueId = "main";
    std::string createdAt;
    std::string completedAt;
    PostCompletionAction completionAction = PostCompletionAction::None;

    std::string contentType;
    std::string etag;
    std::string lastModified;
    std::string errorMessage;
    std::string description;

    std::string sha256;
    std::string md5;

    bool isHlsStream = false;
    int hlsTotalSegments = 0;
    int hlsCompletedSegments = 0;

    bool isVideoPage = false;
    std::string selectedFormatSelector;
    bool audioOnly = false;

    std::vector<SegmentInfo> segments;

    // Runtime-only telemetry
    double speedBytesPerSec = 0.0;
    std::string transientStatusDetail;
    std::string lastDumpPath;
    std::vector<std::string> diagnosticTrace;

    std::string EffectiveUrl() const {
        return finalUrl.empty() ? url : finalUrl;
    }

    std::string DestinationPath() const {
        return str::PathCombineUtf8(saveDirectory, fileName);
    }

    double ProgressPercent() const {
        if (isHlsStream && hlsTotalSegments > 0) {
            return std::clamp(static_cast<double>(hlsCompletedSegments) / static_cast<double>(hlsTotalSegments) * 100.0, 0.0, 100.0);
        }
        if (totalBytes <= 0) {
            return status == DownloadStatus::Completed ? 100.0 : 0.0;
        }
        return std::clamp(static_cast<double>(downloadedBytes) / static_cast<double>(totalBytes) * 100.0, 0.0, 100.0);
    }

    int64_t EstimatedRemainingSeconds() const {
        if (speedBytesPerSec <= 1.0 || totalBytes <= 0 || downloadedBytes >= totalBytes) return -1;
        return static_cast<int64_t>((totalBytes - downloadedBytes) / speedBytesPerSec);
    }

    void AppendDiagnostic(const std::string& line) {
        diagnosticTrace.push_back(line);
        if (diagnosticTrace.size() > 350) {
            diagnosticTrace.erase(diagnosticTrace.begin());
        }
    }
};

struct DownloadQueue {
    std::string id = "main";
    std::string name = "Ana Kuyruk";
    int maxConcurrent = 3;
    bool scheduleEnabled = false;
    int startHour = 2;
    int startMinute = 0;
    int stopHour = 7;
    int stopMinute = 0;
    bool useStopTime = false;
    // Bitmask 0..6 for Sunday..Saturday matching SYSTEMTIME::wDayOfWeek
    bool activeDays[7] = { true, true, true, true, true, true, true };
    PostCompletionAction completionAction = PostCompletionAction::None;
    std::vector<std::string> itemIds;

    // Runtime only
    bool isRunning = false;
};

struct AppSettings {
    AppLanguage language = AppLanguage::Turkish;
    AppTheme theme = AppTheme::Dark;

    std::string defaultSaveDirectory;
    std::string tempDirectory;
    std::map<DownloadCategory, std::string> categoryDirectories;

    int maxConnectionsPerDownload = 8;
    int64_t globalSpeedLimitKBps = 0;
    int connectTimeoutSeconds = 25;
    int maxRetries = 5;

    bool clipboardMonitorEnabled = true;
    std::vector<std::string> monitoredExtensions = {
        ".zip", ".rar", ".7z", ".tar", ".gz", ".xz", ".iso", ".cab",
        ".exe", ".msi", ".msix", ".apk", ".dmg", ".bin",
        ".mp4", ".mkv", ".avi", ".webm", ".mov", ".flv", ".wmv", ".m3u8", ".ts",
        ".mp3", ".flac", ".wav", ".aac", ".ogg", ".m4a",
        ".pdf", ".doc", ".docx", ".xls", ".xlsx", ".ppt", ".pptx", ".epub"
    };

    bool showProgressDialog = true;
    bool autoCloseProgressDialog = false;
    bool playSoundOnComplete = true;
    bool showDropBasket = false;
    bool minimizeToTrayOnClose = true;
    bool startWithWindows = false;

    bool browserBridgeEnabled = true;
    int browserBridgePort = 49271;

    DuplicateFileRule duplicateRule = DuplicateFileRule::AutoRename;

    ProxyMode proxyMode = ProxyMode::System;
    std::string proxyHost;
    int proxyPort = 8080;
    std::string proxyUsername;
    std::string proxyPassword;

    std::string customUserAgent =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/134.0.0.0 Safari/537.36";

    bool useCategorySubfolders = true;
    std::string customYtDlpPath;
    std::string customFfmpegPath;

    static AppSettings CreateDefaults() {
        AppSettings s;
        s.defaultSaveDirectory = str::ToUtf8(win7::GetDefaultDownloadsDir());
        s.tempDirectory = str::PathCombineUtf8(str::ToUtf8(win7::GetLocalAppDataTurboDir()), "Temp");
        s.categoryDirectories = {
            { DownloadCategory::Compressed, str::PathCombineUtf8(s.defaultSaveDirectory, "Compressed") },
            { DownloadCategory::Documents,  str::PathCombineUtf8(s.defaultSaveDirectory, "Documents") },
            { DownloadCategory::Music,      str::PathCombineUtf8(s.defaultSaveDirectory, "Music") },
            { DownloadCategory::Programs,   str::PathCombineUtf8(s.defaultSaveDirectory, "Programs") },
            { DownloadCategory::Video,      str::PathCombineUtf8(s.defaultSaveDirectory, "Video") },
            { DownloadCategory::Other,      s.defaultSaveDirectory }
        };
        return s;
    }

    std::string GetTargetDirectory(DownloadCategory cat) const {
        if (useCategorySubfolders) {
            auto it = categoryDirectories.find(cat);
            if (it != categoryDirectories.end() && !it->second.empty())
                return it->second;
        }
        return defaultSaveDirectory;
    }
};

struct ExternalDownloadRequest {
    std::string url;
    std::string fileName;
    std::string referer;
    std::string userAgent;
    std::string cookie;
    std::map<std::string, std::string> headers;
    bool autoStart = false;
    std::string sourceTitle;
    bool isVideoPage = false;
    bool audioOnly = false;
    std::string preferredQuality;
};

struct ExternalGrabRequest {
    std::string pageUrl;
    std::vector<std::string> links;
};

} // namespace turbodm
