#include "segmented_engine.hpp"
#include "category_classifier.hpp"
#include "crypto_utils.hpp"
#include "diag_logger.hpp"
#include "http_client.hpp"
#include "json_mini.hpp"
#include "str_utils.hpp"
#include "url_probe.hpp"
#include "win7_compat.hpp"

#include <windows.h>
#include <algorithm>
#include <map>
#include <memory>
#include <thread>
#include <vector>

namespace turbodm {

namespace {

constexpr int64_t kMinInitialSegmentSize = 64 * 1024;
constexpr int64_t kMinDynamicSplitSize = kMinInitialSegmentSize * 2; // 128 KB

void LogItemThreadSafe(DownloadItem& item, std::mutex& itemStateMtx, const std::string& category, const std::string& message) {
    std::string shortId;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.AppendDiagnostic("[" + str::FormatNowTimeOnly() + "] [" + category + "] " + message);
        shortId = item.id.empty() ? "-" : item.id.substr(0, std::min<size_t>(8, item.id.size()));
    }
    diag::Log(category, "[item:" + shortId + "] " + message);
}

void SaveMeta(const DownloadItem& item, const std::string& metaPath, std::mutex& itemStateMtx) {
    json::Value root = json::Value::MakeObject();
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        root["url"] = item.EffectiveUrl();
        root["totalBytes"] = item.totalBytes;
        root["etag"] = item.etag;
        json::Value arr = json::Value::MakeArray();
        for (const auto& s : item.segments) {
            json::Value seg = json::Value::MakeObject();
            seg["index"] = s.index;
            seg["startByte"] = s.startByte;
            seg["endByte"] = s.endByte;
            seg["downloadedBytes"] = s.downloadedBytes;
            seg["status"] = static_cast<int>(s.status);
            arr.PushBack(std::move(seg));
        }
        root["segments"] = std::move(arr);
    }

    std::wstring tmpW = str::ToWide(metaPath + ".tmp");
    std::wstring dstW = str::ToWide(metaPath);
    std::string dump = root.Dump(false);

