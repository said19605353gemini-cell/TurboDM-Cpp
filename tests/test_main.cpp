#include "batch_expander.hpp"
#include "browser_bridge.hpp"
#include "category_classifier.hpp"
#include "crypto_utils.hpp"
#include "diag_logger.hpp"
#include "download_manager.hpp"
#include "site_grabber.hpp"
#include "str_utils.hpp"
#include "url_probe.hpp"
#include "video_site.hpp"
#include "win7_compat.hpp"
#include "zip_utils.hpp"

#ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace turbodm;

namespace {

int g_passed = 0;
int g_failed = 0;

void AssertTrue(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error(msg);
}

template <typename Fn>
void RunTest(const std::string& name, Fn fn) {
    std::cout << "[RUN ] " << name << " ... " << std::flush;
    try {
        fn();
        ++g_passed;
        std::cout << "PASS\n";
    } catch (const std::exception& ex) {
        ++g_failed;
        std::cout << "FAIL (" << ex.what() << ")\n";
    }
}

std::string Sha256Mem(const std::vector<uint8_t>& data) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    DWORD objLen = 0, hashLen = 0, cb = 0;
    BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cb, 0);
    BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cb, 0);
    std::vector<uint8_t> obj(objLen), digest(hashLen);
    BCryptCreateHash(hAlg, &hHash, obj.data(), objLen, nullptr, 0, 0);
    if (!data.empty())
        BCryptHashData(hHash, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), 0);
    BCryptFinishHash(hHash, digest.data(), hashLen, 0);
    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (uint8_t b : digest) {
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

std::vector<uint8_t> EncryptAes128Cbc(
    const std::vector<uint8_t>& plain,
    const std::vector<uint8_t>& key16,
    const std::vector<uint8_t>& iv16) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    DWORD keyObjLen = 0, cb = 0;
    BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0);
    BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE,
        reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)), sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&keyObjLen), sizeof(keyObjLen), &cb, 0);
    std::vector<uint8_t> keyObj(keyObjLen);
    BCryptGenerateSymmetricKey(hAlg, &hKey, keyObj.data(), keyObjLen, const_cast<PUCHAR>(key16.data()), 16, 0);
    std::vector<uint8_t> ivc = iv16;
    ULONG outLen = 0;
    BCryptEncrypt(hKey, const_cast<PUCHAR>(plain.data()), static_cast<ULONG>(plain.size()),
        nullptr, ivc.data(), 16, nullptr, 0, &outLen, BCRYPT_BLOCK_PADDING);
    std::vector<uint8_t> out(outLen);
    ivc = iv16;
    BCryptEncrypt(hKey, const_cast<PUCHAR>(plain.data()), static_cast<ULONG>(plain.size()),
        nullptr, ivc.data(), 16, out.data(), outLen, &outLen, BCRYPT_BLOCK_PADDING);
    out.resize(outLen);
    BCryptDestroyKey(hKey);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return out;
}

void DeleteDirTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring p = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteDirTree(p);
            else DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

// Local WinSock2 HTTP/1.1 mock test server supporting Range, slow streams, HLS AES-128, and HTML grabber
class MockHttpServer {
public:
    std::vector<uint8_t> payloadLarge;
    std::string payloadLargeHash;
    std::vector<uint8_t> payloadSmall;
    std::string payloadSmallHash;
    std::vector<uint8_t> hlsExpectedMerged;
    std::string hlsExpectedHash;
    std::vector<uint8_t> aesKey;
    std::vector<uint8_t> hlsInit;
    std::vector<std::vector<uint8_t>> hlsEncSegs;
    uint16_t port = 0;

    MockHttpServer() {
        payloadLarge.resize(3 * 1024 * 1024);
        for (size_t i = 0; i < payloadLarge.size(); ++i)
            payloadLarge[i] = static_cast<uint8_t>((i * 31 + 17) & 0xFF);
        payloadLargeHash = Sha256Mem(payloadLarge);

        payloadSmall.resize(128 * 1024);
        for (size_t i = 0; i < payloadSmall.size(); ++i)
            payloadSmall[i] = static_cast<uint8_t>((i * 13 + 7) & 0xFF);
        payloadSmallHash = Sha256Mem(payloadSmall);

        aesKey = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
        hlsInit = { 'I','N','I','T', 0x01, 0x02 };
        hlsExpectedMerged = hlsInit;
        for (int s = 0; s < 3; ++s) {
            std::vector<uint8_t> raw(4096, static_cast<uint8_t>(0x40 + s));
            hlsExpectedMerged.insert(hlsExpectedMerged.end(), raw.begin(), raw.end());
            std::vector<uint8_t> iv(16, 0);
            int seq = 10 + s;
            iv[12] = static_cast<uint8_t>((seq >> 24) & 0xFF);
            iv[13] = static_cast<uint8_t>((seq >> 16) & 0xFF);
            iv[14] = static_cast<uint8_t>((seq >> 8) & 0xFF);
            iv[15] = static_cast<uint8_t>(seq & 0xFF);
            hlsEncSegs.push_back(EncryptAes128Cbc(raw, aesKey, iv));
        }
        hlsExpectedHash = Sha256Mem(hlsExpectedMerged);
    }

