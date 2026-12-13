#include "download_manager.hpp"
#include "category_classifier.hpp"
#include "crypto_utils.hpp"
#include "diag_logger.hpp"
#include "hls_engine.hpp"
#include "json_mini.hpp"
#include "str_utils.hpp"
#include "video_site.hpp"
#include "win7_compat.hpp"

#include <windows.h>
#include <algorithm>
#include <cstdio>

namespace turbodm {

namespace {

bool ReadFileUtf8(const std::string& path, std::string& out) {
    HANDLE h = CreateFileW(str::ToWide(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    out.resize(static_cast<size_t>(std::min<LONGLONG>(sz.QuadPart, 32 * 1024 * 1024)));
    DWORD got = 0;
    ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr);
    CloseHandle(h);
    out.resize(got);
    return true;
}

void WriteFileUtf8Atomic(const std::string& path, const std::string& data) {
    std::wstring tmpW = str::ToWide(path + ".tmp");
    std::wstring dstW = str::ToWide(path);
    HANDLE h = CreateFileW(tmpW.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    size_t pos = 0;
    while (pos < data.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(data.size() - pos, 4 * 1024 * 1024));
        DWORD w = 0;
        if (!WriteFile(h, data.data() + pos, chunk, &w, nullptr) || w == 0) break;
        pos += w;
    }
    CloseHandle(h);
    MoveFileExW(tmpW.c_str(), dstW.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string InferInitialFileName(const std::string& url, bool isVideoPage, bool audioOnly) {
    auto p = str::ParseHttpUrl(url);
    if (p.valid) {
        auto parts = str::Split(p.pathOnly, '/', true);
        if (!parts.empty()) {
            std::string seg = classify::SanitizeFileName(str::UrlDecode(parts.back()));
            if (isVideoPage) {
                std::string stem = str::GetFileNameWithoutExtension(seg);
                return (stem.empty() ? "video" : stem) + (audioOnly ? ".m4a" : ".mp4");
            }
            if (!seg.empty()) return seg;
        }
    }
    if (isVideoPage) return audioOnly ? "audio.m4a" : "video.mp4";
    return "download.bin";
}

void RebuildCategoryDirectories(AppSettings& s) {
    s.categoryDirectories = {
        { DownloadCategory::Compressed, str::PathCombineUtf8(s.defaultSaveDirectory, "Compressed") },
        { DownloadCategory::Documents,  str::PathCombineUtf8(s.defaultSaveDirectory, "Documents") },
        { DownloadCategory::Music,      str::PathCombineUtf8(s.defaultSaveDirectory, "Music") },
        { DownloadCategory::Programs,   str::PathCombineUtf8(s.defaultSaveDirectory, "Programs") },
        { DownloadCategory::Video,      str::PathCombineUtf8(s.defaultSaveDirectory, "Video") },
        { DownloadCategory::Other,      s.defaultSaveDirectory }
    };
}

} // namespace

DownloadManager::DownloadManager(const std::string& dataDirectory) {
    dataDir_ = str::Trim(dataDirectory);
    if (dataDir_.empty()) {
        dataDir_ = str::ToUtf8(win7::GetLocalAppDataTurboDir());
    }
    win7::EnsureDirectoryRecursive(str::ToWide(dataDir_));
    downloadsPath_ = str::PathCombineUtf8(dataDir_, "downloads.json");
    queuesPath_ = str::PathCombineUtf8(dataDir_, "queues.json");
    settingsPath_ = str::PathCombineUtf8(dataDir_, "settings.json");

    LoadState();
    schedulerThread_ = std::thread(&DownloadManager::SchedulerLoop, this);
}

DownloadManager::~DownloadManager() {
    Shutdown();
}

void DownloadManager::Shutdown() {
    if (shuttingDown_.exchange(true)) return;
    PauseAll();
    if (schedulerThread_.joinable()) schedulerThread_.join();
    std::vector<WorkerEntry> toJoin;
    {
        std::lock_guard<std::mutex> lk(workerJoinMtx_);
        toJoin = std::move(workerThreads_);
        workerThreads_.clear();
    }
    for (auto& w : toJoin) {
        if (w.thr.joinable()) w.thr.join();
    }
}

void DownloadManager::ReapFinishedWorkersLocked() {
    for (auto it = workerThreads_.begin(); it != workerThreads_.end();) {
        if (it->done && it->done->load()) {
            if (it->thr.joinable()) it->thr.join();
            it = workerThreads_.erase(it);
        } else {
            ++it;
        }
    }
}

AppSettings DownloadManager::GetSettingsSnapshot() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return settings_;
}

void DownloadManager::UpdateSettings(const AppSettings& updated) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    bool dirChanged = (updated.defaultSaveDirectory != settings_.defaultSaveDirectory);
    settings_ = updated;
    if (dirChanged && !settings_.defaultSaveDirectory.empty()) {
        RebuildCategoryDirectories(settings_);
    }
    globalThrottler_.SetBytesPerSecond(
        settings_.globalSpeedLimitKBps > 0 ? settings_.globalSpeedLimitKBps * 1024 : 0);
    SaveSettingsUnlocked();
}

std::vector<DownloadItem> DownloadManager::GetItemsSnapshot() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return items_;
}

bool DownloadManager::TryGetItemSnapshot(const std::string& itemId, DownloadItem& out) const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    for (const auto& i : items_) {
        if (i.id == itemId) {
            out = i;
            return true;
        }
    }
    return false;
}

