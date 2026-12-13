#include "win7_compat.hpp"

#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <mmsystem.h>
#include <wininet.h>

#include <algorithm>
#include <cstdio>

namespace turbodm::win7 {

namespace {

struct RtlOsVerInfoW {
    ULONG dwOSVersionInfoSize;
    ULONG dwMajorVersion;
    ULONG dwMinorVersion;
    ULONG dwBuildNumber;
    ULONG dwPlatformId;
    WCHAR szCSDVersion[128];
};

using FnRtlGetVersion = LONG(NTAPI*)(RtlOsVerInfoW*);
using FnSetProcessDpiAwarenessContext = BOOL(WINAPI*)(HANDLE);
using FnSetProcessDpiAwareness = HRESULT(WINAPI*)(int);
using FnGetDpiForWindow = UINT(WINAPI*)(HWND);
using FnGetDpiForMonitor = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
using FnDwmSetWindowAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
using FnSetSuspendState = BOOLEAN(WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);

void CALLBACK DropTopmostTimerProc(HWND hwnd, UINT, UINT_PTR idEvent, DWORD) {
    KillTimer(hwnd, idEvent);
    if (IsWindow(hwnd)) {
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
}

} // namespace

OsVersionInfo GetRealOsVersion() {
    OsVersionInfo out;
    if (auto* ntdll = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<FnRtlGetVersion>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn) {
            RtlOsVerInfoW vi{};
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (fn(&vi) == 0) {
                out.major = vi.dwMajorVersion;
                out.minor = vi.dwMinorVersion;
                out.build = vi.dwBuildNumber;
            }
        }
    }
    wchar_t buf[128]{};
    const wchar_t* label = L"Windows";
    if (out.major == 6 && out.minor == 1) label = L"Windows 7";
    else if (out.major == 6 && out.minor == 2) label = L"Windows 8";
    else if (out.major == 6 && out.minor == 3) label = L"Windows 8.1";
    else if (out.major >= 10 && out.build >= 22000) label = L"Windows 11";
    else if (out.major >= 10) label = L"Windows 10";
    swprintf_s(buf, L"%ls (%lu.%lu.%lu)", label, out.major, out.minor, out.build);
    out.description = buf;
    return out;
}

bool IsWindows8OrGreaterReal() {
    auto v = GetRealOsVersion();
    return v.major > 6 || (v.major == 6 && v.minor >= 2);
}

bool IsWindows10OrGreaterReal() {
    return GetRealOsVersion().major >= 10;
}

void EnableDpiAwarenessSafe() {
    if (auto* user32 = GetModuleHandleW(L"user32.dll")) {
        auto fnCtx = reinterpret_cast<FnSetProcessDpiAwarenessContext>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (fnCtx) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (HANDLE)-4
            if (fnCtx(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4))))
                return;
        }
    }
    if (auto* shcore = LoadLibraryW(L"shcore.dll")) {
        auto fn = reinterpret_cast<FnSetProcessDpiAwareness>(
            GetProcAddress(shcore, "SetProcessDpiAwareness"));
        if (fn && SUCCEEDED(fn(2 /* PROCESS_PER_MONITOR_DPI_AWARE */))) {
            FreeLibrary(shcore);
            return;
        }
        FreeLibrary(shcore);
    }
    SetProcessDPIAware();
}

UINT GetWindowDpiSafe(HWND hwnd) {
    if (hwnd) {
        if (auto* user32 = GetModuleHandleW(L"user32.dll")) {
            auto fn = reinterpret_cast<FnGetDpiForWindow>(GetProcAddress(user32, "GetDpiForWindow"));
            if (fn) {
                UINT dpi = fn(hwnd);
                if (dpi >= 72) return dpi;
            }
        }
        if (auto* shcore = LoadLibraryW(L"shcore.dll")) {
            auto fnMon = reinterpret_cast<FnGetDpiForMonitor>(GetProcAddress(shcore, "GetDpiForMonitor"));
            UINT dpiX = 0, dpiY = 0;
            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            if (fnMon && mon && SUCCEEDED(fnMon(mon, 0 /* MDT_EFFECTIVE_DPI */, &dpiX, &dpiY)) && dpiX >= 72) {
                FreeLibrary(shcore);
                return dpiX;
            }
            FreeLibrary(shcore);
        }
    }
    HDC hdc = GetDC(hwnd);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(hwnd, hdc);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96;
}

int ScaleForDpi(int px96, UINT dpi) {
    return MulDiv(px96, static_cast<int>(dpi), 96);
}

