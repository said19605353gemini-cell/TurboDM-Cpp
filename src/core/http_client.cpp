#include "http_client.hpp"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace turbodm::http {

namespace {

std::wstring QueryHeaderStr(HINTERNET hReq, DWORD infoLevel, const wchar_t* customName = nullptr) {
    DWORD size = 0;
    WinHttpQueryHeaders(hReq, infoLevel, customName ? customName : WINHTTP_HEADER_NAME_BY_INDEX,
        WINHTTP_NO_OUTPUT_BUFFER, &size, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0)
        return {};
    std::wstring buf(size / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(hReq, infoLevel, customName ? customName : WINHTTP_HEADER_NAME_BY_INDEX,
            buf.data(), &size, WINHTTP_NO_HEADER_INDEX))
        return {};
    buf.resize(size / sizeof(wchar_t));
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    return buf;
}

std::string FormatWinHttpError(DWORD err) {
    wchar_t* msg = nullptr;
    DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
        GetModuleHandleW(L"winhttp.dll"),
        err,
        0,
        reinterpret_cast<LPWSTR>(&msg),
        0,
        nullptr);
    std::string out;
    if (len > 0 && msg) {
        out = str::Trim(str::ToUtf8(std::wstring(msg, len)));
        LocalFree(msg);
    }
    if (out.empty()) out = "WinHTTP hata kodu " + std::to_string(err);
    return out;
}

} // namespace

HttpRequest BuildRequestFromItem(
    const std::string& method,
    const std::string& url,
    const DownloadItem* item,
    const AppSettings& settings) {
    HttpRequest r;
    r.method = method;
    r.url = url;
    r.timeoutSeconds = settings.connectTimeoutSeconds;
    r.userAgent = (item && !item->userAgent.empty()) ? item->userAgent : settings.customUserAgent;
    if (item) {
        r.referer = item->referer;
        r.cookie = item->cookieHeader;
        r.customHeaders = item->customHeaders;
    }
    return r;
}