    ~MockHttpServer() { Stop(); }

    void Start() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
        sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        bind(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        int len = sizeof(addr);
        getsockname(sock_, reinterpret_cast<sockaddr*>(&addr), &len);
        port = ntohs(addr.sin_port);
        listen(sock_, SOMAXCONN);
        thr_ = std::thread([this]() {
            while (!stop_.load()) {
                SOCKET c = accept(sock_, nullptr, nullptr);
                if (c == INVALID_SOCKET) break;
                std::thread(&MockHttpServer::ServeClient, this, c).detach();
            }
        });
    }

    void Stop() {
        stop_.store(true);
        if (sock_ != INVALID_SOCKET) {
            closesocket(sock_);
            sock_ = INVALID_SOCKET;
        }
        if (thr_.joinable()) thr_.join();
    }

private:
    SOCKET sock_ = INVALID_SOCKET;
    std::atomic<bool> stop_{ false };
    std::thread thr_;

    static void SendAll(SOCKET s, const char* d, size_t n) {
        size_t pos = 0;
        while (pos < n) {
            int sent = send(s, d + pos, static_cast<int>(n - pos), 0);
            if (sent <= 0) break;
            pos += static_cast<size_t>(sent);
        }
    }

    void ServeClient(SOCKET s) {
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos && req.size() < 65536) {
            int n = recv(s, buf, sizeof(buf), 0);
            if (n <= 0) break;
            req.append(buf, n);
        }
        if (req.find("\r\n\r\n") == std::string::npos) { closesocket(s); return; }

        auto lines = str::SplitLines(req.substr(0, req.find("\r\n\r\n")));
        auto toks = str::Split(lines[0], ' ', true);
        if (toks.size() < 2) { closesocket(s); return; }
        std::string method = toks[0];
        std::string path = toks[1];

        std::string rangeHdr;
        for (const auto& ln : lines) {
            if (str::StartsWithIgnoreCase(ln, "Range:"))
                rangeHdr = str::Trim(ln.substr(6));
        }

        auto sendBytes = [&](const std::vector<uint8_t>& body, const std::string& ctype, bool allowRange, bool slow) {
            int64_t total = static_cast<int64_t>(body.size());
            int64_t start = 0, end = total - 1;
            int code = 200;
            std::string status = "OK";
            if (allowRange && str::StartsWithIgnoreCase(rangeHdr, "bytes=")) {
                std::string spec = rangeHdr.substr(6);
                auto dash = spec.find('-');
                if (dash != std::string::npos) {
                    start = std::strtoll(spec.substr(0, dash).c_str(), nullptr, 10);
                    std::string endStr = spec.substr(dash + 1);
                    end = endStr.empty() ? (total - 1) : std::min<int64_t>(total - 1, std::strtoll(endStr.c_str(), nullptr, 10));
                    code = 206;
                    status = "Partial Content";
                }
            }
            int64_t len = (end >= start && start < total) ? (end - start + 1) : 0;
            std::string hdr = "HTTP/1.1 " + std::to_string(code) + " " + status + "\r\n"
                              "Content-Type: " + ctype + "\r\n"
                              "Content-Length: " + std::to_string(len) + "\r\n"
                              "Connection: close\r\n";
            if (allowRange) hdr += "Accept-Ranges: bytes\r\n";
            if (code == 206)
                hdr += "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" + std::to_string(total) + "\r\n";
            hdr += "\r\n";
            SendAll(s, hdr.data(), hdr.size());
            if (!str::EqualsIgnoreCase(method, "HEAD") && len > 0) {
                int64_t sent = 0;
                while (sent < len && !stop_.load()) {
                    size_t ch = static_cast<size_t>(std::min<int64_t>(len - sent, 16384));
                    SendAll(s, reinterpret_cast<const char*>(body.data() + start + sent), ch);
                    sent += static_cast<int64_t>(ch);
                    if (slow) Sleep(8);
                }
            }
        };

        auto sendText = [&](int code, const std::string& status, const std::string& ctype, const std::string& text) {
            std::string hdr = "HTTP/1.1 " + std::to_string(code) + " " + status + "\r\n"
                              "Content-Type: " + ctype + "\r\n"
                              "Content-Length: " + std::to_string(text.size()) + "\r\n"
                              "Connection: close\r\n\r\n" + text;
            SendAll(s, hdr.data(), hdr.size());
        };

