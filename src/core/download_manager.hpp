#pragma once

#include "models.hpp"
#include "segmented_engine.hpp"
#include "speed_throttler.hpp"
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace turbodm {

class DownloadManager {
public:
    explicit DownloadManager(const std::string& dataDirectory = "");
    ~DownloadManager();

    DownloadManager(const DownloadManager&) = delete;
    DownloadManager& operator=(const DownloadManager&) = delete;

    AppSettings GetSettingsSnapshot() const;
    void UpdateSettings(const AppSettings& updated);

    std::vector<DownloadItem> GetItemsSnapshot() const;
    bool TryGetItemSnapshot(const std::string& itemId, DownloadItem& out) const;
    std::vector<DownloadQueue> GetQueuesSnapshot() const;
    std::pair<int, double> GetLiveStats() const;

    SpeedThrottler& GlobalThrottler() { return globalThrottler_; }

    DownloadItem AddDownload(
        const std::string& url,
        const std::string& fileName = "",
        const std::string& saveDirectory = "",
        int maxConnections = 0,
        const std::string& queueId = "main",
        bool startImmediately = true,
        bool isHls = false,
        const std::string& referer = "",
        const std::string& userAgent = "",
        const std::string& cookie = "",
        const std::map<std::string, std::string>& customHeaders = {},
        const std::string& description = "",
        int64_t knownTotalBytes = -1,
        bool knownResumable = false,
        bool isVideoPage = false,
        const std::string& selectedFormatSelector = "",
        bool audioOnly = false);

    bool StartDownload(const std::string& itemId);
    bool PauseDownload(const std::string& itemId);
    void PauseAll();
    void ClearCompleted();
    bool DeleteDownload(const std::string& itemId, bool deleteFromDisk = false);
    bool RedownloadItem(const std::string& itemId);
    bool RefreshUrl(const std::string& itemId, const std::string& newUrl);

    void SetItemSpeedLimit(const std::string& itemId, int64_t bytesPerSec);
    bool UpdateItemMaxConnections(const std::string& itemId, int maxConnections);
    void SetItemCompletionAction(const std::string& itemId, PostCompletionAction action);

    DownloadQueue CreateQueue(const std::string& name, int maxConcurrent = 3);
    void UpdateQueue(const DownloadQueue& q);
    void DeleteQueue(const std::string& queueId);
    void MoveItemToQueue(const std::string& itemId, const std::string& targetQueueId);
    void StartQueue(const std::string& queueId);
    void StopQueue(const std::string& queueId);

    void RaiseExternalDownloadRequest(const ExternalDownloadRequest& req);
    void RaiseExternalGrabRequest(const ExternalGrabRequest& req);

    void Shutdown();

    // Event callbacks (invoked on background threads; keep handlers thread-safe)
    std::function<void(const DownloadItem&)> onDownloadAdded;
    std::function<void(const DownloadItem&)> onDownloadUpdated;
    std::function<void(const DownloadItem&)> onDownloadRemoved;
    std::function<void(const DownloadItem&)> onDownloadCompleted;
    std::function<void(PostCompletionAction, const std::string&)> onCompletionActionRequested;
    std::function<void(const ExternalDownloadRequest&)> onExternalDownloadRequested;
    std::function<void(const ExternalGrabRequest&)> onExternalGrabRequested;

private:
    struct ActiveRun {
        std::shared_ptr<LiveDownloadControl> control;
        std::shared_ptr<SpeedThrottler> throttler;
        std::shared_ptr<std::mutex> itemMtx;
        std::shared_ptr<DownloadItem> activeWork;
    };

    struct WorkerEntry {
        std::shared_ptr<std::atomic<bool>> done;
        std::thread thr;
    };

    void LoadState();
    void SaveSettingsUnlocked() const;
    void SaveDownloadsUnlocked() const;
    void SaveQueuesUnlocked() const;
    void ReapFinishedWorkersLocked();

    void LaunchWorker(const std::string& itemId);
    void SchedulerLoop();

    std::string dataDir_;
    std::string downloadsPath_;
    std::string queuesPath_;
    std::string settingsPath_;

    mutable std::mutex stateMtx_;
    AppSettings settings_;
    std::vector<DownloadItem> items_;
    std::vector<DownloadQueue> queues_;

    SpeedThrottler globalThrottler_{ 0 };
    std::map<std::string, ActiveRun> activeRuns_;
    std::vector<WorkerEntry> workerThreads_;
    std::mutex workerJoinMtx_;

    std::atomic<bool> shuttingDown_{ false };
    std::thread schedulerThread_;
    std::map<std::string, int> lastSchedTriggerMinute_;
};

} // namespace turbodm
