#pragma once

#include <windows.h>
#include <winhttp.h>
#include <string>

namespace turbodm::win7 {

// App version constant exposed to UI, Bridge, and Diagnostics
inline constexpr const char* kAppVersion = "1.0.0";
inline constexpr const wchar_t* kAppVersionW = L"1.0.0";

struct OsVersionInfo {
    DWORD major = 6;
    DWORD minor = 1;
    DWORD build = 7601;
    std::wstring description;
};

OsVersionInfo GetRealOsVersion();
bool IsWindows8OrGreaterReal();
bool IsWindows10OrGreaterReal();

// Safe DPI awareness helpers (Win7: SetProcessDPIAware + GetDeviceCaps; Win10+: PerMonitorV2)
void EnableDpiAwarenessSafe();
UINT GetWindowDpiSafe(HWND hwnd);
int ScaleForDpi(int px96, UINT dpi);

// Safe immersive dark title bar (Windows 10 build 18985+; no-op on Windows 7)
void TrySetDarkTitleBar(HWND hwnd, bool dark);
// Safe Windows 11 DWM caption/text/border colors (no-op on Windows 7/10)
void TrySetWindowCaptionColor(HWND hwnd, COLORREF captionColor, COLORREF textColor, COLORREF borderColor);

// Configures WinHTTP handle with TLS 1.2/1.1/1.0 cleanly on Windows 7 SP1 and newer
void ConfigureWinHttpTlsSafe(HINTERNET hSession);

// Ensures popups come cleanly to front of Chrome/edge even if main window is minimized/behind
void BringWindowToForegroundSafe(HWND hwnd, bool centerOnWorkArea = false);
void CenterWindowInWorkArea(HWND hwnd);

// Known folders & OS utilities (all compatible with Windows 7 SP1+)
std::wstring GetLocalAppDataTurboDir();
std::wstring GetDefaultDownloadsDir();
std::wstring GetExecutablePath();
std::wstring GetExecutableDir();

bool EnsureDirectoryRecursive(const std::wstring& path);
bool PickFolderDialog(HWND owner, const std::wstring& title, std::wstring& outPath);
bool TrySetClipboardText(const std::wstring& text);
std::wstring TryGetClipboardText();
void PlayCompletionSoundSafe();
void OpenPathWithShell(const std::wstring& path);
void OpenContainingFolder(const std::wstring& filePath);
void ExecutePostCompletionAction(int actionEnumValue, const std::wstring& targetPath);
void SetStartWithWindows(bool enabled);

} // namespace turbodm::win7
