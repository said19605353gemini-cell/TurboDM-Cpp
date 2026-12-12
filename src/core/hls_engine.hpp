#pragma once

#include "models.hpp"
#include "segmented_engine.hpp"
#include "speed_throttler.hpp"
#include <functional>
#include <memory>
#include <mutex>

namespace turbodm {

class HlsDownloadEngine {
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
