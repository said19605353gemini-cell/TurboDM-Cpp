#include "browser_bridge.hpp"
#include "category_classifier.hpp"
#include "diag_logger.hpp"
#include "download_manager.hpp"
#include "json_mini.hpp"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace turbodm {

namespace {

void SendHttpResponse(SOCKET sock, int code, const std::string& statusText, const std::string& jsonBody) {
    std::string hdr =
        "HTTP/1.1 " + std::to_string(code) + " " + statusText + "\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type\r\n"
        "Connection: close\r\n";

    if (code != 204) {
        hdr += "Content-Type: application/json; charset=utf-8\r\n"
               "Content-Length: " + std::to_string(jsonBody.size()) + "\r\n";
    }
    hdr += "\r\n";
    if (code != 204) hdr += jsonBody;

    size_t sentTotal = 0;
    while (sentTotal < hdr.size()) {
        int s = send(sock, hdr.data() + sentTotal, static_cast<int>(hdr.size() - sentTotal), 0);
        if (s <= 0) break;
        sentTotal += static_cast<size_t>(s);
    }
}

} // namespace

BrowserBridgeServer::BrowserBridgeServer(DownloadManager& manager)
    : manager_(manager) {
}

BrowserBridgeServer::~BrowserBridgeServer() {
    Stop();
}

bool BrowserBridgeServer::Start(int port) {
    Stop();
    port_.store(port);
    stopRequested_.store(false);
    lastError_.clear();

    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        lastError_ = "WinSock2 baslatilamadi.";
        return false;
    }
    wsaStarted_ = true;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        lastError_ = "Soket olusturulamadi.";
        WSACleanup();
        wsaStarted_ = false;
        return false;
    }

    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(s, SOMAXCONN) == SOCKET_ERROR) {
        lastError_ = "Port " + std::to_string(port) + " dinlenemedi (WSA " + std::to_string(WSAGetLastError()) + ").";
        closesocket(s);
        WSACleanup();
        wsaStarted_ = false;
        return false;
    }

    listenSock_ = static_cast<uintptr_t>(s);
    listening_.store(true);
    diag::Log("Bridge", "Tarayici koprusu dinlemede: http://127.0.0.1:" + std::to_string(port) + "/");
    acceptThread_ = std::thread(&BrowserBridgeServer::AcceptLoop, this);
    return true;
}

void BrowserBridgeServer::Stop() {
    stopRequested_.store(true);
    listening_.store(false);
    SOCKET s = static_cast<SOCKET>(listenSock_);
    listenSock_ = static_cast<uintptr_t>(INVALID_SOCKET);
    if (s != INVALID_SOCKET) {
        closesocket(s);
    }
    if (acceptThread_.joinable())
        acceptThread_.join();

    for (int i = 0; i < 60 && activeClients_.load() > 0; ++i) {
        Sleep(25);
    }
    if (wsaStarted_) {
        WSACleanup();
        wsaStarted_ = false;
    }
}

void BrowserBridgeServer::AcceptLoop() {
    while (!stopRequested_.load() && listening_.load()) {
        sockaddr_in peer{};
        int peerLen = sizeof(peer);
        SOCKET client = accept(static_cast<SOCKET>(listenSock_), reinterpret_cast<sockaddr*>(&peer), &peerLen);
        if (client == INVALID_SOCKET) break;

        if (peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
            SendHttpResponse(client, 403, "Forbidden", R"({"ok":false,"error":"Loopback only"})");
            closesocket(client);
            continue;
        }

        activeClients_.fetch_add(1);
        std::thread(&BrowserBridgeServer::HandleClient, this, static_cast<uintptr_t>(client)).detach();
    }
}

