#include "progress_dialog.hpp"
#include "category_classifier.hpp"
#include "diag_logger.hpp"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <vector>

namespace turbodm::gui {

namespace {

constexpr int IDC_TAB_BTN_0 = 3001;
constexpr int IDC_TAB_BTN_1 = 3002;
constexpr int IDC_TAB_BTN_2 = 3003;
constexpr int IDC_TAB_BTN_3 = 3004;

constexpr int IDC_CONN_DEC = 3005;
constexpr int IDC_CONN_COMBO = 3006;
constexpr int IDC_CONN_INC = 3007;
constexpr int IDC_SEGS_LV = 3008;
constexpr int IDC_SEGMAP_HOST = 3009;
constexpr int IDC_OVERALL_HOST = 3015;

constexpr int IDC_LIM_ENABLE = 3010;
constexpr int IDC_LIM_BOX = 3011;
constexpr int IDC_LIM_APPLY = 3012;

constexpr int IDC_AUTOCLOSE = 3020;
constexpr int IDC_COMP_ACT = 3021;

constexpr int IDC_LOG_COPY = 3030;
constexpr int IDC_LOG_DUMP = 3031;
constexpr int IDC_LOG_DIR = 3032;
constexpr int IDC_LOG_BOX = 3033;

constexpr int IDC_OPEN_FOLDER = 3040;
constexpr int IDC_OPEN_FILE = 3041;
constexpr int IDC_START = 3042;
constexpr int IDC_STOP = 3043;
constexpr int IDC_HIDE = 3044;

constexpr int kPresets[8] = { 1, 2, 4, 8, 12, 16, 24, 32 };

struct ProgressState {
    UiContext* ctx = nullptr;
    std::string itemId;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;
    HIMAGELIST segRowImgList = nullptr;

    RECT headerCardRc{};
    RECT contentCardRc{};

    HWND headerFile = nullptr;
    HWND headerUrl = nullptr;
    HWND headerPct = nullptr;
    HWND statusLbl = nullptr;
    HWND sizeLbl = nullptr;
    HWND doneLbl = nullptr;
    HWND speedLbl = nullptr;
    HWND etaLbl = nullptr;
    HWND overallProg = nullptr;
    HWND tabBtns[4]{};

    // Tab 0
    HWND segMapBox = nullptr;
    HWND connLabel = nullptr;
    HWND connDec = nullptr;
    HWND connCombo = nullptr;
    HWND connInc = nullptr;
    HWND connHint = nullptr;
    HWND connActive = nullptr;
    HWND segsList = nullptr;

    // Tab 1
    HWND limEnable = nullptr;
    HWND limLabel = nullptr;
    HWND limEdit = nullptr;
    HWND limApply = nullptr;
    HWND limHint = nullptr;

    // Tab 2
    HWND autoClose = nullptr;
    HWND compLabel = nullptr;
    HWND compCombo = nullptr;

    // Tab 3
    HWND logCopy = nullptr;
    HWND logDump = nullptr;
    HWND logDir = nullptr;
    HWND dumpPathLbl = nullptr;
    HWND logEdit = nullptr;

    // Footer
    HWND openFolderBtn = nullptr;
    HWND openFileBtn = nullptr;
    HWND startBtn = nullptr;
    HWND stopBtn = nullptr;
    HWND hideBtn = nullptr;

