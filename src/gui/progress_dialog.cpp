#include "progress_dialog.hpp"
#include "category_classifier.hpp"
#include "diag_logger.hpp"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <commctrl.h>
#include <algorithm>
#include <cstdlib>
#include <vector>

namespace turbodm::gui {

namespace {

constexpr int IDC_TAB = 3001;
constexpr int IDC_CONN_DEC = 3002;
constexpr int IDC_CONN_COMBO = 3003;
constexpr int IDC_CONN_INC = 3004;
constexpr int IDC_SEGS_LV = 3005;
constexpr int IDC_SEGMAP_HOST = 3006;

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

    HWND headerFile = nullptr;
    HWND headerUrl = nullptr;
    HWND headerPct = nullptr;
    HWND statusLbl = nullptr;
    HWND sizeLbl = nullptr;
    HWND doneLbl = nullptr;
    HWND speedLbl = nullptr;
    HWND etaLbl = nullptr;
    HWND overallProg = nullptr;
    HWND tab = nullptr;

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
    DownloadItem snap;
};

void SwitchTabVisibility(ProgressState* st) {
    int t = static_cast<int>(SendMessageW(st->tab, TCM_GETCURSEL, 0, 0));
    if (t < 0) t = 0;
    st->activeTab = t;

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
}

void LayoutProgressWindow(ProgressState* st) {
    RECT rc{};
    GetClientRect(st->hwnd, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;
    auto S = [&](int px) { return win7::ScaleForDpi(px, st->dpi); };

    int m = S(14);
    int contentW = std::max(S(300), W - m * 2);

    MoveWindow(st->headerFile, m + S(10), m + S(6), contentW - S(90), S(22), TRUE);
    MoveWindow(st->headerUrl, m + S(10), m + S(30), contentW - S(90), S(18), TRUE);
    MoveWindow(st->headerPct, m + contentW - S(74), m + S(12), S(64), S(32), TRUE);

    int y = m + S(62);
    MoveWindow(st->statusLbl, m, y, contentW - S(160), S(20), TRUE);
    MoveWindow(st->etaLbl, m + contentW - S(150), y, S(150), S(20), TRUE);

    y += S(22);
    int colW = contentW / 3;
    MoveWindow(st->sizeLbl, m, y, colW, S(20), TRUE);
    MoveWindow(st->doneLbl, m + colW, y, colW, S(20), TRUE);
    MoveWindow(st->speedLbl, m + colW * 2, y, contentW - colW * 2, S(20), TRUE);

    y += S(24);
    MoveWindow(st->overallProg, m, y, contentW, S(14), TRUE);

    y += S(22);
    int footerH = S(42);
    int tabH = std::max(S(160), H - y - footerH - m);
    MoveWindow(st->tab, m, y, contentW, tabH, TRUE);

    RECT tabRc{ m, y, m + contentW, y + tabH };
    SendMessageW(st->tab, TCM_ADJUSTRECT, FALSE, reinterpret_cast<LPARAM>(&tabRc));
    int px = tabRc.left + S(10);
    int py = tabRc.top + S(8);
    int pw = std::max(S(200), static_cast<int>(tabRc.right - tabRc.left) - S(20));
    int ph = std::max(S(100), static_cast<int>(tabRc.bottom - tabRc.top) - S(16));

    // Tab 0 layout
    MoveWindow(st->segMapBox, px, py, pw, S(24), TRUE);
    int cy = py + S(32);
    MoveWindow(st->connLabel, px, cy + S(4), S(102), S(20), TRUE);
    MoveWindow(st->connDec, px + S(104), cy, S(28), S(26), TRUE);
    MoveWindow(st->connCombo, px + S(136), cy, S(68), S(180), TRUE);
    MoveWindow(st->connInc, px + S(208), cy, S(28), S(26), TRUE);
    MoveWindow(st->connActive, px + pw - S(105), cy + S(4), S(105), S(20), TRUE);
    MoveWindow(st->connHint, px + S(244), cy + S(4), std::max(S(60), pw - S(355)), S(20), TRUE);
    cy += S(34);
    MoveWindow(st->segsList, px, cy, pw, std::max(S(60), py + ph - cy), TRUE);

    // Tab 1 layout
    MoveWindow(st->limEnable, px, py + S(6), pw, S(24), TRUE);
    MoveWindow(st->limLabel, px, py + S(40), S(205), S(20), TRUE);
    MoveWindow(st->limEdit, px + S(210), py + S(37), S(95), S(26), TRUE);
    MoveWindow(st->limApply, px + S(315), py + S(37), S(90), S(26), TRUE);
    MoveWindow(st->limHint, px, py + S(74), pw, S(36), TRUE);

    // Tab 2 layout
    MoveWindow(st->autoClose, px, py + S(6), pw, S(24), TRUE);
    MoveWindow(st->compLabel, px, py + S(40), pw, S(20), TRUE);
    MoveWindow(st->compCombo, px, py + S(64), S(280), S(180), TRUE);

    // Tab 3 layout
    MoveWindow(st->logCopy, px, py, S(120), S(28), TRUE);
    MoveWindow(st->logDump, px + S(128), py, S(160), S(28), TRUE);
    MoveWindow(st->logDir, px + S(296), py, S(135), S(28), TRUE);
    MoveWindow(st->dumpPathLbl, px, py + S(34), pw, S(18), TRUE);
    MoveWindow(st->logEdit, px, py + S(56), pw, std::max(S(60), ph - S(56)), TRUE);

    // Footer buttons
    int fy = H - m - S(30);
    MoveWindow(st->openFolderBtn, m, fy, S(105), S(30), TRUE);
    MoveWindow(st->openFileBtn, m + S(113), fy, S(105), S(30), TRUE);
    MoveWindow(st->startBtn, m + contentW - S(326), fy, S(92), S(30), TRUE);
    MoveWindow(st->stopBtn, m + contentW - S(226), fy, S(92), S(30), TRUE);
    MoveWindow(st->hideBtn, m + contentW - S(126), fy, S(126), S(30), TRUE);
}

void UpdateProgressUi(ProgressState* st) {
    DownloadItem item;
    if (!st->ctx->manager->TryGetItemSnapshot(st->itemId, item)) return;
    st->snap = item;

    SetWindowTextW(st->hwnd, str::ToWide(item.fileName + " - Indirme Ilerlemesi").c_str());
    SetWindowTextW(st->headerFile, str::ToWide(item.fileName).c_str());
    SetWindowTextW(st->headerUrl, str::ToWide(item.EffectiveUrl()).c_str());

    char pctBuf[32]{};
    std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", item.ProgressPercent());
    SetWindowTextW(st->headerPct, str::ToWide(pctBuf).c_str());

    SendMessageW(st->overallProg, PBM_SETPOS, static_cast<WPARAM>(item.ProgressPercent()), 0);

    std::string stStr = classify::StatusName(item.status, st->ctx->manager->GetSettingsSnapshot().language);
    if (!item.transientStatusDetail.empty()) stStr += " - " + item.transientStatusDetail;
    else if (item.status == DownloadStatus::Error && !item.errorMessage.empty()) stStr += ": " + item.errorMessage;
    SetWindowTextW(st->statusLbl, str::ToWide(stStr).c_str());

    SetWindowTextW(st->sizeLbl, str::ToWide("Boyut: " + (item.totalBytes > 0 ? classify::FormatBytes(item.totalBytes) : "Bilinmiyor")).c_str());
    SetWindowTextW(st->doneLbl, str::ToWide("Indirilen: " + classify::FormatBytes(item.downloadedBytes)).c_str());
    SetWindowTextW(st->speedLbl, str::ToWide("Hiz: " + classify::FormatSpeed(item.speedBytesPerSec)).c_str());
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

    if (isCompleted) SetWindowTextW(st->connHint, L"Indirme tamamlandi");
    else if (!canEditConn) SetWindowTextW(st->connHint, L"Bu sunucu tek baglantiyi destekliyor");
    else if (isRunning && item.isVideoPage) SetWindowTextW(st->connHint, L"Degisiklik sonraki videoda uygulanir");
    else if (isRunning) SetWindowTextW(st->connHint, L"Indirme sirasinda da artirip azaltabilirsiniz");
    else SetWindowTextW(st->connHint, L"Yeni baglanti sayisini secip Baslat'a basin");

    int activeWorkers = 0;
    for (const auto& s : item.segments) {
        if (s.status == SegmentStatus::Downloading || s.status == SegmentStatus::Connecting) ++activeWorkers;
    }
    std::wstring badge = isRunning
        ? (std::to_wstring(activeWorkers) + L" / " + std::to_wstring(item.maxConnections) + L" aktif")
        : (std::to_wstring(item.maxConnections) + L" baglanti");
    SetWindowTextW(st->connActive, badge.c_str());

    ShowWindow(st->openFolderBtn, isCompleted ? SW_SHOW : SW_HIDE);
    ShowWindow(st->openFileBtn, isCompleted ? SW_SHOW : SW_HIDE);

    InvalidateRect(st->segMapBox, nullptr, FALSE);

    // Sync segments ListView smoothly without flicker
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
    }

    for (int i = 0; i < newCount; ++i) {
        const auto& s = item.segments[i];
        std::wstring c1 = classify::FormatBytes(s.downloadedBytes).empty() ? L"0 B" : str::ToWide(classify::FormatBytes(s.downloadedBytes));
        std::wstring c2 = s.TotalLength() > 0 ? str::ToWide(classify::FormatBytes(s.TotalLength())) : L"--";
        char pbuf[16]{};
        std::snprintf(pbuf, sizeof(pbuf), "%.1f%%", s.ProgressPercent());
        std::wstring c3 = str::ToWide(pbuf);
        std::wstring c4 = str::ToWide(classify::FormatSpeed(s.speedBytesPerSec));
        std::wstring c5 = str::ToWide(classify::SegmentStatusName(s.status));

        ListView_SetItemText(st->segsList, i, 1, c1.data());
        ListView_SetItemText(st->segsList, i, 2, c2.data());
        ListView_SetItemText(st->segsList, i, 3, c3.data());
        ListView_SetItemText(st->segsList, i, 4, c4.data());
        ListView_SetItemText(st->segsList, i, 5, c5.data());
    }

    // Update log box only if trace changed
    if (item.diagnosticTrace.size() != st->lastLogCount) {
        st->lastLogCount = item.diagnosticTrace.size();
        std::string full;
        for (const auto& l : item.diagnosticTrace) full += l + "\r\n";
        SetWindowTextW(st->logEdit, str::ToWide(full).c_str());
        int len = GetWindowTextLengthW(st->logEdit);
        SendMessageW(st->logEdit, EM_SETSEL, len, len);
        SendMessageW(st->logEdit, EM_SCROLLCARET, 0, 0);
        if (!item.lastDumpPath.empty()) {
            SetWindowTextW(st->dumpPathLbl, str::ToWide("Son hata dokumu: " + item.lastDumpPath).c_str());
        }
    }

    if (isCompleted && !st->autoCloseDone && SendMessageW(st->autoClose, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        st->autoCloseDone = true;
        DestroyWindow(st->hwnd);
    }
}

LRESULT CALLBACK SegMapProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR dwRefData) {
    auto* st = reinterpret_cast<ProgressState*>(dwRefData);
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, st->res.BrushPrimary());
        DrawSegmentedProgressBar(hdc, rc, st->snap, st->res.Palette());
        EndPaint(hwnd, &ps);
        return 0;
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
        win7::TrySetDarkTitleBar(hwnd, settings.theme == AppTheme::Dark);