void BrowserBridgeServer::HandleClient(uintptr_t sockVal) {
    struct ClientGuard {
        std::atomic<int>& cnt;
        ~ClientGuard() { cnt.fetch_sub(1); }
    } clientGuard{ activeClients_ };

    SOCKET sock = static_cast<SOCKET>(sockVal);
    if (stopRequested_.load()) {
        closesocket(sock);
        return;
    }
    DWORD rcvTimeout = 5000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));

    std::string raw;
    char buf[4096];
    size_t hdrEnd = std::string::npos;
    int64_t contentLen = 0;

    while (raw.size() < 4 * 1024 * 1024) {
        int n = recv(sock, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, n);
        if (hdrEnd == std::string::npos) {
            hdrEnd = raw.find("\r\n\r\n");
            if (hdrEnd != std::string::npos) {
                std::string hdrs = str::ToLowerAscii(raw.substr(0, hdrEnd));
                auto cl = hdrs.find("content-length:");
                if (cl != std::string::npos) {
                    contentLen = std::strtoll(hdrs.c_str() + cl + 15, nullptr, 10);
                }
            }
        }
        if (hdrEnd != std::string::npos) {
            size_t haveBody = raw.size() - (hdrEnd + 4);
            if (haveBody >= static_cast<size_t>(std::max<int64_t>(0, contentLen)))
                break;
        }
    }

    if (hdrEnd == std::string::npos) {
        closesocket(sock);
        return;
    }

    std::string headerPart = raw.substr(0, hdrEnd);
    std::string body = raw.substr(hdrEnd + 4);
    if (contentLen > 0 && body.size() > static_cast<size_t>(contentLen))
        body.resize(static_cast<size_t>(contentLen));

    auto lines = str::SplitLines(headerPart);
    if (lines.empty()) { closesocket(sock); return; }

    auto reqTokens = str::Split(lines[0], ' ', true);
    if (reqTokens.size() < 2) { closesocket(sock); return; }
    std::string method = reqTokens[0];
    std::string path = reqTokens[1];
    if (auto q = path.find('?'); q != std::string::npos) path.resize(q);
    while (path.size() > 1 && path.back() == '/') path.pop_back();

    if (str::EqualsIgnoreCase(method, "OPTIONS")) {
        SendHttpResponse(sock, 204, "No Content", "");
        closesocket(sock);
        return;
    }

    if (str::EqualsIgnoreCase(method, "GET") && str::EqualsIgnoreCase(path, "/api/ping")) {
        auto [active, spd] = manager_.GetLiveStats();
        json::Value resp = json::Value::MakeObject();
        resp["app"] = "TurboDM";
        resp["version"] = win7::kAppVersion;
        resp["status"] = "ok";
        resp["activeCount"] = active;
        resp["totalSpeedBps"] = spd;
        resp["totalSpeedFormatted"] = classify::FormatSpeed(spd);
        SendHttpResponse(sock, 200, "OK", resp.Dump(false));
        closesocket(sock);
        return;
    }

    if (str::EqualsIgnoreCase(method, "GET") && str::EqualsIgnoreCase(path, "/api/status")) {
        auto [active, spd] = manager_.GetLiveStats();
        auto items = manager_.GetItemsSnapshot();
        json::Value arr = json::Value::MakeArray();
        size_t lim = std::min<size_t>(12, items.size());
        for (size_t i = 0; i < lim; ++i) {
            const auto& it = items[i];
            json::Value obj = json::Value::MakeObject();
            obj["id"] = it.id;
            obj["fileName"] = it.fileName;
            obj["status"] = classify::StatusName(it.status, manager_.GetSettingsSnapshot().language);
            obj["progressPercent"] = std::round(it.ProgressPercent() * 10.0) / 10.0;
            obj["speedFormatted"] = classify::FormatSpeed(it.speedBytesPerSec);
            obj["totalFormatted"] = classify::FormatBytes(it.totalBytes);
            arr.PushBack(std::move(obj));
        }
        json::Value resp = json::Value::MakeObject();
        resp["activeCount"] = active;
        resp["totalSpeedFormatted"] = classify::FormatSpeed(spd);
        resp["items"] = std::move(arr);
        SendHttpResponse(sock, 200, "OK", resp.Dump(false));
        closesocket(sock);
        return;
    }

    if (str::EqualsIgnoreCase(method, "POST") && str::EqualsIgnoreCase(path, "/api/download")) {
        json::Value dto;
        if (!json::Parse(body, dto) || !dto.IsObject()) {
            SendHttpResponse(sock, 400, "Bad Request", R"({"ok":false,"error":"Invalid JSON"})");
            closesocket(sock);
            return;
        }
        ExternalDownloadRequest req;
        req.url = dto.GetString("url");
        if (!str::IsHttpUrl(req.url)) {
            SendHttpResponse(sock, 400, "Bad Request", R"({"ok":false,"error":"Invalid URL"})");
            closesocket(sock);
            return;
        }
        req.fileName = dto.GetString("fileName");
        req.referer = dto.GetString("referer");
        req.userAgent = dto.GetString("userAgent");
        req.cookie = dto.GetString("cookie");
        req.autoStart = dto.GetBool("autoStart", false);
        req.sourceTitle = dto.GetString("sourceTitle");
        req.isVideoPage = dto.GetBool("isVideoPage", false);
        req.audioOnly = dto.GetBool("audioOnly", false);
        req.preferredQuality = dto.GetString("preferredQuality");
        if (const auto* hdrObj = dto.FindIgnoreCase("headers"); hdrObj && hdrObj->IsObject()) {
            for (const auto& kv : hdrObj->AsObject()) {
                if (kv.second.IsString()) req.headers[kv.first] = kv.second.AsString();
            }
        }

        diag::Log("Bridge", "/api/download | Url=" + req.url +
            " | Video=" + std::string(req.isVideoPage ? "true" : "false") +
            " | Quality=" + (req.preferredQuality.empty() ? "-" : req.preferredQuality));
        if (stopRequested_.load()) { closesocket(sock); return; }
        manager_.RaiseExternalDownloadRequest(req);
        SendHttpResponse(sock, 202, "Accepted", R"({"ok":true})");
        closesocket(sock);
        return;
    }

    if (str::EqualsIgnoreCase(method, "POST") && str::EqualsIgnoreCase(path, "/api/grab")) {
        json::Value dto;
        if (!json::Parse(body, dto) || !dto.IsObject()) {
            SendHttpResponse(sock, 400, "Bad Request", R"({"ok":false,"error":"Invalid JSON"})");
            closesocket(sock);
            return;
        }
        ExternalGrabRequest req;
        req.pageUrl = dto.GetString("pageUrl");
        if (const auto* links = dto.FindIgnoreCase("links"); links && links->IsArray()) {
            for (const auto& v : links->AsArray()) {
                if (v.IsString() && !v.AsString().empty())
                    req.links.push_back(v.AsString());
            }
        }
        if (req.links.empty()) {
            SendHttpResponse(sock, 400, "Bad Request", R"({"ok":false,"error":"No links"})");
            closesocket(sock);
            return;
        }
        if (stopRequested_.load()) { closesocket(sock); return; }
        manager_.RaiseExternalGrabRequest(req);
        json::Value resp = json::Value::MakeObject();
        resp["ok"] = true;
        resp["count"] = static_cast<int64_t>(req.links.size());
        SendHttpResponse(sock, 202, "Accepted", resp.Dump(false));
        closesocket(sock);
        return;
    }

    SendHttpResponse(sock, 404, "Not Found", R"({"ok":false,"error":"Not found"})");
    closesocket(sock);
}

} // namespace turbodm
