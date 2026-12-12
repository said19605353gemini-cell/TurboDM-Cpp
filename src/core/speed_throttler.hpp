#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>

namespace turbodm {

class SpeedThrottler {
public:
    explicit SpeedThrottler(int64_t bytesPerSecond = 0);

    int64_t GetBytesPerSecond() const {
        return bytesPerSec_.load();
    }

    void SetBytesPerSecond(int64_t bps);

    // Blocks until token budget permits transferring byteCount (or cancelled)
    void Throttle(int byteCount, const std::atomic<bool>& cancel);

private:
    mutable std::mutex mtx_;
    std::atomic<int64_t> bytesPerSec_{ 0 };
    double availableTokens_ = 0.0;
    uint64_t lastTicksMs_ = 0;
};

} // namespace turbodm
