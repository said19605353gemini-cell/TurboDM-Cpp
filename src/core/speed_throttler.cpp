#include "speed_throttler.hpp"

#include <windows.h>
#include <algorithm>
#include <cmath>

namespace turbodm {

SpeedThrottler::SpeedThrottler(int64_t bytesPerSecond) {
    SetBytesPerSecond(bytesPerSecond);
}

void SpeedThrottler::SetBytesPerSecond(int64_t bps) {
    int64_t clamped = bps > 0 ? bps : 0;
    std::lock_guard<std::mutex> lk(mtx_);
    bytesPerSec_.store(clamped);
    lastTicksMs_ = GetTickCount64();
    availableTokens_ = clamped > 0 ? std::min(static_cast<double>(clamped), 65536.0) : 0.0;
}

void SpeedThrottler::Throttle(int byteCount, const std::atomic<bool>& cancel) {
    if (byteCount <= 0) return;

    while (!cancel.load()) {
        int64_t rate = bytesPerSec_.load();
        if (rate <= 0) return;

        int sleepMs = 0;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            rate = bytesPerSec_.load();
            if (rate <= 0) return;

            uint64_t now = GetTickCount64();
            uint64_t elapsed = (now >= lastTicksMs_) ? (now - lastTicksMs_) : 0;
            if (elapsed > 0) {
                double added = static_cast<double>(rate) * static_cast<double>(elapsed) / 1000.0;
                availableTokens_ = std::min(static_cast<double>(rate), availableTokens_ + added);
                lastTicksMs_ = now;
            }

            if (availableTokens_ >= byteCount || availableTokens_ >= rate * 0.5) {
                availableTokens_ -= byteCount;
                return;
            }

            double deficit = static_cast<double>(byteCount) - availableTokens_;
            double rawMs = std::ceil(deficit / static_cast<double>(rate) * 1000.0);
            sleepMs = static_cast<int>(std::clamp(rawMs, 5.0, 200.0));
        }

        Sleep(static_cast<DWORD>(sleepMs));
    }
}

} // namespace turbodm