        auto mkLbl = [&](const wchar_t* text, HFONT f) {
            HWND h = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS,
                0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
            return h;
        };

        st->headerFile = mkLbl(L"dosya", st->res.FontTitle());
        st->headerUrl = mkLbl(L"https://...", st->res.FontSmall());
        st->headerPct = CreateWindowExW(0, L"STATIC", L"0%", WS_CHILD | WS_VISIBLE | SS_RIGHT,
            0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st->headerPct, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontTitle()), TRUE);

        st->statusLbl = mkLbl(L"Durum", st->res.FontBold());
        st->etaLbl = mkLbl(L"Kalan: --", st->res.FontNormal());
        st->sizeLbl = mkLbl(L"Boyut: --", st->res.FontNormal());
        st->doneLbl = mkLbl(L"Indirilen: 0 B", st->res.FontNormal());
        st->speedLbl = mkLbl(L"Hiz: 0 B/s", st->res.FontBold());

        st->overallProg = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
            0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st->overallProg, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        st->tab = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_TAB), nullptr, nullptr);
        SendMessageW(st->tab, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);

        const wchar_t* tabs[4] = { L"Indirme Durumu", L"Hiz Siniri", L"Bitis Islemi", L"Log / Dokum" };
        for (int i = 0; i < 4; ++i) {
            TCITEMW tie{};
            tie.mask = TCIF_TEXT;
            tie.pszText = const_cast<wchar_t*>(tabs[i]);
            SendMessageW(st->tab, TCM_INSERTITEMW, i, reinterpret_cast<LPARAM>(&tie));
        }

        // Tab 0
        st->segMapBox = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_SEGMAP_HOST), nullptr, nullptr);
        SetWindowSubclass(st->segMapBox, SegMapProc, 1, reinterpret_cast<DWORD_PTR>(st));

        st->connLabel = mkLbl(L"Baglanti Sayisi:", st->res.FontBold());
        st->connDec = CreateWindowExW(0, L"BUTTON", L"-", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_CONN_DEC), nullptr, nullptr);
        st->connCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_CONN_COMBO), nullptr, nullptr);
        SendMessageW(st->connCombo, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        for (int p : kPresets) {
            SendMessageW(st->connCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(std::to_wstring(p).c_str()));
        }
        st->connInc = CreateWindowExW(0, L"BUTTON", L"+", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_CONN_INC), nullptr, nullptr);
        st->connHint = mkLbl(L"Indirme sirasinda da artirip azaltabilirsiniz", st->res.FontSmall());
        st->connActive = CreateWindowExW(0, L"STATIC", L"8 baglanti", WS_CHILD | WS_VISIBLE | SS_RIGHT,
            0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st->connActive, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontBold()), TRUE);

        st->segsList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_SEGS_LV), nullptr, nullptr);
        SendMessageW(st->segsList, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        ListView_SetExtendedListViewStyle(st->segsList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
        ApplyControlDarkTheme(st->segsList, st->res.Palette());

        struct ColDef { const wchar_t* title; int w; };
        ColDef cols[6] = { { L"No", 42 }, { L"Indirilen", 100 }, { L"Boyut", 100 }, { L"%", 64 }, { L"Hiz", 95 }, { L"Durum", 160 } };
        for (int i = 0; i < 6; ++i) {
            LVCOLUMNW col{};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.cx = win7::ScaleForDpi(cols[i].w, st->dpi);
            col.pszText = const_cast<wchar_t*>(cols[i].title);
            ListView_InsertColumn(st->segsList, i, &col);
        }

        // Tab 1
        st->limEnable = CreateWindowExW(0, L"BUTTON", L"Bu indirme icin hiz siniri uygula",
            WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_LIM_ENABLE), nullptr, nullptr);
        SendMessageW(st->limEnable, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        st->limLabel = mkLbl(L"Maksimum hiz (KB/sn):", st->res.FontNormal());
        st->limEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"1024", WS_CHILD | ES_NUMBER,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_LIM_BOX), nullptr, nullptr);
        SendMessageW(st->limEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        st->limApply = CreateWindowExW(0, L"BUTTON", L"Uygula", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_LIM_APPLY), nullptr, nullptr);
        st->limHint = mkLbl(L"Ipucu: 1024 KB/sn = 1 MB/sn. Siniri kaldirmak icin isareti kaldirip Uygula'ya basin.", st->res.FontSmall());

        // Tab 2
        st->autoClose = CreateWindowExW(0, L"BUTTON", L"Indirme tamamlandiginda bu pencereyi otomatik kapat",
            WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_AUTOCLOSE), nullptr, nullptr);
        SendMessageW(st->autoClose, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        SendMessageW(st->autoClose, BM_SETCHECK, settings.autoCloseProgressDialog ? BST_CHECKED : BST_UNCHECKED, 0);
        st->compLabel = mkLbl(L"Indirme bittiginde yapilacak islem:", st->res.FontNormal());
        st->compCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_COMP_ACT), nullptr, nullptr);
        SendMessageW(st->compCombo, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        const wchar_t* acts[6] = { L"Hicbir sey yapma", L"Dosyayi ac", L"Klasoru ac", L"TurboDM'den cik", L"Bilgisayari uyut", L"Bilgisayari kapat" };
        for (auto* a : acts) SendMessageW(st->compCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(a));

        // Tab 3
        st->logCopy = CreateWindowExW(0, L"BUTTON", L"Logu Kopyala", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_LOG_COPY), nullptr, nullptr);
        st->logDump = CreateWindowExW(0, L"BUTTON", L"Dokum Olustur", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_LOG_DUMP), nullptr, nullptr);
        st->logDir = CreateWindowExW(0, L"BUTTON", L"Log Klasorunu Ac", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_LOG_DIR), nullptr, nullptr);
        st->dumpPathLbl = mkLbl(L"Adim adim tani logu asagidadir.", st->res.FontSmall());
        st->logEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_LOG_BOX), nullptr, nullptr);
        SendMessageW(st->logEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontMono()), TRUE);

        // Footer
        st->openFolderBtn = CreateWindowExW(0, L"BUTTON", L"Klasoru Ac", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_OPEN_FOLDER), nullptr, nullptr);
        st->openFileBtn = CreateWindowExW(0, L"BUTTON", L"Dosyayi Ac", WS_CHILD | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_OPEN_FILE), nullptr, nullptr);
        st->startBtn = CreateWindowExW(0, L"BUTTON", L"Baslat", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_START), nullptr, nullptr);
        st->stopBtn = CreateWindowExW(0, L"BUTTON", L"Durdur", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_STOP), nullptr, nullptr);
        st->hideBtn = CreateWindowExW(0, L"BUTTON", L"Arka Plana Gizle", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(IDC_HIDE), nullptr, nullptr);

        DownloadItem initItem;
        if (st->ctx->manager->TryGetItemSnapshot(st->itemId, initItem)) {
            SendMessageW(st->limEnable, BM_SETCHECK, initItem.speedLimitBytesPerSec > 0 ? BST_CHECKED : BST_UNCHECKED, 0);
            if (initItem.speedLimitBytesPerSec > 0)
                SetWindowTextW(st->limEdit, std::to_wstring(initItem.speedLimitBytesPerSec / 1024).c_str());
            SendMessageW(st->compCombo, CB_SETCURSEL, static_cast<WPARAM>(initItem.completionAction), 0);
        }

        LayoutProgressWindow(st);
        SwitchTabVisibility(st);
        UpdateProgressUi(st);
        SetTimer(hwnd, 1, 250, nullptr);
        return 0;
    }

    case WM_SIZE:
        LayoutProgressWindow(st);
        return 0;

    case WM_TIMER:
        if (wp == 1) UpdateProgressUi(st);
        return 0;

    case WM_ERASEBKGND: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(reinterpret_cast<HDC>(wp), &rc, st->res.BrushPrimary());
        return 1;
    }

    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        HWND ctrl = reinterpret_cast<HWND>(lp);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, (ctrl == st->headerPct || ctrl == st->connActive) ? st->res.Palette().accent :
                          (ctrl == st->headerUrl || ctrl == st->connHint || ctrl == st->limHint || ctrl == st->dumpPathLbl) ? st->res.Palette().textSecondary :
                          st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushPrimary());
    }

    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkColor(hdc, st->res.Palette().bgSurface);
        SetTextColor(hdc, st->res.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(st->res.BrushSurface());
    }

    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        bool acc = (dis->CtlID == IDC_START || dis->CtlID == IDC_LIM_APPLY ||
                    dis->CtlID == IDC_LOG_COPY || dis->CtlID == IDC_OPEN_FILE);
        DrawModernButton(dis, st->res.Palette(), acc, st->res.FontNormal());
        return TRUE;
    }

    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (nm->idFrom == IDC_TAB && nm->code == TCN_SELCHANGE) {
            SwitchTabVisibility(st);
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == IDC_CONN_DEC && code == BN_CLICKED) {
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
                SetWindowTextW(st->dumpPathLbl, L"Tam tani raporu panoya kopyalandi.");
            }
        } else if (id == IDC_LOG_DUMP && code == BN_CLICKED) {
            DownloadItem cur;
            if (st->ctx->manager->TryGetItemSnapshot(st->itemId, cur)) {
                auto path = diag::WriteFailureDump(cur, st->ctx->manager->GetSettingsSnapshot(), "UserManualDump");
                SetWindowTextW(st->dumpPathLbl, str::ToWide("Dokum olusturuldu: " + path).c_str());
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
        if (st->ctx) st->ctx->progressWindows.erase(st->itemId);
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
    int w = win7::ScaleForDpi(700, dpi);
    int h = win7::ScaleForDpi(555, dpi);

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        L"TurboDMCppProgressClass",
        L"Indirme Ilerlemesi - TurboDM C++",
        WS_OVERLAPPEDWINDOW,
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
                win7::TrySetDarkTitleBar(kv.second, settings.theme == AppTheme::Dark);
                ApplyControlDarkTheme(st->segsList, st->res.Palette());
                InvalidateRect(kv.second, nullptr, TRUE);
            }
        }
    }
}

} // namespace turbodm::gui
