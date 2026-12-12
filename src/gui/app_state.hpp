#pragma once

#include "browser_bridge.hpp"
#include "download_manager.hpp"
#include "theme.hpp"
#include <windows.h>
#include <map>
#include <memory>
#include <string>

namespace turbodm::gui {

struct UiContext {
    DownloadManager* manager = nullptr;
    BrowserBridgeServer* bridge = nullptr;
    HWND mainHwnd = nullptr;
    HWND dropBasketHwnd = nullptr;
    ThemeResources theme;
    std::map<std::string, HWND> progressWindows;
};

} // namespace turbodm::gui