std::vector<DownloadQueue> DownloadManager::GetQueuesSnapshot() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return queues_;
}

std::pair<int, double> DownloadManager::GetLiveStats() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    int active = 0;
    double speed = 0.0;
    for (const auto& i : items_) {
        if (i.status == DownloadStatus::Downloading ||
            i.status == DownloadStatus::Probing ||
            i.status == DownloadStatus::Merging) {
            ++active;
            speed += i.speedBytesPerSec;
        }
    }
    return { active, speed };
}

DownloadItem DownloadManager::AddDownload(
    const std::string& url,
    const std::string& fileName,
    const std::string& saveDirectory,
    int maxConnections,
    const std::string& queueId,
    bool startImmediately,
    bool isHls,
    const std::string& referer,
    const std::string& userAgent,
    const std::string& cookie,
    const std::map<std::string, std::string>& customHeaders,
    const std::string& description,
    int64_t knownTotalBytes,
    bool knownResumable,
    bool isVideoPage,
    const std::string& selectedFormatSelector,
    bool audioOnly) {

    DownloadItem item;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        item.id = crypto::NewUuidHex();
        item.url = str::Trim(url);
        item.fileName = str::Trim(fileName).empty()
            ? InferInitialFileName(item.url, isVideoPage, audioOnly)
            : classify::SanitizeFileName(fileName);
        item.category = classify::Classify(item.fileName);
        item.saveDirectory = str::Trim(saveDirectory).empty()
            ? settings_.GetTargetDirectory(item.category)
            : saveDirectory;
        item.tempPartPath = str::PathCombineUtf8(settings_.tempDirectory, item.id + "_" + item.fileName + ".tdm");
        item.maxConnections = std::clamp(maxConnections > 0 ? maxConnections : settings_.maxConnectionsPerDownload, 1, 32);
        item.queueId = queueId.empty() ? "main" : queueId;
        item.createdAt = str::FormatNowIsoLocal();
        item.totalBytes = knownTotalBytes;
        item.isResumable = knownResumable;
        item.isHlsStream = isHls || str::ContainsIgnoreCase(item.url, ".m3u8");
        item.isVideoPage = isVideoPage || VideoSiteService::IsKnownVideoSiteUrl(item.url);
        item.selectedFormatSelector = selectedFormatSelector;
        item.audioOnly = audioOnly;
        item.referer = referer;
        item.userAgent = userAgent;
        item.cookieHeader = cookie;
        item.customHeaders = customHeaders;
        item.description = description;
        item.status = DownloadStatus::Queued;

        items_.insert(items_.begin(), item);
        for (auto& q : queues_) {
            if (q.id == item.queueId) {
                q.itemIds.push_back(item.id);
                break;
            }
        }
        SaveDownloadsUnlocked();
        SaveQueuesUnlocked();
    }

    diag::LogItem(&item, "Manager", "Indirme eklendi: " + item.fileName + " <- " + item.url);
    if (onDownloadAdded) onDownloadAdded(item);
    if (startImmediately) StartDownload(item.id);
    return item;
}

bool DownloadManager::StartDownload(const std::string& itemId) {
    bool shouldLaunch = false;
    DownloadItem snap;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        if (activeRuns_.count(itemId) > 0) return true;
        for (auto& it : items_) {
            if (it.id == itemId) {
                if (it.status == DownloadStatus::Completed) return false;
                it.status = DownloadStatus::Probing;
                it.errorMessage.clear();
                snap = it;
                shouldLaunch = true;
                break;
            }
        }
        if (shouldLaunch) SaveDownloadsUnlocked();
    }
    if (!shouldLaunch) return false;
    if (onDownloadUpdated) onDownloadUpdated(snap);
    LaunchWorker(itemId);
    return true;
}

