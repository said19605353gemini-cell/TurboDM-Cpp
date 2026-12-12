#include "main_window.hpp"
#include "add_dialog.hpp"
#include "category_classifier.hpp"
#include "diag_logger.hpp"
#include "other_dialogs.hpp"
#include "progress_dialog.hpp"
#include "resource.h"
#include "str_utils.hpp"
#include "win7_compat.hpp"

#include <commctrl.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>

namespace turbodm::gui {

namespace {

constexpr int IDC_TB_ADD = 5001;
constexpr int IDC_TB_START = 5002;
constexpr int IDC_TB_PAUSE = 5003;
constexpr int IDC_TB_STOPALL = 5004;
constexpr int IDC_TB_DELETE = 5005;
constexpr int IDC_TB_EXT = 5006;
constexpr int IDC_TB_TOOLS = 5007;
constexpr int IDC_TB_SETTINGS = 5008;
constexpr int IDC_SEARCH_EDIT = 5010;
constexpr int IDC_THEME_BTN = 5011;
constexpr int IDC_TREE = 5020;
constexpr int IDC_LIST = 5021;
constexpr int IDC_SPARK = 5022;

struct ToolbarDef {
    int id;
    ToolbarIcon icon;
    const wchar_t* label;
};

constexpr ToolbarDef kToolbarDefs[8] = {
    { IDC_TB_ADD,      ToolbarIcon::Add,       L"Yeni" },
    { IDC_TB_START,    ToolbarIcon::Start,     L"Baslat" },
    { IDC_TB_PAUSE,    ToolbarIcon::Pause,     L"Duraklat" },
    { IDC_TB_STOPALL,  ToolbarIcon::StopAll,   L"Durdur All" },
    { IDC_TB_DELETE,   ToolbarIcon::Delete,    L"Sil" },
    { IDC_TB_EXT,      ToolbarIcon::Extension, L"Tarayici" },
    { IDC_TB_TOOLS,    ToolbarIcon::Tools,     L"Araclar" },
    { IDC_TB_SETTINGS, ToolbarIcon::Settings,  L"Ayarlar" }
};

std::wstring GetEditText(HWND h) {
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return L"";
    std::wstring s(n + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}

bool MatchesFilterItem(const DownloadItem& item, const std::string& tag, const std::string& search) {
    if (!search.empty() &&
        !str::ContainsIgnoreCase(item.fileName, search) &&
        !str::ContainsIgnoreCase(item.url, search)) {
        return false;
    }

    if (tag == "ALL") return true;
    if (tag == "UNFINISHED") return item.status != DownloadStatus::Completed;
    if (tag == "FINISHED") return item.status == DownloadStatus::Completed;
    if (str::StartsWithIgnoreCase(tag, "CAT_")) {
        int c = std::atoi(tag.c_str() + 4);
        return static_cast<int>(item.category) == c;
    }
    if (str::StartsWithIgnoreCase(tag, "QUEUE_")) {
        return item.queueId == tag.substr(6);
    }
    return true;
}

LRESULT CALLBACK SparklineProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<std::pair<UiContext*, std::vector<double>*>*>(dwRefData);
    if (msg == WM_PAINT && self) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{}; GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, self->first->theme.BrushSecondary());
        DrawBandwidthSparkline(hdc, rc, self->second->data(), self->second->size(), self->first->theme.Palette());
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

} // namespace

MainWindow::MainWindow(UiContext* ctx) : ctx_(ctx) {
    speedHistory_.assign(48, 0.0);
}

bool MainWindow::Create(HINSTANCE hInst, bool showInitial) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = MainWindow::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.lpszClassName = L"TurboDMCppMainClass";
    RegisterClassExW(&wc);

    dpi_ = win7::GetWindowDpiSafe(nullptr);
    int w = win7::ScaleForDpi(1100, dpi_);
    int h = win7::ScaleForDpi(680, dpi_);

    hwnd_ = CreateWindowExW(
        WS_EX_APPWINDOW | WS_EX_ACCEPTFILES,
        L"TurboDMCppMainClass",
        L"TurboDM C++ - Gelismis Indirme Yoneticisi",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, w, h,
        nullptr, nullptr, hInst, this);

    if (!hwnd_) return false;
    ctx_->mainHwnd = hwnd_;

    win7::CenterWindowInWorkArea(hwnd_);
    if (showInitial) {
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
    } else {
        MinimizeToTray();
    }

    auto settings = ctx_->manager->GetSettingsSnapshot();
    if (settings.showDropBasket) ToggleDropBasketWindow(ctx_, true);
    return true;
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<MainWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->HandleMessage(msg, wp, lp);
}