    HANDLE h = CreateFileW(tmpW.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, dump.data(), static_cast<DWORD>(dump.size()), &written, nullptr);
        CloseHandle(h);
        MoveFileExW(tmpW.c_str(), dstW.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}

bool TryLoadMetaIfValid(DownloadItem& item, const std::string& metaPath) {
    std::wstring partW = str::ToWide(item.tempPartPath);
    std::wstring metaW = str::ToWide(metaPath);
    if (GetFileAttributesW(partW.c_str()) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(metaW.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }

    HANDLE h = CreateFileW(metaW.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    if (sz.QuadPart <= 0 || sz.QuadPart > 8 * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    std::string raw(static_cast<size_t>(sz.QuadPart), '\0');
    DWORD got = 0;
    ReadFile(h, raw.data(), static_cast<DWORD>(raw.size()), &got, nullptr);
    CloseHandle(h);
    raw.resize(got);

    json::Value root;
    if (!json::Parse(raw, root) || !root.IsObject()) return false;
    int64_t tot = root.GetInt("totalBytes", -1);
    const auto* segsArr = root.Find("segments");
    if (tot <= 0 || !segsArr || !segsArr->IsArray() || segsArr->AsArray().empty()) return false;

    std::vector<SegmentInfo> parsedSegs;
    for (const auto& sv : segsArr->AsArray()) {
        SegmentInfo s;
        s.index = static_cast<int>(sv.GetInt("index", 0));
        s.startByte = sv.GetInt("startByte", 0);
        s.endByte = sv.GetInt("endByte", -1);
        s.downloadedBytes = sv.GetInt("downloadedBytes", 0);
        s.status = static_cast<SegmentStatus>(sv.GetInt("status", 0));
        if (s.status == SegmentStatus::Downloading || s.status == SegmentStatus::Connecting || s.status == SegmentStatus::Paused)
            s.status = SegmentStatus::Pending;
        if (s.endByte >= s.startByte && s.startByte + s.downloadedBytes > s.endByte)
            s.status = SegmentStatus::Completed;
        parsedSegs.push_back(std::move(s));
    }

    item.totalBytes = tot;
    if (item.etag.empty()) item.etag = root.GetString("etag");
    item.segments = std::move(parsedSegs);
    int64_t sum = 0;
    for (const auto& s : item.segments) sum += s.downloadedBytes;
    item.downloadedBytes = sum;
    return true;
}

void InitializeSegments(DownloadItem& item) {
    item.segments.clear();
    item.downloadedBytes = 0;

    if (!item.isResumable || item.totalBytes <= 0) {
        SegmentInfo s;
        s.index = 0;
        s.startByte = 0;
        s.endByte = item.totalBytes > 0 ? (item.totalBytes - 1) : -1;
        s.status = SegmentStatus::Pending;
        item.segments.push_back(std::move(s));
        return;
    }

    int count = std::clamp(item.maxConnections, 1, 32);
    while (count > 1 && (item.totalBytes / count) < kMinInitialSegmentSize)
        --count;

    int64_t chunk = item.totalBytes / count;
    int64_t cursor = 0;
    for (int i = 0; i < count; ++i) {
        int64_t end = (i == count - 1) ? (item.totalBytes - 1) : (cursor + chunk - 1);
        SegmentInfo s;
        s.index = i;
        s.startByte = cursor;
        s.endByte = end;
        s.status = SegmentStatus::Pending;
        item.segments.push_back(std::move(s));
        cursor = end + 1;
    }
}

void PreallocateFile(HANDLE hFile, int64_t totalBytes) {
    if (totalBytes <= 0) return;
    DWORD br = 0;
    // Sparse hint is optional and helps fast allocation on NTFS (Win7+)
    DeviceIoControl(hFile, 0x000900C4 /* FSCTL_SET_SPARSE */, nullptr, 0, nullptr, 0, &br, nullptr);
    LARGE_INTEGER li{};
    li.QuadPart = totalBytes;
    if (SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) {
        SetEndOfFile(hFile);
    }
}

bool WriteAtOffset(HANDLE hFile, std::mutex& fileMtx, int64_t offset, const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lk(fileMtx);
    LARGE_INTEGER li{};
    li.QuadPart = offset;
    if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) return false;
    size_t done = 0;
    while (done < len) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - done, 4 * 1024 * 1024));
        DWORD written = 0;
        if (!WriteFile(hFile, data + done, chunk, &written, nullptr) || written == 0)
            return false;
        done += written;
    }
    return true;
}

int AcquireNextOrSplitSegment(
    DownloadItem& item,
    std::mutex& itemStateMtx,
    const std::map<int, int64_t>& inFlightEnd) {

    std::lock_guard<std::mutex> lk(itemStateMtx);

    for (size_t i = 0; i < item.segments.size(); ++i) {
        auto& s = item.segments[i];
        if (s.status == SegmentStatus::Pending && (s.endByte < 0 || s.RemainingBytes() > 0)) {
            s.status = SegmentStatus::Connecting;
            return static_cast<int>(i);
        }
    }

    if (!item.isResumable || item.totalBytes <= 0)
        return -1;

    int bestIdx = -1;
    int64_t maxSafeRemaining = 0;
    int64_t bestSafeStart = 0;

    for (size_t i = 0; i < item.segments.size(); ++i) {
        const auto& active = item.segments[i];
        if (active.status != SegmentStatus::Downloading || active.endByte < active.startByte)
            continue;

        int64_t committedEnd = active.startByte + active.downloadedBytes;
        auto it = inFlightEnd.find(active.index);
        int64_t reservedEnd = (it != inFlightEnd.end()) ? (it->second + 1) : committedEnd;
        int64_t safeStart = std::max(committedEnd, reservedEnd);
        int64_t remaining = active.endByte - safeStart + 1;

        if (remaining >= kMinDynamicSplitSize && remaining > maxSafeRemaining) {
            maxSafeRemaining = remaining;
            bestIdx = static_cast<int>(i);
            bestSafeStart = safeStart;
        }
    }

    if (bestIdx < 0) return -1;

    int64_t splitPoint = bestSafeStart + (maxSafeRemaining / 2);
    int64_t originalEnd = item.segments[bestIdx].endByte;
    item.segments[bestIdx].endByte = splitPoint - 1;

    SegmentInfo newSeg;
    newSeg.index = static_cast<int>(item.segments.size());
    newSeg.startByte = splitPoint;
    newSeg.endByte = originalEnd;
    newSeg.status = SegmentStatus::Connecting;
    item.segments.push_back(std::move(newSeg));
    return static_cast<int>(item.segments.size() - 1);
}