void DownloadManager::LaunchWorker(const std::string& itemId) {
    ActiveRun run;
    run.control = std::make_shared<LiveDownloadControl>();
    run.throttler = std::make_shared<SpeedThrottler>(0);
    run.itemMtx = std::make_shared<std::mutex>();
    auto workPtr = std::make_shared<DownloadItem>();

    AppSettings settingsCopy;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        if (activeRuns_.count(itemId) > 0 || shuttingDown_.load()) return;
        auto it = std::find_if(items_.begin(), items_.end(), [&](const DownloadItem& d) { return d.id == itemId; });
        if (it == items_.end()) return;
        *workPtr = *it;
        settingsCopy = settings_;
        run.throttler->SetBytesPerSecond(workPtr->speedLimitBytesPerSec);
        run.activeWork = workPtr;
        activeRuns_[itemId] = run;
    }

    std::lock_guard<std::mutex> jlk(workerJoinMtx_);
    ReapFinishedWorkersLocked();
    auto doneFlag = std::make_shared<std::atomic<bool>>(false);
    std::thread thr([this, itemId, run, workPtr, settingsCopy, doneFlag]() {
        struct DoneGuard {
            std::shared_ptr<std::atomic<bool>> flag;
            ~DoneGuard() { if (flag) flag->store(true); }
        } doneGuard{ doneFlag };

        auto syncProgress = [&](const DownloadItem& updated) {
            {
                std::lock_guard<std::mutex> lk(stateMtx_);
                for (auto& d : items_) {
                    if (d.id == itemId) {
                        int curMax = d.maxConnections;
                        int64_t curLim = d.speedLimitBytesPerSec;
                        PostCompletionAction curAct = d.completionAction;
                        d = updated;
                        d.maxConnections = curMax;
                        d.speedLimitBytesPerSec = curLim;
                        d.completionAction = curAct;
                        break;
                    }
                }
            }
            if (onDownloadUpdated) onDownloadUpdated(updated);
        };

        if (workPtr->isVideoPage) {
            VideoSiteDownloadEngine::Download(*workPtr, settingsCopy, globalThrottler_, *run.throttler,
                syncProgress, run.control, *run.itemMtx);
        } else if (workPtr->isHlsStream) {
            HlsDownloadEngine::Download(*workPtr, settingsCopy, globalThrottler_, *run.throttler,
                syncProgress, run.control, *run.itemMtx);
        } else {
            SegmentedDownloadEngine::Download(*workPtr, settingsCopy, globalThrottler_, *run.throttler,
                syncProgress, run.control, *run.itemMtx);
        }

        bool completed = false;
        PostCompletionAction compAct = PostCompletionAction::None;
        std::string destPath;
        DownloadItem finalSnap;
        {
            std::lock_guard<std::mutex> lk(stateMtx_);
            activeRuns_.erase(itemId);
            for (auto& d : items_) {
                if (d.id == itemId) {
                    int curMax = d.maxConnections;
                    int64_t curLim = d.speedLimitBytesPerSec;
                    PostCompletionAction curAct = d.completionAction;
                    {
                        std::lock_guard<std::mutex> ilk(*run.itemMtx);
                        d = *workPtr;
                    }
                    d.maxConnections = curMax;
                    d.speedLimitBytesPerSec = curLim;
                    d.completionAction = curAct;

                    if (d.status == DownloadStatus::Error) {
                        diag::WriteFailureDump(d, settings_);
                    } else if (d.status == DownloadStatus::Completed) {
                        completed = true;
                        compAct = d.completionAction;
                        destPath = d.DestinationPath();
                    }
                    finalSnap = d;
                    break;
                }
            }
            SaveDownloadsUnlocked();
        }

        if (onDownloadUpdated && !finalSnap.id.empty()) onDownloadUpdated(finalSnap);
        if (completed) {
            if (onDownloadCompleted) onDownloadCompleted(finalSnap);
            if (compAct != PostCompletionAction::None && onCompletionActionRequested)
                onCompletionActionRequested(compAct, destPath);
        }
    });
    workerThreads_.push_back(WorkerEntry{ doneFlag, std::move(thr) });
}

bool DownloadManager::PauseDownload(const std::string& itemId) {
    ActiveRun run;
    bool hadRun = false;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        if (auto it = activeRuns_.find(itemId); it != activeRuns_.end()) {
            run = it->second;
            hadRun = true;
        }
        for (auto& d : items_) {
            if (d.id == itemId && (d.status == DownloadStatus::Queued || !hadRun)) {
                if (d.status == DownloadStatus::Queued) d.status = DownloadStatus::Paused;
            }
        }
    }
    if (hadRun && run.control) {
        run.control->cancelRequested.store(true);
    }
    DownloadItem snap;
    if (TryGetItemSnapshot(itemId, snap) && onDownloadUpdated) onDownloadUpdated(snap);
    return hadRun;
}

void DownloadManager::PauseAll() {
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        for (const auto& kv : activeRuns_) ids.push_back(kv.first);
    }
    for (const auto& id : ids) PauseDownload(id);
}

void DownloadManager::ClearCompleted() {
    std::vector<DownloadItem> removed;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        for (auto it = items_.begin(); it != items_.end();) {
            if (it->status == DownloadStatus::Completed) {
                removed.push_back(*it);
                for (auto& q : queues_) {
                    q.itemIds.erase(std::remove(q.itemIds.begin(), q.itemIds.end(), it->id), q.itemIds.end());
                }
                it = items_.erase(it);
            } else {
                ++it;
            }
        }
        SaveDownloadsUnlocked();
        SaveQueuesUnlocked();
    }
    for (const auto& r : removed) {
        if (onDownloadRemoved) onDownloadRemoved(r);
    }
}

bool DownloadManager::DeleteDownload(const std::string& itemId, bool deleteFromDisk) {
    PauseDownload(itemId);
    DownloadItem removed;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        for (auto it = items_.begin(); it != items_.end(); ++it) {
            if (it->id == itemId) {
                removed = *it;
                items_.erase(it);
                found = true;
                break;
            }
        }
        if (found) {
            for (auto& q : queues_) {
                q.itemIds.erase(std::remove(q.itemIds.begin(), q.itemIds.end(), itemId), q.itemIds.end());
            }
            SaveDownloadsUnlocked();
            SaveQueuesUnlocked();
        }
    }
    if (!found) return false;
    DeleteFileW(str::ToWide(removed.tempPartPath).c_str());
    DeleteFileW(str::ToWide(removed.tempPartPath + ".meta").c_str());
    if (deleteFromDisk) DeleteFileW(str::ToWide(removed.DestinationPath()).c_str());
    if (onDownloadRemoved) onDownloadRemoved(removed);
    return true;
}

