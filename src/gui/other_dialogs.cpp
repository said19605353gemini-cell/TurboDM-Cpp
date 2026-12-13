#include "other_dialogs.hpp"
#include "add_dialog.hpp"
#include "batch_expander.hpp"
#include "category_classifier.hpp"
#include "crypto_utils.hpp"
#include "resource.h"
#include "site_grabber.hpp"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <commctrl.h>
#include <shellapi.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

namespace turbodm::gui {

namespace {

std::wstring GetTxt(HWND h) {
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return L"";
    std::wstring s(n + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}

std::string TryExtractUrlShortcut(const std::wstring& filePath) {
    if (!str::EndsWithIgnoreCase(str::ToUtf8(filePath), ".url")) return "";
    wchar_t buf[2048]{};
    DWORD n = GetPrivateProfileStringW(L"InternetShortcut", L"URL", L"", buf, 2048, filePath.c_str());
    if (n == 0) return "";
    std::string u = str::Trim(str::ToUtf8(std::wstring(buf, n)));
    return str::IsHttpUrl(u) ? u : "";
}

template <typename StateT>
void RunModalLoop(HWND hwnd, HWND owner, StateT* st) {
    if (owner && IsWindowVisible(owner) && !IsIconic(owner))
        EnableWindow(owner, FALSE);
    win7::BringWindowToForegroundSafe(hwnd, true);

    MSG msg{};
    while (st->running && IsWindow(hwnd)) {
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) {
            PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (gm < 0) break;

        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageW(hwnd, WM_CLOSE, 0, 0);
            continue;
        }
        if (IsDialogMessageW(hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    if (owner && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
}

HWND MakeLbl(HWND parent, const wchar_t* text, int x, int y, int w, int h, UINT dpi, HFONT font) {
    auto S = [&](int px) { return win7::ScaleForDpi(px, dpi); };
    HWND ctrl = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_PATHELLIPSIS,
        S(x), S(y), S(w), S(h), parent, nullptr, nullptr, nullptr);
    SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return ctrl;
}

HWND MakeEdit(HWND parent, const wchar_t* text, int x, int y, int w, int h, UINT dpi, HFONT font, DWORD extraStyle = ES_AUTOHSCROLL, int id = 0) {
    auto S = [&](int px) { return win7::ScaleForDpi(px, dpi); };
    HWND ctrl = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | extraStyle,
        S(x), S(y), S(w), S(h), parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return ctrl;
}

HWND MakeBtn(HWND parent, const wchar_t* text, int x, int y, int w, int h, UINT dpi, int id) {
    auto S = [&](int px) { return win7::ScaleForDpi(px, dpi); };
    HWND ctrl = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        S(x), S(y), S(w), S(h), parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    AttachHoverSubclass(ctrl);
    return ctrl;
}

HWND MakeCheck(HWND parent, const wchar_t* text, int x, int y, int w, int h, UINT dpi, HFONT font, bool checked, int id = 0) {
    auto S = [&](int px) { return win7::ScaleForDpi(px, dpi); };
    HWND ctrl = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        S(x), S(y), S(w), S(h), parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(ctrl, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    return ctrl;
}

HWND MakeCombo(HWND parent, int x, int y, int w, int h, UINT dpi, HFONT font, int id = 0) {
    auto S = [&](int px) { return win7::ScaleForDpi(px, dpi); };
    HWND ctrl = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        S(x), S(y), S(w), S(h), parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return ctrl;
}

// ======================= 1. SETTINGS DIALOG =======================
struct SettingsState {
    UiContext* ctx = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;
    bool running = true;
    bool saved = false;

    HWND saveDirEd = nullptr, tempDirEd = nullptr, maxConnEd = nullptr, speedLimEd = nullptr;
    HWND retriesEd = nullptr, timeoutEd = nullptr;
    HWND themeCb = nullptr, langCb = nullptr, dupCb = nullptr, proxyCb = nullptr;
    HWND proxyHostEd = nullptr, proxyPortEd = nullptr;
    HWND bridgeChk = nullptr, bridgePortEd = nullptr, clipChk = nullptr, progChk = nullptr;
    HWND autoCloseChk = nullptr, soundChk = nullptr, trayChk = nullptr, winStartChk = nullptr;
    HWND subDirChk = nullptr, ytdlpEd = nullptr, ffmpegEd = nullptr;
};

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SettingsState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = static_cast<SettingsState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        auto s = st->ctx->manager->GetSettingsSnapshot();
        st->res.Update(s.theme, st->dpi);
        const auto& pal = st->res.Palette();
        win7::TrySetDarkTitleBar(hwnd, s.theme == AppTheme::Dark);
        win7::TrySetWindowCaptionColor(hwnd, pal.bgPrimary, pal.textPrimary, pal.border);
        HFONT fn = st->res.FontNormal();

        int y = 14;
        MakeLbl(hwnd, L"Varsayılan Kayıt Klasörü:", 16, y + 3, 180, 18, st->dpi, fn);
        st->saveDirEd = MakeEdit(hwnd, str::ToWide(s.defaultSaveDirectory).c_str(), 200, y, 270, 24, st->dpi, fn);
        MakeBtn(hwnd, L"...", 476, y, 36, 24, st->dpi, 4001);
        y += 30;

        MakeLbl(hwnd, L"Geçici Parça Klasörü:", 16, y + 3, 180, 18, st->dpi, fn);
        st->tempDirEd = MakeEdit(hwnd, str::ToWide(s.tempDirectory).c_str(), 200, y, 270, 24, st->dpi, fn);
        MakeBtn(hwnd, L"...", 476, y, 36, 24, st->dpi, 4002);
        y += 30;

        MakeLbl(hwnd, L"Varsayılan Bağlantı (1-32):", 16, y + 3, 180, 18, st->dpi, fn);
        st->maxConnEd = MakeEdit(hwnd, std::to_wstring(s.maxConnectionsPerDownload).c_str(), 200, y, 70, 24, st->dpi, fn, ES_NUMBER);
        MakeLbl(hwnd, L"Genel Hız Sınırı (KB/s):", 285, y + 3, 145, 18, st->dpi, fn);
        st->speedLimEd = MakeEdit(hwnd, std::to_wstring(s.globalSpeedLimitKBps).c_str(), 435, y, 77, 24, st->dpi, fn, ES_NUMBER);
        y += 30;

        MakeLbl(hwnd, L"Zaman Aşımı (sn):", 16, y + 3, 180, 18, st->dpi, fn);
        st->timeoutEd = MakeEdit(hwnd, std::to_wstring(s.connectTimeoutSeconds).c_str(), 200, y, 70, 24, st->dpi, fn, ES_NUMBER);
        MakeLbl(hwnd, L"Tekrar Deneme:", 285, y + 3, 145, 18, st->dpi, fn);
        st->retriesEd = MakeEdit(hwnd, std::to_wstring(s.maxRetries).c_str(), 435, y, 77, 24, st->dpi, fn, ES_NUMBER);
        y += 30;

        MakeLbl(hwnd, L"Tema / Dil:", 16, y + 3, 180, 18, st->dpi, fn);
        st->themeCb = MakeCombo(hwnd, 200, y, 145, 100, st->dpi, fn);
        SendMessageW(st->themeCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Koyu (Midnight)"));
        SendMessageW(st->themeCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Açık (Cloud)"));
        SendMessageW(st->themeCb, CB_SETCURSEL, s.theme == AppTheme::Light ? 1 : 0, 0);

        st->langCb = MakeCombo(hwnd, 355, y, 157, 100, st->dpi, fn);
        SendMessageW(st->langCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Türkçe"));
        SendMessageW(st->langCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
        SendMessageW(st->langCb, CB_SETCURSEL, s.language == AppLanguage::English ? 1 : 0, 0);
        y += 32;

        MakeLbl(hwnd, L"Aynı Dosya Kuralı / Proxy:", 16, y + 3, 180, 18, st->dpi, fn);
        st->dupCb = MakeCombo(hwnd, 200, y, 145, 100, st->dpi, fn);
        SendMessageW(st->dupCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Otomatik Yeniden Adlandır"));
        SendMessageW(st->dupCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Üzerine Yaz"));
        SendMessageW(st->dupCb, CB_SETCURSEL, s.duplicateRule == DuplicateFileRule::Overwrite ? 1 : 0, 0);

        st->proxyCb = MakeCombo(hwnd, 355, y, 157, 120, st->dpi, fn);
        SendMessageW(st->proxyCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Sistem Proxy"));
        SendMessageW(st->proxyCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Proxy Yok"));
        SendMessageW(st->proxyCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Özel Proxy"));
        SendMessageW(st->proxyCb, CB_SETCURSEL, static_cast<WPARAM>(s.proxyMode), 0);
        y += 32;

        MakeLbl(hwnd, L"Özel Proxy Host / Port:", 16, y + 3, 180, 18, st->dpi, fn);
        st->proxyHostEd = MakeEdit(hwnd, str::ToWide(s.proxyHost).c_str(), 200, y, 225, 24, st->dpi, fn);
        st->proxyPortEd = MakeEdit(hwnd, std::to_wstring(s.proxyPort).c_str(), 432, y, 80, 24, st->dpi, fn, ES_NUMBER);
        y += 30;

        st->subDirChk = MakeCheck(hwnd, L"Kategoriye göre alt klasörlere ayır (Video, Müzik vb.)", 16, y, 496, 20, st->dpi, fn, s.useCategorySubfolders);
        y += 24;
        st->clipChk = MakeCheck(hwnd, L"Panodaki indirilebilir bağlantıları otomatik algıla", 16, y, 496, 20, st->dpi, fn, s.clipboardMonitorEnabled);
        y += 24;
        st->progChk = MakeCheck(hwnd, L"İndirme başlayınca ilerleme penceresini göster", 16, y, 305, 20, st->dpi, fn, s.showProgressDialog);
        st->autoCloseChk = MakeCheck(hwnd, L"Bitince otomatik kapat", 325, y, 185, 20, st->dpi, fn, s.autoCloseProgressDialog);
        y += 24;
        st->soundChk = MakeCheck(hwnd, L"Tamamlanınca ses çal", 16, y, 180, 20, st->dpi, fn, s.playSoundOnComplete);
        st->trayChk = MakeCheck(hwnd, L"Kapatınca tepsiye küçült", 200, y, 165, 20, st->dpi, fn, s.minimizeToTrayOnClose);
        st->winStartChk = MakeCheck(hwnd, L"Windows ile başlat", 372, y, 145, 20, st->dpi, fn, s.startWithWindows);
        y += 26;

        st->bridgeChk = MakeCheck(hwnd, L"Tarayıcı Köprüsü Portu:", 16, y + 2, 180, 20, st->dpi, fn, s.browserBridgeEnabled);
        st->bridgePortEd = MakeEdit(hwnd, std::to_wstring(s.browserBridgePort).c_str(), 200, y, 80, 24, st->dpi, fn, ES_NUMBER);
        y += 32;

        MakeLbl(hwnd, L"Özel yt-dlp Yolu:", 16, y + 3, 180, 18, st->dpi, fn);
        st->ytdlpEd = MakeEdit(hwnd, str::ToWide(s.customYtDlpPath).c_str(), 200, y, 312, 24, st->dpi, fn);
        y += 28;
        MakeLbl(hwnd, L"Özel FFmpeg Yolu:", 16, y + 3, 180, 18, st->dpi, fn);
        st->ffmpegEd = MakeEdit(hwnd, str::ToWide(s.customFfmpegPath).c_str(), 200, y, 312, 24, st->dpi, fn);
        y += 38;

        MakeBtn(hwnd, L"Kaydet", 302, y, 100, 30, st->dpi, 4010);
        MakeBtn(hwnd, L"İptal", 412, y, 100, 30, st->dpi, 4011);
        return 0;
    }

    case WM_ERASEBKGND: {
        RECT rc{}; GetClientRect(hwnd, &rc);
        FillRect(reinterpret_cast<HDC>(wp), &rc, st->res.BrushPrimary());
        return 1;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushPrimary());
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkColor(hdc, st->res.Palette().bgInput);
        SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushInput());
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        DrawModernButton(dis, st->res.Palette(), dis->CtlID == 4010, st->res.FontNormal());
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == 4001) {
            std::wstring p = GetTxt(st->saveDirEd);
            if (win7::PickFolderDialog(hwnd, L"Kayıt Klasörü Seç", p)) SetWindowTextW(st->saveDirEd, p.c_str());
        } else if (id == 4002) {
            std::wstring p = GetTxt(st->tempDirEd);
            if (win7::PickFolderDialog(hwnd, L"Geçici Klasör Seç", p)) SetWindowTextW(st->tempDirEd, p.c_str());
        } else if (id == 4010) {
            auto s = st->ctx->manager->GetSettingsSnapshot();
            int oldPort = s.browserBridgePort;
            bool oldBr = s.browserBridgeEnabled;
            s.defaultSaveDirectory = str::Trim(str::ToUtf8(GetTxt(st->saveDirEd)));
            s.tempDirectory = str::Trim(str::ToUtf8(GetTxt(st->tempDirEd)));
            s.maxConnectionsPerDownload = std::clamp(_wtoi(GetTxt(st->maxConnEd).c_str()), 1, 32);
            s.globalSpeedLimitKBps = std::max<int64_t>(0, _wtoi64(GetTxt(st->speedLimEd).c_str()));
            s.connectTimeoutSeconds = std::clamp(_wtoi(GetTxt(st->timeoutEd).c_str()), 5, 120);
            s.maxRetries = std::clamp(_wtoi(GetTxt(st->retriesEd).c_str()), 0, 20);
            s.theme = SendMessageW(st->themeCb, CB_GETCURSEL, 0, 0) == 1 ? AppTheme::Light : AppTheme::Dark;
            s.language = SendMessageW(st->langCb, CB_GETCURSEL, 0, 0) == 1 ? AppLanguage::English : AppLanguage::Turkish;
            s.duplicateRule = SendMessageW(st->dupCb, CB_GETCURSEL, 0, 0) == 1 ? DuplicateFileRule::Overwrite : DuplicateFileRule::AutoRename;
            s.proxyMode = static_cast<ProxyMode>(std::clamp<int>(static_cast<int>(SendMessageW(st->proxyCb, CB_GETCURSEL, 0, 0)), 0, 2));
            s.proxyHost = str::Trim(str::ToUtf8(GetTxt(st->proxyHostEd)));
            s.proxyPort = std::clamp(_wtoi(GetTxt(st->proxyPortEd).c_str()), 1, 65535);
            s.useCategorySubfolders = (SendMessageW(st->subDirChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.clipboardMonitorEnabled = (SendMessageW(st->clipChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.showProgressDialog = (SendMessageW(st->progChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.autoCloseProgressDialog = (SendMessageW(st->autoCloseChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.playSoundOnComplete = (SendMessageW(st->soundChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.minimizeToTrayOnClose = (SendMessageW(st->trayChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.startWithWindows = (SendMessageW(st->winStartChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.browserBridgeEnabled = (SendMessageW(st->bridgeChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.browserBridgePort = std::clamp(_wtoi(GetTxt(st->bridgePortEd).c_str()), 1024, 65535);
            s.customYtDlpPath = str::Trim(str::ToUtf8(GetTxt(st->ytdlpEd)));
            s.customFfmpegPath = str::Trim(str::ToUtf8(GetTxt(st->ffmpegEd)));

            st->ctx->manager->UpdateSettings(s);
            win7::SetStartWithWindows(s.startWithWindows);
            if (st->ctx->bridge && (oldPort != s.browserBridgePort || oldBr != s.browserBridgeEnabled)) {
                if (s.browserBridgeEnabled) st->ctx->bridge->Start(s.browserBridgePort);
                else st->ctx->bridge->Stop();
            }
            st->saved = true;
            st->running = false;
            DestroyWindow(hwnd);
        } else if (id == 4011) {
            st->running = false;
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE: st->running = false; DestroyWindow(hwnd); return 0;
    case WM_DESTROY: st->running = false; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ======================= 2. BATCH DOWNLOAD DIALOG =======================
struct BatchState {
    UiContext* ctx = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;
    bool running = true;
    HWND urlsEdit = nullptr, countLbl = nullptr, queueCb = nullptr, startChk = nullptr;
    std::vector<DownloadQueue> queues;
};

LRESULT CALLBACK BatchWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<BatchState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = static_cast<BatchState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        auto s = st->ctx->manager->GetSettingsSnapshot();
        st->res.Update(s.theme, st->dpi);
        const auto& pal = st->res.Palette();
        win7::TrySetDarkTitleBar(hwnd, s.theme == AppTheme::Dark);
        win7::TrySetWindowCaptionColor(hwnd, pal.bgPrimary, pal.textPrimary, pal.border);
        HFONT fn = st->res.FontNormal();

        MakeLbl(hwnd, L"Her satıra URL veya kalıp yazın (örnek: https://site.com/parca_[01-25].zip):", 16, 14, 520, 18, st->dpi, fn);
        st->urlsEdit = MakeEdit(hwnd, L"", 16, 38, 520, 210, st->dpi, fn,
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | ES_WANTRETURN, 4101);
        st->countLbl = MakeLbl(hwnd, L"0 geçerli URL algılandı", 16, 254, 280, 20, st->dpi, fn);
        MakeBtn(hwnd, L"Önizle", 436, 252, 100, 24, st->dpi, 4102);

        MakeLbl(hwnd, L"Hedef Kuyruk:", 16, 288, 100, 18, st->dpi, fn);
        st->queueCb = MakeCombo(hwnd, 120, 284, 180, 150, st->dpi, fn);
        st->queues = st->ctx->manager->GetQueuesSnapshot();
        for (const auto& q : st->queues) SendMessageW(st->queueCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str::ToWide(q.name).c_str()));
        if (!st->queues.empty()) SendMessageW(st->queueCb, CB_SETCURSEL, 0, 0);

        st->startChk = MakeCheck(hwnd, L"Hemen başlat", 320, 287, 150, 20, st->dpi, fn, false);

        MakeBtn(hwnd, L"Tümünü Ekle", 326, 326, 105, 30, st->dpi, 4110);
        MakeBtn(hwnd, L"İptal", 436, 326, 100, 30, st->dpi, 4111);
        return 0;
    }
    case WM_ERASEBKGND: { RECT rc{}; GetClientRect(hwnd, &rc); FillRect(reinterpret_cast<HDC>(wp), &rc, st->res.BrushPrimary()); return 1; }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkMode(hdc, TRANSPARENT); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushPrimary());
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkColor(hdc, st->res.Palette().bgInput); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushInput());
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        DrawModernButton(dis, st->res.Palette(), dis->CtlID == 4110, st->res.FontNormal());
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == 4102 || (id == 4101 && HIWORD(wp) == EN_CHANGE)) {
            auto urls = batch::ParseUrlList(str::ToUtf8(GetTxt(st->urlsEdit)));
            SetWindowTextW(st->countLbl, (std::to_wstring(urls.size()) + L" geçerli URL algılandı").c_str());
        } else if (id == 4110) {
            auto urls = batch::ParseUrlList(str::ToUtf8(GetTxt(st->urlsEdit)));
            if (urls.empty()) {
                MessageBoxW(hwnd, L"Geçerli en az bir URL girin.", L"TurboDM", MB_OK | MB_ICONWARNING);
                return 0;
            }
            int qi = static_cast<int>(SendMessageW(st->queueCb, CB_GETCURSEL, 0, 0));
            std::string qId = (qi >= 0 && qi < static_cast<int>(st->queues.size())) ? st->queues[qi].id : "main";
            bool autoStart = (SendMessageW(st->startChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            for (const auto& u : urls) {
                st->ctx->manager->AddDownload(u, "", "", 0, qId, autoStart);
            }
            if (!autoStart) st->ctx->manager->StartQueue(qId);
            st->running = false;
            DestroyWindow(hwnd);
        } else if (id == 4111) {
            st->running = false; DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE: st->running = false; DestroyWindow(hwnd); return 0;
    case WM_DESTROY: st->running = false; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ======================= 3. SITE GRABBER DIALOG =======================
struct GrabberState {
    UiContext* ctx = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;
    HIMAGELIST rowImgList = nullptr;
    bool running = true;
    const ExternalGrabRequest* prefilled = nullptr;

    HWND urlEd = nullptr, presetCb = nullptr, depthCb = nullptr, sameDomChk = nullptr, scanBtn = nullptr, listLv = nullptr, statusLbl = nullptr;
    std::vector<std::string> rawAllUrls;
    std::vector<GrabbedLinkItem> allLinks;
    std::vector<GrabbedLinkItem> links;
    std::atomic<bool> cancelScan{ false };
    std::mutex thrMtx;
    std::thread scanThread;

    void JoinScan() {
        cancelScan.store(true);
        std::thread t;
        { std::lock_guard<std::mutex> lk(thrMtx); t = std::move(scanThread); }
        if (t.joinable()) t.join();
    }
};

constexpr UINT WM_GRAB_DONE = WM_APP + 120;

void PopulateGrabberList(GrabberState* st) {
    SendMessageW(st->listLv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(st->listLv);
    for (int i = 0; i < static_cast<int>(st->links.size()); ++i) {
        const auto& g = st->links[i];
        LVITEMW lvi{};
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        std::wstring fn = str::ToWide(g.fileName);
        lvi.pszText = fn.data();
        ListView_InsertItem(st->listLv, &lvi);
        std::wstring ext = str::ToWide(g.extension.empty() ? "-" : g.extension);
        std::wstring sz = g.sizeBytes >= 0 ? str::ToWide(classify::FormatBytes(g.sizeBytes)) : L"--";
        std::wstring urlW = str::ToWide(g.url);
        ListView_SetItemText(st->listLv, i, 1, ext.data());
        ListView_SetItemText(st->listLv, i, 2, sz.data());
        ListView_SetItemText(st->listLv, i, 3, urlW.data());
        ListView_SetCheckState(st->listLv, i, g.isSelected ? TRUE : FALSE);
    }
    SendMessageW(st->listLv, WM_SETREDRAW, TRUE, 0);
    SetWindowTextW(st->statusLbl, (std::to_wstring(st->links.size()) + L" öğe listelendi").c_str());
}

void ApplyGrabberPresetFilter(GrabberState* st) {
    int presetIdx = static_cast<int>(SendMessageW(st->presetCb, CB_GETCURSEL, 0, 0));
    if (presetIdx < 0) presetIdx = 0;
    auto preset = static_cast<GrabberFilterPreset>(presetIdx);

    if (!st->rawAllUrls.empty()) {
        st->links = SiteGrabberService::FilterLinks(st->rawAllUrls, preset);
    } else if (preset == GrabberFilterPreset::All) {
        st->links = st->allLinks;
    } else {
        std::vector<std::string> urls;
        urls.reserve(st->allLinks.size());
        for (const auto& item : st->allLinks) urls.push_back(item.url);
        st->links = SiteGrabberService::FilterLinks(urls, preset);
    }
    PopulateGrabberList(st);
}

LRESULT CALLBACK GrabberWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<GrabberState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = static_cast<GrabberState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        auto s = st->ctx->manager->GetSettingsSnapshot();
        st->res.Update(s.theme, st->dpi);
        const auto& pal = st->res.Palette();
        win7::TrySetDarkTitleBar(hwnd, s.theme == AppTheme::Dark);
        win7::TrySetWindowCaptionColor(hwnd, pal.bgPrimary, pal.textPrimary, pal.border);
        HFONT fn = st->res.FontNormal();

        MakeLbl(hwnd, L"Web Sayfası Adresi:", 14, 16, 130, 18, st->dpi, fn);
        st->urlEd = MakeEdit(hwnd, st->prefilled ? str::ToWide(st->prefilled->pageUrl).c_str() : L"", 150, 13, 390, 24, st->dpi, fn);
        st->scanBtn = MakeBtn(hwnd, L"Siteyi Tara", 548, 13, 106, 25, st->dpi, 4201);

        MakeLbl(hwnd, L"Filtre:", 14, 48, 50, 18, st->dpi, fn);
        st->presetCb = MakeCombo(hwnd, 68, 45, 160, 180, st->dpi, fn, 4202);
        const wchar_t* presets[7] = { L"Tümü", L"Video", L"Ses", L"Resimler", L"Arşivler", L"Belgeler", L"Programlar" };
        for (auto* p : presets) SendMessageW(st->presetCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p));
        SendMessageW(st->presetCb, CB_SETCURSEL, 0, 0);

        MakeLbl(hwnd, L"Derinlik:", 240, 48, 60, 18, st->dpi, fn);
        st->depthCb = MakeCombo(hwnd, 302, 45, 70, 100, st->dpi, fn);
        for (auto* d : { L"0", L"1", L"2" }) SendMessageW(st->depthCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d));
        SendMessageW(st->depthCb, CB_SETCURSEL, 0, 0);

        st->sameDomChk = MakeCheck(hwnd, L"Sadece aynı alan adı", 386, 47, 175, 20, st->dpi, fn, true);

        st->listLv = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | LVS_REPORT,
            win7::ScaleForDpi(14, st->dpi), win7::ScaleForDpi(78, st->dpi),
            win7::ScaleForDpi(640, st->dpi), win7::ScaleForDpi(290, st->dpi),
            hwnd, reinterpret_cast<HMENU>(4203), nullptr, nullptr);
        SendMessageW(st->listLv, WM_SETFONT, reinterpret_cast<WPARAM>(fn), TRUE);
        ListView_SetExtendedListViewStyle(st->listLv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        st->rowImgList = ImageList_Create(1, win7::ScaleForDpi(24, st->dpi), ILC_COLOR32, 1, 1);
        ListView_SetImageList(st->listLv, st->rowImgList, LVSIL_SMALL);
        ApplyControlDarkTheme(st->listLv, pal);

        struct Col { const wchar_t* n; int w; };
        Col cols[4] = { { L"Dosya", 190 }, { L"Tür", 65 }, { L"Boyut", 80 }, { L"URL", 285 } };
        for (int i = 0; i < 4; ++i) {
            LVCOLUMNW c{}; c.mask = LVCF_TEXT | LVCF_WIDTH; c.cx = win7::ScaleForDpi(cols[i].w, st->dpi);
            c.pszText = const_cast<wchar_t*>(cols[i].n);
            ListView_InsertColumn(st->listLv, i, &c);
        }

        st->statusLbl = MakeLbl(hwnd, L"Taramaya hazır.", 14, 378, 300, 18, st->dpi, fn);
        MakeBtn(hwnd, L"Tümünü Seç", 14, 404, 100, 28, st->dpi, 4210);
        MakeBtn(hwnd, L"Seçimi Kaldır", 122, 404, 105, 28, st->dpi, 4211);
        MakeBtn(hwnd, L"Seçilenleri İndir", 420, 404, 130, 28, st->dpi, 4212);
        MakeBtn(hwnd, L"Kapat", 558, 404, 96, 28, st->dpi, 4213);

        if (st->prefilled && !st->prefilled->links.empty()) {
            st->rawAllUrls = st->prefilled->links;
            st->allLinks = SiteGrabberService::FilterLinks(st->prefilled->links, GrabberFilterPreset::All);
            st->links = st->allLinks;
            PopulateGrabberList(st);
        }
        return 0;
    }
    case WM_ERASEBKGND: { RECT rc{}; GetClientRect(hwnd, &rc); FillRect(reinterpret_cast<HDC>(wp), &rc, st->res.BrushPrimary()); return 1; }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkMode(hdc, TRANSPARENT); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushPrimary());
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkColor(hdc, st->res.Palette().bgInput); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushInput());
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        DrawModernButton(dis, st->res.Palette(), dis->CtlID == 4201 || dis->CtlID == 4212, st->res.FontNormal());
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == 4202 && code == CBN_SELCHANGE) {
            ApplyGrabberPresetFilter(st);
        } else if (id == 4201) {
            std::string url = str::Trim(str::ToUtf8(GetTxt(st->urlEd)));
            if (!str::IsHttpUrl(url)) { SetWindowTextW(st->statusLbl, L"Geçersiz URL!"); return 0; }
            st->JoinScan();
            st->cancelScan.store(false);
            EnableWindow(st->scanBtn, FALSE);
            SetWindowTextW(st->statusLbl, L"Sayfa taranıyor...");
            int depth = static_cast<int>(SendMessageW(st->depthCb, CB_GETCURSEL, 0, 0));
            bool sameDom = (SendMessageW(st->sameDomChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            auto settings = st->ctx->manager->GetSettingsSnapshot();
            HWND dlg = hwnd;
            std::lock_guard<std::mutex> lk(st->thrMtx);
            st->scanThread = std::thread([st, dlg, url, settings, depth, sameDom]() {
                auto* res = new std::vector<GrabbedLinkItem>(
                    SiteGrabberService::Grab(url, settings, GrabberFilterPreset::All,
                        "", depth, sameDom, false, nullptr, &st->cancelScan));
                if (!st->cancelScan.load() && IsWindow(dlg))
                    PostMessageW(dlg, WM_GRAB_DONE, 0, reinterpret_cast<LPARAM>(res));
                else
                    delete res;
            });
        } else if (id == 4210 || id == 4211) {
            BOOL chk = (id == 4210) ? TRUE : FALSE;
            int n = ListView_GetItemCount(st->listLv);
            for (int i = 0; i < n; ++i) ListView_SetCheckState(st->listLv, i, chk);
        } else if (id == 4212) {
            int n = ListView_GetItemCount(st->listLv);
            int added = 0;
            for (int i = 0; i < n && i < static_cast<int>(st->links.size()); ++i) {
                if (ListView_GetCheckState(st->listLv, i)) {
                    st->ctx->manager->AddDownload(st->links[i].url, st->links[i].fileName, "", 0, "main", false);
                    ++added;
                }
            }
            if (added > 0) st->ctx->manager->StartQueue("main");
            st->running = false;
            DestroyWindow(hwnd);
        } else if (id == 4213) {
            st->running = false; DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_GRAB_DONE: {
        std::unique_ptr<std::vector<GrabbedLinkItem>> got(reinterpret_cast<std::vector<GrabbedLinkItem>*>(lp));
        EnableWindow(st->scanBtn, TRUE);
        if (got) {
            st->rawAllUrls.clear();
            st->allLinks = std::move(*got);
            ApplyGrabberPresetFilter(st);
        }
        return 0;
    }
    case WM_CLOSE: st->running = false; DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        st->JoinScan();
        if (st->rowImgList) {
            ImageList_Destroy(st->rowImgList);
            st->rowImgList = nullptr;
        }
        st->running = false;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ======================= 4. SCHEDULER & QUEUES DIALOG =======================
struct SchedState {
    UiContext* ctx = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;
    bool running = true;

    HWND qList = nullptr, nameEd = nullptr, maxConcEd = nullptr, schedChk = nullptr;
    HWND startHourEd = nullptr, startMinEd = nullptr, useStopChk = nullptr, stopHourEd = nullptr, stopMinEd = nullptr;
    HWND dayChk[7]{};
    HWND compCb = nullptr;
    std::vector<DownloadQueue> queues;
    int selIdx = 0;
};

void LoadSelectedQueueUi(SchedState* st) {
    if (st->selIdx < 0 || st->selIdx >= static_cast<int>(st->queues.size())) return;
    const auto& q = st->queues[st->selIdx];
    SetWindowTextW(st->nameEd, str::ToWide(q.name).c_str());
    SetWindowTextW(st->maxConcEd, std::to_wstring(q.maxConcurrent).c_str());
    SendMessageW(st->schedChk, BM_SETCHECK, q.scheduleEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(st->startHourEd, std::to_wstring(q.startHour).c_str());
    SetWindowTextW(st->startMinEd, std::to_wstring(q.startMinute).c_str());
    SendMessageW(st->useStopChk, BM_SETCHECK, q.useStopTime ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(st->stopHourEd, std::to_wstring(q.stopHour).c_str());
    SetWindowTextW(st->stopMinEd, std::to_wstring(q.stopMinute).c_str());
    for (int i = 0; i < 7; ++i)
        SendMessageW(st->dayChk[i], BM_SETCHECK, q.activeDays[i] ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st->compCb, CB_SETCURSEL, static_cast<WPARAM>(q.completionAction), 0);
}

LRESULT CALLBACK SchedWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SchedState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = static_cast<SchedState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        auto s = st->ctx->manager->GetSettingsSnapshot();
        st->res.Update(s.theme, st->dpi);
        const auto& pal = st->res.Palette();
        win7::TrySetDarkTitleBar(hwnd, s.theme == AppTheme::Dark);
        win7::TrySetWindowCaptionColor(hwnd, pal.bgPrimary, pal.textPrimary, pal.border);
        HFONT fn = st->res.FontNormal();

        MakeLbl(hwnd, L"Kuyruklar:", 14, 14, 150, 18, st->dpi, fn);
        st->qList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | LBS_NOTIFY | WS_VSCROLL,
            win7::ScaleForDpi(14, st->dpi), win7::ScaleForDpi(36, st->dpi),
            win7::ScaleForDpi(180, st->dpi), win7::ScaleForDpi(220, st->dpi),
            hwnd, reinterpret_cast<HMENU>(4301), nullptr, nullptr);
        SendMessageW(st->qList, WM_SETFONT, reinterpret_cast<WPARAM>(fn), TRUE);

        MakeBtn(hwnd, L"Yeni Kuyruk", 14, 266, 86, 26, st->dpi, 4302);
        MakeBtn(hwnd, L"Sil", 106, 266, 88, 26, st->dpi, 4303);

        int x = 210, y = 36;
        MakeLbl(hwnd, L"Kuyruk Adı:", x, y + 3, 100, 18, st->dpi, fn);
        st->nameEd = MakeEdit(hwnd, L"", x + 110, y, 265, 24, st->dpi, fn);
        y += 32;

        MakeLbl(hwnd, L"Eş Zamanlı İndirme (1-10):", x, y + 3, 185, 18, st->dpi, fn);
        st->maxConcEd = MakeEdit(hwnd, L"3", x + 190, y, 60, 24, st->dpi, fn, ES_NUMBER);
        y += 34;

        st->schedChk = MakeCheck(hwnd, L"Zamanlanmış başlatma aktif", x, y, 260, 20, st->dpi, fn, false);
        y += 28;

        MakeLbl(hwnd, L"Başlama Saati (SS:DD):", x, y + 3, 160, 18, st->dpi, fn);
        st->startHourEd = MakeEdit(hwnd, L"2", x + 165, y, 40, 24, st->dpi, fn, ES_NUMBER);
        st->startMinEd = MakeEdit(hwnd, L"0", x + 212, y, 40, 24, st->dpi, fn, ES_NUMBER);
        y += 30;

        st->useStopChk = MakeCheck(hwnd, L"Durdurma Saati:", x, y + 2, 155, 20, st->dpi, fn, false);
        st->stopHourEd = MakeEdit(hwnd, L"7", x + 165, y, 40, 24, st->dpi, fn, ES_NUMBER);
        st->stopMinEd = MakeEdit(hwnd, L"0", x + 212, y, 40, 24, st->dpi, fn, ES_NUMBER);
        y += 34;

        MakeLbl(hwnd, L"Aktif Günler:", x, y, 100, 18, st->dpi, fn);
        y += 22;
        const wchar_t* dNames[7] = { L"Paz", L"Pzt", L"Sal", L"Çar", L"Per", L"Cum", L"Cmt" };
        for (int i = 0; i < 7; ++i) {
            st->dayChk[i] = MakeCheck(hwnd, dNames[i], x + i * 52, y, 48, 20, st->dpi, fn, true);
        }
        y += 32;

        MakeLbl(hwnd, L"Kuyruk Bitiş İşlemi:", x, y + 3, 140, 18, st->dpi, fn);
        st->compCb = MakeCombo(hwnd, x + 145, y, 210, 150, st->dpi, fn);
        for (auto* a : { L"Hiçbir şey", L"Dosyayı aç", L"Klasörü aç", L"Çık", L"Uyut", L"Kapat" })
            SendMessageW(st->compCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(a));
        y += 42;

        MakeBtn(hwnd, L"Kaydet", x, y, 88, 28, st->dpi, 4310);
        MakeBtn(hwnd, L"Kuyruğu Başlat", x + 96, y, 124, 28, st->dpi, 4311);
        MakeBtn(hwnd, L"Durdur", x + 228, y, 74, 28, st->dpi, 4312);
        MakeBtn(hwnd, L"Kapat", x + 310, y, 76, 28, st->dpi, 4313);

        st->queues = st->ctx->manager->GetQueuesSnapshot();
        for (const auto& q : st->queues)
            SendMessageW(st->qList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str::ToWide(q.name).c_str()));
        SendMessageW(st->qList, LB_SETCURSEL, 0, 0);
        LoadSelectedQueueUi(st);
        return 0;
    }
    case WM_ERASEBKGND: { RECT rc{}; GetClientRect(hwnd, &rc); FillRect(reinterpret_cast<HDC>(wp), &rc, st->res.BrushPrimary()); return 1; }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkMode(hdc, TRANSPARENT); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushPrimary());
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkColor(hdc, st->res.Palette().bgInput); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushInput());
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        DrawModernButton(dis, st->res.Palette(), dis->CtlID == 4310 || dis->CtlID == 4311, st->res.FontNormal());
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == 4301 && HIWORD(wp) == LBN_SELCHANGE) {
            st->selIdx = static_cast<int>(SendMessageW(st->qList, LB_GETCURSEL, 0, 0));
            LoadSelectedQueueUi(st);
        } else if (id == 4302) {
            auto q = st->ctx->manager->CreateQueue("Yeni Kuyruk " + std::to_string(st->queues.size() + 1), 3);
            st->queues = st->ctx->manager->GetQueuesSnapshot();
            SendMessageW(st->qList, LB_RESETCONTENT, 0, 0);
            for (const auto& itemQ : st->queues)
                SendMessageW(st->qList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str::ToWide(itemQ.name).c_str()));
            st->selIdx = static_cast<int>(st->queues.size()) - 1;
            SendMessageW(st->qList, LB_SETCURSEL, st->selIdx, 0);
            LoadSelectedQueueUi(st);
        } else if (id == 4303) {
            if (st->selIdx >= 0 && st->selIdx < static_cast<int>(st->queues.size()) && st->queues[st->selIdx].id != "main") {
                st->ctx->manager->DeleteQueue(st->queues[st->selIdx].id);
                st->queues = st->ctx->manager->GetQueuesSnapshot();
                SendMessageW(st->qList, LB_RESETCONTENT, 0, 0);
                for (const auto& itemQ : st->queues)
                    SendMessageW(st->qList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str::ToWide(itemQ.name).c_str()));
                st->selIdx = 0;
                SendMessageW(st->qList, LB_SETCURSEL, 0, 0);
                LoadSelectedQueueUi(st);
            }
        } else if (id == 4310 || id == 4311 || id == 4312) {
            if (st->selIdx >= 0 && st->selIdx < static_cast<int>(st->queues.size())) {
                auto q = st->queues[st->selIdx];
                std::string newName = str::Trim(str::ToUtf8(GetTxt(st->nameEd)));
                if (!newName.empty()) q.name = newName;
                q.maxConcurrent = std::clamp(_wtoi(GetTxt(st->maxConcEd).c_str()), 1, 10);
                q.scheduleEnabled = (SendMessageW(st->schedChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
                q.startHour = std::clamp(_wtoi(GetTxt(st->startHourEd).c_str()), 0, 23);
                q.startMinute = std::clamp(_wtoi(GetTxt(st->startMinEd).c_str()), 0, 59);
                q.useStopTime = (SendMessageW(st->useStopChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
                q.stopHour = std::clamp(_wtoi(GetTxt(st->stopHourEd).c_str()), 0, 23);
                q.stopMinute = std::clamp(_wtoi(GetTxt(st->stopMinEd).c_str()), 0, 59);
                for (int i = 0; i < 7; ++i)
                    q.activeDays[i] = (SendMessageW(st->dayChk[i], BM_GETCHECK, 0, 0) == BST_CHECKED);
                q.completionAction = static_cast<PostCompletionAction>(
                    std::max(0, static_cast<int>(SendMessageW(st->compCb, CB_GETCURSEL, 0, 0))));
                st->ctx->manager->UpdateQueue(q);
                st->queues[st->selIdx] = q;

                SendMessageW(st->qList, LB_DELETESTRING, st->selIdx, 0);
                SendMessageW(st->qList, LB_INSERTSTRING, st->selIdx, reinterpret_cast<LPARAM>(str::ToWide(q.name).c_str()));
                SendMessageW(st->qList, LB_SETCURSEL, st->selIdx, 0);

                if (id == 4311) st->ctx->manager->StartQueue(q.id);
                if (id == 4312) st->ctx->manager->StopQueue(q.id);
            }
        } else if (id == 4313) {
            st->running = false; DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE: st->running = false; DestroyWindow(hwnd); return 0;
    case WM_DESTROY: st->running = false; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ======================= 5. FILE PROPERTIES DIALOG =======================
constexpr UINT WM_HASH_DONE = WM_APP + 130;

struct PropsState {
    UiContext* ctx = nullptr;
    std::string itemId;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;
    bool running = true;

    HWND urlEd = nullptr, md5Lbl = nullptr, shaLbl = nullptr, hashBtn = nullptr;
    std::atomic<bool> cancelHash{ false };
    std::mutex thrMtx;
    std::thread hashThread;

    void JoinHash() {
        cancelHash.store(true);
        std::thread t;
        { std::lock_guard<std::mutex> lk(thrMtx); t = std::move(hashThread); }
        if (t.joinable()) t.join();
    }
};

LRESULT CALLBACK PropsWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<PropsState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = static_cast<PropsState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        auto s = st->ctx->manager->GetSettingsSnapshot();
        st->res.Update(s.theme, st->dpi);
        const auto& pal = st->res.Palette();
        win7::TrySetDarkTitleBar(hwnd, s.theme == AppTheme::Dark);
        win7::TrySetWindowCaptionColor(hwnd, pal.bgPrimary, pal.textPrimary, pal.border);
        HFONT fn = st->res.FontNormal();

        DownloadItem d;
        st->ctx->manager->TryGetItemSnapshot(st->itemId, d);

        int y = 16;
        MakeLbl(hwnd, str::ToWide("Dosya Adı: " + d.fileName).c_str(), 16, y, 480, 20, st->dpi, st->res.FontBold());
        y += 26;
        MakeLbl(hwnd, str::ToWide("Durum: " + classify::StatusName(d.status) + "  \xE2\x80\xA2  Boyut: " +
            classify::FormatBytes(d.totalBytes)).c_str(), 16, y, 480, 18, st->dpi, fn);
        y += 24;
        MakeLbl(hwnd, str::ToWide("Kayıt Yolu: " + d.DestinationPath()).c_str(), 16, y, 480, 18, st->dpi, fn);
        y += 28;
        MakeLbl(hwnd, L"İndirme Adresi (Yenilemek için düzenleyebilirsiniz):", 16, y, 480, 18, st->dpi, fn);
        y += 20;
        st->urlEd = MakeEdit(hwnd, str::ToWide(d.EffectiveUrl()).c_str(), 16, y, 365, 24, st->dpi, fn);
        MakeBtn(hwnd, L"Adresi Yenile", 390, y, 108, 24, st->dpi, 4401);
        y += 34;

        st->md5Lbl = MakeLbl(hwnd, str::ToWide("MD5: " + (d.md5.empty() ? "--" : d.md5)).c_str(), 16, y, 480, 18, st->dpi, st->res.FontMono());
        y += 20;
        st->shaLbl = MakeLbl(hwnd, str::ToWide("SHA-256: " + (d.sha256.empty() ? "--" : d.sha256)).c_str(), 16, y, 480, 20, st->dpi, st->res.FontMono());
        y += 32;

        st->hashBtn = MakeBtn(hwnd, L"Checksum Hesapla", 16, y, 145, 28, st->dpi, 4402);
        MakeBtn(hwnd, L"Klasörü Aç", 170, y, 110, 28, st->dpi, 4403);
        MakeBtn(hwnd, L"Kapat", 398, y, 100, 28, st->dpi, 4404);
        return 0;
    }
    case WM_ERASEBKGND: { RECT rc{}; GetClientRect(hwnd, &rc); FillRect(reinterpret_cast<HDC>(wp), &rc, st->res.BrushPrimary()); return 1; }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkMode(hdc, TRANSPARENT); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushPrimary());
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkColor(hdc, st->res.Palette().bgInput); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushInput());
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        DrawModernButton(dis, st->res.Palette(), dis->CtlID == 4401 || dis->CtlID == 4402, st->res.FontNormal());
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == 4401) {
            std::string newUrl = str::Trim(str::ToUtf8(GetTxt(st->urlEd)));
            if (st->ctx->manager->RefreshUrl(st->itemId, newUrl))
                MessageBoxW(hwnd, L"İndirme bağlantısı güncellendi.", L"TurboDM", MB_OK | MB_ICONINFORMATION);
            else
                MessageBoxW(hwnd, L"Geçerli HTTP/HTTPS URL girin.", L"TurboDM", MB_OK | MB_ICONWARNING);
        } else if (id == 4402) {
            DownloadItem d;
            if (st->ctx->manager->TryGetItemSnapshot(st->itemId, d)) {
                st->JoinHash();
                st->cancelHash.store(false);
                EnableWindow(st->hashBtn, FALSE);
                SetWindowTextW(st->md5Lbl, L"MD5: Hesaplanıyor...");
                SetWindowTextW(st->shaLbl, L"SHA-256: Hesaplanıyor...");
                std::wstring pathW = str::ToWide(d.DestinationPath());
                HWND dlg = hwnd;
                std::lock_guard<std::mutex> lk(st->thrMtx);
                st->hashThread = std::thread([st, dlg, pathW]() {
                    auto* c = new crypto::FileChecksums(crypto::ComputeFileChecksums(pathW, &st->cancelHash));
                    if (!st->cancelHash.load() && IsWindow(dlg)) {
                        PostMessageW(dlg, WM_HASH_DONE, 0, reinterpret_cast<LPARAM>(c));
                    } else {
                        delete c;
                    }
                });
            }
        } else if (id == 4403) {
            DownloadItem d;
            if (st->ctx->manager->TryGetItemSnapshot(st->itemId, d))
                win7::OpenContainingFolder(str::ToWide(d.DestinationPath()));
        } else if (id == 4404) {
            st->running = false; DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_HASH_DONE: {
        std::unique_ptr<crypto::FileChecksums> c(reinterpret_cast<crypto::FileChecksums*>(lp));
        EnableWindow(st->hashBtn, TRUE);
        if (c && c->ok) {
            SetWindowTextW(st->md5Lbl, str::ToWide("MD5: " + c->md5).c_str());
            SetWindowTextW(st->shaLbl, str::ToWide("SHA-256: " + c->sha256).c_str());
        } else {
            SetWindowTextW(st->md5Lbl, L"MD5: --");
            SetWindowTextW(st->shaLbl, L"SHA-256: --");
            MessageBoxW(hwnd, L"Tamamlanmış dosya bulunamadı.", L"TurboDM", MB_OK | MB_ICONWARNING);
        }
        return 0;
    }
    case WM_CLOSE: st->running = false; DestroyWindow(hwnd); return 0;
    case WM_DESTROY: st->JoinHash(); st->running = false; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ======================= 6. BROWSER EXTENSION DIALOG =======================
struct ExtState {
    UiContext* ctx = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;
    bool running = true;
    std::wstring extDir;
};

LRESULT CALLBACK ExtWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<ExtState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = static_cast<ExtState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        auto s = st->ctx->manager->GetSettingsSnapshot();
        st->res.Update(s.theme, st->dpi);
        const auto& pal = st->res.Palette();
        win7::TrySetDarkTitleBar(hwnd, s.theme == AppTheme::Dark);
        win7::TrySetWindowCaptionColor(hwnd, pal.bgPrimary, pal.textPrimary, pal.border);
        HFONT fn = st->res.FontNormal();

        st->extDir = str::ToWide(str::PathCombineUtf8(str::ToUtf8(win7::GetExecutableDir()), "TarayiciEklentisi"));
        if (GetFileAttributesW(st->extDir.c_str()) == INVALID_FILE_ATTRIBUTES) {
            st->extDir = str::ToWide(str::PathCombineUtf8(str::ToUtf8(win7::GetExecutableDir()), "BrowserExtension"));
        }

        bool active = st->ctx->bridge && st->ctx->bridge->IsListening();
        int port = st->ctx->bridge ? st->ctx->bridge->GetPort() : s.browserBridgePort;

        MakeLbl(hwnd, L"Chrome / Edge / Brave Tarayıcı Eklentisi Kurulumu", 16, 14, 480, 22, st->dpi, st->res.FontTitle());
        MakeLbl(hwnd, str::ToWide("Yerel Köprü Durumu: " + std::string(active ? "Aktif" : "Kapalı") +
            " (http://127.0.0.1:" + std::to_string(port) + ")").c_str(), 16, 44, 480, 18, st->dpi, fn);
        MakeLbl(hwnd, (L"Eklenti Klasörü: " + st->extDir).c_str(), 16, 68, 480, 18, st->dpi, fn);
        MakeLbl(hwnd,
            L"1. Chrome veya Edge'de adres çubuğuna chrome://extensions yazın.\r\n"
            L"2. Sağ üstten 'Geliştirici modu'nu açın.\r\n"
            L"3. 'Paketlenmemiş öğe yükle' butonuna basın.\r\n"
            L"4. Aşağıdaki butondan açılan TarayiciEklentisi klasörünü seçin.\r\n"
            L"YouTube'da videonun sağ üstünde TurboDM İndir butonu görünür.",
            16, 98, 480, 95, st->dpi, fn);

        MakeBtn(hwnd, L"Eklenti Klasörünü Aç", 16, 206, 175, 30, st->dpi, 4501);
        MakeBtn(hwnd, L"Kapat", 398, 206, 100, 30, st->dpi, 4502);
        return 0;
    }
    case WM_ERASEBKGND: { RECT rc{}; GetClientRect(hwnd, &rc); FillRect(reinterpret_cast<HDC>(wp), &rc, st->res.BrushPrimary()); return 1; }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp); SetBkMode(hdc, TRANSPARENT); SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushPrimary());
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        DrawModernButton(dis, st->res.Palette(), dis->CtlID == 4501, st->res.FontNormal());
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == 4501) win7::OpenPathWithShell(st->extDir);
        else if (id == 4502) { st->running = false; DestroyWindow(hwnd); }
        return 0;
    }
    case WM_CLOSE: st->running = false; DestroyWindow(hwnd); return 0;
    case WM_DESTROY: st->running = false; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ======================= 7. DROP BASKET MINI WINDOW =======================
struct BasketState {
    UiContext* ctx = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;
    std::wstring speedText = L"0 B/s";
    int activeCount = 0;
};

void ApplyBasketRoundRgn(HWND hwnd, UINT dpi) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int r = win7::ScaleForDpi(14, dpi);
    HRGN rgn = CreateRoundRectRgn(0, 0, rc.right + 1, rc.bottom + 1, r, r);
    SetWindowRgn(hwnd, rgn, TRUE);
}

void OpenAddFromBasket(BasketState* st) {
    ExternalDownloadRequest req;
    std::string clip = str::Trim(str::ToUtf8(win7::TryGetClipboardText()));
    if (str::IsHttpUrl(clip)) req.url = clip;
    ShowAddDownloadDialog(st->ctx, nullptr, req);
}

void ShowBasketContextMenu(BasketState* st, POINT pt) {
    HMENU pm = CreatePopupMenu();
    AppendMenuW(pm, MF_STRING, 4601, L"TurboDM'yi Göster");
    AppendMenuW(pm, MF_STRING, 4602, L"Yeni İndirme Ekle...");
    AppendMenuW(pm, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(pm, MF_STRING, 4603, L"Bırakma Kutusunu Gizle");
    SetForegroundWindow(st->hwnd);
    int cmd = TrackPopupMenu(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, st->hwnd, nullptr);
    DestroyMenu(pm);
    if (cmd == 4601 && st->ctx->mainHwnd && IsWindow(st->ctx->mainHwnd)) {
        PostMessageW(st->ctx->mainHwnd, WM_APP_SHOW_MAIN, 0, 0);
    } else if (cmd == 4602) {
        OpenAddFromBasket(st);
    } else if (cmd == 4603) {
        auto s = st->ctx->manager->GetSettingsSnapshot();
        s.showDropBasket = false;
        st->ctx->manager->UpdateSettings(s);
        ToggleDropBasketWindow(st->ctx, false);
    }
}

LRESULT CALLBACK BasketWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<BasketState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = static_cast<BasketState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE:
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        st->res.Update(st->ctx->manager->GetSettingsSnapshot().theme, st->dpi);
        DragAcceptFiles(hwnd, TRUE);
        ApplyBasketRoundRgn(hwnd, st->dpi);
        return 0;

    case WM_SIZE:
        ApplyBasketRoundRgn(hwnd, st->dpi);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST: {
        LRESULT hit = DefWindowProcW(hwnd, msg, wp, lp);
        return hit == HTCLIENT ? HTCAPTION : hit;
    }

    case WM_LBUTTONDBLCLK:
    case WM_NCLBUTTONDBLCLK:
        OpenAddFromBasket(st);
        return 0;

    case WM_RBUTTONUP:
    case WM_NCRBUTTONUP: {
        POINT pt{};
        GetCursorPos(&pt);
        ShowBasketContextMenu(st, pt);
        return 0;
    }

    case WM_DROPFILES: {
        HDROP hd = reinterpret_cast<HDROP>(wp);
        UINT count = DragQueryFileW(hd, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            wchar_t path[MAX_PATH]{};
            DragQueryFileW(hd, i, path, MAX_PATH);
            std::wstring p(path);
            std::string utf = str::ToUtf8(p);
            if (str::IsHttpUrl(utf)) {
                ExternalDownloadRequest req;
                req.url = utf;
                ShowAddDownloadDialog(st->ctx, nullptr, req);
            } else if (auto u = TryExtractUrlShortcut(p); !u.empty()) {
                ExternalDownloadRequest req;
                req.url = u;
                ShowAddDownloadDialog(st->ctx, nullptr, req);
            }
        }
        DragFinish(hd);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int W = rc.right - rc.left;
        int H = rc.bottom - rc.top;
        if (W > 0 && H > 0) {
            auto S = [&](int px) { return win7::ScaleForDpi(px, st->dpi); };
            const auto& pal = st->res.Palette();
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
            HGDIOBJ oldBmp = SelectObject(mem, bmp);

            FillRect(mem, &rc, st->res.BrushCard());

            Gdiplus::Graphics g(mem);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

            // Top gradient accent strip
            Gdiplus::LinearGradientBrush strip(
                Gdiplus::PointF(0.0f, 0.0f), Gdiplus::PointF(static_cast<float>(W), 0.0f),
                Gdiplus::Color(255, GetRValue(pal.accent), GetGValue(pal.accent), GetBValue(pal.accent)),
                Gdiplus::Color(255, GetRValue(pal.accentSecondary), GetGValue(pal.accentSecondary), GetBValue(pal.accentSecondary)));
            g.FillRectangle(&strip, 0.0f, 0.0f, static_cast<float>(W), static_cast<float>(S(4)));

            // Download badge on left
            float cx = static_cast<float>(S(24));
            float cy = static_cast<float>(H) * 0.5f + S(2);
            Gdiplus::SolidBrush badge(Gdiplus::Color(38, GetRValue(pal.accent), GetGValue(pal.accent), GetBValue(pal.accent)));
            g.FillEllipse(&badge, cx - S(13), cy - S(13), static_cast<float>(S(26)), static_cast<float>(S(26)));
            Gdiplus::Pen ap(Gdiplus::Color(255, GetRValue(pal.accent), GetGValue(pal.accent), GetBValue(pal.accent)), 2.0f);
            ap.SetStartCap(Gdiplus::LineCapRound);
            ap.SetEndCap(Gdiplus::LineCapRound);
            g.DrawLine(&ap, cx, cy - 6.0f, cx, cy + 4.0f);
            g.DrawLine(&ap, cx - 4.0f, cy, cx, cy + 4.0f);
            g.DrawLine(&ap, cx + 4.0f, cy, cx, cy + 4.0f);
            g.DrawLine(&ap, cx - 5.5f, cy + 7.0f, cx + 5.5f, cy + 7.0f);

            // Outer border
            Gdiplus::Pen bd(Gdiplus::Color(220, GetRValue(pal.border), GetGValue(pal.border), GetBValue(pal.border)), 1.5f);
            g.DrawRectangle(&bd, 0.5f, 0.5f, static_cast<float>(W) - 1.5f, static_cast<float>(H) - 1.5f);

            SetBkMode(mem, TRANSPARENT);
            SetTextColor(mem, pal.accent);
            HGDIOBJ oldF = SelectObject(mem, st->res.FontBold());
            RECT topRc{ S(44), S(10), W - S(10), S(28) };
            DrawTextW(mem, L"TurboDM", -1, &topRc, DT_LEFT | DT_SINGLELINE);

            SetTextColor(mem, st->activeCount > 0 ? pal.success : pal.textPrimary);
            SelectObject(mem, st->res.FontSmall());
            RECT spdRc{ S(44), S(30), W - S(10), H - S(6) };
            DrawTextW(mem, st->speedText.c_str(), -1, &spdRc, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, oldF);

            BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DESTROY:
        if (st->ctx) st->ctx->dropBasketHwnd = nullptr;
        delete st;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RegisterClassName(const wchar_t* name, WNDPROC proc) {
    WNDCLASSEXW wc{};
    if (GetClassInfoExW(GetModuleHandleW(nullptr), name, &wc)) return;
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
    wc.lpszClassName = name;
    RegisterClassExW(&wc);
}

} // namespace

bool ShowSettingsDialog(UiContext* ctx, HWND owner) {
    RegisterClassName(L"TurboDMCppSettingsClass", SettingsWndProc);
    auto* st = new SettingsState();
    st->ctx = ctx;
    UINT dpi = win7::GetWindowDpiSafe(owner);
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TurboDMCppSettingsClass", L"Seçenekler / Ayarlar",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
        win7::ScaleForDpi(540, dpi), win7::ScaleForDpi(545, dpi),
        owner, nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) { delete st; return false; }
    RunModalLoop(hwnd, owner, st);
    bool saved = st->saved;
    delete st;
    return saved;
}

void ShowBatchDownloadDialog(UiContext* ctx, HWND owner) {
    RegisterClassName(L"TurboDMCppBatchClass", BatchWndProc);
    auto* st = new BatchState();
    st->ctx = ctx;
    UINT dpi = win7::GetWindowDpiSafe(owner);
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TurboDMCppBatchClass", L"Toplu İndirme",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
        win7::ScaleForDpi(568, dpi), win7::ScaleForDpi(410, dpi),
        owner, nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) { delete st; return; }
    RunModalLoop(hwnd, owner, st);
    delete st;
}

void ShowSiteGrabberDialog(UiContext* ctx, HWND owner, const ExternalGrabRequest* prefilled) {
    RegisterClassName(L"TurboDMCppGrabberClass", GrabberWndProc);
    auto* st = new GrabberState();
    st->ctx = ctx;
    st->prefilled = prefilled;
    UINT dpi = win7::GetWindowDpiSafe(owner);
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TurboDMCppGrabberClass", L"Site Yakalayıcı",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
        win7::ScaleForDpi(684, dpi), win7::ScaleForDpi(486, dpi),
        owner, nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) { delete st; return; }
    RunModalLoop(hwnd, owner, st);
    delete st;
}

void ShowSchedulerQueuesDialog(UiContext* ctx, HWND owner) {
    RegisterClassName(L"TurboDMCppSchedClass", SchedWndProc);
    auto* st = new SchedState();
    st->ctx = ctx;
    UINT dpi = win7::GetWindowDpiSafe(owner);
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TurboDMCppSchedClass", L"Zamanlayıcı ve Kuyruklar",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
        win7::ScaleForDpi(620, dpi), win7::ScaleForDpi(420, dpi),
        owner, nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) { delete st; return; }
    RunModalLoop(hwnd, owner, st);
    delete st;
}

void ShowPropertiesDialog(UiContext* ctx, HWND owner, const std::string& itemId) {
    RegisterClassName(L"TurboDMCppPropsClass", PropsWndProc);
    auto* st = new PropsState();
    st->ctx = ctx;
    st->itemId = itemId;
    UINT dpi = win7::GetWindowDpiSafe(owner);
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TurboDMCppPropsClass", L"Dosya Özellikleri",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
        win7::ScaleForDpi(528, dpi), win7::ScaleForDpi(320, dpi),
        owner, nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) { delete st; return; }
    RunModalLoop(hwnd, owner, st);
    delete st;
}

void ShowBrowserExtensionDialog(UiContext* ctx, HWND owner) {
    RegisterClassName(L"TurboDMCppExtClass", ExtWndProc);
    auto* st = new ExtState();
    st->ctx = ctx;
    UINT dpi = win7::GetWindowDpiSafe(owner);
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TurboDMCppExtClass", L"Tarayıcı Eklentisi Kurulumu",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
        win7::ScaleForDpi(528, dpi), win7::ScaleForDpi(295, dpi),
        owner, nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) { delete st; return; }
    RunModalLoop(hwnd, owner, st);
    delete st;
}

void ToggleDropBasketWindow(UiContext* ctx, bool show) {
    if (!ctx) return;
    if (!show) {
        if (ctx->dropBasketHwnd && IsWindow(ctx->dropBasketHwnd))
            DestroyWindow(ctx->dropBasketHwnd);
        ctx->dropBasketHwnd = nullptr;
        return;
    }
    if (ctx->dropBasketHwnd && IsWindow(ctx->dropBasketHwnd)) {
        ShowWindow(ctx->dropBasketHwnd, SW_SHOWNA);
        return;
    }

    RegisterClassName(L"TurboDMCppBasketClass", BasketWndProc);
    auto* st = new BasketState();
    st->ctx = ctx;
    UINT dpi = win7::GetWindowDpiSafe(ctx->mainHwnd);
    int w = win7::ScaleForDpi(164, dpi);
    int h = win7::ScaleForDpi(60, dpi);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = work.right - w - win7::ScaleForDpi(24, dpi);
    int y = work.bottom - h - win7::ScaleForDpi(24, dpi);

    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"TurboDMCppBasketClass", L"TurboDM Basket",
        WS_POPUP | WS_VISIBLE,
        x, y, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) { delete st; return; }
    ctx->dropBasketHwnd = hwnd;
}

void RefreshDropBasketWindow(UiContext* ctx) {
    if (!ctx || !ctx->dropBasketHwnd || !IsWindow(ctx->dropBasketHwnd)) return;
    auto* st = reinterpret_cast<BasketState*>(GetWindowLongPtrW(ctx->dropBasketHwnd, GWLP_USERDATA));
    if (!st) return;
    auto [act, spd] = ctx->manager->GetLiveStats();
    auto settings = ctx->manager->GetSettingsSnapshot();
    bool wantDark = (settings.theme == AppTheme::Dark);
    if (st->res.Palette().isDark != wantDark) {
        st->res.Update(settings.theme, st->dpi);
    }
    st->activeCount = act;
    st->speedText = str::ToWide(classify::FormatSpeed(spd) + (act > 0 ? (" (" + std::to_string(act) + ")") : ""));
    InvalidateRect(ctx->dropBasketHwnd, nullptr, FALSE);
}

} // namespace turbodm::gui