bool DownloadSegmentWithRetry(
    DownloadItem& item,
    size_t segIdx,
    const AppSettings& settings,
    HANDLE hFile,
    std::mutex& fileMtx,
    SpeedThrottler& globalThrottler,
    SpeedThrottler& itemThrottler,
    std::mutex& itemStateMtx,
    std::map<int, int64_t>& inFlightEnd,
    const std::atomic<bool>& mainCancel,
    const std::shared_ptr<http::CancelHandle>& workerHandle,
    std::string& fatalErrOut) {

    int maxRetries = std::clamp(settings.maxRetries, 0, 20);
    int attempt = 0;

    auto returnAsPendingIfIncomplete = [&]() {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        auto& s = item.segments[segIdx];
        inFlightEnd.erase(s.index);
        if (s.status != SegmentStatus::Completed && s.status != SegmentStatus::Error) {
            s.status = SegmentStatus::Pending;
            s.speedBytesPerSec = 0.0;
        }
    };

    while (!mainCancel.load() && !workerHandle->cancelled.load()) {
        int64_t startOffset = 0;
        int64_t endOffset = -1;
        std::string urlSnapshot;
        bool isResumableSnap = false;
        int segLogicalId = 0;

        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            auto& s = item.segments[segIdx];
            startOffset = s.startByte + s.downloadedBytes;
            endOffset = s.endByte;
            segLogicalId = s.index;
            if (endOffset >= s.startByte && startOffset > endOffset) {
                s.status = SegmentStatus::Completed;
                s.speedBytesPerSec = 0.0;
                inFlightEnd.erase(segLogicalId);
                return true;
            }
            s.status = SegmentStatus::Connecting;
            s.lastError.clear();
            urlSnapshot = item.EffectiveUrl();
            isResumableSnap = item.isResumable;
        }

        http::HttpRequest req;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            req = http::BuildRequestFromItem("GET", urlSnapshot, &item, settings);
        }
        if (isResumableSnap && endOffset >= startOffset) {
            req.hasRange = true;
            req.rangeStart = startOffset;
            req.rangeEnd = endOffset;
        } else if (isResumableSnap && startOffset > 0) {
            req.hasRange = true;
            req.rangeStart = startOffset;
            req.rangeEnd = -1;
        }

        bool segmentDone = false;
        bool fallbackReset = false;

        auto resp = http::Execute(req, settings, mainCancel,
            [&](const uint8_t* data, size_t len) -> bool {
                if (mainCancel.load() || workerHandle->cancelled.load())
                    return false;

                int64_t writeOffset = 0;
                size_t writeLen = 0;
                {
                    std::lock_guard<std::mutex> lk(itemStateMtx);
                    auto& s = item.segments[segIdx];
                    if (s.status != SegmentStatus::Downloading)
                        s.status = SegmentStatus::Downloading;

                    writeOffset = s.startByte + s.downloadedBytes;
                    if (s.endByte >= s.startByte) {
                        int64_t allowed = s.endByte - writeOffset + 1;
                        if (allowed <= 0) {
                            s.status = SegmentStatus::Completed;
                            s.speedBytesPerSec = 0.0;
                            segmentDone = true;
                            return false;
                        }
                        writeLen = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(len), allowed));
                    } else {
                        writeLen = len;
                    }
                    inFlightEnd[segLogicalId] = writeOffset + static_cast<int64_t>(writeLen) - 1;
                }

                if (itemThrottler.GetBytesPerSecond() > 0)
                    itemThrottler.Throttle(static_cast<int>(writeLen), workerHandle->cancelled);
                if (globalThrottler.GetBytesPerSecond() > 0)
                    globalThrottler.Throttle(static_cast<int>(writeLen), workerHandle->cancelled);

                if (mainCancel.load() || workerHandle->cancelled.load())
                    return false;

                if (!WriteAtOffset(hFile, fileMtx, writeOffset, data, writeLen)) {
                    fallbackReset = false;
                    return false;
                }

                {
                    std::lock_guard<std::mutex> lk(itemStateMtx);
                    auto& s = item.segments[segIdx];
                    s.downloadedBytes += static_cast<int64_t>(writeLen);
                    if (s.endByte >= s.startByte && s.startByte + s.downloadedBytes > s.endByte) {
                        s.status = SegmentStatus::Completed;
                        s.speedBytesPerSec = 0.0;
                        segmentDone = true;
                        return false;
                    }
                }
                return true;
            },
            workerHandle);

        if (!mainCancel.load() && workerHandle->cancelled.load() && !segmentDone) {
            returnAsPendingIfIncomplete();
            return true;
        }
        if (mainCancel.load()) {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            inFlightEnd.erase(segLogicalId);
            return true;
        }

        if (segmentDone) {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            inFlightEnd.erase(segLogicalId);
            return true;
        }

        // Handle 200 OK instead of 206 Partial Content
        if (isResumableSnap && startOffset > 0 && resp.statusCode == 200) {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            if (segLogicalId == 0 && item.segments.size() == 1) {
                item.segments[segIdx].downloadedBytes = 0;
                item.isResumable = false;
                fallbackReset = true;
            } else {
                resp.success = false;
                resp.errorMessage = "Sunucu aralik (Range) istegini reddetti.";
            }
        }

        if (resp.success && !fallbackReset) {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            auto& s = item.segments[segIdx];
            if (s.endByte < 0 || s.RemainingBytes() == 0) {
                s.status = SegmentStatus::Completed;
                s.speedBytesPerSec = 0.0;
                inFlightEnd.erase(segLogicalId);
                return true;
            }
            resp.errorMessage = "Baglanti veri tamamlanmadan kapandi.";
        }

        ++attempt;
        std::string errMsg = resp.errorMessage.empty() ? "Baglanti hatasi" : resp.errorMessage;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            auto& s = item.segments[segIdx];
            s.lastError = errMsg;
            s.speedBytesPerSec = 0.0;
            if (!item.isResumable && s.downloadedBytes > 0) s.downloadedBytes = 0;
            inFlightEnd.erase(segLogicalId);
        }
        LogItemThreadSafe(item, itemStateMtx, "Segmented",
            "Segment #" + std::to_string(segLogicalId) + " deneme " +
            std::to_string(attempt) + "/" + std::to_string(maxRetries) + " hatasi: " + errMsg);

        if (attempt > maxRetries) {
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.segments[segIdx].status = SegmentStatus::Error;
            }
            fatalErrOut = errMsg;
            return false;
        }

        int delayMs = std::min(8000, 500 * (1 << std::min(attempt - 1, 4)));
        for (int waited = 0; waited < delayMs; waited += 50) {
            if (mainCancel.load()) return true;
            if (workerHandle->cancelled.load()) {
                returnAsPendingIfIncomplete();
                return true;
            }
            Sleep(50);
        }
    }

    if (!mainCancel.load() && workerHandle->cancelled.load())
        returnAsPendingIfIncomplete();
    return true;
}

} // namespace