bool DownloadManager::RedownloadItem(const std::string& itemId) {
    PauseDownload(itemId);
    for (int i = 0; i < 40; ++i) {
        bool busy = false;
        {
            std::lock_guard<std::mutex> lk(stateMtx_);
            busy = activeRuns_.count(itemId) > 0;
        }
        if (!busy) break;
        Sleep(50);
    }
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        for (auto& d : items_) {
            if (d.id == itemId) {
                DeleteFileW(str::ToWide(d.tempPartPath).c_str());
                DeleteFileW(str::ToWide(d.tempPartPath + ".meta").c_str());
                d.segments.clear();
                d.downloadedBytes = 0;
                d.sha256.clear();
                d.md5.clear();
                d.errorMessage.clear();
                d.status = DownloadStatus::Queued;
                SaveDownloadsUnlocked();
                break;
            }
        }
    }
    return StartDownload(itemId);
}

bool DownloadManager::RefreshUrl(const std::string& itemId, const std::string& newUrl) {
    if (!str::IsHttpUrl(newUrl)) return false;
    bool wasActive = false;
    DownloadItem snap;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        wasActive = activeRuns_.count(itemId) > 0;
    }
    if (wasActive) {
        PauseDownload(itemId);
        for (int i = 0; i < 40; ++i) {
            bool busy = false;
            {
                std::lock_guard<std::mutex> lk(stateMtx_);
                busy = activeRuns_.count(itemId) > 0;
            }
            if (!busy) break;
            Sleep(50);
        }
    }
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        for (auto& d : items_) {
            if (d.id == itemId) {
                d.finalUrl = str::Trim(newUrl);
                d.etag.clear();
                d.errorMessage.clear();
                snap = d;
                SaveDownloadsUnlocked();
                break;
            }
        }
    }
    if (onDownloadUpdated && !snap.id.empty()) onDownloadUpdated(snap);
    if (wasActive) StartDownload(itemId);
    return true;
}

void DownloadManager::SetItemSpeedLimit(const std::string& itemId, int64_t bytesPerSec) {
    int64_t clamped = std::max<int64_t>(0, bytesPerSec);
    std::shared_ptr<SpeedThrottler> thr;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        for (auto& d : items_) {
            if (d.id == itemId) {
                d.speedLimitBytesPerSec = clamped;
                break;
            }
        }
        if (auto it = activeRuns_.find(itemId); it != activeRuns_.end())
            thr = it->second.throttler;
        SaveDownloadsUnlocked();
    }
    if (thr) thr->SetBytesPerSecond(clamped);
}

bool DownloadManager::UpdateItemMaxConnections(const std::string& itemId, int maxConnections) {
    int clamped = std::clamp(maxConnections, 1, 32);
    std::shared_ptr<LiveDownloadControl> ctrl;
    std::shared_ptr<std::mutex> itemMtx;
    std::shared_ptr<DownloadItem> activeWork;
    DownloadItem snap;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        auto it = std::find_if(items_.begin(), items_.end(), [&](const DownloadItem& d) { return d.id == itemId; });
        if (it == items_.end()) return false;
        if (it->status == DownloadStatus::Completed) return false;
        if ((it->status == DownloadStatus::Downloading || it->status == DownloadStatus::Merging) &&
            !it->isResumable && !it->isHlsStream && !it->isVideoPage && !it->segments.empty()) {
            return false;
        }
        if (it->maxConnections == clamped) return true;
        it->maxConnections = clamped;
        snap = *it;

        if (auto r = activeRuns_.find(itemId); r != activeRuns_.end()) {
            ctrl = r->second.control;
            itemMtx = r->second.itemMtx;
            activeWork = r->second.activeWork;
        }
        SaveDownloadsUnlocked();
    }

    if (itemMtx && activeWork) {
        std::lock_guard<std::mutex> lk(*itemMtx);
        activeWork->maxConnections = clamped;
        snap = *activeWork;
    }
    if (ctrl) {
        ctrl->NotifyConnectionsChanged();
    }
    if (onDownloadUpdated) onDownloadUpdated(snap);
    return true;
}

void DownloadManager::SetItemCompletionAction(const std::string& itemId, PostCompletionAction action) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    for (auto& d : items_) {
        if (d.id == itemId) {
            d.completionAction = action;
            SaveDownloadsUnlocked();
            break;
        }
    }
}

DownloadQueue DownloadManager::CreateQueue(const std::string& name, int maxConcurrent) {
    DownloadQueue q;
    q.id = crypto::NewUuidHex();
    q.name = str::Trim(name).empty() ? "Yeni Kuyruk" : str::Trim(name);
    q.maxConcurrent = std::clamp(maxConcurrent, 1, 10);
    std::lock_guard<std::mutex> lk(stateMtx_);
    queues_.push_back(q);
    SaveQueuesUnlocked();
    return q;
}