HttpResponse Execute(
    const HttpRequest& req,
    const AppSettings& settings,
    const std::atomic<bool>& cancel,
    const StreamChunkCallback& onChunk,
    const std::shared_ptr<CancelHandle>& handleTracker) {

    HttpResponse res;
    std::string currentUrl = req.url;
    res.finalUrl = currentUrl;

    std::string ua = !req.userAgent.empty() ? req.userAgent : settings.customUserAgent;
    DWORD accessType = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
    std::wstring proxyStr;
    if (settings.proxyMode == ProxyMode::None) {
        accessType = WINHTTP_ACCESS_TYPE_NO_PROXY;
    } else if (settings.proxyMode == ProxyMode::Manual && !settings.proxyHost.empty()) {
        accessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        proxyStr = str::ToWide(settings.proxyHost + ":" + std::to_string(settings.proxyPort));
    }

    HINTERNET hSession = WinHttpOpen(
        str::ToWide(ua).c_str(),
        accessType,
        proxyStr.empty() ? WINHTTP_NO_PROXY_NAME : proxyStr.c_str(),
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        res.errorMessage = FormatWinHttpError(GetLastError());
        return res;
    }

    win7::ConfigureWinHttpTlsSafe(hSession);

    int timeoutMs = std::clamp(req.timeoutSeconds, 5, 120) * 1000;
    WinHttpSetTimeouts(hSession, 10000, timeoutMs, timeoutMs, std::max(timeoutMs, 60000));

    std::string curMethod = req.method;
    constexpr int kMaxRedirects = 10;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        if (cancel.load() || (handleTracker && handleTracker->cancelled.load())) {
            res.cancelled = true;
            res.errorMessage = "Iptal edildi.";
            WinHttpCloseHandle(hSession);
            return res;
        }

        auto parsed = str::ParseHttpUrl(currentUrl);
        if (!parsed.valid) {
            res.errorMessage = "Gecersiz HTTP/HTTPS URL: " + currentUrl;
            WinHttpCloseHandle(hSession);
            return res;
        }

        HINTERNET hConn = WinHttpConnect(hSession, str::ToWide(parsed.host).c_str(), parsed.port, 0);
        if (!hConn) {
            res.errorMessage = FormatWinHttpError(GetLastError());
            WinHttpCloseHandle(hSession);
            return res;
        }

        DWORD flags = parsed.isHttps ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(
            hConn,
            str::ToWide(curMethod).c_str(),
            str::ToWide(parsed.pathAndQuery).c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            flags);
        if (!hReq) {
            res.errorMessage = FormatWinHttpError(GetLastError());
            WinHttpCloseHandle(hConn);
            WinHttpCloseHandle(hSession);
            return res;
        }

        // Disable WinHTTP auto-redirect so we manually track FinalUrl and preserve headers/scheme transitions
        DWORD redirPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirPolicy, sizeof(redirPolicy));

        if (settings.proxyMode == ProxyMode::Manual && !settings.proxyUsername.empty()) {
            WinHttpSetCredentials(hReq, WINHTTP_AUTH_TARGET_PROXY, WINHTTP_AUTH_SCHEME_BASIC,
                str::ToWide(settings.proxyUsername).c_str(),
                str::ToWide(settings.proxyPassword).c_str(),
                nullptr);
        }

        // Request identity encoding cleanly so Win7 and Win10 agree on exact compressed vs uncompressed byte offsets
        WinHttpAddRequestHeaders(hReq, L"Accept-Encoding: identity\r\n", static_cast<DWORD>(-1L),
            WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

        if (!req.referer.empty()) {
            std::wstring hdr = L"Referer: " + str::ToWide(req.referer) + L"\r\n";
            WinHttpAddRequestHeaders(hReq, hdr.c_str(), static_cast<DWORD>(-1L),
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        }
        if (!req.cookie.empty()) {
            std::wstring hdr = L"Cookie: " + str::ToWide(req.cookie) + L"\r\n";
            WinHttpAddRequestHeaders(hReq, hdr.c_str(), static_cast<DWORD>(-1L),
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        }
        for (const auto& kv : req.customHeaders) {
            if (str::EqualsIgnoreCase(kv.first, "Accept-Encoding") || str::EqualsIgnoreCase(kv.first, "Range"))
                continue;
            std::wstring hdr = str::ToWide(kv.first + ": " + kv.second + "\r\n");
            WinHttpAddRequestHeaders(hReq, hdr.c_str(), static_cast<DWORD>(-1L),
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        }

        if (req.hasRange && !str::EqualsIgnoreCase(curMethod, "HEAD")) {
            std::string rng = "Range: bytes=" + std::to_string(req.rangeStart) + "-";
            if (req.rangeEnd >= req.rangeStart) rng += std::to_string(req.rangeEnd);
            rng += "\r\n";
            WinHttpAddRequestHeaders(hReq, str::ToWide(rng).c_str(), static_cast<DWORD>(-1L),
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        }

        if (handleTracker) handleTracker->AttachRequest(hReq);

        BOOL sent = WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
        BOOL recvd = sent ? WinHttpReceiveResponse(hReq, nullptr) : FALSE;
        DWORD lastErr = GetLastError();

        if (cancel.load() || (handleTracker && handleTracker->cancelled.load())) {
            if (handleTracker) handleTracker->DetachRequest();
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConn);
            WinHttpCloseHandle(hSession);
            res.cancelled = true;
            res.errorMessage = "Iptal edildi.";
            return res;
        }

        if (!sent || !recvd) {
            if (handleTracker) handleTracker->DetachRequest();
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConn);
            WinHttpCloseHandle(hSession);
            res.errorMessage = FormatWinHttpError(lastErr);
            return res;
        }

        DWORD statusCode = 0, statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

        if ((statusCode == 301 || statusCode == 302 || statusCode == 303 || statusCode == 307 || statusCode == 308) &&
            hop < kMaxRedirects) {
            std::wstring locW = QueryHeaderStr(hReq, WINHTTP_QUERY_LOCATION);
            if (handleTracker) handleTracker->DetachRequest();
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConn);
            std::string loc = str::Trim(str::ToUtf8(locW));
            if (!loc.empty()) {
                currentUrl = str::ResolveRelativeUrl(currentUrl, loc);
                if (statusCode == 303) curMethod = "GET";
                continue;
            }
        }

        res.statusCode = static_cast<int>(statusCode);
        res.finalUrl = currentUrl;
        res.statusText = str::ToUtf8(QueryHeaderStr(hReq, WINHTTP_QUERY_STATUS_TEXT));
        res.contentType = str::ToUtf8(QueryHeaderStr(hReq, WINHTTP_QUERY_CONTENT_TYPE));
        res.contentDisposition = str::ToUtf8(QueryHeaderStr(hReq, WINHTTP_QUERY_CONTENT_DISPOSITION));
        res.acceptRanges = str::ToUtf8(QueryHeaderStr(hReq, WINHTTP_QUERY_ACCEPT_RANGES));
        res.contentRange = str::ToUtf8(QueryHeaderStr(hReq, WINHTTP_QUERY_CONTENT_RANGE));
        res.etag = str::ToUtf8(QueryHeaderStr(hReq, WINHTTP_QUERY_ETAG));
        res.lastModified = str::ToUtf8(QueryHeaderStr(hReq, WINHTTP_QUERY_LAST_MODIFIED));

        std::string clStr = str::ToUtf8(QueryHeaderStr(hReq, WINHTTP_QUERY_CONTENT_LENGTH));
        if (!clStr.empty()) {
            res.contentLength = std::strtoll(clStr.c_str(), nullptr, 10);
        }

        res.success = (statusCode >= 200 && statusCode < 300);

        if (!str::EqualsIgnoreCase(curMethod, "HEAD") && (res.success || onChunk == nullptr)) {
            std::vector<uint8_t> buf(32 * 1024);
            while (!cancel.load() && !(handleTracker && handleTracker->cancelled.load())) {
                DWORD readBytes = 0;
                if (!WinHttpReadData(hReq, buf.data(), static_cast<DWORD>(buf.size()), &readBytes)) {
                    DWORD readErr = GetLastError();
                    if (cancel.load() || (handleTracker && handleTracker->cancelled.load())) {
                        res.cancelled = true;
                        res.success = false;
                        res.errorMessage = "Iptal edildi.";
                    } else if (readErr != 0) {
                        res.success = false;
                        res.errorMessage = FormatWinHttpError(readErr);
                    }
                    break;
                }
                if (readBytes == 0) break;

                if (onChunk) {
                    if (!onChunk(buf.data(), readBytes)) {
                        if (cancel.load() || (handleTracker && handleTracker->cancelled.load()))
                            res.cancelled = true;
                        res.success = false;
                        break;
                    }
                } else {
                    if (res.body.size() < 32 * 1024 * 1024) {
                        res.body.append(reinterpret_cast<const char*>(buf.data()), readBytes);
                    }
                }
            }
            if (cancel.load() || (handleTracker && handleTracker->cancelled.load())) {
                res.cancelled = true;
                res.success = false;
            }
        }

        if (!res.success && !res.cancelled && res.errorMessage.empty()) {
            res.errorMessage = "HTTP " + std::to_string(res.statusCode) +
                               (res.statusText.empty() ? "" : (" " + res.statusText));
        }

        if (handleTracker) handleTracker->DetachRequest();
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);
        return res;
    }

    res.errorMessage = "Cok fazla yonlendirme (redirect).";
    WinHttpCloseHandle(hSession);
    return res;
}

} // namespace turbodm::http