void SegmentedDownloadEngine::Download(
    DownloadItem& item,
    const AppSettings& settings,
    SpeedThrottler& globalThrottler,
    SpeedThrottler& itemThrottler,
    const std::function<void(const DownloadItem&)>& onProgress,
    const std::shared_ptr<LiveDownloadControl>& control,
    std::mutex& itemStateMtx) {

    const auto& mainCancel = control->cancelRequested;
    std::string metaPath;
    std::string tempPartPath;
    std::string saveDir;
    std::string fileName;
    std::string effUrl;

    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.errorMessage.clear();
        item.transientStatusDetail.clear();
        tempPartPath = item.tempPartPath;
        metaPath = tempPartPath + ".meta";
        saveDir = item.saveDirectory;
        fileName = item.fileName;
        effUrl = item.EffectiveUrl();
        itemThrottler.SetBytesPerSecond(item.speedLimitBytesPerSec);
    }

    win7::EnsureDirectoryRecursive(str::ToWide(str::GetDirectoryFromPath(tempPartPath)));
    win7::EnsureDirectoryRecursive(str::ToWide(saveDir));

    bool isResuming = false;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        isResuming = TryLoadMetaIfValid(item, metaPath);
    }

    bool serverChanged = false;
    if (!isResuming || item.totalBytes < 0) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Probing;
            snap = item;
        }
        onProgress(snap);

        DownloadItem headerCopy;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            headerCopy = item;
        }
        auto probe = UrlProbeService::Probe(effUrl, settings, &headerCopy, &mainCancel);
        if (mainCancel.load()) {
            DownloadItem cancelSnap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.status = DownloadStatus::Paused;
                item.speedBytesPerSec = 0.0;
                cancelSnap = item;
            }
            onProgress(cancelSnap);
            return;
        }
        if (!probe.success) {
            DownloadItem errSnap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.status = DownloadStatus::Error;
                item.errorMessage = probe.errorMessage.empty() ? "Sunucuya baglanilamadi." : probe.errorMessage;
                errSnap = item;
            }
            onProgress(errSnap);
            return;
        }

        std::lock_guard<std::mutex> lk(itemStateMtx);
        serverChanged = isResuming &&
            ((item.totalBytes > 0 && probe.totalBytes > 0 && item.totalBytes != probe.totalBytes) ||
             (!item.etag.empty() && !probe.etag.empty() && item.etag != probe.etag));

        item.finalUrl = probe.finalUrl;
        item.totalBytes = probe.totalBytes;
        item.isResumable = probe.isResumable;
        item.contentType = probe.contentType;
        item.etag = probe.etag;
        item.lastModified = probe.lastModified;

        if ((item.fileName.empty() || item.fileName == "download.bin") && !probe.fileName.empty()) {
            item.fileName = probe.fileName;
            item.category = classify::Classify(item.fileName, item.contentType);
        }

        if (!isResuming || serverChanged || item.segments.empty())
            InitializeSegments(item);
    }

    DownloadItem startSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.status = DownloadStatus::Downloading;
        if (item.segments.empty()) InitializeSegments(item);

        // When resuming with more connections (e.g. 4 -> 16), pre-split pending segments
        // so all workers get ranges immediately instead of exiting while initial workers connect.
        if (item.isResumable && item.totalBytes > 0) {
            int desired = std::clamp(item.maxConnections, 1, 32);
            int incompleteCount = 0;
            for (const auto& s : item.segments) {
                if (s.status == SegmentStatus::Pending && s.RemainingBytes() > 0) ++incompleteCount;
            }
            while (incompleteCount < desired) {
                int bestIdx = -1;
                int64_t bestRem = 0;
                for (size_t i = 0; i < item.segments.size(); ++i) {
                    const auto& s = item.segments[i];
                    if (s.status != SegmentStatus::Pending || s.endByte < s.startByte) continue;
                    int64_t rem = s.RemainingBytes();
                    if (rem >= kMinDynamicSplitSize && rem > bestRem) {
                        bestRem = rem;
                        bestIdx = static_cast<int>(i);
                    }
                }
                if (bestIdx < 0) break;
                int64_t safeStart = item.segments[bestIdx].startByte + item.segments[bestIdx].downloadedBytes;
                int64_t splitPoint = safeStart + (bestRem / 2);
                int64_t origEnd = item.segments[bestIdx].endByte;
                item.segments[bestIdx].endByte = splitPoint - 1;

                SegmentInfo newSeg;
                newSeg.index = static_cast<int>(item.segments.size());
                newSeg.startByte = splitPoint;
                newSeg.endByte = origEnd;
                newSeg.status = SegmentStatus::Pending;
                item.segments.push_back(std::move(newSeg));
                ++incompleteCount;
            }
        }
        startSnap = item;
    }
    onProgress(startSnap);

    HANDLE hFile = CreateFileW(str::ToWide(tempPartPath).c_str(),
        GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        DownloadItem errSnap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            item.errorMessage = "Gecici parca dosyasi olusturulamadi.";
            errSnap = item;
        }
        onProgress(errSnap);
        return;
    }

    bool freshStart = !isResuming || serverChanged;
    if (item.totalBytes > 0 && freshStart)
        PreallocateFile(hFile, item.totalBytes);

    std::mutex fileMtx;
    std::map<int, int64_t> inFlightEnd;

    struct WorkerSlot {
        int id = 0;
        std::shared_ptr<http::CancelHandle> handle;
        bool cancelRequested = false;
        bool finished = false;
        std::thread thr;
    };

    std::mutex poolMtx;
    std::vector<std::unique_ptr<WorkerSlot>> pool;
    int nextWorkerId = 0;
    std::atomic<bool> shuttingDown{ false };
    std::string fatalError;
    HANDLE doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    auto getDesiredWorkers = [&]() -> int {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        return (item.isResumable && item.totalBytes > 0)
            ? std::clamp(item.maxConnections, 1, 32)
            : 1;
    };

    auto hasPendingWork = [&]() -> bool {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        for (const auto& s : item.segments) {
            if (s.status == SegmentStatus::Pending && (s.endByte < 0 || s.RemainingBytes() > 0))
                return true;
        }
        return false;
    };

    auto hasSplittableWork = [&]() -> bool {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        for (const auto& s : item.segments) {
            if (s.status == SegmentStatus::Pending && (s.endByte < 0 || s.RemainingBytes() > 0))
                return true;
            if (s.status == SegmentStatus::Downloading && s.endByte >= s.startByte) {
                int64_t committed = s.startByte + s.downloadedBytes;
                auto it = inFlightEnd.find(s.index);
                int64_t reserved = (it != inFlightEnd.end()) ? (it->second + 1) : committed;
                int64_t safeStart = std::max(committed, reserved);
                if (s.endByte - safeStart + 1 >= kMinDynamicSplitSize)
                    return true;
            }
        }
        return false;
    };

    // Forward declare lambda wrapper via std::function for respawn guard
    std::function<void(bool)> reconcileWorkers;

    auto spawnWorkerLocked = [&](std::vector<std::unique_ptr<WorkerSlot>>& list) {
        auto slot = std::make_unique<WorkerSlot>();
        slot->id = ++nextWorkerId;
        slot->handle = std::make_shared<http::CancelHandle>();
        WorkerSlot* raw = slot.get();

        raw->thr = std::thread([&, raw]() {
            while (!mainCancel.load() && !raw->handle->cancelled.load()) {
                int segIdx = AcquireNextOrSplitSegment(item, itemStateMtx, inFlightEnd);
                if (segIdx < 0) break;

                std::string errOut;
                bool ok = DownloadSegmentWithRetry(
                    item, static_cast<size_t>(segIdx), settings,
                    hFile, fileMtx, globalThrottler, itemThrottler,
                    itemStateMtx, inFlightEnd, mainCancel, raw->handle, errOut);
                if (!ok) {
                    std::lock_guard<std::mutex> plk(poolMtx);
                    if (fatalError.empty()) fatalError = errOut;
                    shuttingDown.store(true);
                    control->cancelRequested.store(true);
                    for (auto& w : pool) {
                        if (w && w->handle) w->handle->Abort();
                    }
                    break;
                }
            }

            bool respawn = false;
            bool allDone = false;
            bool wasScaleDown = !mainCancel.load() && raw->handle->cancelled.load();
            {
                std::lock_guard<std::mutex> plk(poolMtx);
                raw->finished = true;
                int unfinishedAll = 0;
                int unfinishedActive = 0;
                for (const auto& w : pool) {
                    if (w && !w->finished) {
                        ++unfinishedAll;
                        if (!w->cancelRequested) ++unfinishedActive;
                    }
                }
                if (shuttingDown.load() || mainCancel.load() || !fatalError.empty()) {
                    allDone = (unfinishedAll == 0);
                } else if (unfinishedAll == 0 || (wasScaleDown && unfinishedActive < getDesiredWorkers())) {
                    respawn = hasPendingWork();
                    allDone = (unfinishedAll == 0 && !respawn);
                }
            }

            if (respawn) {
                reconcileWorkers(false);
            } else if (allDone && doneEvent) {
                SetEvent(doneEvent);
            }
        });

        list.push_back(std::move(slot));
    };

    reconcileWorkers = [&](bool allowSplitWithoutPending) {
        std::vector<std::shared_ptr<http::CancelHandle>> toAbort;
        {
            std::lock_guard<std::mutex> plk(poolMtx);
            if (shuttingDown.load() || mainCancel.load()) return;

            int desired = getDesiredWorkers();
            int activeCount = 0;
            for (const auto& w : pool) {
                if (w && !w->finished && !w->cancelRequested)
                    ++activeCount;
            }

            if (activeCount < desired) {
                if (allowSplitWithoutPending || hasPendingWork()) {
                    int addN = desired - activeCount;
                    for (int i = 0; i < addN; ++i)
                        spawnWorkerLocked(pool);
                }
            } else if (activeCount > desired) {
                int excess = activeCount - desired;
                for (auto it = pool.rbegin(); it != pool.rend() && excess > 0; ++it) {
                    auto& w = *it;
                    if (w && !w->finished && !w->cancelRequested) {
                        w->cancelRequested = true;
                        toAbort.push_back(w->handle);
                        --excess;
                    }
                }
            }
        }
        for (const auto& h : toAbort) {
            if (h) h->Abort();
        }
    };

    control->SetConnectionsChangedCallback([&]() {
        int curConns = 0;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            curConns = item.maxConnections;
        }
        LogItemThreadSafe(item, itemStateMtx, "Segmented",
            "Baglanti sayisi canli guncellendi: " + std::to_string(curConns));
        reconcileWorkers(true);
    });

    std::atomic<bool> monitorStop{ false };
    std::thread monitorThread([&]() {
        std::map<int, int64_t> lastSegBytes;
        int64_t lastTotal = 0;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            lastTotal = item.downloadedBytes;
        }
        uint64_t lastTick = GetTickCount64();
        uint64_t lastSave = lastTick;

        while (!monitorStop.load() && !mainCancel.load()) {
            Sleep(250);
            if (monitorStop.load() || mainCancel.load()) break;

            uint64_t now = GetTickCount64();
            double dt = std::max(0.05, static_cast<double>(now - lastTick) / 1000.0);
            lastTick = now;

            int64_t total = 0;
            DownloadItem monSnap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                for (auto& seg : item.segments) {
                    int64_t cur = seg.downloadedBytes;
                    total += cur;
                    int64_t prev = lastSegBytes.count(seg.index) ? lastSegBytes[seg.index] : cur;
                    double inst = std::max(0.0, static_cast<double>(cur - prev) / dt);
                    seg.speedBytesPerSec = (seg.status == SegmentStatus::Downloading)
                        ? (seg.speedBytesPerSec * 0.6 + inst * 0.4)
                        : 0.0;
                    lastSegBytes[seg.index] = cur;
                }
                double totalInst = std::max(0.0, static_cast<double>(total - lastTotal) / dt);
                item.downloadedBytes = total;
                item.speedBytesPerSec = item.speedBytesPerSec * 0.55 + totalInst * 0.45;
                lastTotal = total;
                monSnap = item;
            }

            if (now - lastSave >= 2000) {
                SaveMeta(item, metaPath, itemStateMtx);
                lastSave = now;
            }

            reconcileWorkers(hasSplittableWork());
            onProgress(monSnap);
        }
    });

    LogItemThreadSafe(item, itemStateMtx, "Segmented",
        "Motor basliyor | Resuming=" + std::string(isResuming ? "true" : "false") +
        " | TotalBytes=" + std::to_string(item.totalBytes) +
        " | Workers=" + std::to_string(getDesiredWorkers()));

    reconcileWorkers(true);

    // Wait until workers complete or mainCancel triggers
    while (WaitForSingleObject(doneEvent, 100) == WAIT_TIMEOUT) {
        if (mainCancel.load()) {
            std::vector<std::shared_ptr<http::CancelHandle>> allHandles;
            {
                std::lock_guard<std::mutex> plk(poolMtx);
                for (const auto& w : pool) {
                    if (w && w->handle) allHandles.push_back(w->handle);
                }
            }
            for (const auto& h : allHandles) h->Abort();
            break;
        }
    }

    shuttingDown.store(true);
    control->ClearConnectionsChangedCallback();

    // Join all spawned worker threads safely
    for (;;) {
        std::thread toJoin;
        {
            std::lock_guard<std::mutex> plk(poolMtx);
            for (auto& w : pool) {
                if (w && w->thr.joinable()) {
                    toJoin = std::move(w->thr);
                    break;
                }
            }
        }
        if (!toJoin.joinable()) break;
        toJoin.join();
    }

    monitorStop.store(true);
    if (monitorThread.joinable()) monitorThread.join();
    if (doneEvent) CloseHandle(doneEvent);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);

    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        int64_t sum = 0;
        for (auto& s : item.segments) {
            sum += s.downloadedBytes;
            s.speedBytesPerSec = 0.0;
        }
        item.downloadedBytes = sum;
        item.speedBytesPerSec = 0.0;
    }

    if (mainCancel.load() && fatalError.empty()) {
        DownloadItem pauseSnap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            for (auto& s : item.segments) {
                if (s.status == SegmentStatus::Downloading || s.status == SegmentStatus::Connecting)
                    s.status = SegmentStatus::Paused;
            }
            item.status = DownloadStatus::Paused;
            pauseSnap = item;
        }
        SaveMeta(item, metaPath, itemStateMtx);
        onProgress(pauseSnap);
        return;
    }

    bool anySegErr = false;
    bool missingBytes = false;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        for (const auto& s : item.segments) {
            if (s.status == SegmentStatus::Error) { anySegErr = true; break; }
        }
        missingBytes = (item.totalBytes > 0 && item.downloadedBytes < item.totalBytes);
    }

    if (!fatalError.empty() || anySegErr || missingBytes) {
        DownloadItem errSnap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            if (item.errorMessage.empty()) {
                if (!fatalError.empty()) item.errorMessage = fatalError;
                else {
                    for (const auto& s : item.segments) {
                        if (!s.lastError.empty()) { item.errorMessage = s.lastError; break; }
                    }
                    if (item.errorMessage.empty()) item.errorMessage = "Indirme tamamlanamadi.";
                }
            }
            errSnap = item;
        }
        SaveMeta(item, metaPath, itemStateMtx);
        onProgress(errSnap);
        return;
    }

    // Finalize destination file cleanly according to duplicate rule
    std::string finalDest = item.DestinationPath();
    if (GetFileAttributesW(str::ToWide(finalDest).c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (settings.duplicateRule == DuplicateFileRule::AutoRename) {
            finalDest = classify::MakeUniqueFilePath(item.saveDirectory, item.fileName);
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.fileName = str::GetFileNameFromPath(finalDest);
        }
    }

    if (!MoveFileExW(str::ToWide(tempPartPath).c_str(), str::ToWide(finalDest).c_str(), MOVEFILE_REPLACE_EXISTING)) {
        // Fallback copy across volumes (Temp on C: -> Save on D:)
        if (CopyFileW(str::ToWide(tempPartPath).c_str(), str::ToWide(finalDest).c_str(), FALSE)) {
            DeleteFileW(str::ToWide(tempPartPath).c_str());
        } else {
            DownloadItem errSnap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.status = DownloadStatus::Error;
                item.errorMessage = "Indirilen dosya hedef klasore tasinamadi.";
                errSnap = item;
            }
            onProgress(errSnap);
            return;
        }
    }
    DeleteFileW(str::ToWide(metaPath).c_str());

    auto sums = crypto::ComputeFileChecksums(str::ToWide(finalDest));
    DownloadItem doneSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        if (item.totalBytes < 0) item.totalBytes = item.downloadedBytes;
        item.sha256 = sums.sha256;
        item.md5 = sums.md5;
        item.completedAt = str::FormatNowIsoLocal();
        item.status = DownloadStatus::Completed;
        doneSnap = item;
    }
    LogItemThreadSafe(item, itemStateMtx, "Segmented", "Tamamlandi | SHA256=" + sums.sha256);
    onProgress(doneSnap);
}

} // namespace turbodm