    int activeTab = 0;
    bool syncingConn = false;
    bool autoCloseDone = false;
    size_t lastLogCount = 999999;
    std::wstring lastConnHint;
    std::wstring lastConnActive;
    std::vector<std::array<std::wstring, 5>> cachedSegTexts;
    DownloadItem snap;
};

void ApplyProgressFonts(ProgressState* st) {
    const auto& th = st->res;
    auto setF = [&](HWND h, HFONT f) {
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
    };
    setF(st->headerFile, th.FontTitle());
    setF(st->headerUrl, th.FontSmall());
    setF(st->headerPct, th.FontTitle());
    setF(st->statusLbl, th.FontBold());
    setF(st->etaLbl, th.FontNormal());
    setF(st->sizeLbl, th.FontNormal());
    setF(st->doneLbl, th.FontNormal());
    setF(st->speedLbl, th.FontBold());
    for (HWND tb : st->tabBtns) setF(tb, th.FontBold());

    setF(st->connLabel, th.FontBold());
    setF(st->connCombo, th.FontNormal());
    setF(st->connHint, th.FontSmall());
    setF(st->connActive, th.FontBold());
    setF(st->segsList, th.FontNormal());

    setF(st->limEnable, th.FontNormal());
    setF(st->limLabel, th.FontNormal());
    setF(st->limEdit, th.FontNormal());
    setF(st->limHint, th.FontSmall());

    setF(st->autoClose, th.FontNormal());
    setF(st->compLabel, th.FontNormal());
    setF(st->compCombo, th.FontNormal());

    setF(st->dumpPathLbl, th.FontSmall());
    setF(st->logEdit, th.FontMono());
}

void SwitchTabVisibility(ProgressState* st, int newTab) {
    st->activeTab = std::clamp(newTab, 0, 3);
    int t = st->activeTab;

    auto vis = [&](HWND h, bool show) { if (h) ShowWindow(h, show ? SW_SHOW : SW_HIDE); };

    bool t0 = (t == 0);
    vis(st->segMapBox, t0);
    vis(st->connLabel, t0);
    vis(st->connDec, t0);
    vis(st->connCombo, t0);
    vis(st->connInc, t0);
    vis(st->connHint, t0);
    vis(st->connActive, t0);
    vis(st->segsList, t0);

    bool t1 = (t == 1);
    vis(st->limEnable, t1);
    vis(st->limLabel, t1);
    vis(st->limEdit, t1);
    vis(st->limApply, t1);
    vis(st->limHint, t1);

    bool t2 = (t == 2);
    vis(st->autoClose, t2);
    vis(st->compLabel, t2);
    vis(st->compCombo, t2);

    bool t3 = (t == 3);
    vis(st->logCopy, t3);
    vis(st->logDump, t3);
    vis(st->logDir, t3);
    vis(st->dumpPathLbl, t3);
    vis(st->logEdit, t3);

    for (HWND b : st->tabBtns) {
        if (b) InvalidateRect(b, nullptr, FALSE);
    }
}

void LayoutProgressWindow(ProgressState* st) {
    RECT rc{};
    GetClientRect(st->hwnd, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;
    auto S = [&](int px) { return win7::ScaleForDpi(px, st->dpi); };

    int m = S(16);
    int contentW = std::max(S(320), W - m * 2);

    st->headerCardRc = RECT{ m, m, m + contentW, m + S(62) };
    MoveWindow(st->headerFile, m + S(14), m + S(10), contentW - S(105), S(22), TRUE);
    MoveWindow(st->headerUrl, m + S(14), m + S(35), contentW - S(105), S(18), TRUE);
    MoveWindow(st->headerPct, m + contentW - S(84), m + S(16), S(70), S(30), TRUE);

    int y = m + S(72);
    MoveWindow(st->statusLbl, m, y, contentW - S(165), S(20), TRUE);
    MoveWindow(st->etaLbl, m + contentW - S(155), y, S(155), S(20), TRUE);

    y += S(22);
    int colW = contentW / 3;
    MoveWindow(st->sizeLbl, m, y, colW, S(20), TRUE);
    MoveWindow(st->doneLbl, m + colW, y, colW, S(20), TRUE);
    MoveWindow(st->speedLbl, m + colW * 2, y, contentW - colW * 2, S(20), TRUE);

    y += S(24);
    MoveWindow(st->overallProg, m, y, contentW, S(14), TRUE);

    y += S(24);
    int tabBtnH = S(30);
    int tabGap = S(8);
    int tabBtnW = (contentW - tabGap * 3) / 4;
    for (int i = 0; i < 4; ++i) {
        MoveWindow(st->tabBtns[i], m + i * (tabBtnW + tabGap), y, tabBtnW, tabBtnH, TRUE);
    }

    y += tabBtnH + S(10);
    int footerH = S(42);
    int cardH = std::max(S(160), H - y - footerH - m);
    st->contentCardRc = RECT{ m, y, m + contentW, y + cardH };

    int px = m + S(14);
    int py = y + S(14);
    int pw = std::max(S(200), contentW - S(28));
    int ph = std::max(S(100), cardH - S(28));

    // Tab 0 layout
    MoveWindow(st->segMapBox, px, py, pw, S(22), TRUE);
    int cy = py + S(32);
    MoveWindow(st->connLabel, px, cy + S(4), S(106), S(20), TRUE);
    MoveWindow(st->connDec, px + S(110), cy, S(28), S(26), TRUE);
    MoveWindow(st->connCombo, px + S(142), cy, S(68), S(180), TRUE);
    MoveWindow(st->connInc, px + S(214), cy, S(28), S(26), TRUE);
    MoveWindow(st->connActive, px + pw - S(105), cy + S(4), S(105), S(20), TRUE);
    MoveWindow(st->connHint, px + S(250), cy + S(4), std::max(S(60), pw - S(360)), S(20), TRUE);
    cy += S(34);
    MoveWindow(st->segsList, px, cy, pw, std::max(S(60), py + ph - cy), TRUE);

    // Tab 1 layout
    MoveWindow(st->limEnable, px, py + S(6), pw, S(24), TRUE);
    MoveWindow(st->limLabel, px, py + S(42), S(205), S(20), TRUE);
    MoveWindow(st->limEdit, px + S(210), py + S(39), S(95), S(26), TRUE);
    MoveWindow(st->limApply, px + S(315), py + S(39), S(95), S(26), TRUE);
    MoveWindow(st->limHint, px, py + S(78), pw, S(36), TRUE);

    // Tab 2 layout
    MoveWindow(st->autoClose, px, py + S(6), pw, S(24), TRUE);
    MoveWindow(st->compLabel, px, py + S(42), pw, S(20), TRUE);
    MoveWindow(st->compCombo, px, py + S(66), S(290), S(180), TRUE);

    // Tab 3 layout
    MoveWindow(st->logCopy, px, py, S(124), S(28), TRUE);
    MoveWindow(st->logDump, px + S(132), py, S(158), S(28), TRUE);
    MoveWindow(st->logDir, px + S(298), py, S(138), S(28), TRUE);
    MoveWindow(st->dumpPathLbl, px, py + S(36), pw, S(18), TRUE);
    MoveWindow(st->logEdit, px, py + S(58), pw, std::max(S(60), ph - S(58)), TRUE);

    // Footer buttons
    int fy = H - m - S(32);
    MoveWindow(st->openFolderBtn, m, fy, S(108), S(32), TRUE);
    MoveWindow(st->openFileBtn, m + S(116), fy, S(108), S(32), TRUE);
    MoveWindow(st->startBtn, m + contentW - S(334), fy, S(94), S(32), TRUE);
    MoveWindow(st->stopBtn, m + contentW - S(232), fy, S(94), S(32), TRUE);
    MoveWindow(st->hideBtn, m + contentW - S(130), fy, S(130), S(32), TRUE);
}

void UpdateProgressUi(ProgressState* st) {
    DownloadItem item;
    if (!st->ctx->manager->TryGetItemSnapshot(st->itemId, item)) return;
    st->snap = item;

    SetWindowTextW(st->hwnd, str::ToWide(item.fileName + " \xE2\x80\xA2 İndirme İlerlemesi").c_str());
    SetWindowTextW(st->headerFile, str::ToWide(item.fileName).c_str());
    SetWindowTextW(st->headerUrl, str::ToWide(item.EffectiveUrl()).c_str());

    char pctBuf[32]{};
    std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", item.ProgressPercent());
    SetWindowTextW(st->headerPct, str::ToWide(pctBuf).c_str());

    InvalidateRect(st->overallProg, nullptr, FALSE);

    std::string stStr = classify::StatusName(item.status, st->ctx->manager->GetSettingsSnapshot().language);
    if (!item.transientStatusDetail.empty()) stStr += " - " + item.transientStatusDetail;
    else if (item.status == DownloadStatus::Error && !item.errorMessage.empty()) stStr += ": " + item.errorMessage;
    SetWindowTextW(st->statusLbl, str::ToWide(stStr).c_str());

    SetWindowTextW(st->sizeLbl, str::ToWide("Boyut: " + (item.totalBytes > 0 ? classify::FormatBytes(item.totalBytes) : "Bilinmiyor")).c_str());
    SetWindowTextW(st->doneLbl, str::ToWide("İndirilen: " + classify::FormatBytes(item.downloadedBytes)).c_str());
    SetWindowTextW(st->speedLbl, str::ToWide("Hız: " + classify::FormatSpeed(item.speedBytesPerSec)).c_str());
    SetWindowTextW(st->etaLbl, str::ToWide("Kalan: " + classify::FormatDurationSeconds(item.EstimatedRemainingSeconds())).c_str());

    bool isRunning = (item.status == DownloadStatus::Downloading ||
                      item.status == DownloadStatus::Probing ||
                      item.status == DownloadStatus::Merging ||
                      item.status == DownloadStatus::Queued);
    bool isCompleted = (item.status == DownloadStatus::Completed);

    EnableWindow(st->startBtn, (!isRunning && !isCompleted) ? TRUE : FALSE);
    EnableWindow(st->stopBtn, isRunning ? TRUE : FALSE);

    bool canEditConn = !isCompleted && (item.isResumable || item.isHlsStream || item.isVideoPage || !isRunning || item.segments.empty());
    EnableWindow(st->connCombo, canEditConn ? TRUE : FALSE);
    EnableWindow(st->connDec, (canEditConn && item.maxConnections > 1) ? TRUE : FALSE);
    EnableWindow(st->connInc, (canEditConn && item.maxConnections < 32) ? TRUE : FALSE);

    if (!SendMessageW(st->connCombo, CB_GETDROPPEDSTATE, 0, 0)) {
        int curSel = static_cast<int>(SendMessageW(st->connCombo, CB_GETCURSEL, 0, 0));
        wchar_t curTxt[16]{};
        if (curSel >= 0) SendMessageW(st->connCombo, CB_GETLBTEXT, curSel, reinterpret_cast<LPARAM>(curTxt));
        if (_wtoi(curTxt) != item.maxConnections) {
            st->syncingConn = true;
            std::wstring target = std::to_wstring(item.maxConnections);
            int found = static_cast<int>(SendMessageW(st->connCombo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                reinterpret_cast<LPARAM>(target.c_str())));
            if (found == CB_ERR) {
                found = static_cast<int>(SendMessageW(st->connCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(target.c_str())));
            }
            SendMessageW(st->connCombo, CB_SETCURSEL, found, 0);
            st->syncingConn = false;
        }
    }

    const wchar_t* hintText = L"Yeni bağlantı sayısını seçip Başlat'a basın";
    if (isCompleted) hintText = L"İndirme tamamlandı";
    else if (!canEditConn) hintText = L"Bu sunucu tek bağlantıyı destekliyor";
    else if (isRunning && item.isVideoPage) hintText = L"Değişiklik sonraki videoda uygulanır";
    else if (isRunning) hintText = L"İndirme sırasında da artırıp azaltabilirsiniz";
    if (st->lastConnHint != hintText) {
        st->lastConnHint = hintText;
        SetWindowTextW(st->connHint, st->lastConnHint.c_str());
    }

    int activeWorkers = 0;
    for (const auto& s : item.segments) {
        if (s.status == SegmentStatus::Downloading || s.status == SegmentStatus::Connecting) ++activeWorkers;
    }
    std::wstring badge = isRunning
        ? (std::to_wstring(activeWorkers) + L" / " + std::to_wstring(item.maxConnections) + L" aktif")
        : (std::to_wstring(item.maxConnections) + L" bağlantı");
    if (st->lastConnActive != badge) {
        st->lastConnActive = std::move(badge);
        SetWindowTextW(st->connActive, st->lastConnActive.c_str());
    }

    ShowWindow(st->openFolderBtn, isCompleted ? SW_SHOW : SW_HIDE);
    ShowWindow(st->openFileBtn, isCompleted ? SW_SHOW : SW_HIDE);

    InvalidateRect(st->segMapBox, nullptr, FALSE);

    int curCount = ListView_GetItemCount(st->segsList);
    int newCount = static_cast<int>(item.segments.size());
    if (curCount != newCount) {
        SendMessageW(st->segsList, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(st->segsList);
        for (int i = 0; i < newCount; ++i) {
            LVITEMW lvi{};
            lvi.mask = LVIF_TEXT;
            lvi.iItem = i;
            std::wstring no = std::to_wstring(item.segments[i].index + 1);
            lvi.pszText = no.data();
            ListView_InsertItem(st->segsList, &lvi);
        }
        SendMessageW(st->segsList, WM_SETREDRAW, TRUE, 0);
        st->cachedSegTexts.assign(newCount, {});
    } else if (static_cast<int>(st->cachedSegTexts.size()) != newCount) {
        st->cachedSegTexts.assign(newCount, {});
    }

    for (int i = 0; i < newCount; ++i) {
        const auto& s = item.segments[i];
        std::array<std::wstring, 5> vals;
        vals[0] = classify::FormatBytes(s.downloadedBytes).empty() ? L"0 B" : str::ToWide(classify::FormatBytes(s.downloadedBytes));
        vals[1] = s.TotalLength() > 0 ? str::ToWide(classify::FormatBytes(s.TotalLength())) : L"--";
        char pbuf[16]{};
        std::snprintf(pbuf, sizeof(pbuf), "%.1f%%", s.ProgressPercent());
        vals[2] = str::ToWide(pbuf);
        vals[3] = str::ToWide(classify::FormatSpeed(s.speedBytesPerSec));
        vals[4] = str::ToWide(classify::SegmentStatusName(s.status));

        for (int c = 0; c < 5; ++c) {
            if (vals[c] != st->cachedSegTexts[i][c]) {
                st->cachedSegTexts[i][c] = std::move(vals[c]);
                ListView_SetItemText(st->segsList, i, c + 1, st->cachedSegTexts[i][c].data());
            }
        }
    }

    if (item.diagnosticTrace.size() != st->lastLogCount) {
        st->lastLogCount = item.diagnosticTrace.size();
        std::string full;
        for (const auto& l : item.diagnosticTrace) full += l + "\r\n";
        SetWindowTextW(st->logEdit, str::ToWide(full).c_str());
        int len = GetWindowTextLengthW(st->logEdit);
        SendMessageW(st->logEdit, EM_SETSEL, len, len);
        SendMessageW(st->logEdit, EM_SCROLLCARET, 0, 0);
        if (!item.lastDumpPath.empty()) {
            SetWindowTextW(st->dumpPathLbl, str::ToWide("Son hata dökümü: " + item.lastDumpPath).c_str());
        }
    }

    if (isCompleted && !st->autoCloseDone && SendMessageW(st->autoClose, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        st->autoCloseDone = true;
        DestroyWindow(st->hwnd);
    }
}

LRESULT CALLBACK SegMapProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* st = reinterpret_cast<ProgressState*>(dwRefData);
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT && st) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w > 0 && h > 0) {
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ old = SelectObject(mem, bmp);
            FillRect(mem, &rc, st->res.BrushCard());
            DrawSegmentedProgressBar(mem, rc, st->snap, st->res.Palette());
            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, SegMapProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK OverallProgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* st = reinterpret_cast<ProgressState*>(dwRefData);
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT && st) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w > 0 && h > 0) {
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ old = SelectObject(mem, bmp);
            FillRect(mem, &rc, st->res.BrushPrimary());
            DownloadItem smoothItem = st->snap;
            smoothItem.segments.clear();
            DrawSegmentedProgressBar(mem, rc, smoothItem, st->res.Palette());
            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, OverallProgProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK ProgressWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<ProgressState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = static_cast<ProgressState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        auto settings = st->ctx->manager->GetSettingsSnapshot();
        st->res.Update(settings.theme, st->dpi);
        const auto& pal = st->res.Palette();
        win7::TrySetDarkTitleBar(hwnd, settings.theme == AppTheme::Dark);
        win7::TrySetWindowCaptionColor(hwnd, pal.bgPrimary, pal.textPrimary, pal.border);

        auto mkLbl = [&](const wchar_t* text) {
            return CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS,
                0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        };

        st->headerFile = mkLbl(L"dosya");
        st->headerUrl = mkLbl(L"https://...");
        st->headerPct = CreateWindowExW(0, L"STATIC", L"0%", WS_CHILD | WS_VISIBLE | SS_RIGHT,
            0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);

        st->statusLbl = mkLbl(L"Durum");
        st->etaLbl = CreateWindowExW(0, L"STATIC", L"Kalan: --", WS_CHILD | WS_VISIBLE | SS_RIGHT,
            0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        st->sizeLbl = mkLbl(L"Boyut: --");
        st->doneLbl = mkLbl(L"İndirilen: 0 B");
        st->speedLbl = mkLbl(L"Hız: 0 B/s");

        st->overallProg = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_OVERALL_HOST)), nullptr, nullptr);
        SetWindowSubclass(st->overallProg, OverallProgProc, 1, reinterpret_cast<DWORD_PTR>(st));