void TrySetDarkTitleBar(HWND hwnd, bool dark) {
    if (!hwnd || !IsWindows10OrGreaterReal()) return;
    HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
    bool loaded = false;
    if (!dwm) {
        dwm = LoadLibraryW(L"dwmapi.dll");
        loaded = dwm != nullptr;
    }
    if (!dwm) return;
    auto fn = reinterpret_cast<FnDwmSetWindowAttribute>(
        GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        BOOL val = dark ? TRUE : FALSE;
        // DWMWA_USE_IMMERSIVE_DARK_MODE (20 on Win10 2004+/Win11, 19 on older Win10)
        if (FAILED(fn(hwnd, 20, &val, sizeof(val)))) {
            fn(hwnd, 19, &val, sizeof(val));
        }
    }
    if (loaded) FreeLibrary(dwm);
}

void TrySetWindowCaptionColor(HWND hwnd, COLORREF captionColor, COLORREF textColor, COLORREF borderColor) {
    if (!hwnd || !IsWindows10OrGreaterReal()) return;
    HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
    bool loaded = false;
    if (!dwm) {
        dwm = LoadLibraryW(L"dwmapi.dll");
        loaded = dwm != nullptr;
    }
    if (!dwm) return;
    auto fn = reinterpret_cast<FnDwmSetWindowAttribute>(
        GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        fn(hwnd, 34 /* DWMWA_BORDER_COLOR */, &borderColor, sizeof(borderColor));
        fn(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &captionColor, sizeof(captionColor));
        fn(hwnd, 36 /* DWMWA_TEXT_COLOR */, &textColor, sizeof(textColor));
    }
    if (loaded) FreeLibrary(dwm);
}

void ConfigureWinHttpTlsSafe(HINTERNET hSession) {
    if (!hSession) return;

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x00000800
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 0x00000200
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1   0x00000080
#endif

    // Try TLS 1.3 + 1.2 on Win10 1903+ / Win11, fall back cleanly to TLS 1.2/1.1/1.0 for Win7 SP1 / Win8 / Win8.1.
    DWORD protos13 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 |
                     WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos13, sizeof(protos13))) {
        DWORD protos12 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 |
                         WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 |
                         WINHTTP_FLAG_SECURE_PROTOCOL_TLS1;
        if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos12, sizeof(protos12))) {
            DWORD protos11 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1;
            if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos11, sizeof(protos11))) {
                DWORD protos10 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1;
                WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos10, sizeof(protos10));
            }
        }
    }
}

void CenterWindowInWorkArea(HWND hwnd) {
    if (!IsWindow(hwnd)) return;
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;

    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;
    int x = mi.rcWork.left + std::max(0, (workW - w) / 2);
    int y = mi.rcWork.top + std::max(0, (workH - h) / 2);
    SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void BringWindowToForegroundSafe(HWND hwnd, bool centerOnWorkArea) {
    if (!IsWindow(hwnd)) return;
    if (IsIconic(hwnd))
        ShowWindow(hwnd, SW_RESTORE);
    else
        ShowWindow(hwnd, SW_SHOW);

    if (centerOnWorkArea) {
        CenterWindowInWorkArea(hwnd);
    } else {
        RECT rc{};
        GetWindowRect(hwnd, &rc);
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            bool clipped = rc.left < mi.rcWork.left || rc.top < mi.rcWork.top ||
                           rc.right > mi.rcWork.right || rc.bottom > mi.rcWork.bottom;
            if (clipped) CenterWindowInWorkArea(hwnd);
        }
    }

    // Pulse TOPMOST cleanly so dialogs from Chrome/YouTube always appear on top instead of flashing on taskbar
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);

    HWND fg = GetForegroundWindow();
    DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD curThread = GetCurrentThreadId();
    bool attached = false;
    if (fgThread != 0 && fgThread != curThread)
        attached = AttachThreadInput(curThread, fgThread, TRUE) != FALSE;

    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);

    if (attached)
        AttachThreadInput(curThread, fgThread, FALSE);

    SetTimer(hwnd, 0x7D01, 180, DropTopmostTimerProc);
}

std::wstring GetLocalAppDataTurboDir() {
    PWSTR raw = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
        base = raw;
        CoTaskMemFree(raw);
    } else {
        wchar_t buf[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, buf)))
            base = buf;
    }
    if (base.empty()) base = GetExecutableDir();
    std::wstring dir = base + L"\\TurboDM-Cpp";
    EnsureDirectoryRecursive(dir);
    return dir;
}

std::wstring GetDefaultDownloadsDir() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &raw)) && raw) {
        std::wstring d = raw;
        CoTaskMemFree(raw);
        if (!d.empty()) return d;
    }
    wchar_t buf[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYDOCUMENTS, nullptr, 0, buf)))
        return std::wstring(buf) + L"\\Downloads";
    return GetExecutableDir() + L"\\Downloads";
}

