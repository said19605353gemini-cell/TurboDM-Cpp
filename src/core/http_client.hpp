#pragma once

#include "models.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace turbodm::http {

struct CancelHandle {
    std::mutex mtx;
    HINTERNET activeReq = nullptr;
    std::atomic<bool> cancelled{ false };

    void AttachRequest(HINTERNET req) {
        std::lock_guard<std::mutex> lk(mtx);
        activeReq = req;
    }

    void DetachRequest() {
        std::lock_guard<std::mutex> lk(mtx);
        activeReq = nullptr;
    }

    void Abort() {
        cancelled.store(true);
        std::lock_guard<std::mutex> lk(mtx);
        if (activeReq) {
            WinHttpCloseHandle(activeReq);
            activeReq = nullptr;
        }
    }
};

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::string referer;
    std::string userAgent;
    std::string cookie;
    std::map<std::string, std::string> customHeaders;
    bool hasRange = false;
    int64_t rangeStart = 0;
    int64_t rangeEnd = -1; // -1 = open-ended
    int timeoutSeconds = 25;
};

struct HttpResponse {
    bool success = false;
    bool cancelled = false;
    int statusCode = 0;
    std::string statusText;
    std::string finalUrl;
    std::string contentType;
    std::string contentDisposition;
    std::string acceptRanges;
    std::string contentRange;
    std::string etag;
    std::string lastModified;
    int64_t contentLength = -1;
    std::string body; // populated when streamCallback is null
    std::string errorMessage;
};

using StreamChunkCallback = std::function<bool(const uint8_t* data, size_t len)>;

HttpResponse Execute(
    const HttpRequest& req,
    const AppSettings& settings,
    const std::atomic<bool>& cancel,
    const StreamChunkCallback& onChunk = nullptr,
    const std::shared_ptr<CancelHandle>& handleTracker = nullptr);

HttpRequest BuildRequestFromItem(
    const std::string& method,
    const std::string& url,
    const DownloadItem* item,
    const AppSettings& settings);

} // namespace turbodm::http