void DownloadManager::UpdateQueue(const DownloadQueue& q) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    for (auto& ex : queues_) {
        if (ex.id == q.id) {
            bool running = ex.isRunning;
            ex = q;
            ex.isRunning = running;
            SaveQueuesUnlocked();
            return;
        }
    }
}

void DownloadManager::DeleteQueue(const std::string& queueId) {
    if (queueId == "main") return;
    std::lock_guard<std::mutex> lk(stateMtx_);
    auto it = std::find_if(queues_.begin(), queues_.end(), [&](const DownloadQueue& q) { return q.id == queueId; });
    if (it == queues_.end()) return;
    auto mainIt = std::find_if(queues_.begin(), queues_.end(), [&](const DownloadQueue& q) { return q.id == "main"; });
    for (const auto& id : it->itemIds) {
        for (auto& d : items_) {
            if (d.id == id) d.queueId = "main";
        }
        if (mainIt != queues_.end() && std::find(mainIt->itemIds.begin(), mainIt->itemIds.end(), id) == mainIt->itemIds.end())
            mainIt->itemIds.push_back(id);
    }
    queues_.erase(it);
    SaveQueuesUnlocked();
    SaveDownloadsUnlocked();
}

void DownloadManager::MoveItemToQueue(const std::string& itemId, const std::string& targetQueueId) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    auto tgt = std::find_if(queues_.begin(), queues_.end(), [&](const DownloadQueue& q) { return q.id == targetQueueId; });
    if (tgt == queues_.end()) return;
    for (auto& q : queues_)
        q.itemIds.erase(std::remove(q.itemIds.begin(), q.itemIds.end(), itemId), q.itemIds.end());
    tgt->itemIds.push_back(itemId);
    for (auto& d : items_) {
        if (d.id == itemId) d.queueId = targetQueueId;
    }
    SaveQueuesUnlocked();
    SaveDownloadsUnlocked();
}

void DownloadManager::StartQueue(const std::string& queueId) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    for (auto& q : queues_) {
        if (q.id == queueId) {
            q.isRunning = true;
            for (auto& d : items_) {
                if (d.queueId == queueId && d.status == DownloadStatus::Paused)
                    d.status = DownloadStatus::Queued;
            }
            SaveDownloadsUnlocked();
            return;
        }
    }
}

void DownloadManager::StopQueue(const std::string& queueId) {
    std::vector<std::string> toPause;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        for (auto& q : queues_) {
            if (q.id == queueId) {
                q.isRunning = false;
                for (const auto& d : items_) {
                    if (d.queueId == queueId &&
                        (d.status == DownloadStatus::Downloading || d.status == DownloadStatus::Probing)) {
                        toPause.push_back(d.id);
                    }
                }
                break;
            }
        }
    }
    for (const auto& id : toPause) PauseDownload(id);
}

void DownloadManager::RaiseExternalDownloadRequest(const ExternalDownloadRequest& req) {
    if (onExternalDownloadRequested) onExternalDownloadRequested(req);
}

void DownloadManager::RaiseExternalGrabRequest(const ExternalGrabRequest& req) {
    if (onExternalGrabRequested) onExternalGrabRequested(req);
}

void DownloadManager::SchedulerLoop() {
    while (!shuttingDown_.load()) {
        for (int i = 0; i < 10 && !shuttingDown_.load(); ++i) Sleep(100);
        if (shuttingDown_.load()) break;

        SYSTEMTIME st{};
        GetLocalTime(&st);
        int curMinOfDay = st.wHour * 60 + st.wMinute;
        int curDayKey = st.wYear * 10000 + st.wMonth * 100 + st.wDay;
        int uniqueMinKey = curDayKey * 1440 + curMinOfDay;

        std::vector<std::string> toStart;
        std::vector<std::string> toStopQueues;
        std::vector<PostCompletionAction> finishActions;
        std::string defaultSaveDirSnap;

        {
            std::lock_guard<std::mutex> lk(stateMtx_);
            defaultSaveDirSnap = settings_.defaultSaveDirectory;
            for (auto& q : queues_) {
                if (q.scheduleEnabled && q.activeDays[st.wDayOfWeek % 7]) {
                    int startMin = q.startHour * 60 + q.startMinute;
                    if (curMinOfDay == startMin && st.wSecond <= 2 &&
                        lastSchedTriggerMinute_[q.id + "_start"] != uniqueMinKey) {
                        lastSchedTriggerMinute_[q.id + "_start"] = uniqueMinKey;
                        q.isRunning = true;
                        for (auto& d : items_) {
                            if (d.queueId == q.id && d.status == DownloadStatus::Paused)
                                d.status = DownloadStatus::Queued;
                        }
                    }
                    if (q.useStopTime) {
                        int stopMin = q.stopHour * 60 + q.stopMinute;
                        if (curMinOfDay == stopMin && st.wSecond <= 2 &&
                            lastSchedTriggerMinute_[q.id + "_stop"] != uniqueMinKey) {
                            lastSchedTriggerMinute_[q.id + "_stop"] = uniqueMinKey;
                            toStopQueues.push_back(q.id);
                        }
                    }
                }

                if (q.isRunning) {
                    int runningCount = 0;
                    int queuedCount = 0;
                    for (const auto& d : items_) {
                        if (d.queueId != q.id) continue;
                        if (d.status == DownloadStatus::Downloading || d.status == DownloadStatus::Probing ||
                            d.status == DownloadStatus::Merging) {
                            ++runningCount;
                        } else if (d.status == DownloadStatus::Queued) {
                            ++queuedCount;
                        }
                    }

                    int slots = std::max(0, q.maxConcurrent - runningCount);
                    if (slots > 0 && queuedCount > 0) {
                        for (const auto& d : items_) {
                            if (slots == 0) break;
                            if (d.queueId == q.id && d.status == DownloadStatus::Queued) {
                                toStart.push_back(d.id);
                                --slots;
                            }
                        }
                    } else if (runningCount == 0 && queuedCount == 0) {
                        q.isRunning = false;
                        if (q.completionAction != PostCompletionAction::None)
                            finishActions.push_back(q.completionAction);
                    }
                }
            }
        }

        for (const auto& qid : toStopQueues) StopQueue(qid);
        for (const auto& id : toStart) StartDownload(id);
        for (auto act : finishActions) {
            if (onCompletionActionRequested) onCompletionActionRequested(act, defaultSaveDirSnap);
        }
    }
}

