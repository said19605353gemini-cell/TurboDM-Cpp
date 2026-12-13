#include "app_state.hpp"
#include "main_window.hpp"
#include "resource.h"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>

using namespace turbodm;
using namespace turbodm::gui;

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int) {
    win7::EnableDpiAwarenessSafe();
    OleInitialize(nullptr);

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_TAB_CLASSES |
                ICC_BAR_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    InitGdiPlusOnce();

    HANDLE singleMtx = CreateMutexW(nullptr, TRUE, L"Local\\TurboDMCpp_SingleInstance");
    if (singleMtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"TurboDMCppMainClass", nullptr);
        if (existing) {
            PostMessageW(existing, WM_APP_SHOW_MAIN, 0, 0);
        }
        CloseHandle(singleMtx);
        ShutdownGdiPlusOnce();
        OleUninitialize();
        return 0;
    }

    bool startMinimized = (lpCmdLine && wcsstr(lpCmdLine, L"--minimized") != nullptr);

    DownloadManager manager;
    BrowserBridgeServer bridge(manager);
    auto settings = manager.GetSettingsSnapshot();
    if (settings.browserBridgeEnabled) {
        bridge.Start(settings.browserBridgePort);
    }

    UiContext ctx;
    ctx.manager = &manager;
    ctx.bridge = &bridge;

    MainWindow mainWin(&ctx);
    if (!mainWin.Create(hInst, !startMinimized)) {
        bridge.Stop();
        manager.Shutdown();
        if (singleMtx) CloseHandle(singleMtx);
        ShutdownGdiPlusOnce();
        OleUninitialize();
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            if (msg.wParam == 'N') {
                SendMessageW(ctx.mainHwnd, WM_COMMAND, MAKEWPARAM(1001 /* IDM_TASK_ADD */, 0), 0);
                continue;
            }
            if (msg.wParam == 'F') {
                HWND hSearch = GetDlgItem(ctx.mainHwnd, 5010 /* IDC_SEARCH_EDIT */);
                if (hSearch && IsWindow(hSearch)) {
                    SetFocus(hSearch);
                    SendMessageW(hSearch, EM_SETSEL, 0, -1);
                }
                continue;
            }
        }
        // Route Tab/Esc/Enter dialog navigation cleanly for modeless progress windows too
        HWND active = GetActiveWindow();
        if (active && active != ctx.mainHwnd && IsDialogMessageW(active, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    bridge.Stop();
    manager.Shutdown();
    if (singleMtx) CloseHandle(singleMtx);
    ShutdownGdiPlusOnce();
    OleUninitialize();
    return static_cast<int>(msg.wParam);
}