void MainWindow::CreateMenus() {
    HMENU bar = CreateMenu();

    HMENU tasks = CreatePopupMenu();
    AppendMenuW(tasks, MF_STRING, IDM_TASK_ADD, L"Yeni Indirme Ekle...\tCtrl+N");
    AppendMenuW(tasks, MF_STRING, IDM_TASK_BATCH, L"Toplu Indirme...");
    AppendMenuW(tasks, MF_STRING, IDM_TASK_GRABBER, L"Site Yakalayici...");
    AppendMenuW(tasks, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tasks, MF_STRING, IDM_TASK_PAUSE_ALL, L"Tum Indirmeleri Durdur");
    AppendMenuW(tasks, MF_STRING, IDM_TASK_CLEAR_DONE, L"Tamamlananlari Listeden Temizle");
    AppendMenuW(tasks, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tasks, MF_STRING, IDM_TASK_EXIT, L"Cikis");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(tasks), L"Gorevler");

    HMENU dls = CreatePopupMenu();
    AppendMenuW(dls, MF_STRING, IDM_DL_PROGRESS, L"Ilerleme Penceresini Ac");
    AppendMenuW(dls, MF_STRING, IDM_DL_RESUME, L"Devam Et / Baslat");
    AppendMenuW(dls, MF_STRING, IDM_DL_PAUSE, L"Durdur");
    AppendMenuW(dls, MF_STRING, IDM_DL_REDOWNLOAD, L"Yeniden Indir");
    AppendMenuW(dls, MF_STRING, IDM_DL_PROPS, L"Ozellikler / Adres Yenile...");
    AppendMenuW(dls, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(dls, MF_STRING, IDM_DL_DELETE_LIST, L"Listeden Kaldir");
    AppendMenuW(dls, MF_STRING, IDM_DL_DELETE_DISK, L"Diskten ve Listeden Sil");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(dls), L"Indirmeler");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, IDM_VIEW_BASKET, L"Kayan Birakma Kutusunu Goster/Gizle");
    AppendMenuW(view, MF_STRING, IDM_VIEW_THEME, L"Tema Degistir (Koyu / Acik)");
    AppendMenuW(view, MF_STRING, IDM_VIEW_LANGUAGE, L"Dil Degistir (TR / EN)");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"Gorunum");

    HMENU tools = CreatePopupMenu();
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_SCHEDULER, L"Zamanlayici ve Kuyruklar...");
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_EXTENSION, L"Tarayici Eklentisi Kurulumu...");
    AppendMenuW(tools, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_LOGS, L"Tani Loglari Klasorunu Ac");
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_DUMP, L"Anlik Sistem Dokumu Olustur");
    AppendMenuW(tools, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_SETTINGS, L"Secenekler / Ayarlar...");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(tools), L"Araclar");

    SetMenu(hwnd_, bar);
    if (hMenuBar_) DestroyMenu(hMenuBar_);
    hMenuBar_ = bar;
}

void MainWindow::CreateControls() {
    auto s = ctx_->manager->GetSettingsSnapshot();
    ctx_->theme.Update(s.theme, dpi_);
    win7::TrySetDarkTitleBar(hwnd_, s.theme == AppTheme::Dark);

    toolbarBtns_.clear();
    for (const auto& td : kToolbarDefs) {
        HWND b = CreateWindowExW(0, L"BUTTON", td.label, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(td.id)), nullptr, nullptr);
        toolbarBtns_.push_back(b);
    }

    searchEdit_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(IDC_SEARCH_EDIT), nullptr, nullptr);
    SendMessageW(searchEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx_->theme.FontNormal()), TRUE);
    SendMessageW(searchEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Ara (dosya / URL)..."));

    themeBtn_ = CreateWindowExW(0, L"BUTTON", L"Tema", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(IDC_THEME_BTN), nullptr, nullptr);

    treeView_ = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
        WS_CHILD | WS_VISIBLE | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(IDC_TREE), nullptr, nullptr);
    SendMessageW(treeView_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx_->theme.FontNormal()), TRUE);
    ApplyControlDarkTheme(treeView_, ctx_->theme.Palette());

    sidebarSpeedLbl_ = CreateWindowExW(0, L"STATIC", L"Hiz: 0 B/s", WS_CHILD | WS_VISIBLE,
        0, 0, 10, 10, hwnd_, nullptr, nullptr, nullptr);
    SendMessageW(sidebarSpeedLbl_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx_->theme.FontBold()), TRUE);

    sparklineHost_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(IDC_SPARK), nullptr, nullptr);
    auto* sparkRef = new std::pair<UiContext*, std::vector<double>*>(ctx_, &speedHistory_);
    SetWindowSubclass(sparklineHost_, SparklineProc, 1, reinterpret_cast<DWORD_PTR>(sparkRef));

    globalCapLbl_ = CreateWindowExW(0, L"STATIC", L"Sinir: Sinirsiz", WS_CHILD | WS_VISIBLE,
        0, 0, 10, 10, hwnd_, nullptr, nullptr, nullptr);
    SendMessageW(globalCapLbl_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx_->theme.FontSmall()), TRUE);

    listView_ = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(IDC_LIST), nullptr, nullptr);
    SendMessageW(listView_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx_->theme.FontNormal()), TRUE);
    ListView_SetExtendedListViewStyle(listView_, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    ApplyControlDarkTheme(listView_, ctx_->theme.Palette());

    struct Col { const wchar_t* name; int w; };
    Col cols[8] = {
        { L"Dosya Adi", 240 }, { L"Boyut", 88 }, { L"Indirilen", 88 }, { L"Ilerleme", 130 },
        { L"Hiz", 95 }, { L"Kalan", 85 }, { L"Durum", 115 }, { L"Kuyruk", 88 }
    };
    for (int i = 0; i < 8; ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.cx = win7::ScaleForDpi(cols[i].w, dpi_);
        col.pszText = const_cast<wchar_t*>(cols[i].name);
        ListView_InsertColumn(listView_, i, &col);
    }

    statusLbl_ = CreateWindowExW(0, L"STATIC", L"Hazir", WS_CHILD | WS_VISIBLE,
        0, 0, 10, 10, hwnd_, nullptr, nullptr, nullptr);
    SendMessageW(statusLbl_, WM_SETFONT, reinterpret_cast<WPARAM>(ctx_->theme.FontSmall()), TRUE);
}

