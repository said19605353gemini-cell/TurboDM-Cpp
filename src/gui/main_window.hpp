#pragma once

#include "app_state.hpp"
#include <windows.h>
#include <commctrl.h>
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
    void LayoutControls();
    void PopulateSidebar();
    void RebuildList();
    void UpdateRowTexts(int listIdx, const DownloadItem& item);
    void UpdateStatusBarAndSparkline();
    void RefreshTheme();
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

    // Toolbar owner-draw buttons + Search + Theme
    std::vector<HWND> toolbarBtns_;
    HWND searchEdit_ = nullptr;
    HWND themeBtn_ = nullptr;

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

    HTREEITEM hTreeAll_ = nullptr;
    HTREEITEM hTreeUnfin_ = nullptr;
    HTREEITEM hTreeFin_ = nullptr;
    HTREEITEM hTreeCats_ = nullptr;
    HTREEITEM hTreeQueues_ = nullptr;
};

} // namespace turbodm::gui
