#include "hls_engine.hpp"
#include "category_classifier.hpp"
#include "crypto_utils.hpp"
#include "diag_logger.hpp"
#include "http_client.hpp"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <thread>
#include <vector>

namespace turbodm {

namespace {

struct HlsEntry {
    int seq = 0;
    std::string url;
    std::string keyUrl;
    bool hasExplicitIv = false;
    std::vector<uint8_t> explicitIv;
};

std::string GetHlsSegPath(const std::string& workDir, int idx) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "seg_%06d.bin", idx);
    return str::PathCombineUtf8(workDir, buf);
}

bool FileExistsSize(const std::string& path, int64_t* sizeOut = nullptr) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(str::ToWide(path).c_str(), GetFileExInfoStandard, &data))
        return false;
    if (sizeOut) {
        LARGE_INTEGER li{};
        li.HighPart = static_cast<LONG>(data.nFileSizeHigh);
        li.LowPart = data.nFileSizeLow;
        *sizeOut = li.QuadPart;
    }
    return true;
}

bool WriteAllBytesAtomic(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::wstring tmpW = str::ToWide(path + ".tmp");
    std::wstring dstW = str::ToWide(path);
    HANDLE h = CreateFileW(tmpW.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t done = 0;
    bool ok = true;
    while (done < bytes.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - done, 4 * 1024 * 1024));
        DWORD w = 0;
        if (!WriteFile(h, bytes.data() + done, chunk, &w, nullptr) || w == 0) {
            ok = false;
            break;
        }
        done += w;
    }
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmpW.c_str()); return false; }
    if (!MoveFileExW(tmpW.c_str(), dstW.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpW.c_str());
        return false;
    }
    return true;
}

bool ReadAllBytes(const std::string& path, std::vector<uint8_t>& out) {
    HANDLE h = CreateFileW(str::ToWide(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    out.resize(static_cast<size_t>(sz.QuadPart));
    size_t pos = 0;
    while (pos < out.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - pos, 4 * 1024 * 1024));
        DWORD r = 0;
        if (!ReadFile(h, out.data() + pos, chunk, &r, nullptr) || r == 0) break;
        pos += r;
    }
    CloseHandle(h);
    out.resize(pos);
    return true;
}

std::vector<uint8_t> ParseHexIv(std::string hex) {
    if (str::StartsWithIgnoreCase(hex, "0x")) hex = hex.substr(2);
    while (hex.size() < 32) hex.insert(hex.begin(), '0');
    std::vector<uint8_t> iv(16, 0);
    for (size_t i = 0; i < 16 && (i * 2 + 1) < hex.size(); ++i) {
        unsigned int v = 0;
        std::sscanf(hex.substr(i * 2, 2).c_str(), "%2x", &v);
        iv[i] = static_cast<uint8_t>(v);
    }
    return iv;
}

std::vector<uint8_t> CreateSeqIv(int seq) {
    std::vector<uint8_t> iv(16, 0);
    iv[12] = static_cast<uint8_t>((seq >> 24) & 0xFF);
    iv[13] = static_cast<uint8_t>((seq >> 16) & 0xFF);
    iv[14] = static_cast<uint8_t>((seq >> 8) & 0xFF);
    iv[15] = static_cast<uint8_t>(seq & 0xFF);
    return iv;
}

std::string ExtractQuotedAttr(const std::string& line, const std::string& attrName) {
    std::string lower = str::ToLowerAscii(line);
    std::string needle = str::ToLowerAscii(attrName) + "=\"";
    auto p = lower.find(needle);
    if (p == std::string::npos) return "";
    size_t start = p + needle.size();
    auto end = line.find('"', start);
    if (end == std::string::npos) return "";
    return line.substr(start, end - start);
}

std::string ExtractTokenAttr(const std::string& line, const std::string& attrName) {
    std::string lower = str::ToLowerAscii(line);
    std::string needle = str::ToLowerAscii(attrName) + "=";
    auto p = lower.find(needle);
    if (p == std::string::npos) return "";
    size_t start = p + needle.size();
    auto end = line.find(',', start);
    return str::Trim(end == std::string::npos ? line.substr(start) : line.substr(start, end - start));
}

