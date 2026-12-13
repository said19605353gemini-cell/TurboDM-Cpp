#include "url_probe.hpp"
#include "category_classifier.hpp"
#include "diag_logger.hpp"
#include "http_client.hpp"
#include "str_utils.hpp"
#include "video_site.hpp"

#include <algorithm>
#include <cstdlib>

namespace turbodm {

namespace {

int64_t ParseContentRangeTotal(const std::string& cr) {
    auto slash = cr.rfind('/');
    if (slash == std::string::npos || slash + 1 >= cr.size()) return -1;
    std::string totalStr = str::Trim(cr.substr(slash + 1));
    if (totalStr == "*" || totalStr.empty()) return -1;
    return std::strtoll(totalStr.c_str(), nullptr, 10);
}

std::string ParseFilenameFromDisposition(const std::string& cd) {
    if (cd.empty()) return "";
    // Try filename*=UTF-8''...
    std::string lower = str::ToLowerAscii(cd);
    size_t star = lower.find("filename*=");
    if (star != std::string::npos) {
        std::string tail = cd.substr(star + 10);
        auto semi = tail.find(';');
        if (semi != std::string::npos) tail.resize(semi);
        tail = str::Trim(tail);
        auto q1 = tail.find('\'');
        if (q1 != std::string::npos) {
            auto q2 = tail.find('\'', q1 + 1);
            if (q2 != std::string::npos) tail = tail.substr(q2 + 1);
        }
        while (!tail.empty() && (tail.front() == '"' || tail.front() == '\'')) tail.erase(tail.begin());
        while (!tail.empty() && (tail.back() == '"' || tail.back() == '\'')) tail.pop_back();
        if (!tail.empty()) return classify::SanitizeFileName(str::UrlDecode(tail));
    }

    size_t plain = lower.find("filename=");
    if (plain != std::string::npos) {
        std::string tail = cd.substr(plain + 9);
        auto semi = tail.find(';');
        if (semi != std::string::npos) tail.resize(semi);
        tail = str::Trim(tail);
        while (!tail.empty() && (tail.front() == '"' || tail.front() == '\'')) tail.erase(tail.begin());
        while (!tail.empty() && (tail.back() == '"' || tail.back() == '\'')) tail.pop_back();
        if (!tail.empty()) return classify::SanitizeFileName(str::UrlDecode(tail));
    }
    return "";
}

std::string ResolveFileName(const http::HttpResponse& resp, const std::string& finalUrl, const std::string& contentType) {
    std::string fromCd = ParseFilenameFromDisposition(resp.contentDisposition);
    if (!fromCd.empty()) return fromCd;

    auto parsed = str::ParseHttpUrl(finalUrl);
    if (parsed.valid) {
        auto parts = str::Split(parsed.pathOnly, '/', true);
        if (!parts.empty()) {
            std::string seg = classify::SanitizeFileName(str::UrlDecode(parts.back()));
            if (!seg.empty()) {
                if (str::GetExtensionLower(seg).empty()) {
                    std::string ext = classify::GetExtensionForMime(contentType);
                    if (!ext.empty()) seg += ext;
                }
                return seg;
            }
        }
    }

    std::string ext = classify::GetExtensionForMime(contentType);
    if (ext.empty()) ext = ".bin";
    return "download_" + str::FormatNowCompactStamp() + ext;
}

void PopulateFromResponse(const http::HttpResponse& resp, UrlProbeResult& result) {
    result.success = true;
    result.httpStatusCode = resp.statusCode;
    if (!resp.finalUrl.empty()) result.finalUrl = resp.finalUrl;
    result.contentType = resp.contentType.substr(0, resp.contentType.find(';'));
    result.contentType = str::Trim(result.contentType);
    result.etag = resp.etag;
    result.lastModified = resp.lastModified;

    if (resp.contentLength >= 0 && result.totalBytes < 0 && resp.statusCode != 206) {
        result.totalBytes = resp.contentLength;
    }
    int64_t crLen = ParseContentRangeTotal(resp.contentRange);
    if (crLen > 0) result.totalBytes = crLen;

    if (str::ContainsIgnoreCase(resp.acceptRanges, "bytes") || resp.statusCode == 206)
        result.isResumable = true;

    result.fileName = ResolveFileName(resp, result.finalUrl, result.contentType);
}

bool IsM3u8(const std::string& url, const std::string& contentType) {
    auto p = str::ParseHttpUrl(url);
    if (p.valid && str::EndsWithIgnoreCase(p.pathOnly, ".m3u8")) return true;
    return str::ContainsIgnoreCase(contentType, "mpegurl");
}

std::string EnsureHlsTsExtension(const std::string& fileName) {
    std::string ext = str::GetExtensionLower(fileName);
    if (ext.empty() || ext == ".m3u8") {
        std::string stem = str::GetFileNameWithoutExtension(fileName);
        if (stem.empty()) stem = "stream";
        return stem + ".ts";
    }
    return fileName;
}

void TryParseHlsMaster(
    UrlProbeResult& result,
    const AppSettings& settings,
    const DownloadItem* tpl,
    const std::atomic<bool>& cancel) {
    auto req = http::BuildRequestFromItem("GET", result.finalUrl, tpl, settings);
    auto resp = http::Execute(req, settings, cancel);
    if (!resp.success || resp.body.empty()) return;

    auto lines = str::SplitLines(resp.body);
    for (size_t i = 0; i + 1 < lines.size(); ++i) {
        if (!str::StartsWithIgnoreCase(lines[i], "#EXT-X-STREAM-INF:")) continue;
        const std::string& nextLine = lines[i + 1];
        if (nextLine.empty() || nextLine[0] == '#') continue;

        std::string attrs = lines[i].substr(18);
        std::string upper = str::ToLowerAscii(attrs);
        HlsVariantInfo v;
        if (auto bp = upper.find("bandwidth="); bp != std::string::npos) {
            v.bandwidth = std::strtoll(attrs.c_str() + bp + 10, nullptr, 10);
        }
        if (auto rp = upper.find("resolution="); rp != std::string::npos) {
            std::string tail = attrs.substr(rp + 11);
            auto comma = tail.find(',');
            if (comma != std::string::npos) tail.resize(comma);
            v.resolution = str::Trim(tail);
        }
        v.url = str::ResolveRelativeUrl(result.finalUrl, nextLine);
        result.hlsVariants.push_back(std::move(v));
    }
}

} // namespace

UrlProbeResult UrlProbeService::Probe(
    const std::string& url,
    const AppSettings& settings,
    const DownloadItem* headerTemplate,
    const std::atomic<bool>* cancelPtr) {

    std::atomic<bool> dummyCancel{ false };
    const auto& cancel = cancelPtr ? *cancelPtr : dummyCancel;

    UrlProbeResult result;
    result.requestedUrl = url;
    result.finalUrl = url;

    if (!str::IsHttpUrl(url)) {
        result.errorMessage = "Gecersiz HTTP/HTTPS baglantisi.";
        return result;
    }

    if ((headerTemplate && headerTemplate->isVideoPage) || VideoSiteService::IsKnownVideoSiteUrl(url)) {
        return VideoSiteService::ProbeVideoPage(url, settings, headerTemplate, cancel);
    }

    diag::LogItem(const_cast<DownloadItem*>(headerTemplate), "Probe", "HTTP baglanti kontrol ediliyor: " + url);

    auto headReq = http::BuildRequestFromItem("HEAD", url, headerTemplate, settings);
    auto headResp = http::Execute(headReq, settings, cancel);

    if (headResp.cancelled) {
        result.errorMessage = "Iptal edildi.";
        return result;
    }

    if (headResp.success) {
        PopulateFromResponse(headResp, result);
        if (!result.isResumable && result.totalBytes > 0) {
            auto rReq = http::BuildRequestFromItem("GET", result.finalUrl, headerTemplate, settings);
            rReq.hasRange = true;
            rReq.rangeStart = 0;
            rReq.rangeEnd = 0;
            bool stoppedEarly = false;
            auto rResp = http::Execute(rReq, settings, cancel, [&](const uint8_t*, size_t) -> bool {
                stoppedEarly = true;
                return false;
            });
            if ((rResp.success || (stoppedEarly && rResp.statusCode >= 200 && rResp.statusCode < 300)) &&
                rResp.statusCode == 206) {
                PopulateFromResponse(rResp, result);
                result.isResumable = true;
            }
        }
    } else {
        auto rReq = http::BuildRequestFromItem("GET", result.finalUrl, headerTemplate, settings);
        rReq.hasRange = true;
        rReq.rangeStart = 0;
        rReq.rangeEnd = 0;
        bool stoppedEarly = false;
        auto rResp = http::Execute(rReq, settings, cancel, [&](const uint8_t*, size_t) -> bool {
            stoppedEarly = true;
            return false;
        });
        result.httpStatusCode = rResp.statusCode;
        bool okStatus = rResp.success || (stoppedEarly && rResp.statusCode >= 200 && rResp.statusCode < 300);
        if (okStatus || rResp.statusCode == 206) {
            PopulateFromResponse(rResp, result);
            if (rResp.statusCode == 206) result.isResumable = true;
        } else {
            result.errorMessage = rResp.errorMessage.empty()
                ? ("HTTP " + std::to_string(rResp.statusCode))
                : rResp.errorMessage;
            return result;
        }
    }

    if (IsM3u8(result.finalUrl, result.contentType)) {
        result.isHlsPlaylist = true;
        result.fileName = EnsureHlsTsExtension(result.fileName);
        TryParseHlsMaster(result, settings, headerTemplate, cancel);
    }

    return result;
}

} // namespace turbodm