void MainWindow::LayoutControls() {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;
    auto S = [&](int px) { return win7::ScaleForDpi(px, dpi_); };

    int tbH = S(58);
    int btnW = S(64);
    int btnH = S(48);
    int bx = S(10);
    for (HWND b : toolbarBtns_) {
        MoveWindow(b, bx, S(5), btnW, btnH, TRUE);
        bx += btnW + S(4);
    }

    int rightPad = S(12);
    int themeW = S(60);
    int searchW = std::max(S(110), std::min(S(210), W - bx - themeW - rightPad * 2));
    MoveWindow(themeBtn_, W - rightPad - themeW, S(16), themeW, S(26), TRUE);
    MoveWindow(searchEdit_, W - rightPad - themeW - S(8) - searchW, S(16), searchW, S(26), TRUE);

    int statusH = S(24);
    int bodyTop = tbH;
    int bodyH = std::max(S(120), H - bodyTop - statusH);
    int sideW = S(215);
    int sparkAreaH = S(115);

    MoveWindow(treeView_, 0, bodyTop, sideW, std::max(S(60), bodyH - sparkAreaH), TRUE);
    int sy = bodyTop + bodyH - sparkAreaH + S(8);
    MoveWindow(sidebarSpeedLbl_, S(10), sy, sideW - S(20), S(18), TRUE);
    MoveWindow(sparklineHost_, S(10), sy + S(22), sideW - S(20), S(54), TRUE);
    MoveWindow(globalCapLbl_, S(10), sy + S(82), sideW - S(20), S(18), TRUE);

    MoveWindow(listView_, sideW + S(2), bodyTop, std::max(S(200), W - sideW - S(2)), bodyH, TRUE);
    MoveWindow(statusLbl_, S(10), H - statusH + S(4), W - S(20), statusH - S(4), TRUE);
}

void MainWindow::PopulateSidebar() {
    TreeView_DeleteAllItems(treeView_);
    auto addItem = [&](HTREEITEM parent, const wchar_t* txt, const char* tag) -> HTREEITEM {
        TVINSERTSTRUCTW tvis{};
        tvis.hParent = parent ? parent : TVI_ROOT;
        tvis.hInsertAfter = TVI_LAST;
        tvis.item.mask = TVIF_TEXT | TVIF_PARAM;
        tvis.item.pszText = const_cast<wchar_t*>(txt);
        tvis.item.lParam = reinterpret_cast<LPARAM>(_strdup(tag));
        return TreeView_InsertItem(treeView_, &tvis);
    };

    hTreeAll_ = addItem(nullptr, L"Tum Indirmeler", "ALL");
    hTreeUnfin_ = addItem(nullptr, L"Tamamlanmayanlar", "UNFINISHED");
    hTreeFin_ = addItem(nullptr, L"Tamamlananlar", "FINISHED");
    hTreeCats_ = addItem(nullptr, L"Kategoriler", "ALL");
    addItem(hTreeCats_, L"Sikistirilmis", "CAT_1");
    addItem(hTreeCats_, L"Belgeler", "CAT_2");
    addItem(hTreeCats_, L"Muzik", "CAT_3");
    addItem(hTreeCats_, L"Programlar", "CAT_4");
    addItem(hTreeCats_, L"Video", "CAT_5");
    addItem(hTreeCats_, L"Digerleri", "CAT_6");
    hTreeQueues_ = addItem(nullptr, L"Kuyruklar", "ALL");
    for (const auto& q : ctx_->manager->GetQueuesSnapshot()) {
        std::string tag = "QUEUE_" + q.id;
        addItem(hTreeQueues_, str::ToWide(q.name).c_str(), tag.c_str());
    }
    TreeView_Expand(treeView_, hTreeCats_, TVE_EXPAND);
    TreeView_Expand(treeView_, hTreeQueues_, TVE_EXPAND);
    TreeView_SelectItem(treeView_, hTreeAll_);
}

void MainWindow::UpdateRowTexts(int i, const DownloadItem& d) {
    auto lang = ctx_->manager->GetSettingsSnapshot().language;
    std::wstring c0 = str::ToWide(d.fileName);
    std::wstring c1 = d.totalBytes > 0 ? str::ToWide(classify::FormatBytes(d.totalBytes)) : L"--";
    std::wstring c2 = str::ToWide(classify::FormatBytes(d.downloadedBytes));
    char pbuf[24]{};
    std::snprintf(pbuf, sizeof(pbuf), "%.1f%%", d.ProgressPercent());
    std::wstring c3 = str::ToWide(pbuf);
    std::wstring c4 = str::ToWide(classify::FormatSpeed(d.speedBytesPerSec));
    std::wstring c5 = str::ToWide(classify::FormatDurationSeconds(d.EstimatedRemainingSeconds()));
    std::wstring c6 = str::ToWide(classify::StatusName(d.status, lang) +
        (d.transientStatusDetail.empty() ? "" : (" (" + d.transientStatusDetail + ")")));
    std::wstring c7 = str::ToWide(d.queueId);

    ListView_SetItemText(listView_, i, 0, c0.data());
    ListView_SetItemText(listView_, i, 1, c1.data());
    ListView_SetItemText(listView_, i, 2, c2.data());
    ListView_SetItemText(listView_, i, 3, c3.data());
    ListView_SetItemText(listView_, i, 4, c4.data());
    ListView_SetItemText(listView_, i, 5, c5.data());
    ListView_SetItemText(listView_, i, 6, c6.data());
    ListView_SetItemText(listView_, i, 7, c7.data());
}