bool DownloadBytesWithRetry(
    const std::string& url,
    const DownloadItem& tpl,
    const AppSettings& settings,
    const std::atomic<bool>& cancel,
    std::vector<uint8_t>& bytesOut,
    std::string& errOut,
    const std::shared_ptr<http::CancelHandle>& cancelHandle = nullptr) {

    int maxRetries = std::clamp(settings.maxRetries, 1, 10);
    for (int a = 1; a <= maxRetries; ++a) {
        if (cancel.load() || (cancelHandle && cancelHandle->cancelled.load())) return false;
        auto req = http::BuildRequestFromItem("GET", url, &tpl, settings);
        auto resp = http::Execute(req, settings, cancel, nullptr, cancelHandle);
        if (resp.cancelled) return false;
        if (resp.success) {
            bytesOut.assign(resp.body.begin(), resp.body.end());
            return true;
        }
        errOut = resp.errorMessage;
        if (a < maxRetries) {
            for (int w = 0; w < a * 500 && !cancel.load() && !(cancelHandle && cancelHandle->cancelled.load()); w += 50) Sleep(50);
        }
    }
    return false;
}

} // namespace

void HlsDownloadEngine::Download(
    DownloadItem& item,
    const AppSettings& settings,
    SpeedThrottler& globalThrottler,
    SpeedThrottler& itemThrottler,
    const std::function<void(const DownloadItem&)>& onProgress,
    const std::shared_ptr<LiveDownloadControl>& control,
    std::mutex& itemStateMtx) {

    const auto& mainCancel = control->cancelRequested;
    DownloadItem tplCopy;
    std::string effUrl;
    DownloadItem initSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.isHlsStream = true;
        item.isResumable = true;
        item.errorMessage.clear();
        item.status = DownloadStatus::Probing;
        itemThrottler.SetBytesPerSecond(item.speedLimitBytesPerSec);
        effUrl = item.EffectiveUrl();
        tplCopy = item;
        initSnap = item;
    }
    onProgress(initSnap);

    std::string workDir = str::PathCombineUtf8(settings.tempDirectory, "hls_" + item.id);
    win7::EnsureDirectoryRecursive(str::ToWide(workDir));
    win7::EnsureDirectoryRecursive(str::ToWide(item.saveDirectory));

    // Resolve Master -> Media playlist
    std::string mediaUrl = effUrl;
    std::string playlistText;
    bool resolvedOk = false;
    for (int hop = 0; hop < 4; ++hop) {
        auto req = http::BuildRequestFromItem("GET", mediaUrl, &tplCopy, settings);
        auto resp = http::Execute(req, settings, mainCancel);
        if (resp.cancelled) {
            DownloadItem snap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.status = DownloadStatus::Paused;
                snap = item;
            }
            onProgress(snap);
            return;
        }
        if (!resp.success) {
            DownloadItem snap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.status = DownloadStatus::Error;
                item.errorMessage = resp.errorMessage;
                snap = item;
            }
            onProgress(snap);
            return;
        }
        playlistText = resp.body;
        if (!str::ContainsIgnoreCase(playlistText, "#EXT-X-STREAM-INF:")) {
            resolvedOk = true;
            break;
        }

        auto lines = str::SplitLines(playlistText);
        int64_t bestBw = -1;
        std::string bestUrl;
        for (size_t i = 0; i + 1 < lines.size(); ++i) {
            if (!str::StartsWithIgnoreCase(lines[i], "#EXT-X-STREAM-INF:")) continue;
            if (lines[i + 1].empty() || lines[i + 1][0] == '#') continue;
            std::string bwStr = ExtractTokenAttr(lines[i], "BANDWIDTH");
            int64_t bw = bwStr.empty() ? 0 : std::strtoll(bwStr.c_str(), nullptr, 10);
            if (bw >= bestBw) {
                bestBw = bw;
                bestUrl = str::ResolveRelativeUrl(mediaUrl, lines[i + 1]);
            }
        }
        if (bestUrl.empty()) break;
        mediaUrl = bestUrl;
    }

    if (!resolvedOk) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            item.errorMessage = "HLS oynatma listesi cozulemedi.";
            snap = item;
        }
        onProgress(snap);
        return;
    }

    // Parse media segments & keys
    std::string initUrl;
    std::vector<HlsEntry> entries;
    int mediaSeq = 0;
    std::string currentKeyUrl;
    bool hasExplicitIv = false;
    std::vector<uint8_t> currentIv;
    bool expectSegment = false;

    for (const auto& line : str::SplitLines(playlistText)) {
        if (str::StartsWithIgnoreCase(line, "#EXT-X-MEDIA-SEQUENCE:")) {
            mediaSeq = std::atoi(line.c_str() + 22);
        } else if (str::StartsWithIgnoreCase(line, "#EXT-X-MAP:")) {
            std::string u = ExtractQuotedAttr(line, "URI");
            if (!u.empty()) initUrl = str::ResolveRelativeUrl(mediaUrl, u);
        } else if (str::StartsWithIgnoreCase(line, "#EXT-X-KEY:")) {
            std::string method = ExtractTokenAttr(line, "METHOD");
            if (str::EqualsIgnoreCase(method, "NONE")) {
                currentKeyUrl.clear();
                hasExplicitIv = false;
                currentIv.clear();
            } else if (str::EqualsIgnoreCase(method, "AES-128")) {
                std::string u = ExtractQuotedAttr(line, "URI");
                currentKeyUrl = u.empty() ? "" : str::ResolveRelativeUrl(mediaUrl, u);
                std::string ivHex = ExtractTokenAttr(line, "IV");
                if (!ivHex.empty()) {
                    hasExplicitIv = true;
                    currentIv = ParseHexIv(ivHex);
                } else {
                    hasExplicitIv = false;
                    currentIv.clear();
                }
            }
        } else if (str::StartsWithIgnoreCase(line, "#EXTINF:")) {
            expectSegment = true;
        } else if (!line.empty() && line[0] != '#' && expectSegment) {
            HlsEntry e;
            e.seq = mediaSeq + static_cast<int>(entries.size());
            e.url = str::ResolveRelativeUrl(mediaUrl, line);
            e.keyUrl = currentKeyUrl;
            e.hasExplicitIv = hasExplicitIv;
            e.explicitIv = currentIv;
            entries.push_back(std::move(e));
            expectSegment = false;
        }
    }

    if (entries.empty()) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            item.errorMessage = "HLS oynatma listesinde medya parcasi bulunamadi.";
            snap = item;
        }
        onProgress(snap);
        return;
    }

    int64_t initialDownloaded = 0;
    DownloadItem startSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.hlsTotalSegments = static_cast<int>(entries.size());
        item.status = DownloadStatus::Downloading;
        item.segments.clear();
        int compCount = 0;
        for (size_t i = 0; i < entries.size(); ++i) {
            int64_t fsz = 0;
            bool exists = FileExistsSize(GetHlsSegPath(workDir, static_cast<int>(i)), &fsz);
            SegmentInfo s;
            s.index = static_cast<int>(i);
            s.startByte = static_cast<int64_t>(i);
            s.endByte = static_cast<int64_t>(i);
            s.status = exists ? SegmentStatus::Completed : SegmentStatus::Pending;
            s.downloadedBytes = exists ? 1 : 0;
            if (exists) {
                ++compCount;
                initialDownloaded += fsz;
            }
            item.segments.push_back(std::move(s));
        }
        item.hlsCompletedSegments = compCount;
        item.downloadedBytes = initialDownloaded;
        startSnap = item;
    }
    onProgress(startSnap);

    std::vector<uint8_t> initBytes;
    if (!initUrl.empty()) {
        std::string initPath = str::PathCombineUtf8(workDir, "init.bin");
        if (!ReadAllBytes(initPath, initBytes)) {
            std::string err;
            if (!DownloadBytesWithRetry(initUrl, tplCopy, settings, mainCancel, initBytes, err)) {
                DownloadItem snap;
                {
                    std::lock_guard<std::mutex> lk(itemStateMtx);
                    item.status = mainCancel.load() ? DownloadStatus::Paused : DownloadStatus::Error;
                    if (!mainCancel.load()) item.errorMessage = err;
                    snap = item;
                }
                onProgress(snap);
                return;
            }
            WriteAllBytesAtomic(initPath, initBytes);
        }
    }

    std::mutex keyMtx;
    std::map<std::string, std::vector<uint8_t>> keyCache;
    std::atomic<int> nextIdx{ 0 };
    std::atomic<int64_t> totalBytesAtom{ initialDownloaded };

    std::mutex poolMtx;
    struct HlsSlot {
        std::atomic<bool> stopFlag{ false };
        std::shared_ptr<http::CancelHandle> handle;
        bool finished = false;
        std::thread thr;
    };
    std::vector<std::unique_ptr<HlsSlot>> pool;
    std::atomic<bool> workerError{ false };
    std::string fatalErr;
    HANDLE doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    auto getDesired = [&]() {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        return std::clamp(item.maxConnections, 1, 32);
    };

    auto spawnSlot = [&]() {
        auto slot = std::make_unique<HlsSlot>();
        slot->handle = std::make_shared<http::CancelHandle>();
        HlsSlot* raw = slot.get();
        raw->thr = std::thread([&, raw]() {
            while (!mainCancel.load() && !workerError.load() && !raw->stopFlag.load()) {
                int idx = nextIdx.fetch_add(1);
                if (idx >= static_cast<int>(entries.size())) break;

                std::string segPath = GetHlsSegPath(workDir, idx);
                if (FileExistsSize(segPath)) {
                    std::lock_guard<std::mutex> lk(itemStateMtx);
                    item.segments[idx].status = SegmentStatus::Completed;
                    item.segments[idx].downloadedBytes = 1;
                    continue;
                }

                {
                    std::lock_guard<std::mutex> lk(itemStateMtx);
                    item.segments[idx].status = SegmentStatus::Downloading;
                }

                const auto& entry = entries[idx];
                std::vector<uint8_t> data;
                std::string err;
                if (!DownloadBytesWithRetry(entry.url, tplCopy, settings, mainCancel, data, err, raw->handle)) {
                    if (!mainCancel.load() && !raw->stopFlag.load()) {
                        std::lock_guard<std::mutex> plk(poolMtx);
                        if (fatalErr.empty()) fatalErr = err.empty() ? "HLS parca indirilemedi." : err;
                        workerError.store(true);
                    } else {
                        std::lock_guard<std::mutex> lk(itemStateMtx);
                        item.segments[idx].status = SegmentStatus::Paused;
                    }
                    break;
                }

                if (itemThrottler.GetBytesPerSecond() > 0)
                    itemThrottler.Throttle(static_cast<int>(data.size()), mainCancel);
                if (globalThrottler.GetBytesPerSecond() > 0)
                    globalThrottler.Throttle(static_cast<int>(data.size()), mainCancel);
                if (mainCancel.load()) break;

                if (!entry.keyUrl.empty()) {
                    std::vector<uint8_t> aesKey;
                    {
                        std::lock_guard<std::mutex> klk(keyMtx);
                        auto it = keyCache.find(entry.keyUrl);
                        if (it != keyCache.end()) {
                            aesKey = it->second;
                        } else {
                            if (!DownloadBytesWithRetry(entry.keyUrl, tplCopy, settings, mainCancel, aesKey, err, raw->handle)) {
                                if (!mainCancel.load() && !raw->stopFlag.load()) {
                                    std::lock_guard<std::mutex> plk(poolMtx);
                                    if (fatalErr.empty()) fatalErr = "AES-128 anahtari indirilemedi.";
                                    workerError.store(true);
                                }
                                break;
                            }
                            keyCache[entry.keyUrl] = aesKey;
                        }
                    }
                    std::vector<uint8_t> plain;
                    auto iv = entry.hasExplicitIv ? entry.explicitIv : CreateSeqIv(entry.seq);
                    if (!crypto::DecryptAes128CbcPkcs7(data, aesKey, iv, plain)) {
                        std::lock_guard<std::mutex> plk(poolMtx);
                        if (fatalErr.empty()) fatalErr = "AES-128 HLS sifre cozme hatasi.";
                        workerError.store(true);
                        break;
                    }
                    data = std::move(plain);
                }

                WriteAllBytesAtomic(segPath, data);
                totalBytesAtom.fetch_add(static_cast<int64_t>(data.size()));

                {
                    std::lock_guard<std::mutex> lk(itemStateMtx);
                    item.segments[idx].status = SegmentStatus::Completed;
                    item.segments[idx].downloadedBytes = 1;
                }
            }

            std::lock_guard<std::mutex> plk(poolMtx);
            raw->finished = true;
            bool anyRunning = false;
            for (const auto& w : pool) {
                if (w && !w->finished) { anyRunning = true; break; }
            }
            if (!anyRunning && doneEvent) SetEvent(doneEvent);
        });
        pool.push_back(std::move(slot));
    };

    auto reconcile = [&]() {
        std::vector<std::shared_ptr<http::CancelHandle>> toAbort;
        {
            std::lock_guard<std::mutex> plk(poolMtx);
            if (mainCancel.load() || workerError.load()) return;
            if (nextIdx.load() >= static_cast<int>(entries.size())) return;

            int desired = getDesired();
            int active = 0;
            for (const auto& w : pool) {
                if (w && !w->finished && !w->stopFlag.load()) ++active;
            }
            if (active < desired) {
                for (int i = 0; i < desired - active; ++i) spawnSlot();
            } else if (active > desired) {
                int excess = active - desired;
                for (auto it = pool.rbegin(); it != pool.rend() && excess > 0; ++it) {
                    auto& w = *it;
                    if (w && !w->finished && !w->stopFlag.load()) {
                        w->stopFlag.store(true);
                        if (w->handle) toAbort.push_back(w->handle);
                        --excess;
                    }
                }
            }
        }
        for (const auto& h : toAbort) h->Abort();
    };

    control->SetConnectionsChangedCallback(reconcile);
    reconcile();

    std::atomic<bool> monStop{ false };
    std::thread monitorThread([&]() {
        int64_t lastBytes = totalBytesAtom.load();
        uint64_t lastTick = GetTickCount64();
        while (!monStop.load() && !mainCancel.load()) {
            Sleep(300);
            if (monStop.load() || mainCancel.load()) break;
            reconcile();

            uint64_t now = GetTickCount64();
            double dt = std::max(0.05, static_cast<double>(now - lastTick) / 1000.0);
            lastTick = now;

            int64_t cur = totalBytesAtom.load();
            double inst = std::max(0.0, static_cast<double>(cur - lastBytes) / dt);
            lastBytes = cur;

            DownloadItem monSnap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.downloadedBytes = cur;
                item.speedBytesPerSec = item.speedBytesPerSec * 0.55 + inst * 0.45;
                int doneSegs = 0;
                for (const auto& s : item.segments) {
                    if (s.status == SegmentStatus::Completed) ++doneSegs;
                }
                item.hlsCompletedSegments = doneSegs;
                if (doneSegs > 0) {
                    item.totalBytes = static_cast<int64_t>(
                        (static_cast<double>(cur) / doneSegs) * static_cast<double>(entries.size()));
                }
                monSnap = item;
            }
            onProgress(monSnap);
        }
    });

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
    control->ClearConnectionsChangedCallback();

    for (;;) {
        std::thread tj;
        {
            std::lock_guard<std::mutex> plk(poolMtx);
            for (auto& w : pool) {
                if (w && w->thr.joinable()) { tj = std::move(w->thr); break; }
            }
        }
        if (!tj.joinable()) break;
        tj.join();
    }

    monStop.store(true);
    if (monitorThread.joinable()) monitorThread.join();
    if (doneEvent) CloseHandle(doneEvent);

    if (mainCancel.load()) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Paused;
            item.speedBytesPerSec = 0.0;
            snap = item;
        }
        onProgress(snap);
        return;
    }

    if (workerError.load() || !fatalErr.empty()) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            item.errorMessage = fatalErr.empty() ? "HLS akisi indirilemedi." : fatalErr;
            item.speedBytesPerSec = 0.0;
            snap = item;
        }
        onProgress(snap);
        return;
    }

    // Merge segments cleanly into destination
    DownloadItem mergeSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.status = DownloadStatus::Merging;
        item.speedBytesPerSec = 0.0;
        mergeSnap = item;
    }
    onProgress(mergeSnap);

    std::string finalDest = item.DestinationPath();
    if (GetFileAttributesW(str::ToWide(finalDest).c_str()) != INVALID_FILE_ATTRIBUTES &&
        settings.duplicateRule == DuplicateFileRule::AutoRename) {
        finalDest = classify::MakeUniqueFilePath(item.saveDirectory, item.fileName);
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.fileName = str::GetFileNameFromPath(finalDest);
    }

    HANDLE hOut = CreateFileW(str::ToWide(finalDest).c_str(), GENERIC_WRITE, 0,
        nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            item.errorMessage = "HLS cikis dosyasi olusturulamadi.";
            snap = item;
        }
        onProgress(snap);
        return;
    }

    int64_t finalSize = 0;
    auto writeVec = [&](const std::vector<uint8_t>& buf) -> bool {
        size_t pos = 0;
        while (pos < buf.size()) {
            DWORD ch = static_cast<DWORD>(std::min<size_t>(buf.size() - pos, 4 * 1024 * 1024));
            DWORD w = 0;
            if (!WriteFile(hOut, buf.data() + pos, ch, &w, nullptr) || w == 0) {
                return false;
            }
            pos += w;
        }
        finalSize += static_cast<int64_t>(buf.size());
        return true;
    };

    bool writeOk = true;
    if (!initBytes.empty()) writeOk = writeVec(initBytes);
    for (size_t i = 0; i < entries.size(); ++i) {
        std::string sp = GetHlsSegPath(workDir, static_cast<int>(i));
        if (writeOk) {
            std::vector<uint8_t> segBytes;
            if (ReadAllBytes(sp, segBytes)) writeOk = writeVec(segBytes);
        }
        if (writeOk) DeleteFileW(str::ToWide(sp).c_str());
    }
    CloseHandle(hOut);
    if (!writeOk) {
        DeleteFileW(str::ToWide(finalDest).c_str());
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            item.errorMessage = "HLS dosyasi diske yazilamadi (disk dolu olabilir).";
            snap = item;
        }
        onProgress(snap);
        return;
    }
    DeleteFileW(str::ToWide(str::PathCombineUtf8(workDir, "init.bin")).c_str());
    RemoveDirectoryW(str::ToWide(workDir).c_str());

    auto sums = crypto::ComputeFileChecksums(str::ToWide(finalDest));
    DownloadItem doneSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.downloadedBytes = finalSize;
        item.totalBytes = finalSize;
        item.hlsCompletedSegments = item.hlsTotalSegments;
        item.sha256 = sums.sha256;
        item.md5 = sums.md5;
        item.completedAt = str::FormatNowIsoLocal();
        item.status = DownloadStatus::Completed;
        doneSnap = item;
    }
    diag::LogItem(&item, "HLS", "Tamamlandi | Parcalar=" + std::to_string(entries.size()) + " | SHA256=" + sums.sha256);
    onProgress(doneSnap);
}

} // namespace turbodm