void DownloadManager::LoadState() {
    settings_ = AppSettings::CreateDefaults();
    std::string raw;
    if (ReadFileUtf8(settingsPath_, raw)) {
        json::Value v;
        if (json::Parse(raw, v) && v.IsObject()) {
            settings_.language = static_cast<AppLanguage>(v.GetInt("language", 0));
            settings_.theme = static_cast<AppTheme>(v.GetInt("theme", 0));
            if (auto s = v.GetString("defaultSaveDirectory"); !s.empty()) {
                settings_.defaultSaveDirectory = s;
                RebuildCategoryDirectories(settings_);
            }
            if (auto s = v.GetString("tempDirectory"); !s.empty()) settings_.tempDirectory = s;
            settings_.maxConnectionsPerDownload = static_cast<int>(std::clamp<int64_t>(v.GetInt("maxConnectionsPerDownload", 8), 1, 32));
            settings_.globalSpeedLimitKBps = std::max<int64_t>(0, v.GetInt("globalSpeedLimitKBps", 0));
            settings_.connectTimeoutSeconds = static_cast<int>(std::clamp<int64_t>(v.GetInt("connectTimeoutSeconds", 25), 5, 120));
            settings_.maxRetries = static_cast<int>(std::clamp<int64_t>(v.GetInt("maxRetries", 5), 0, 20));
            settings_.clipboardMonitorEnabled = v.GetBool("clipboardMonitorEnabled", true);
            settings_.showProgressDialog = v.GetBool("showProgressDialog", true);
            settings_.autoCloseProgressDialog = v.GetBool("autoCloseProgressDialog", false);
            settings_.playSoundOnComplete = v.GetBool("playSoundOnComplete", true);
            settings_.showDropBasket = v.GetBool("showDropBasket", false);
            settings_.minimizeToTrayOnClose = v.GetBool("minimizeToTrayOnClose", true);
            settings_.startWithWindows = v.GetBool("startWithWindows", false);
            settings_.browserBridgeEnabled = v.GetBool("browserBridgeEnabled", true);
            settings_.browserBridgePort = static_cast<int>(v.GetInt("browserBridgePort", 49271));
            settings_.duplicateRule = static_cast<DuplicateFileRule>(v.GetInt("duplicateRule", 0));
            settings_.proxyMode = static_cast<ProxyMode>(v.GetInt("proxyMode", 0));
            settings_.proxyHost = v.GetString("proxyHost");
            settings_.proxyPort = static_cast<int>(v.GetInt("proxyPort", 8080));
            settings_.proxyUsername = v.GetString("proxyUsername");
            settings_.proxyPassword = v.GetString("proxyPassword");
            if (auto ua = v.GetString("customUserAgent"); !ua.empty()) settings_.customUserAgent = ua;
            settings_.useCategorySubfolders = v.GetBool("useCategorySubfolders", true);
            settings_.customYtDlpPath = v.GetString("customYtDlpPath");
            settings_.customFfmpegPath = v.GetString("customFfmpegPath");
        }
    }
    globalThrottler_.SetBytesPerSecond(settings_.globalSpeedLimitKBps > 0 ? settings_.globalSpeedLimitKBps * 1024 : 0);

    queues_.clear();
    if (ReadFileUtf8(queuesPath_, raw)) {
        json::Value v;
        if (json::Parse(raw, v) && v.IsArray()) {
            for (const auto& qv : v.AsArray()) {
                DownloadQueue q;
                q.id = qv.GetString("id", "main");
                q.name = qv.GetString("name", "Ana Kuyruk");
                q.maxConcurrent = static_cast<int>(qv.GetInt("maxConcurrent", 3));
                q.scheduleEnabled = qv.GetBool("scheduleEnabled", false);
                q.startHour = static_cast<int>(qv.GetInt("startHour", 2));
                q.startMinute = static_cast<int>(qv.GetInt("startMinute", 0));
                q.stopHour = static_cast<int>(qv.GetInt("stopHour", 7));
                q.stopMinute = static_cast<int>(qv.GetInt("stopMinute", 0));
                q.useStopTime = qv.GetBool("useStopTime", false);
                q.completionAction = static_cast<PostCompletionAction>(qv.GetInt("completionAction", 0));
                if (const auto* days = qv.Find("activeDays"); days && days->IsArray() && days->AsArray().size() == 7) {
                    for (size_t i = 0; i < 7; ++i) q.activeDays[i] = days->AsArray()[i].AsBool(true);
                }
                if (const auto* ids = qv.Find("itemIds"); ids && ids->IsArray()) {
                    for (const auto& idv : ids->AsArray()) {
                        if (idv.IsString()) q.itemIds.push_back(idv.AsString());
                    }
                }
                queues_.push_back(std::move(q));
            }
        }
    }
    if (queues_.empty()) {
        DownloadQueue mainQ;
        mainQ.id = "main";
        mainQ.name = "Ana Kuyruk";
        mainQ.maxConcurrent = 3;
        queues_.push_back(std::move(mainQ));
    }

    items_.clear();
    if (ReadFileUtf8(downloadsPath_, raw)) {
        json::Value v;
        if (json::Parse(raw, v) && v.IsArray()) {
            for (const auto& dv : v.AsArray()) {
                DownloadItem d;
                d.id = dv.GetString("id");
                d.url = dv.GetString("url");
                d.finalUrl = dv.GetString("finalUrl");
                d.fileName = dv.GetString("fileName", "download.bin");
                d.saveDirectory = dv.GetString("saveDirectory");
                d.tempPartPath = dv.GetString("tempPartPath");
                d.category = static_cast<DownloadCategory>(dv.GetInt("category", static_cast<int>(DownloadCategory::Other)));
                d.totalBytes = dv.GetInt("totalBytes", -1);
                d.downloadedBytes = dv.GetInt("downloadedBytes", 0);
                d.status = static_cast<DownloadStatus>(dv.GetInt("status", static_cast<int>(DownloadStatus::Paused)));
                if (d.status == DownloadStatus::Downloading || d.status == DownloadStatus::Probing || d.status == DownloadStatus::Merging)
                    d.status = DownloadStatus::Paused;
                d.isResumable = dv.GetBool("isResumable", false);
                d.maxConnections = static_cast<int>(dv.GetInt("maxConnections", 8));
                d.speedLimitBytesPerSec = dv.GetInt("speedLimitBytesPerSec", 0);
                d.referer = dv.GetString("referer");
                d.userAgent = dv.GetString("userAgent");
                d.cookieHeader = dv.GetString("cookieHeader");
                if (const auto* ch = dv.Find("customHeaders"); ch && ch->IsObject()) {
                    for (const auto& kv : ch->AsObject()) {
                        if (kv.second.IsString()) d.customHeaders[kv.first] = kv.second.AsString();
                    }
                }
                d.queueId = dv.GetString("queueId", "main");
                d.createdAt = dv.GetString("createdAt");
                d.completedAt = dv.GetString("completedAt");
                d.completionAction = static_cast<PostCompletionAction>(dv.GetInt("completionAction", 0));
                d.contentType = dv.GetString("contentType");
                d.etag = dv.GetString("etag");
                d.errorMessage = dv.GetString("errorMessage");
                d.description = dv.GetString("description");
                d.sha256 = dv.GetString("sha256");
                d.md5 = dv.GetString("md5");
                d.isHlsStream = dv.GetBool("isHlsStream", false);
                d.isVideoPage = dv.GetBool("isVideoPage", false);
                d.selectedFormatSelector = dv.GetString("selectedFormatSelector");
                d.audioOnly = dv.GetBool("audioOnly", false);
                if (!d.id.empty() && !d.url.empty()) items_.push_back(std::move(d));
            }
        }
    }
}