std::wstring GetExecutablePath() {
    std::wstring buf(32768, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(len);
    return buf;
}

std::wstring GetExecutableDir() {
    auto p = GetExecutablePath();
    auto pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : p.substr(0, pos);
}

bool EnsureDirectoryRecursive(const std::wstring& path) {
    if (path.empty()) return false;
    std::wstring clean = path;
    std::replace(clean.begin(), clean.end(), L'/', L'\\');
    while (clean.size() > 3 && clean.back() == L'\\')
        clean.pop_back();
    int r = SHCreateDirectoryExW(nullptr, clean.c_str(), nullptr);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

bool PickFolderDialog(HWND owner, const std::wstring& title, std::wstring& outPath) {
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool didInit = SUCCEEDED(hrCo);

    IFileDialog* pfd = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
    bool ok = false;
    if (SUCCEEDED(hr) && pfd) {
        DWORD opts = 0;
        if (SUCCEEDED(pfd->GetOptions(&opts)))
            pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        if (!title.empty())
            pfd->SetTitle(title.c_str());

        if (!outPath.empty()) {
            IShellItem* initFolder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(outPath.c_str(), nullptr, IID_PPV_ARGS(&initFolder))) && initFolder) {
                pfd->SetFolder(initFolder);
                initFolder->Release();
            }
        }

        if (SUCCEEDED(pfd->Show(owner))) {
            IShellItem* psi = nullptr;
            if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
                PWSTR pathPtr = nullptr;
                if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pathPtr)) && pathPtr) {
                    outPath = pathPtr;
                    CoTaskMemFree(pathPtr);
                    ok = true;
                }
                psi->Release();
            }
        }
        pfd->Release();
    } else {
        BROWSEINFOW bi{};
        bi.hwndOwner = owner;
        bi.lpszTitle = title.c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t buf[MAX_PATH]{};
            if (SHGetPathFromIDListW(pidl, buf)) {
                outPath = buf;
                ok = true;
            }
            CoTaskMemFree(pidl);
        }
    }

    if (didInit) CoUninitialize();
    return ok;
}

bool TrySetClipboardText(const std::wstring& text) {
    for (int i = 0; i < 6; ++i) {
        if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            size_t bytes = (text.size() + 1) * sizeof(wchar_t);
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (hMem) {
                if (void* ptr = GlobalLock(hMem)) {
                    memcpy(ptr, text.c_str(), bytes);
                    GlobalUnlock(hMem);
                }
                if (SetClipboardData(CF_UNICODETEXT, hMem)) {
                    CloseClipboard();
                    return true;
                }
                GlobalFree(hMem);
            }
            CloseClipboard();
        }
        Sleep(30);
    }
    return false;
}

std::wstring TryGetClipboardText() {
    std::wstring res;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return res;
    if (!OpenClipboard(nullptr)) return res;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        if (const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(hData))) {
            res = ptr;
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return res;
}

void PlayCompletionSoundSafe() {
    MessageBeep(MB_ICONASTERISK);
}

void OpenPathWithShell(const std::wstring& path) {
    if (path.empty()) return;
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenContainingFolder(const std::wstring& filePath) {
    if (filePath.empty()) return;
    DWORD attr = GetFileAttributesW(filePath.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        std::wstring args = L"/select,\"" + filePath + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        auto pos = filePath.find_last_of(L"\\/");
        std::wstring dir = (pos == std::wstring::npos) ? filePath : filePath.substr(0, pos);
        if (!dir.empty())
            ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"\"" + dir + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    }
}

void ExecutePostCompletionAction(int actionEnumValue, const std::wstring& targetPath) {
    switch (actionEnumValue) {
    case 1: // OpenFile
        OpenPathWithShell(targetPath);
        break;
    case 2: // OpenFolder
        OpenContainingFolder(targetPath);
        break;
    case 3: // ExitApp
        PostQuitMessage(0);
        break;
    case 4: { // SleepSystem
        if (HMODULE powr = LoadLibraryW(L"powrprof.dll")) {
            auto fn = reinterpret_cast<FnSetSuspendState>(GetProcAddress(powr, "SetSuspendState"));
            if (fn) fn(FALSE, FALSE, FALSE);
            FreeLibrary(powr);
        }
        break;
    }
    case 5: { // ShutdownSystem
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        wchar_t cmd[] = L"shutdown.exe /s /t 15";
        if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        break;
    }
    default:
        break;
    }
}

void SetStartWithWindows(bool enabled) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return;
    }
    if (enabled) {
        auto exe = GetExecutablePath();
        if (!exe.empty()) {
            std::wstring val = L"\"" + exe + L"\" --minimized";
            RegSetValueExW(hKey, L"TurboDMCpp", 0, REG_SZ,
                reinterpret_cast<const BYTE*>(val.c_str()),
                static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
        }
    } else {
        RegDeleteValueW(hKey, L"TurboDMCpp");
    }
    RegCloseKey(hKey);
}

} // namespace turbodm::win7