        if (path == "/large.bin") sendBytes(payloadLarge, "application/octet-stream", true, false);
        else if (path == "/large_slow.bin") sendBytes(payloadLarge, "application/octet-stream", true, true);
        else if (path == "/small.bin") sendBytes(payloadSmall, "application/octet-stream", true, false);
        else if (path == "/no_range.bin") sendBytes(payloadSmall, "application/octet-stream", false, false);
        else if (path == "/no_range_probe.bin") sendBytes(payloadLarge, "application/octet-stream", false, true);
        else if (path == "/master.m3u8") {
            sendText(200, "OK", "application/vnd.apple.mpegurl",
                "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1200000,RESOLUTION=1280x720\n/media.m3u8\n");
        } else if (path == "/media.m3u8") {
            sendText(200, "OK", "application/vnd.apple.mpegurl",
                "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:10\n"
                "#EXT-X-MAP:URI=\"/init.bin\"\n"
                "#EXT-X-KEY:METHOD=AES-128,URI=\"/key.bin\"\n"
                "#EXTINF:4.0,\n/seg0.bin\n"
                "#EXTINF:4.0,\n/seg1.bin\n"
                "#EXTINF:4.0,\n/seg2.bin\n"
                "#EXT-X-ENDLIST\n");
        } else if (path == "/init.bin") sendBytes(hlsInit, "application/octet-stream", true, false);
        else if (path == "/key.bin") sendBytes(aesKey, "application/octet-stream", false, false);
        else if (path == "/seg0.bin") sendBytes(hlsEncSegs[0], "video/mp2t", true, false);
        else if (path == "/seg1.bin") sendBytes(hlsEncSegs[1], "video/mp2t", true, false);
        else if (path == "/seg2.bin") sendBytes(hlsEncSegs[2], "video/mp2t", true, false);
        else if (path == "/page.html") {
            sendText(200, "OK", "text/html",
                "<html><body>"
                "<a href=\"/files/movie.mp4\">Video</a>"
                "<a href=\"files/archive.zip\">Zip</a>"
                "<a href=\"/sub.html\">Next</a>"
                "</body></html>");
        } else if (path == "/sub.html") {
            sendText(200, "OK", "text/html",
                "<html><body><a href=\"/docs/guide.pdf\">Guide</a></body></html>");
        } else {
            sendText(404, "Not Found", "text/plain", "Not Found");
        }

        closesocket(s);
    }
};

std::string HttpLoopbackPost(uint16_t port, const std::string& method, const std::string& path, const std::string& body, int& codeOut) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) { closesocket(s); return ""; }

    std::string req = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n";
    if (!body.empty()) {
        req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    } else {
        req += "\r\n";
    }
    send(s, req.data(), static_cast<int>(req.size()), 0);

    std::string raw;
    char buf[4096];
    int n = 0;
    while ((n = recv(s, buf, sizeof(buf), 0)) > 0) raw.append(buf, n);
    closesocket(s);

    auto p = raw.find("\r\n\r\n");
    if (p == std::string::npos) return "";
    auto firstSpace = raw.find(' ');
    codeOut = firstSpace != std::string::npos ? std::atoi(raw.c_str() + firstSpace + 1) : 0;
    return raw.substr(p + 4);
}

DownloadItem WaitStatus(DownloadManager& dm, const std::string& id, std::function<bool(const DownloadItem&)> pred, int timeoutMs) {
    DownloadItem d;
    for (int elapsed = 0; elapsed < timeoutMs; elapsed += 40) {
        if (dm.TryGetItemSnapshot(id, d) && pred(d)) return d;
        Sleep(40);
    }
    dm.TryGetItemSnapshot(id, d);
    return d;
}

} // namespace