void DownloadManager::SaveSettingsUnlocked() const {
    json::Value v = json::Value::MakeObject();
    v["language"] = static_cast<int>(settings_.language);
    v["theme"] = static_cast<int>(settings_.theme);
    v["defaultSaveDirectory"] = settings_.defaultSaveDirectory;
    v["tempDirectory"] = settings_.tempDirectory;
    v["maxConnectionsPerDownload"] = settings_.maxConnectionsPerDownload;
    v["globalSpeedLimitKBps"] = settings_.globalSpeedLimitKBps;
    v["connectTimeoutSeconds"] = settings_.connectTimeoutSeconds;
    v["maxRetries"] = settings_.maxRetries;
    v["clipboardMonitorEnabled"] = settings_.clipboardMonitorEnabled;
    v["showProgressDialog"] = settings_.showProgressDialog;
    v["autoCloseProgressDialog"] = settings_.autoCloseProgressDialog;
    v["playSoundOnComplete"] = settings_.playSoundOnComplete;
    v["showDropBasket"] = settings_.showDropBasket;
    v["minimizeToTrayOnClose"] = settings_.minimizeToTrayOnClose;
    v["startWithWindows"] = settings_.startWithWindows;
    v["browserBridgeEnabled"] = settings_.browserBridgeEnabled;
    v["browserBridgePort"] = settings_.browserBridgePort;
    v["duplicateRule"] = static_cast<int>(settings_.duplicateRule);
    v["proxyMode"] = static_cast<int>(settings_.proxyMode);
    v["proxyHost"] = settings_.proxyHost;
    v["proxyPort"] = settings_.proxyPort;
    v["proxyUsername"] = settings_.proxyUsername;
    v["proxyPassword"] = settings_.proxyPassword;
    v["customUserAgent"] = settings_.customUserAgent;
    v["useCategorySubfolders"] = settings_.useCategorySubfolders;
    v["customYtDlpPath"] = settings_.customYtDlpPath;
    v["customFfmpegPath"] = settings_.customFfmpegPath;
    WriteFileUtf8Atomic(settingsPath_, v.Dump(true));
}