void MainWindow::RebuildList() {
    std::string search = str::Trim(str::ToUtf8(GetEditText(searchEdit_)));
    auto all = ctx_->manager->GetItemsSnapshot();
    std::vector<DownloadItem> filtered;
    for (const auto& it : all) {
        if (MatchesFilterItem(it, activeFilterTag_, search)) filtered.push_back(it);
    }

    // Fast in-place update when row IDs unchanged (avoids flickering and preserves selection)
    bool sameOrder = (filtered.size() == visibleItems_.size());
    if (sameOrder) {
        for (size_t i = 0; i < filtered.size(); ++i) {
            if (filtered[i].id != visibleItems_[i].id) { sameOrder = false; break; }
        }
    }

    visibleItems_ = std::move(filtered);
    if (sameOrder) {
        for (int i = 0; i < static_cast<int>(visibleItems_.size()); ++i)
            UpdateRowTexts(i, visibleItems_[i]);
        return;
    }

    SendMessageW(listView_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(listView_);
    for (int i = 0; i < static_cast<int>(visibleItems_.size()); ++i) {
        LVITEMW lvi{};
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        std::wstring fn = str::ToWide(visibleItems_[i].fileName);
        lvi.pszText = fn.data();
        ListView_InsertItem(listView_, &lvi);
        UpdateRowTexts(i, visibleItems_[i]);
    }
    SendMessageW(listView_, WM_SETREDRAW, TRUE, 0);
}

void MainWindow::UpdateStatusBarAndSparkline() {
    auto [active, spd] = ctx_->manager->GetLiveStats();
    auto s = ctx_->manager->GetSettingsSnapshot();

    speedHistory_.erase(speedHistory_.begin());
    speedHistory_.push_back(spd);
    InvalidateRect(sparklineHost_, nullptr, FALSE);

    SetWindowTextW(sidebarSpeedLbl_, str::ToWide("Hiz: " + classify::FormatSpeed(spd)).c_str());
    SetWindowTextW(globalCapLbl_, str::ToWide(s.globalSpeedLimitKBps > 0
        ? ("Sinir: " + std::to_string(s.globalSpeedLimitKBps) + " KB/s")
        : "Sinir: Sinirsiz").c_str());

    std::string bridgeTxt = (ctx_->bridge && ctx_->bridge->IsListening())
        ? ("Kopru: 127.0.0.1:" + std::to_string(ctx_->bridge->GetPort()))
        : "Kopru: Kapali";
    std::string status = "Aktif: " + std::to_string(active) +
        "  |  Toplam Hiz: " + classify::FormatSpeed(spd) +
        "  |  Kayitli: " + std::to_string(ctx_->manager->GetItemsSnapshot().size()) +
        "  |  " + bridgeTxt +
        "  |  OS: " + str::ToUtf8(win7::GetRealOsVersion().description);
    SetWindowTextW(statusLbl_, str::ToWide(status).c_str());
    RefreshDropBasketWindow(ctx_);
}

void MainWindow::RefreshTheme() {
    auto s = ctx_->manager->GetSettingsSnapshot();
    ctx_->theme.Update(s.theme, dpi_);
    win7::TrySetDarkTitleBar(hwnd_, s.theme == AppTheme::Dark);
    ApplyControlDarkTheme(listView_, ctx_->theme.Palette());
    ApplyControlDarkTheme(treeView_, ctx_->theme.Palette());
    RefreshProgressThemes(ctx_);
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void MainWindow::WireManagerCallbacks() {
    HWND hMain = hwnd_;
    auto markDirty = [hMain]() {
        if (IsWindow(hMain)) PostMessageW(hMain, WM_APP_STATE_DIRTY, 0, 0);
    };

    ctx_->manager->onDownloadAdded = [hMain](const DownloadItem& d) {
        if (IsWindow(hMain)) {
            PostMessageW(hMain, WM_APP_STATE_DIRTY, 0, 0);
            auto* idCopy = new std::string(d.id);
            PostMessageW(hMain, WM_APP_OPEN_PROGRESS, 0, reinterpret_cast<LPARAM>(idCopy));
        }
    };
    ctx_->manager->onDownloadUpdated = [markDirty](const DownloadItem&) { markDirty(); };
    ctx_->manager->onDownloadRemoved = [this](const DownloadItem& d) {
        if (IsWindow(hwnd_)) {
            PostMessageW(hwnd_, WM_APP_STATE_DIRTY, 0, 0);
            CloseProgressWindowIfOpen(ctx_, d.id);
        }
    };
    ctx_->manager->onDownloadCompleted = [hMain](const DownloadItem& d) {
        if (IsWindow(hMain)) {
            PostMessageW(hMain, WM_APP_DOWNLOAD_DONE, 0, reinterpret_cast<LPARAM>(new std::string(d.fileName)));
        }
    };
    ctx_->manager->onCompletionActionRequested = [hMain](PostCompletionAction act, const std::string& path) {
        if (IsWindow(hMain)) {
            PostMessageW(hMain, WM_APP_COMPLETION_ACT, static_cast<WPARAM>(act),
                reinterpret_cast<LPARAM>(new std::string(path)));
        }
    };
    ctx_->manager->onExternalDownloadRequested = [hMain](const ExternalDownloadRequest& req) {
        if (IsWindow(hMain)) {
            PostMessageW(hMain, WM_APP_EXTERNAL_DOWNLOAD, 0, reinterpret_cast<LPARAM>(new ExternalDownloadRequest(req)));
        }
    };
    ctx_->manager->onExternalGrabRequested = [hMain](const ExternalGrabRequest& req) {
        if (IsWindow(hMain)) {
            PostMessageW(hMain, WM_APP_EXTERNAL_GRAB, 0, reinterpret_cast<LPARAM>(new ExternalGrabRequest(req)));
        }
    };
}

std::vector<std::string> MainWindow::GetSelectedIds() const {
    std::vector<std::string> ids;
    int idx = -1;
    while ((idx = ListView_GetNextItem(listView_, idx, LVNI_SELECTED)) != -1) {
        if (idx >= 0 && idx < static_cast<int>(visibleItems_.size()))
            ids.push_back(visibleItems_[idx].id);
    }
    return ids;
}

void MainWindow::RestoreFromTray() {
    ShowWindow(hwnd_, SW_RESTORE);
    win7::BringWindowToForegroundSafe(hwnd_, false);
}

void MainWindow::MinimizeToTray() {
    if (!trayAdded_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = 1;
        nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        nid.uCallbackMessage = WM_APP_TRAYICON;
        nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP_ICON));
        wcscpy_s(nid.szTip, L"TurboDM C++ Download Manager");
        trayAdded_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    }
    ShowWindow(hwnd_, SW_HIDE);
}

