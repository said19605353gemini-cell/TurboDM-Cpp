#pragma once

#include "models.hpp"
#include "segmented_engine.hpp"
#include "speed_throttler.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace turbodm {

class VideoSiteService {
public:
    static std::string GetToolsDirectory();
    static bool IsYouTubeUrl(const std::string& url);
    static bool IsKnownVideoSiteUrl(const std::string& url);

    static std::string FindJsRuntimeSpec();
    static std::string FindYtDlpExecutable(const AppSettings& settings);
    static std::string FindFfmpegExecutable(const AppSettings& settings);
    static bool IsValidWindowsExe(const std::string& path);

    static bool ShouldSendCookiesFirst(const std::string& url, const std::string& cookieHeader, const std::string& jsRuntimeSpec);
    static bool IsGenericVideoFileName(const std::string& fileName);
    static std::string AdaptFormatSelector(const std::string& selector, bool audioOnly, bool hasFfmpeg);

    static std::vector<VideoFormatInfo> CreateStandardPresets();

    struct ToolLaunch {
        bool found = false;
        std::string exePath;
        std::vector<std::string> baseArgs;
        bool isBatchShim = false;
    };

    static ToolLaunch CreateYtDlpLaunch(const AppSettings& settings);

    struct ParsedProgress {
        bool valid = false;
        double percent = 0.0;
        int64_t totalBytes = -1;
        double speedBps = 0.0;
    };

    static ParsedProgress ParseYtDlpProgressLine(const std::string& line);

    static std::string InstallYtDlp(
        const AppSettings& settings,
        const std::function<void(double)>& onProgress = nullptr,
        const std::atomic<bool>* cancel = nullptr,
        std::string* errOut = nullptr);

    static std::string InstallFfmpeg(
        const AppSettings& settings,
        const std::function<void(double)>& onProgress = nullptr,
        const std::atomic<bool>* cancel = nullptr,
        std::string* errOut = nullptr);

    static UrlProbeResult ProbeVideoPage(
        const std::string& url,
        const AppSettings& settings,
        const DownloadItem* headerTemplate,
        const std::atomic<bool>& cancel);
};

class VideoSiteDownloadEngine {
public:
    static void Download(
        DownloadItem& item,
        const AppSettings& settings,
        SpeedThrottler& globalThrottler,
        SpeedThrottler& itemThrottler,
        const std::function<void(const DownloadItem&)>& onProgress,
        const std::shared_ptr<LiveDownloadControl>& control,
        std::mutex& itemStateMtx);
};

} // namespace turbodm