void DownloadManager::SaveQueuesUnlocked() const {
    json::Value arr = json::Value::MakeArray();
    for (const auto& q : queues_) {
        json::Value qv = json::Value::MakeObject();
        qv["id"] = q.id;
        qv["name"] = q.name;
        qv["maxConcurrent"] = q.maxConcurrent;
        qv["scheduleEnabled"] = q.scheduleEnabled;
        qv["startHour"] = q.startHour;
        qv["startMinute"] = q.startMinute;
        qv["stopHour"] = q.stopHour;
        qv["stopMinute"] = q.stopMinute;
        qv["useStopTime"] = q.useStopTime;
        qv["completionAction"] = static_cast<int>(q.completionAction);
        json::Value days = json::Value::MakeArray();
        for (int i = 0; i < 7; ++i) days.PushBack(q.activeDays[i]);
        qv["activeDays"] = std::move(days);
        json::Value ids = json::Value::MakeArray();
        for (const auto& id : q.itemIds) ids.PushBack(id);
        qv["itemIds"] = std::move(ids);
        arr.PushBack(std::move(qv));
    }
    WriteFileUtf8Atomic(queuesPath_, arr.Dump(true));
}

void DownloadManager::SaveDownloadsUnlocked() const {
    json::Value arr = json::Value::MakeArray();
    for (const auto& d : items_) {
        json::Value dv = json::Value::MakeObject();
        dv["id"] = d.id;
        dv["url"] = d.url;
        dv["finalUrl"] = d.finalUrl;
        dv["fileName"] = d.fileName;
        dv["saveDirectory"] = d.saveDirectory;
        dv["tempPartPath"] = d.tempPartPath;
        dv["category"] = static_cast<int>(d.category);
        dv["totalBytes"] = d.totalBytes;
        dv["downloadedBytes"] = d.downloadedBytes;
        dv["status"] = static_cast<int>(d.status);
        dv["isResumable"] = d.isResumable;
        dv["maxConnections"] = d.maxConnections;
        dv["speedLimitBytesPerSec"] = d.speedLimitBytesPerSec;
        dv["referer"] = d.referer;
        dv["userAgent"] = d.userAgent;
        dv["cookieHeader"] = d.cookieHeader;
        if (!d.customHeaders.empty()) {
            json::Value ch = json::Value::MakeObject();
            for (const auto& kv : d.customHeaders) ch[kv.first] = kv.second;
            dv["customHeaders"] = std::move(ch);
        }
        dv["queueId"] = d.queueId;
        dv["createdAt"] = d.createdAt;
        dv["completedAt"] = d.completedAt;
        dv["completionAction"] = static_cast<int>(d.completionAction);
        dv["contentType"] = d.contentType;
        dv["etag"] = d.etag;
        dv["errorMessage"] = d.errorMessage;
        dv["description"] = d.description;
        dv["sha256"] = d.sha256;
        dv["md5"] = d.md5;
        dv["isHlsStream"] = d.isHlsStream;
        dv["isVideoPage"] = d.isVideoPage;
        dv["selectedFormatSelector"] = d.selectedFormatSelector;
        dv["audioOnly"] = d.audioOnly;
        arr.PushBack(std::move(dv));
    }
    WriteFileUtf8Atomic(downloadsPath_, arr.Dump(true));
}

void RebuildCategoryDirectories(AppSettings& s) {
    s.categoryDirectories = {
        { DownloadCategory::Compressed, str::PathCombineUtf8(s.defaultSaveDirectory, "Compressed") },
        { DownloadCategory::Documents,  str::PathCombineUtf8(s.defaultSaveDirectory, "Documents") },
        { DownloadCategory::Music,      str::PathCombineUtf8(s.defaultSaveDirectory, "Music") },
        { DownloadCategory::Programs,   str::PathCombineUtf8(s.defaultSaveDirectory, "Programs") },
        { DownloadCategory::Video,      str::PathCombineUtf8(s.defaultSaveDirectory, "Video") },
        { DownloadCategory::Other,      s.defaultSaveDirectory }
    };
}

} // namespace turbodm