        const wchar_t* tabs[4] = { L"İndirme Durumu", L"Hız Sınırı", L"Bitiş İşlemi", L"Log / Döküm" };
        for (int i = 0; i < 4; ++i) {
            st->tabBtns[i] = CreateWindowExW(0, L"BUTTON", tabs[i], WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TAB_BTN_0 + i)), nullptr, nullptr);
            AttachHoverSubclass(st->tabBtns[i]);
        }

        // Tab 0
        st->segMapBox = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SEGMAP_HOST)), nullptr, nullptr);
        SetWindowSubclass(st->segMapBox, SegMapProc, 1, reinterpret_cast<DWORD_PTR>(st));

        st->connLabel = mkLbl(L"Bağlantı Sayısı:");
        st->connDec = CreateWindowExW(0, L"BUTTON", L"-", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CONN_DEC)), nullptr, nullptr);
        AttachHoverSubclass(st->connDec);
        st->connCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CONN_COMBO)), nullptr, nullptr);
        for (int p : kPresets) {
            SendMessageW(st->connCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(std::to_wstring(p).c_str()));
        }
        st->connInc = CreateWindowExW(0, L"BUTTON", L"+", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CONN_INC)), nullptr, nullptr);
        AttachHoverSubclass(st->connInc);
        st->connHint = mkLbl(L"İndirme sırasında da artırıp azaltabilirsiniz");
        st->connActive = CreateWindowExW(0, L"STATIC", L"8 bağlantı", WS_CHILD | WS_VISIBLE | SS_RIGHT,
            0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);

        st->segsList = CreateWindowExW(0, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SEGS_LV)), nullptr, nullptr);
        ListView_SetExtendedListViewStyle(st->segsList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        st->segRowImgList = ImageList_Create(1, win7::ScaleForDpi(24, st->dpi), ILC_COLOR32, 1, 1);
        ListView_SetImageList(st->segsList, st->segRowImgList, LVSIL_SMALL);
        ApplyControlDarkTheme(st->segsList, pal);

        struct ColDef { const wchar_t* title; int w; };
        ColDef cols[6] = { { L"No", 42 }, { L"İndirilen", 104 }, { L"Boyut", 104 }, { L"%", 64 }, { L"Hız", 98 }, { L"Durum", 168 } };
        for (int i = 0; i < 6; ++i) {
            LVCOLUMNW col{};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.cx = win7::ScaleForDpi(cols[i].w, st->dpi);
            col.pszText = const_cast<wchar_t*>(cols[i].title);
            ListView_InsertColumn(st->segsList, i, &col);
        }

        // Tab 1
        st->limEnable = CreateWindowExW(0, L"BUTTON", L"Bu indirme için hız sınırı uygula",
            WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIM_ENABLE)), nullptr, nullptr);
        st->limLabel = mkLbl(L"Maksimum hız (KB/sn):");
        st->limEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"1024", WS_CHILD | ES_NUMBER,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIM_BOX)), nullptr, nullptr);
        st->limApply = CreateWindowExW(0, L"BUTTON", L"Uygula", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIM_APPLY)), nullptr, nullptr);
        AttachHoverSubclass(st->limApply);
        st->limHint = mkLbl(L"İpucu: 1024 KB/sn = 1 MB/sn. Sınırı kaldırmak için işareti kaldırıp Uygula'ya basın.");

        // Tab 2
        st->autoClose = CreateWindowExW(0, L"BUTTON", L"İndirme tamamlandığında bu pencereyi otomatik kapat",
            WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTOCLOSE)), nullptr, nullptr);
        SendMessageW(st->autoClose, BM_SETCHECK, settings.autoCloseProgressDialog ? BST_CHECKED : BST_UNCHECKED, 0);
        st->compLabel = mkLbl(L"İndirme bittiğinde yapılacak işlem:");
        st->compCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_COMP_ACT)), nullptr, nullptr);
        const wchar_t* acts[6] = { L"Hiçbir şey yapma", L"Dosyayı aç", L"Klasörü aç", L"TurboDM'den çık", L"Bilgisayarı uyut", L"Bilgisayarı kapat" };
        for (auto* a : acts) SendMessageW(st->compCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(a));

        // Tab 3
        st->logCopy = CreateWindowExW(0, L"BUTTON", L"Logu Kopyala", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LOG_COPY)), nullptr, nullptr);
        st->logDump = CreateWindowExW(0, L"BUTTON", L"Döküm Oluştur", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LOG_DUMP)), nullptr, nullptr);
        st->logDir = CreateWindowExW(0, L"BUTTON", L"Log Klasörünü Aç", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LOG_DIR)), nullptr, nullptr);
        AttachHoverSubclass(st->logCopy);
        AttachHoverSubclass(st->logDump);
        AttachHoverSubclass(st->logDir);
        st->dumpPathLbl = mkLbl(L"Adım adım tanı logu aşağıdadır.");
        st->logEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LOG_BOX)), nullptr, nullptr);

        // Footer
        st->openFolderBtn = CreateWindowExW(0, L"BUTTON", L"Klasörü Aç", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_OPEN_FOLDER)), nullptr, nullptr);
        st->openFileBtn = CreateWindowExW(0, L"BUTTON", L"Dosyayı Aç", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_OPEN_FILE)), nullptr, nullptr);
        st->startBtn = CreateWindowExW(0, L"BUTTON", L"Başlat", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_START)), nullptr, nullptr);
        st->stopBtn = CreateWindowExW(0, L"BUTTON", L"Durdur", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STOP)), nullptr, nullptr);
        st->hideBtn = CreateWindowExW(0, L"BUTTON", L"Arka Plana Gizle", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HIDE)), nullptr, nullptr);
        AttachHoverSubclass(st->openFolderBtn);
        AttachHoverSubclass(st->openFileBtn);
        AttachHoverSubclass(st->startBtn);
        AttachHoverSubclass(st->stopBtn);
        AttachHoverSubclass(st->hideBtn);

        ApplyProgressFonts(st);

        DownloadItem initItem;
        if (st->ctx->manager->TryGetItemSnapshot(st->itemId, initItem)) {
            SendMessageW(st->limEnable, BM_SETCHECK, initItem.speedLimitBytesPerSec > 0 ? BST_CHECKED : BST_UNCHECKED, 0);
            if (initItem.speedLimitBytesPerSec > 0)
                SetWindowTextW(st->limEdit, std::to_wstring(initItem.speedLimitBytesPerSec / 1024).c_str());
            SendMessageW(st->compCombo, CB_SETCURSEL, static_cast<WPARAM>(initItem.completionAction), 0);
        }

        LayoutProgressWindow(st);
        SwitchTabVisibility(st, 0);
        UpdateProgressUi(st);
        SetTimer(hwnd, 1, 250, nullptr);
        return 0;
    }

    case WM_SIZE:
        LayoutProgressWindow(st);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_TIMER:
        if (wp == 1) UpdateProgressUi(st);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int W = rc.right - rc.left;
        int H = rc.bottom - rc.top;
        if (W > 0 && H > 0) {
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
            HGDIOBJ old = SelectObject(mem, bmp);
            const auto& pal = st->res.Palette();
            FillRect(mem, &rc, st->res.BrushPrimary());
            DrawRoundedCard(mem, st->headerCardRc, pal.cardBg, pal.border, 10.0f, 1.0f);
            DrawRoundedCard(mem, st->contentCardRc, pal.cardBg, pal.border, 10.0f, 1.0f);
            BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        HWND ctrl = reinterpret_cast<HWND>(lp);
        const auto& pal = st->res.Palette();
        SetBkMode(hdc, TRANSPARENT);
        bool inCard = (ctrl == st->headerFile || ctrl == st->headerUrl || ctrl == st->headerPct ||
                       ctrl == st->connLabel || ctrl == st->connHint || ctrl == st->connActive ||
                       ctrl == st->limEnable || ctrl == st->limLabel || ctrl == st->limHint ||
                       ctrl == st->autoClose || ctrl == st->compLabel || ctrl == st->dumpPathLbl);
        SetTextColor(hdc, (ctrl == st->headerPct || ctrl == st->connActive || ctrl == st->speedLbl) ? pal.accent :
                          (ctrl == st->headerUrl || ctrl == st->connHint || ctrl == st->limHint || ctrl == st->dumpPathLbl) ? pal.textSecondary :
                          pal.textPrimary);
        return reinterpret_cast<LRESULT>(inCard ? st->res.BrushCard() : st->res.BrushPrimary());
    }

    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkColor(hdc, st->res.Palette().bgInput);
        SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushInput());
    }

    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        const auto& pal = st->res.Palette();
        if (dis->CtlID >= IDC_TAB_BTN_0 && dis->CtlID <= IDC_TAB_BTN_3) {
            int idx = static_cast<int>(dis->CtlID - IDC_TAB_BTN_0);
            DrawPillTabButton(dis, pal, st->activeTab == idx, st->res.FontBold());
            return TRUE;
        }
        bool acc = (dis->CtlID == IDC_START || dis->CtlID == IDC_LIM_APPLY ||
                    dis->CtlID == IDC_LOG_COPY || dis->CtlID == IDC_OPEN_FILE);
        bool inCard = (dis->CtlID == IDC_CONN_DEC || dis->CtlID == IDC_CONN_INC ||
                       dis->CtlID == IDC_LIM_APPLY || dis->CtlID == IDC_LOG_COPY ||
                       dis->CtlID == IDC_LOG_DUMP || dis->CtlID == IDC_LOG_DIR);
        DrawModernButton(dis, pal, acc, acc ? st->res.FontBold() : st->res.FontNormal(),
            inCard ? pal.cardBg : pal.bgPrimary);
        return TRUE;
    }

    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (nm->idFrom == IDC_SEGS_LV && nm->code == NM_CUSTOMDRAW) {
            auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lp);
            const auto& pal = st->res.Palette();
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
            if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                int row = static_cast<int>(cd->nmcd.dwItemSpec);
                bool sel = (ListView_GetItemState(st->segsList, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
                cd->clrTextBk = sel ? pal.selectionBg : ((row % 2 == 1) ? pal.gridRowAlt : pal.bgSurface);
                cd->clrText = pal.textPrimary;
                if (cd->iSubItem == 5 && row >= 0 && row < static_cast<int>(st->snap.segments.size())) {
                    switch (st->snap.segments[row].status) {
                    case SegmentStatus::Completed:   cd->clrText = pal.success; break;
                    case SegmentStatus::Downloading:
                    case SegmentStatus::Connecting:  cd->clrText = pal.accent; break;
                    case SegmentStatus::Paused:      cd->clrText = pal.warning; break;
                    case SegmentStatus::Error:       cd->clrText = pal.danger; break;
                    default: break;
                    }
                }
                return CDRF_NEWFONT;
            }
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id >= IDC_TAB_BTN_0 && id <= IDC_TAB_BTN_3 && code == BN_CLICKED) {
            SwitchTabVisibility(st, id - IDC_TAB_BTN_0);
        } else if (id == IDC_CONN_DEC && code == BN_CLICKED) {
            int cur = st->snap.maxConnections;
            int next = 1;
            for (int i = 7; i >= 0; --i) {
                if (kPresets[i] < cur) { next = kPresets[i]; break; }
            }
            if (cur == 1) next = 1;
            st->ctx->manager->UpdateItemMaxConnections(st->itemId, next);
            UpdateProgressUi(st);
        } else if (id == IDC_CONN_INC && code == BN_CLICKED) {
            int cur = st->snap.maxConnections;
            int next = 32;
            for (int p : kPresets) {
                if (p > cur) { next = p; break; }
            }
            st->ctx->manager->UpdateItemMaxConnections(st->itemId, next);
            UpdateProgressUi(st);
        } else if (id == IDC_CONN_COMBO && code == CBN_SELCHANGE && !st->syncingConn) {
            int sel = static_cast<int>(SendMessageW(st->connCombo, CB_GETCURSEL, 0, 0));
            wchar_t txt[16]{};
            if (sel >= 0 && SendMessageW(st->connCombo, CB_GETLBTEXT, sel, reinterpret_cast<LPARAM>(txt)) != CB_ERR) {
                int val = _wtoi(txt);
                if (val >= 1 && val <= 32) {
                    st->ctx->manager->UpdateItemMaxConnections(st->itemId, val);
                    UpdateProgressUi(st);
                }
            }
        } else if (id == IDC_LIM_APPLY && code == BN_CLICKED) {
            bool on = (SendMessageW(st->limEnable, BM_GETCHECK, 0, 0) == BST_CHECKED);
            wchar_t buf[32]{};
            GetWindowTextW(st->limEdit, buf, 32);
            int64_t kbps = std::max<int64_t>(0, _wtoi64(buf));
            st->ctx->manager->SetItemSpeedLimit(st->itemId, (on && kbps > 0) ? (kbps * 1024) : 0);
        } else if (id == IDC_COMP_ACT && code == CBN_SELCHANGE) {
            int sel = static_cast<int>(SendMessageW(st->compCombo, CB_GETCURSEL, 0, 0));
            if (sel >= 0) {
                st->ctx->manager->SetItemCompletionAction(st->itemId, static_cast<PostCompletionAction>(sel));
            }
        } else if (id == IDC_LOG_COPY && code == BN_CLICKED) {
            DownloadItem cur;
            if (st->ctx->manager->TryGetItemSnapshot(st->itemId, cur)) {
                auto txt = diag::BuildItemDumpText(cur, st->ctx->manager->GetSettingsSnapshot(), "UserCopyFromProgress");
                win7::TrySetClipboardText(str::ToWide(txt));
                SetWindowTextW(st->dumpPathLbl, L"Tam tanı raporu panoya kopyalandı.");
            }
        } else if (id == IDC_LOG_DUMP && code == BN_CLICKED) {
            DownloadItem cur;
            if (st->ctx->manager->TryGetItemSnapshot(st->itemId, cur)) {
                auto path = diag::WriteFailureDump(cur, st->ctx->manager->GetSettingsSnapshot(), "UserManualDump");
                SetWindowTextW(st->dumpPathLbl, str::ToWide("Döküm oluşturuldu: " + path).c_str());
                win7::OpenContainingFolder(str::ToWide(path));
            }
        } else if (id == IDC_LOG_DIR && code == BN_CLICKED) {
            auto d = diag::GetLogsDirectory();
            win7::EnsureDirectoryRecursive(str::ToWide(d));
            win7::OpenPathWithShell(str::ToWide(d));
        } else if (id == IDC_OPEN_FOLDER && code == BN_CLICKED) {
            win7::OpenContainingFolder(str::ToWide(st->snap.DestinationPath()));
        } else if (id == IDC_OPEN_FILE && code == BN_CLICKED) {
            win7::OpenPathWithShell(str::ToWide(st->snap.DestinationPath()));
        } else if (id == IDC_START && code == BN_CLICKED) {
            st->ctx->manager->StartDownload(st->itemId);
            UpdateProgressUi(st);
        } else if (id == IDC_STOP && code == BN_CLICKED) {
            st->ctx->manager->PauseDownload(st->itemId);
            UpdateProgressUi(st);
        } else if (id == IDC_HIDE && code == BN_CLICKED) {
            DestroyWindow(hwnd);
        }
        return 0;
    }

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, 1);
        if (st->segMapBox) RemoveWindowSubclass(st->segMapBox, SegMapProc, 1);
        if (st->overallProg) RemoveWindowSubclass(st->overallProg, OverallProgProc, 1);
        if (st->segRowImgList) {
            ImageList_Destroy(st->segRowImgList);
            st->segRowImgList = nullptr;
        }
        if (st->ctx) st->ctx->progressWindows.erase(st->itemId);
        return 0;

    case WM_NCDESTROY:
        delete st;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RegisterProgressClassOnce() {
    static bool reg = false;
    if (reg) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ProgressWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
    wc.lpszClassName = L"TurboDMCppProgressClass";
    RegisterClassExW(&wc);
    reg = true;
}

} // namespace

