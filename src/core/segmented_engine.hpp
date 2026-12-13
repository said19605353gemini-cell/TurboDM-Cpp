#pragma once

#include "models.hpp"
#include "speed_throttler.hpp"
#include <atomic>
#include <functional>
#include <mutex>

namespace turbodm {

class LiveDownloadControl {
public:
    std::atomic<bool> cancelRequested{ false };

    void SetConnectionsChangedCallback(std::function<void()> cb) {
        std::lock_guard<std::mutex> lk(cbMtx_);
        onConnectionsChanged_ = std::move(cb);
    }

    void ClearConnectionsChangedCallback() {
        std::lock_guard<std::mutex> lk(cbMtx_);
        onConnectionsChanged_ = nullptr;
    }

    void NotifyConnectionsChanged() {
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lk(cbMtx_);
            cb = onConnectionsChanged_;
        }
        if (cb) cb();
    }

private:
    std::mutex cbMtx_;
    std::function<void()> onConnectionsChanged_;
};

class SegmentedDownloadEngine {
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