int main() {
    std::wstring testRootW = str::ToWide(str::PathCombineUtf8(str::ToUtf8(win7::GetLocalAppDataTurboDir()),
        "test_run_" + std::to_string(GetCurrentProcessId())));
    std::string testRoot = str::ToUtf8(testRootW);
    win7::EnsureDirectoryRecursive(testRootW);

    MockHttpServer srv;
    srv.Start();
    std::string baseUrl = "http://127.0.0.1:" + std::to_string(srv.port);

    RunTest("1. Multi-segment download & dynamic splitting integrity", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t1");
        DownloadManager dm(dir);
        auto s = dm.GetSettingsSnapshot();
        s.defaultSaveDirectory = str::PathCombineUtf8(dir, "Downloads");
        s.tempDirectory = str::PathCombineUtf8(dir, "Temp");
        s.useCategorySubfolders = false;
        dm.UpdateSettings(s);

        auto item = dm.AddDownload(baseUrl + "/large.bin", "multi.bin", "", 8, "main", true);
        auto done = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Completed || d.status == DownloadStatus::Error; }, 20000);
        AssertTrue(done.status == DownloadStatus::Completed, "Expected Completed, got err: " + done.errorMessage);
        AssertTrue(done.sha256 == srv.payloadLargeHash, "SHA-256 mismatch!");
        AssertTrue(done.segments.size() >= 8, "Expected >= 8 segments");
    });

    RunTest("2. Pause mid-flight & resume persistence integrity", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t2");
        DownloadManager dm(dir);
        auto s = dm.GetSettingsSnapshot();
        s.defaultSaveDirectory = str::PathCombineUtf8(dir, "Downloads");
        s.tempDirectory = str::PathCombineUtf8(dir, "Temp");
        s.useCategorySubfolders = false;
        dm.UpdateSettings(s);

        auto item = dm.AddDownload(baseUrl + "/large_slow.bin", "pause_resume.bin", "", 4, "main", false);
        dm.SetItemSpeedLimit(item.id, 350 * 1024);
        dm.StartDownload(item.id);
        WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Downloading && d.downloadedBytes >= 64 * 1024; }, 10000);
        dm.PauseDownload(item.id);
        auto paused = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Paused; }, 10000);
        AssertTrue(paused.status == DownloadStatus::Paused, "Failed to pause mid-flight");

        dm.SetItemSpeedLimit(item.id, 0);
        dm.RefreshUrl(item.id, baseUrl + "/large.bin");
        dm.StartDownload(item.id);
        auto done = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Completed || d.status == DownloadStatus::Error; }, 20000);
        AssertTrue(done.status == DownloadStatus::Completed, "Resume failed: " + done.errorMessage);
        AssertTrue(done.sha256 == srv.payloadLargeHash, "Resumed SHA-256 mismatch!");
    });

    RunTest("3. Non-resumable single-stream fallback", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t3");
        DownloadManager dm(dir);
        auto s = dm.GetSettingsSnapshot();
        s.defaultSaveDirectory = str::PathCombineUtf8(dir, "Downloads");
        s.tempDirectory = str::PathCombineUtf8(dir, "Temp");
        s.useCategorySubfolders = false;
        dm.UpdateSettings(s);

        auto item = dm.AddDownload(baseUrl + "/no_range.bin", "norange.bin", "", 8, "main", true);
        auto done = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Completed || d.status == DownloadStatus::Error; }, 15000);
        AssertTrue(done.status == DownloadStatus::Completed, "Fallback stream failed: " + done.errorMessage);
        AssertTrue(done.sha256 == srv.payloadSmallHash, "Fallback SHA-256 mismatch");
    });

    RunTest("4. Speed limiter throttling accuracy", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t4");
        DownloadManager dm(dir);
        auto s = dm.GetSettingsSnapshot();
        s.defaultSaveDirectory = str::PathCombineUtf8(dir, "Downloads");
        s.tempDirectory = str::PathCombineUtf8(dir, "Temp");
        s.useCategorySubfolders = false;
        dm.UpdateSettings(s);

        auto item = dm.AddDownload(baseUrl + "/small.bin", "throttled.bin", "", 2, "main", false);
        dm.SetItemSpeedLimit(item.id, 96 * 1024);
        ULONGLONG t0 = GetTickCount64();
        dm.StartDownload(item.id);
        auto done = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Completed; }, 15000);
        ULONGLONG dt = GetTickCount64() - t0;
        AssertTrue(done.status == DownloadStatus::Completed, "Throttled download failed");
        AssertTrue(dt >= 400, "Throttler did not slow down transfer: " + std::to_string(dt) + "ms");
    });

    RunTest("5. HLS (.m3u8) Master + AES-128 encrypted segments download & BCrypt decrypt", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t5");
        DownloadManager dm(dir);
        auto s = dm.GetSettingsSnapshot();
        s.defaultSaveDirectory = str::PathCombineUtf8(dir, "Downloads");
        s.tempDirectory = str::PathCombineUtf8(dir, "Temp");
        s.useCategorySubfolders = false;
        dm.UpdateSettings(s);

        auto item = dm.AddDownload(baseUrl + "/master.m3u8", "stream.ts", "", 2, "main", true, true);
        auto done = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Completed || d.status == DownloadStatus::Error; }, 15000);
        AssertTrue(done.status == DownloadStatus::Completed, "HLS failed: " + done.errorMessage);
        AssertTrue(done.sha256 == srv.hlsExpectedHash, "Decrypted HLS SHA-256 mismatch!");
    });

    RunTest("6. Batch URL wildcard expansion & list parsing", [&]() {
        auto ex1 = batch::ExpandPattern("https://ex.com/f_[01-05].jpg");
        AssertTrue(ex1.size() == 5 && ex1[0] == "https://ex.com/f_01.jpg" && ex1[4] == "https://ex.com/f_05.jpg", "Numeric pad failed");
        auto ex2 = batch::ExpandPattern("https://ex.com/p_[1-7:2].zip");
        AssertTrue(ex2.size() == 4 && ex2[1] == "https://ex.com/p_3.zip", "Step expansion failed");
        auto ex3 = batch::ExpandPattern("https://ex.com/v_[a-c].bin");
        AssertTrue(ex3.size() == 3 && ex3[2] == "https://ex.com/v_c.bin", "Alpha expansion failed");
        auto lst = batch::ParseUrlList("# comment\nhttps://ex.com/a_[1-2].bin\nhttps://ex.com/direct.zip\n");
        AssertTrue(lst.size() == 3, "ParseUrlList count mismatch");
    });

    RunTest("7. Site Grabber crawl, depth & preset filtering", [&]() {
        AppSettings s = AppSettings::CreateDefaults();
        auto items = SiteGrabberService::Grab(baseUrl + "/page.html", s, GrabberFilterPreset::Documents, "", 1, true, false);
        bool foundGuide = false;
        for (const auto& i : items) {
            if (i.fileName == "guide.pdf") foundGuide = true;
        }
        AssertTrue(foundGuide, "Grabber depth 1 did not find guide.pdf on sub.html");
    });

    RunTest("8. DownloadManager Queue concurrency & BrowserBridgeServer HTTP API", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t8");
        DownloadManager dm(dir);
        BrowserBridgeServer bridge(dm);
        int port = 49399;
        AssertTrue(bridge.Start(port), "Bridge failed to listen on port");

        int code = 0;
        std::string ping = HttpLoopbackPost(static_cast<uint16_t>(port), "GET", "/api/ping", "", code);
        AssertTrue(code == 200 && ping.find("TurboDM") != std::string::npos, "Bridge /api/ping failed");

        ExternalDownloadRequest gotReq;
        std::atomic<bool> gotExt{ false };
        dm.onExternalDownloadRequested = [&](const ExternalDownloadRequest& r) {
            gotReq = r;
            gotExt.store(true);
        };
        std::string postResp = HttpLoopbackPost(static_cast<uint16_t>(port), "POST", "/api/download",
            R"({"url":"https://www.youtube.com/watch?v=abc","isVideoPage":true,"audioOnly":true,"preferredQuality":"mp3"})", code);
        AssertTrue(code == 202 && gotExt.load() && gotReq.isVideoPage && gotReq.audioOnly && gotReq.preferredQuality == "mp3",
            "Bridge /api/download did not preserve fields");
        bridge.Stop();
    });

    RunTest("9. VideoSiteService safety, FFmpeg-free selector, generic names & progress parse", [&]() {
        AssertTrue(!VideoSiteService::ShouldSendCookiesFirst("https://www.youtube.com/watch?v=123", "SID=x", ""),
            "YouTube without JS runtime must skip Cookie first");
        AssertTrue(VideoSiteService::ShouldSendCookiesFirst("https://www.youtube.com/watch?v=123", "SID=x", "node:node.exe"),
            "YouTube with JS runtime may use Cookie first");
        AssertTrue(VideoSiteService::IsGenericVideoFileName("watch.mp4"), "Generic filename missed");
        AssertTrue(!VideoSiteService::IsGenericVideoFileName("My Video.mp4"), "Real title flagged generic");
        std::string adapted = VideoSiteService::AdaptFormatSelector("bestvideo+bestaudio/best[height<=720]", false, false);
        AssertTrue(adapted.find('+') == std::string::npos, "No-ffmpeg selector kept '+'");
        auto prog = VideoSiteService::ParseYtDlpProgressLine("[download]  42.5% of ~  100.00MiB at    2.50MiB/s ETA 00:10");
        AssertTrue(prog.valid && prog.percent > 42.0 && prog.speedBps > 2.0 * 1024 * 1024, "Progress parser failed");
    });

    RunTest("10. Zip DEFLATE extraction utility", [&]() {
        // Test stored + fixed Huffman deflate stream ("Hello TurboDM")
        // Raw DEFLATE fixed-huffman or uncompressed block (BTYPE=0: 0x01, len=13, ~len, payload)
        std::vector<uint8_t> block = { 0x01, 13, 0, 0xF2, 0xFF, 'H','e','l','l','o',' ','T','u','r','b','o','D','M' };
        std::vector<uint8_t> out;
        AssertTrue(zip::InflateRaw(block.data(), block.size(), out), "InflateRaw failed");
        std::string text(out.begin(), out.end());
        AssertTrue(text == "Hello TurboDM", "Decompressed payload mismatch");
    });

    RunTest("11. Pause download, raise connections 4 -> 16, and resume integrity", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t11");
        DownloadManager dm(dir);
        auto s = dm.GetSettingsSnapshot();
        s.defaultSaveDirectory = str::PathCombineUtf8(dir, "Downloads");
        s.tempDirectory = str::PathCombineUtf8(dir, "Temp");
        s.useCategorySubfolders = false;
        dm.UpdateSettings(s);

        auto item = dm.AddDownload(baseUrl + "/large_slow.bin", "boost.bin", "", 4, "main", false);
        dm.SetItemSpeedLimit(item.id, 256 * 1024);
        dm.StartDownload(item.id);
        WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Downloading && d.downloadedBytes >= 64 * 1024; }, 10000);
        dm.PauseDownload(item.id);
        WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Paused; }, 10000);
        AssertTrue(dm.UpdateItemMaxConnections(item.id, 16), "Failed to update connections while paused");
        dm.SetItemSpeedLimit(item.id, 0);
        dm.RefreshUrl(item.id, baseUrl + "/large.bin");
        dm.StartDownload(item.id);
        auto done = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Completed || d.status == DownloadStatus::Error; }, 20000);
        AssertTrue(done.status == DownloadStatus::Completed, "Boost resume failed");
        AssertTrue(done.segments.size() >= 16, "Expected >= 16 segments");
        AssertTrue(done.sha256 == srv.payloadLargeHash, "Boost resume SHA-256 mismatch");
    });

    RunTest("12. Live mid-download connection scale UP (2 -> 12) and DOWN (12 -> 2) with full integrity", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t12");
        DownloadManager dm(dir);
        auto s = dm.GetSettingsSnapshot();
        s.defaultSaveDirectory = str::PathCombineUtf8(dir, "Downloads");
        s.tempDirectory = str::PathCombineUtf8(dir, "Temp");
        s.useCategorySubfolders = false;
        dm.UpdateSettings(s);

        auto item = dm.AddDownload(baseUrl + "/large_slow.bin", "live_scale.bin", "", 2, "main", false);
        dm.SetItemSpeedLimit(item.id, 384 * 1024);
        dm.StartDownload(item.id);

        auto active = WaitStatus(dm, item.id, [](const DownloadItem& d) {
            return d.status == DownloadStatus::Downloading && d.downloadedBytes >= 32 * 1024;
        }, 10000);
        AssertTrue(active.status == DownloadStatus::Downloading, "Expected active Downloading state");

        AssertTrue(dm.UpdateItemMaxConnections(item.id, 12), "Live scale UP 2->12 rejected");
        auto splitUp = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.segments.size() >= 8; }, 8000);
        AssertTrue(splitUp.segments.size() >= 8, "Expected live split >= 8 segments, got " + std::to_string(splitUp.segments.size()));

        AssertTrue(dm.UpdateItemMaxConnections(item.id, 2), "Live scale DOWN 12->2 rejected");
        auto scaledDown = WaitStatus(dm, item.id, [](const DownloadItem& d) {
            int act = 0;
            for (const auto& sg : d.segments) {
                if (sg.status == SegmentStatus::Downloading || sg.status == SegmentStatus::Connecting) ++act;
            }
            return act <= 2 && d.status == DownloadStatus::Downloading;
        }, 8000);
        int activeAfter = 0;
        for (const auto& sg : scaledDown.segments) {
            if (sg.status == SegmentStatus::Downloading || sg.status == SegmentStatus::Connecting) ++activeAfter;
        }
        AssertTrue(activeAfter <= 2, "Expected <= 2 active workers after live scale DOWN, got " + std::to_string(activeAfter));

        dm.SetItemSpeedLimit(item.id, 0);
        auto done = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Completed || d.status == DownloadStatus::Error; }, 25000);
        AssertTrue(done.status == DownloadStatus::Completed, "Live scale download failed: " + done.errorMessage);
        AssertTrue(done.sha256 == srv.payloadLargeHash, "SHA-256 mismatch after live UP/DOWN!");
    });

    RunTest("13. DiagnosticLogger sanitization & automatic failure dump generation", [&]() {
        std::string ddir = str::PathCombineUtf8(testRoot, "diag_base");
        diag::ConfigureBaseDirectory(ddir);
        std::string masked = diag::SanitizeCommandArgs({ "--add-header", "Cookie:SID=secret123", "https://example.com" });
        AssertTrue(masked.find("secret123") == std::string::npos && masked.find("Cookie:<REDACTED") != std::string::npos,
            "Cookie not sanitized: " + masked);

        std::string dir = str::PathCombineUtf8(testRoot, "t13");
        DownloadManager dm(dir);
        auto item = dm.AddDownload(baseUrl + "/missing_404.bin", "broken.bin", "", 2, "main", true);
        auto err = WaitStatus(dm, item.id, [](const DownloadItem& d) {
            return d.status == DownloadStatus::Error && !d.lastDumpPath.empty();
        }, 10000);
        AssertTrue(err.status == DownloadStatus::Error, "Expected Error on 404");
        AssertTrue(!err.lastDumpPath.empty() && GetFileAttributesW(str::ToWide(err.lastDumpPath).c_str()) != INVALID_FILE_ATTRIBUTES,
            "Failure dump file missing");
        diag::ConfigureBaseDirectory("");
    });

    RunTest("14. Win7/8/8.1/10/11 (x86/x64) PE Subsystem (6.01), import & manifest audit", [&]() {
        std::string exeDir = str::ToUtf8(win7::GetExecutableDir());
        std::string targetExe = str::PathCombineUtf8(exeDir, "TurboDM.exe");
        HANDLE h = CreateFileW(str::ToWide(targetExe).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        AssertTrue(h != INVALID_HANDLE_VALUE, "TurboDM.exe not found next to tests: " + targetExe);
        LARGE_INTEGER sz{};
        GetFileSizeEx(h, &sz);
        std::vector<uint8_t> pe(static_cast<size_t>(sz.QuadPart));
        DWORD got = 0;
        ReadFile(h, pe.data(), static_cast<DWORD>(pe.size()), &got, nullptr);
        CloseHandle(h);

        auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(pe.data());
        AssertTrue(dos->e_magic == IMAGE_DOS_SIGNATURE, "Bad DOS magic");
        auto* nth = reinterpret_cast<const IMAGE_NT_HEADERS*>(pe.data() + dos->e_lfanew);
        AssertTrue(nth->Signature == IMAGE_NT_SIGNATURE, "Bad NT signature");
        WORD wantMachine = (sizeof(void*) == 8) ? IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386;
        AssertTrue(nth->FileHeader.Machine == wantMachine, "PE machine mismatch for build architecture");
        AssertTrue(nth->OptionalHeader.MajorSubsystemVersion == 6 && nth->OptionalHeader.MinorSubsystemVersion == 1,
            "Expected Win7 subsystem 6.01, got " + std::to_string(nth->OptionalHeader.MajorSubsystemVersion) + "." + std::to_string(nth->OptionalHeader.MinorSubsystemVersion));

        auto rvaToOff = [&](DWORD rva) -> size_t {
            auto* sec = IMAGE_FIRST_SECTION(nth);
            for (WORD i = 0; i < nth->FileHeader.NumberOfSections; ++i) {
                DWORD va = sec[i].VirtualAddress;
                DWORD span = std::max(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData);
                if (rva >= va && rva < va + span) {
                    return static_cast<size_t>(rva - va + sec[i].PointerToRawData);
                }
            }
            return 0;
        };

        auto impDir = nth->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        AssertTrue(impDir.VirtualAddress != 0, "Missing import table");
        size_t impOff = rvaToOff(impDir.VirtualAddress);
        AssertTrue(impOff != 0, "Invalid import table offset");

        const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(pe.data() + impOff);
        for (; desc->Name != 0; ++desc) {
            size_t dllOff = rvaToOff(desc->Name);
            std::string dllName = str::ToLowerAscii(reinterpret_cast<const char*>(pe.data() + dllOff));
            AssertTrue(!str::StartsWithIgnoreCase(dllName, "api-ms-win-"), "Win10 API set import forbidden on Win7: " + dllName);
            static const char* kForbiddenDlls[] = {
                "vcruntime", "msvcp", "ucrtbase", "shcore.dll", "dwmapi.dll"
            };
            for (const char* badDll : kForbiddenDlls) {
                AssertTrue(dllName.find(badDll) == std::string::npos, "Forbidden non-static/Win8+ DLL import: " + dllName);
            }

            DWORD iltRva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
            size_t iltOff = rvaToOff(iltRva);
            if (iltOff == 0) continue;
            const auto* thunk = reinterpret_cast<const IMAGE_THUNK_DATA*>(pe.data() + iltOff);
            for (; thunk->u1.AddressOfData != 0; ++thunk) {
                if (IMAGE_SNAP_BY_ORDINAL(thunk->u1.Ordinal)) continue;
                size_t hintOff = rvaToOff(static_cast<DWORD>(thunk->u1.AddressOfData));
                if (hintOff == 0) continue;
                const char* fn = reinterpret_cast<const char*>(pe.data() + hintOff + 2);
                static const char* kWin8PlusApis[] = {
                    "WaitOnAddress", "WakeByAddressSingle", "WakeByAddressAll",
                    "GetSystemTimePreciseAsFileTime", "GetDpiForWindow", "GetDpiForMonitor",
                    "SetProcessDpiAwareness", "SetProcessDpiAwarenessContext",
                    "GetCurrentThreadStackLimits", "CreateFile2", "CopyFile2", "PathCchCombine"
                };
                for (const char* bad : kWin8PlusApis) {
                    AssertTrue(std::strcmp(fn, bad) != 0, std::string("Non-Win7 static import found: ") + fn);
                }
            }
        }

        std::string rawPe(reinterpret_cast<const char*>(pe.data()), pe.size());
        static const char* kManifestMarkers[] = {
            "Microsoft.Windows.Common-Controls",
            "{35138b9a-5d96-4fbd-8e2d-a2440225f93a}", // Windows 7
            "{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}", // Windows 8
            "{1f676c76-80e1-4239-95bb-83d0f6d0da78}", // Windows 8.1
            "{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"  // Windows 10 / 11
        };
        for (const char* marker : kManifestMarkers) {
            AssertTrue(rawPe.find(marker) != std::string::npos,
                std::string("Embedded manifest missing compatibility marker: ") + marker);
        }
    });

    RunTest("15. ProbeNonRangeNoFullBodyDownload", [&]() {
        AppSettings s = AppSettings::CreateDefaults();
        ULONGLONG t0 = GetTickCount64();
        auto res = UrlProbeService::Probe(baseUrl + "/no_range_probe.bin", s);
        ULONGLONG dt = GetTickCount64() - t0;
        AssertTrue(res.success, "Probe failed on non-range resource: " + res.errorMessage);
        AssertTrue(!res.isResumable, "Non-range resource reported resumable");
        AssertTrue(res.totalBytes == static_cast<int64_t>(srv.payloadLarge.size()),
            "Unexpected totalBytes: " + std::to_string(res.totalBytes));
        AssertTrue(dt < 1200, "Probe downloaded full slow body (" + std::to_string(dt) + "ms)");
    });

    RunTest("16. SettingsCategoryDirSync & customHeaders persistence", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t16");
        std::string customBase = str::PathCombineUtf8(dir, "MyCustomDownloads");
        std::string itemId;
        {
            DownloadManager dm(dir);
            auto s = dm.GetSettingsSnapshot();
            s.defaultSaveDirectory = customBase;
            s.useCategorySubfolders = true;
            dm.UpdateSettings(s);

            auto updated = dm.GetSettingsSnapshot();
            AssertTrue(updated.GetTargetDirectory(DownloadCategory::Video) == str::PathCombineUtf8(customBase, "Video"),
                "Category directory not synced: " + updated.GetTargetDirectory(DownloadCategory::Video));

            std::map<std::string, std::string> hdrs = { {"X-Test-Token", "abc-987"} };
            auto item = dm.AddDownload(baseUrl + "/small.bin", "hdr.bin", "", 2, "main", false,
                false, "https://ref.local", "UA-1", "SID=1", hdrs);
            itemId = item.id;
        }
        {
            DownloadManager dm2(dir);
            auto s2 = dm2.GetSettingsSnapshot();
            AssertTrue(s2.GetTargetDirectory(DownloadCategory::Video) == str::PathCombineUtf8(customBase, "Video"),
                "Reloaded category directory mismatch");
            DownloadItem loaded;
            AssertTrue(dm2.TryGetItemSnapshot(itemId, loaded), "Failed to reload item");
            AssertTrue(loaded.customHeaders.count("X-Test-Token") && loaded.customHeaders["X-Test-Token"] == "abc-987",
                "customHeaders did not persist across reload");
        }
    });

    RunTest("17. RefreshUrlWhilePausedAndActive", [&]() {
        std::string dir = str::PathCombineUtf8(testRoot, "t17");
        DownloadManager dm(dir);
        auto s = dm.GetSettingsSnapshot();
        s.defaultSaveDirectory = str::PathCombineUtf8(dir, "Downloads");
        s.tempDirectory = str::PathCombineUtf8(dir, "Temp");
        s.useCategorySubfolders = false;
        dm.UpdateSettings(s);

        auto item = dm.AddDownload(baseUrl + "/large_slow.bin", "refresh.bin", "", 4, "main", false);
        dm.SetItemSpeedLimit(item.id, 128 * 1024);
        dm.StartDownload(item.id);
        WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Downloading; }, 8000);

        dm.SetItemSpeedLimit(item.id, 0);
        AssertTrue(dm.RefreshUrl(item.id, baseUrl + "/large.bin"), "RefreshUrl failed");
        auto done = WaitStatus(dm, item.id, [](const DownloadItem& d) { return d.status == DownloadStatus::Completed || d.status == DownloadStatus::Error; }, 20000);
        AssertTrue(done.status == DownloadStatus::Completed, "Refreshed active download did not complete: " + done.errorMessage);
        AssertTrue(done.finalUrl == baseUrl + "/large.bin", "finalUrl mismatch after RefreshUrl");
        AssertTrue(done.sha256 == srv.payloadLargeHash, "SHA-256 mismatch after RefreshUrl");
    });

    RunTest("18. VideoAudioM4aVsMp3", [&]() {
        auto presets = VideoSiteService::CreateStandardPresets();
        const VideoFormatInfo* mp3Preset = nullptr;
        const VideoFormatInfo* m4aPreset = nullptr;
        for (const auto& p : presets) {
            if (p.extension == "mp3") mp3Preset = &p;
            if (p.extension == "m4a") m4aPreset = &p;
        }
        AssertTrue(mp3Preset != nullptr && m4aPreset != nullptr, "Missing MP3 or M4A preset");
        AssertTrue(mp3Preset->isAudioOnly && m4aPreset->isAudioOnly, "Audio presets must set isAudioOnly");
        AssertTrue(mp3Preset->formatSelector == "__AUDIO_MP3__", "MP3 selector mismatch");
        AssertTrue(m4aPreset->formatSelector != "__AUDIO_MP3__", "M4A selector must not be __AUDIO_MP3__");
        std::string adaptedM4a = VideoSiteService::AdaptFormatSelector(m4aPreset->formatSelector, true, true);
        std::string adaptedMp3 = VideoSiteService::AdaptFormatSelector(mp3Preset->formatSelector, true, true);
        AssertTrue(adaptedM4a.find("m4a") != std::string::npos, "M4A selector lost m4a preference: " + adaptedM4a);
        AssertTrue(adaptedMp3 == "bestaudio/best", "MP3 selector adaptation mismatch: " + adaptedMp3);
    });

    srv.Stop();
    DeleteDirTree(testRootW);
    WSACleanup();

    std::cout << "\nTest Summary: " << g_passed << " passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? 0 : 1;
}