void OpenOrFocusProgressWindow(UiContext* ctx, const std::string& itemId) {
    if (!ctx || !ctx->manager || itemId.empty()) return;
    if (auto it = ctx->progressWindows.find(itemId); it != ctx->progressWindows.end() && IsWindow(it->second)) {
        win7::BringWindowToForegroundSafe(it->second, false);
        return;
    }

    RegisterProgressClassOnce();
    auto* st = new ProgressState();
    st->ctx = ctx;
    st->itemId = itemId;

    UINT dpi = win7::GetWindowDpiSafe(ctx->mainHwnd);
    int w = win7::ScaleForDpi(720, dpi);
    int h = win7::ScaleForDpi(570, dpi);

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        L"TurboDMCppProgressClass",
        L"İndirme İlerlemesi - TurboDM C++",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), st);

    if (!hwnd) {
        delete st;
        return;
    }

    ctx->progressWindows[itemId] = hwnd;
    win7::BringWindowToForegroundSafe(hwnd, true);
}

void CloseProgressWindowIfOpen(UiContext* ctx, const std::string& itemId) {
    if (!ctx) return;
    if (auto it = ctx->progressWindows.find(itemId); it != ctx->progressWindows.end() && IsWindow(it->second)) {
        DestroyWindow(it->second);
    }
}

void RefreshProgressThemes(UiContext* ctx) {
    if (!ctx || !ctx->manager) return;
    auto settings = ctx->manager->GetSettingsSnapshot();
    for (const auto& kv : ctx->progressWindows) {
        if (IsWindow(kv.second)) {
            auto* st = reinterpret_cast<ProgressState*>(GetWindowLongPtrW(kv.second, GWLP_USERDATA));
            if (st) {
                st->res.Update(settings.theme, st->dpi);
                const auto& pal = st->res.Palette();
                win7::TrySetDarkTitleBar(kv.second, settings.theme == AppTheme::Dark);
                win7::TrySetWindowCaptionColor(kv.second, pal.bgPrimary, pal.textPrimary, pal.border);
                ApplyProgressFonts(st);
                ApplyControlDarkTheme(st->segsList, pal);
                RedrawWindow(kv.second, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            }
        }
    }
}

} // namespace turbodm::gui