void MainWindow::RemoveTrayIcon() {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void MainWindow::ShowTrayBalloon(const std::wstring& title, const std::wstring& body) {
    if (!trayAdded_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = 1;
        nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        nid.uCallbackMessage = WM_APP_TRAYICON;
        nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP_ICON));
        wcscpy_s(nid.szTip, L"TurboDM C++ Download Manager");
        trayAdded_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    }
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, body.c_str(), _TRUNCATE);
    nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void MainWindow::HandleExternalDownload(const ExternalDownloadRequest& req) {
    if (req.autoStart) {
        ctx_->manager->AddDownload(req.url, req.fileName, "", 0, "main", true,
            false, req.referer, req.userAgent, req.cookie, req.headers,
            req.sourceTitle, -1, false, req.isVideoPage, "", req.audioOnly);
        return;
    }
    ShowAddDownloadDialog(ctx_, hwnd_, req);
}

void MainWindow::HandleExternalGrab(const ExternalGrabRequest& req) {
    RestoreFromTray();
    ShowSiteGrabberDialog(ctx_, hwnd_, &req);
}

void MainWindow::ShowAddUrl(const std::string& initialUrl) {
    ExternalDownloadRequest req;
    req.url = initialUrl;
    if (req.url.empty()) {
        std::string clip = str::Trim(str::ToUtf8(win7::TryGetClipboardText()));
        if (str::IsHttpUrl(clip)) req.url = clip;
    }
    ShowAddDownloadDialog(ctx_, hwnd_, req);
}

