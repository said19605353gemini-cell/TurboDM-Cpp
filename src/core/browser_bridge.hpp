#pragma once

#include "models.hpp"
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace turbodm {

class DownloadManager;

class BrowserBridgeServer {
public:
    explicit BrowserBridgeServer(DownloadManager& manager);
    ~BrowserBridgeServer();

    bool Start(int port);
    void Stop();

    int GetPort() const { return port_.load(); }
    bool IsListening() const { return listening_.load(); }
    std::string GetLastError() const { return lastError_; }

private:
    void AcceptLoop();
    void HandleClient(uintptr_t clientSock);

    DownloadManager& manager_;
    std::atomic<int> port_{ 49271 };
    std::atomic<bool> listening_{ false };
    std::atomic<bool> stopRequested_{ false };
    std::atomic<int> activeClients_{ 0 };
    bool wsaStarted_ = false;
    uintptr_t listenSock_ = static_cast<uintptr_t>(-1);
    std::thread acceptThread_;
    std::string lastError_;
};

} // namespace turbodm
