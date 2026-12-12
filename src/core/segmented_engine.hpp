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
    std::function<void()> onConnectionsChanged;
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