void MainWindow::ShowListContextMenu(POINT screenPt) {
    auto ids = GetSelectedIds();
    if (ids.empty()) return;

    HMENU pop = CreatePopupMenu();
    AppendMenuW(pop, MF_STRING, IDM_DL_PROGRESS, L"Ilerleme Penceresini Goster");
    AppendMenuW(pop, MF_STRING, IDM_DL_RESUME, L"Baslat / Devam Et");
    AppendMenuW(pop, MF_STRING, IDM_DL_PAUSE, L"Durdur");
    AppendMenuW(pop, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(pop, MF_STRING, IDM_DL_OPEN_FILE, L"Dosyayi Ac");
    AppendMenuW(pop, MF_STRING, IDM_DL_OPEN_FOLDER, L"Klasoru Ac");
    AppendMenuW(pop, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(pop, MF_STRING, IDM_DL_REDOWNLOAD, L"Yeniden Indir");
    AppendMenuW(pop, MF_STRING, IDM_DL_PROPS, L"Ozellikler / Adres Yenile...");
    AppendMenuW(pop, MF_STRING, IDM_DL_LOG_DUMP, L"Hata Dokumu Olustur (.txt)");
    AppendMenuW(pop, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(pop, MF_STRING, IDM_DL_DELETE_LIST, L"Listeden Kaldir");
    AppendMenuW(pop, MF_STRING, IDM_DL_DELETE_DISK, L"Diskten ve Listeden Sil");

    TrackPopupMenu(pop, TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    DestroyMenu(pop);
}

void MainWindow::HandleCommand(int cmdId) {
    auto ids = GetSelectedIds();
    switch (cmdId) {
    case IDC_TB_ADD:
    case IDM_TASK_ADD:
    case IDM_TRAY_ADD:
        ShowAddUrl();
        break;
    case IDM_TASK_BATCH:
        ShowBatchDownloadDialog(ctx_, hwnd_);
        break;
    case IDM_TASK_GRABBER:
        ShowSiteGrabberDialog(ctx_, hwnd_);
        break;
    case IDC_TB_STOPALL:
    case IDM_TASK_PAUSE_ALL:
    case IDM_TRAY_PAUSE_ALL:
        ctx_->manager->PauseAll();
        RebuildList();
        break;
    case IDM_TASK_CLEAR_DONE:
        ctx_->manager->ClearCompleted();
        RebuildList();
        break;
    case IDM_TASK_EXIT:
    case IDM_TRAY_EXIT:
        realExit_ = true;
        DestroyWindow(hwnd_);
        break;
    case IDC_TB_START:
    case IDM_DL_RESUME:
        for (const auto& id : ids) ctx_->manager->StartDownload(id);
        break;
    case IDC_TB_PAUSE:
    case IDM_DL_PAUSE:
        for (const auto& id : ids) ctx_->manager->PauseDownload(id);
        break;
    case IDM_DL_REDOWNLOAD:
        for (const auto& id : ids) ctx_->manager->RedownloadItem(id);
        break;
    case IDM_DL_PROGRESS:
        if (!ids.empty()) OpenOrFocusProgressWindow(ctx_, ids[0]);
        break;
    case IDM_DL_OPEN_FILE:
        if (!ids.empty()) {
            DownloadItem d;
            if (ctx_->manager->TryGetItemSnapshot(ids[0], d))
                win7::OpenPathWithShell(str::ToWide(d.DestinationPath()));
        }
        break;
    case IDM_DL_OPEN_FOLDER:
        if (!ids.empty()) {
            DownloadItem d;
            if (ctx_->manager->TryGetItemSnapshot(ids[0], d))
                win7::OpenContainingFolder(str::ToWide(d.DestinationPath()));
        }
        break;
    case IDM_DL_PROPS:
        if (!ids.empty()) ShowPropertiesDialog(ctx_, hwnd_, ids[0]);
        break;
    case IDM_DL_LOG_DUMP:
        if (!ids.empty()) {
            DownloadItem d;
            if (ctx_->manager->TryGetItemSnapshot(ids[0], d)) {
                auto p = diag::WriteFailureDump(d, ctx_->manager->GetSettingsSnapshot(), "ContextMenuSnapshot");
                win7::OpenContainingFolder(str::ToWide(p));
            }
        }
        break;
    case IDC_TB_DELETE:
    case IDM_DL_DELETE_LIST:
        for (const auto& id : ids) {
            CloseProgressWindowIfOpen(ctx_, id);
            ctx_->manager->DeleteDownload(id, false);
        }
        RebuildList();
        break;
    case IDM_DL_DELETE_DISK:
        if (!ids.empty() && MessageBoxW(hwnd_, L"Secili dosyalar diskten kalici olarak silinsin mi?", L"TurboDM", MB_YESNO | MB_ICONWARNING) == IDYES) {
            for (const auto& id : ids) {
                CloseProgressWindowIfOpen(ctx_, id);
                ctx_->manager->DeleteDownload(id, true);
            }
            RebuildList();
        }
        break;
    case IDM_VIEW_BASKET:
    case IDM_TRAY_BASKET: {
        auto s = ctx_->manager->GetSettingsSnapshot();
        s.showDropBasket = !(ctx_->dropBasketHwnd && IsWindow(ctx_->dropBasketHwnd));
        ctx_->manager->UpdateSettings(s);
        ToggleDropBasketWindow(ctx_, s.showDropBasket);
        break;
    }
    case IDC_THEME_BTN:
    case IDM_VIEW_THEME: {
        auto s = ctx_->manager->GetSettingsSnapshot();
        s.theme = (s.theme == AppTheme::Dark) ? AppTheme::Light : AppTheme::Dark;
        ctx_->manager->UpdateSettings(s);
        RefreshTheme();
        break;
    }
    case IDM_VIEW_LANGUAGE: {
        auto s = ctx_->manager->GetSettingsSnapshot();
        s.language = (s.language == AppLanguage::Turkish) ? AppLanguage::English : AppLanguage::Turkish;
        ctx_->manager->UpdateSettings(s);
        RebuildList();
        break;
    }
    case IDC_TB_TOOLS: {
        RECT r{};
        GetWindowRect(toolbarBtns_[6], &r);
        HMENU tm = CreatePopupMenu();
        AppendMenuW(tm, MF_STRING, IDM_TASK_BATCH, L"Toplu Indirme...");
        AppendMenuW(tm, MF_STRING, IDM_TASK_GRABBER, L"Site Yakalayici...");
        AppendMenuW(tm, MF_STRING, IDM_TOOLS_SCHEDULER, L"Zamanlayici ve Kuyruklar...");
        AppendMenuW(tm, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(tm, MF_STRING, IDM_TOOLS_LOGS, L"Tani Loglari Klasorunu Ac");
        AppendMenuW(tm, MF_STRING, IDM_TOOLS_DUMP, L"Anlik Sistem Dokumu Olustur");
        AppendMenuW(tm, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(tm, MF_STRING, IDM_VIEW_BASKET, L"Birakma Kutusunu Goster/Gizle");
        TrackPopupMenu(tm, TPM_LEFTALIGN | TPM_TOPALIGN, r.left, r.bottom, 0, hwnd_, nullptr);
        DestroyMenu(tm);
        break;
    }
    case IDM_TOOLS_SCHEDULER:
        ShowSchedulerQueuesDialog(ctx_, hwnd_);
        PopulateSidebar();
        break;
    case IDC_TB_EXT:
    case IDM_TOOLS_EXTENSION:
        ShowBrowserExtensionDialog(ctx_, hwnd_);
        break;
    case IDM_TOOLS_LOGS: {
        auto d = diag::GetLogsDirectory();
        win7::EnsureDirectoryRecursive(str::ToWide(d));
        win7::OpenPathWithShell(str::ToWide(d));
        break;
    }
    case IDM_TOOLS_DUMP: {
        auto items = ctx_->manager->GetItemsSnapshot();
        DownloadItem snap = items.empty() ? DownloadItem{} : items[0];
        if (snap.id.empty()) { snap.id = "system"; snap.fileName = "snapshot"; }
        auto p = diag::WriteFailureDump(snap, ctx_->manager->GetSettingsSnapshot(), "MainMenuManualSnapshot");
        win7::OpenContainingFolder(str::ToWide(p));
        break;
    }
    case IDC_TB_SETTINGS:
    case IDM_TOOLS_SETTINGS:
        if (ShowSettingsDialog(ctx_, hwnd_)) {
            RefreshTheme();
            RebuildList();
        }
        break;
    case IDM_TRAY_SHOW:
        RestoreFromTray();
        break;
    }
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        CreateMenus();
        CreateControls();
        LayoutControls();
        PopulateSidebar();
        RebuildList();
        WireManagerCallbacks();
        AddClipboardFormatListener(hwnd_);
        SetTimer(hwnd_, 1, 500, nullptr);
        return 0;

    case WM_SIZE:
        LayoutControls();
        return 0;

    case WM_ERASEBKGND: {
        RECT rc{}; GetClientRect(hwnd_, &rc);
        FillRect(reinterpret_cast<HDC>(wp), &rc, ctx_->theme.BrushPrimary());
        return 1;
    }

    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, ctx_->theme.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(ctx_->theme.BrushPrimary());
    }

    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkColor(hdc, ctx_->theme.Palette().bgInput);
        SetTextColor(hdc, ctx_->theme.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(ctx_->theme.BrushInput());
    }

    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        for (const auto& td : kToolbarDefs) {
            if (dis->CtlID == static_cast<UINT>(td.id)) {
                DrawToolbarIconButton(dis, ctx_->theme.Palette(), td.icon, td.label, ctx_->theme.FontSmall());
                return TRUE;
            }
        }
        if (dis->CtlID == IDC_THEME_BTN) {
            DrawModernButton(dis, ctx_->theme.Palette(), false, ctx_->theme.FontSmall());
            return TRUE;
        }
        return FALSE;
    }

    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (nm->idFrom == IDC_TREE && nm->code == TVN_SELCHANGEDW) {
            auto* nmtv = reinterpret_cast<NMTREEVIEWW*>(lp);
            if (nmtv->itemNew.lParam) {
                activeFilterTag_ = reinterpret_cast<const char*>(nmtv->itemNew.lParam);
                RebuildList();
            }
        } else if (nm->idFrom == IDC_TREE && nm->code == TVN_DELETEITEMW) {
            auto* nmtv = reinterpret_cast<NMTREEVIEWW*>(lp);
            if (nmtv->itemOld.lParam) free(reinterpret_cast<void*>(nmtv->itemOld.lParam));
        } else if (nm->idFrom == IDC_LIST && nm->code == NM_DBLCLK) {
            auto ids = GetSelectedIds();
            if (!ids.empty()) OpenOrFocusProgressWindow(ctx_, ids[0]);
        } else if (nm->idFrom == IDC_LIST && nm->code == NM_RCLICK) {
            POINT pt{}; GetCursorPos(&pt);
            ShowListContextMenu(pt);
        } else if (nm->idFrom == IDC_LIST && nm->code == NM_CUSTOMDRAW) {
            auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lp);
            const auto& pal = ctx_->theme.Palette();
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
            if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                int row = static_cast<int>(cd->nmcd.dwItemSpec);
                bool sel = (ListView_GetItemState(listView_, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
                cd->clrTextBk = sel ? pal.selectionBg : ((row % 2 == 1) ? pal.gridRowAlt : pal.bgSurface);
                cd->clrText = pal.textPrimary;

                if (cd->iSubItem == 3 && row >= 0 && row < static_cast<int>(visibleItems_.size())) {
                    // Paint crisp inline progress bar cleanly on subitem 3!
                    RECT cell{};
                    ListView_GetSubItemRect(listView_, row, 3, LVIR_BOUNDS, &cell);
                    HBRUSH bgBr = CreateSolidBrush(cd->clrTextBk);
                    FillRect(cd->nmcd.hdc, &cell, bgBr);
                    DeleteObject(bgBr);

                    RECT barRc = cell;
                    barRc.left += 4; barRc.right -= 4; barRc.top += 3; barRc.bottom -= 3;
                    DrawSegmentedProgressBar(cd->nmcd.hdc, barRc, visibleItems_[row], pal);

                    char buf[24]{};
                    std::snprintf(buf, sizeof(buf), "%.1f%%", visibleItems_[row].ProgressPercent());
                    SetBkMode(cd->nmcd.hdc, TRANSPARENT);
                    SetTextColor(cd->nmcd.hdc, RGB(255, 255, 255));
                    DrawTextW(cd->nmcd.hdc, str::ToWide(buf).c_str(), -1, &cell, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    return CDRF_SKIPDEFAULT;
                }
                return CDRF_NEWFONT;
            }
        }
        return 0;
    }

    case WM_TIMER:
        if (wp == 1) {
            RebuildList();
            UpdateStatusBarAndSparkline();
        }
        return 0;

    case WM_CLIPBOARDUPDATE: {
        auto s = ctx_->manager->GetSettingsSnapshot();
        if (!s.clipboardMonitorEnabled) return 0;
        std::string txt = str::Trim(str::ToUtf8(win7::TryGetClipboardText()));
        if (txt.empty() || txt == lastClipUrl_ || !str::IsHttpUrl(txt)) return 0;
        std::string ext = str::GetExtensionLower(str::ParseHttpUrl(txt).pathOnly);
        bool matched = false;
        for (const auto& e : s.monitoredExtensions) {
            if (str::EqualsIgnoreCase(e, ext)) { matched = true; break; }
        }
        if (matched) {
            lastClipUrl_ = txt;
            ShowAddUrl(txt);
        }
        return 0;
    }

    case WM_DROPFILES: {
        HDROP hd = reinterpret_cast<HDROP>(wp);
        UINT count = DragQueryFileW(hd, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            wchar_t path[MAX_PATH]{};
            DragQueryFileW(hd, i, path, MAX_PATH);
            std::string utf = str::ToUtf8(path);
            if (str::IsHttpUrl(utf)) ShowAddUrl(utf);
        }
        DragFinish(hd);
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wp) == IDC_SEARCH_EDIT && HIWORD(wp) == EN_CHANGE) {
            RebuildList();
        } else {
            HandleCommand(LOWORD(wp));
        }
        return 0;

    case WM_APP_STATE_DIRTY:
        RebuildList();
        UpdateStatusBarAndSparkline();
        return 0;

    case WM_APP_OPEN_PROGRESS: {
        std::unique_ptr<std::string> idPtr(reinterpret_cast<std::string*>(lp));
        auto s = ctx_->manager->GetSettingsSnapshot();
        if (idPtr && s.showProgressDialog) {
            DownloadItem d;
            if (ctx_->manager->TryGetItemSnapshot(*idPtr, d) &&
                (d.status == DownloadStatus::Downloading || d.status == DownloadStatus::Probing || d.status == DownloadStatus::Queued)) {
                OpenOrFocusProgressWindow(ctx_, *idPtr);
            }
        }
        return 0;
    }

    case WM_APP_DOWNLOAD_DONE: {
        std::unique_ptr<std::string> fnPtr(reinterpret_cast<std::string*>(lp));
        RebuildList();
        auto s = ctx_->manager->GetSettingsSnapshot();
        if (s.playSoundOnComplete) win7::PlayCompletionSoundSafe();
        if (fnPtr) ShowTrayBalloon(L"Indirme Tamamlandi", str::ToWide(*fnPtr) + L" basariyla indirildi.");
        return 0;
    }

    case WM_APP_COMPLETION_ACT: {
        std::unique_ptr<std::string> pathPtr(reinterpret_cast<std::string*>(lp));
        if (pathPtr) win7::ExecutePostCompletionAction(static_cast<int>(wp), str::ToWide(*pathPtr));
        return 0;
    }

    case WM_APP_EXTERNAL_DOWNLOAD: {
        std::unique_ptr<ExternalDownloadRequest> req(reinterpret_cast<ExternalDownloadRequest*>(lp));
        if (req) HandleExternalDownload(*req);
        return 0;
    }

    case WM_APP_EXTERNAL_GRAB: {
        std::unique_ptr<ExternalGrabRequest> req(reinterpret_cast<ExternalGrabRequest*>(lp));
        if (req) HandleExternalGrab(*req);
        return 0;
    }

    case WM_APP_SHOW_MAIN:
        RestoreFromTray();
        return 0;

    case WM_APP_TRAYICON: {
        if (lp == WM_LBUTTONDBLCLK) {
            RestoreFromTray();
        } else if (lp == WM_RBUTTONUP) {
            POINT pt{}; GetCursorPos(&pt);
            HMENU tm = CreatePopupMenu();
            AppendMenuW(tm, MF_STRING, IDM_TRAY_SHOW, L"TurboDM'yi Goster");
            AppendMenuW(tm, MF_STRING, IDM_TRAY_ADD, L"Yeni Indirme Ekle");
            AppendMenuW(tm, MF_STRING, IDM_TRAY_PAUSE_ALL, L"Tumunu Durdur");
            AppendMenuW(tm, MF_STRING, IDM_TRAY_BASKET, L"Birakma Kutusunu Goster/Gizle");
            AppendMenuW(tm, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(tm, MF_STRING, IDM_TRAY_EXIT, L"Cikis");
            SetForegroundWindow(hwnd_);
            TrackPopupMenu(tm, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
            DestroyMenu(tm);
        }
        return 0;
    }

    case WM_CLOSE: {
        auto s = ctx_->manager->GetSettingsSnapshot();
        if (!realExit_ && s.minimizeToTrayOnClose) {
            MinimizeToTray();
            return 0;
        }
        DestroyWindow(hwnd_);
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd_, 1);
        RemoveClipboardFormatListener(hwnd_);
        RemoveTrayIcon();
        if (ctx_->dropBasketHwnd && IsWindow(ctx_->dropBasketHwnd))
            DestroyWindow(ctx_->dropBasketHwnd);
        if (hMenuBar_) { DestroyMenu(hMenuBar_); hMenuBar_ = nullptr; }
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace turbodm::gui
