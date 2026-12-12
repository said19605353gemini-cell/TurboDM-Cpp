#pragma once

#include "models.hpp"
#include <atomic>
#include <string>

namespace turbodm {

class UrlProbeService {
public:
    static UrlProbeResult Probe(
        const std::string& url,
        const AppSettings& settings,
        const DownloadItem* headerTemplate = nullptr,
        const std::atomic<bool>* cancel = nullptr);
};

} // namespace turbodm
