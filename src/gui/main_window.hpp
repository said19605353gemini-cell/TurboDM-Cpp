#pragma once

#include "app_state.hpp"
#include <windows.h>
#include <commctrl.h>
#include <array>
#include <atomic>
#include <string>
#include <vector>

namespace turbodm::gui {

class MainWindow {
public:
    explicit MainWindow(UiContext* ctx);
    bool Create(HINSTANCE hInst, bool showInitial);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    void CreateMenus();
    void CreateControls();
    void ApplyFonts();
    void LayoutControls();
    void PopulateSidebar();
    void UpdateSidebarCounts();
    void RebuildList(bool forceImmediate = false);
    void UpdateRowTexts(int listIdx, const DownloadItem& item);
    void UpdateStatusBarAndSparkline(bool pushSparklineSample);
    void RefreshTheme();
    void RefreshLanguage();
    void PaintChrome(HDC hdc);

    void WireManagerCallbacks();

    std::vector<std::string> GetSelectedIds() const;
    void RestoreFromTray();
    void MinimizeToTray();
    void RemoveTrayIcon();
    void ShowTrayBalloon(const std::wstring& title, const std::wstring& body);

    void HandleExternalDownload(const ExternalDownloadRequest& req);
    void HandleExternalGrab(const ExternalGrabRequest& req);
    void ShowAddUrl(const std::string& initialUrl = "");
    void ShowListContextMenu(POINT screenPt);
    void HandleCommand(int cmdId);

    UiContext* ctx_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    HMENU hMenuBar_ = nullptr;
    HIMAGELIST listRowImgList_ = nullptr;

    // Toolbar owner-draw buttons + Search + Theme
    std::vector<HWND> toolbarBtns_;
    HWND searchEdit_ = nullptr;
    HWND themeBtn_ = nullptr;
    RECT searchPillRc_{};

    // Sidebar + Sparkline
    HWND treeView_ = nullptr;
    HWND sparklineHost_ = nullptr;
    HWND sidebarSpeedLbl_ = nullptr;
    HWND globalCapLbl_ = nullptr;

    // Main ListView + Status bar
    HWND listView_ = nullptr;
    HWND statusLbl_ = nullptr;

    // Filter state
    std::string activeFilterTag_ = "ALL";
    std::vector<DownloadItem> visibleItems_;
    std::vector<double> speedHistory_;
    std::string lastClipUrl_;
    bool trayAdded_ = false;
    bool realExit_ = false;
    bool bridgeOnline_ = false;

    std::atomic<bool> stateDirtyPending_{ false };
    ULONGLONG lastDirtyRefreshTick_ = 0;
    int lastCountTotal_ = -1;
    int lastCountUnfin_ = -1;
    int lastCountDone_ = -1;
    AppLanguage lastCountLang_ = AppLanguage::Turkish;
    std::vector<std::array<std::wstring, 8>> cachedRowTexts_;
    std::vector<DownloadStatus> cachedRowStatus_;
    std::vector<int> cachedRowProgKey_;
    std::wstring lastSpeedLblText_;
    std::wstring lastCapLblText_;
    std::wstring lastStatusLblText_;

    HTREEITEM hTreeAll_ = nullptr;
    HTREEITEM hTreeUnfin_ = nullptr;
    HTREEITEM hTreeFin_ = nullptr;
    HTREEITEM hTreeCats_ = nullptr;
    HTREEITEM hTreeQueues_ = nullptr;
};

} // namespace turbodm::gui
