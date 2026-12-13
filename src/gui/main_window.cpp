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
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cstdio>
#include <map>

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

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
    const wchar_t* labelTr;
    const wchar_t* labelEn;
};

constexpr ToolbarDef kToolbarDefs[8] = {
    { IDC_TB_ADD,      ToolbarIcon::Add,       L"Yeni",         L"New" },
    { IDC_TB_START,    ToolbarIcon::Start,     L"Başlat",       L"Start" },
    { IDC_TB_PAUSE,    ToolbarIcon::Pause,     L"Duraklat",     L"Pause" },
    { IDC_TB_STOPALL,  ToolbarIcon::StopAll,   L"Tümü Durdur",  L"Stop All" },
    { IDC_TB_DELETE,   ToolbarIcon::Delete,    L"Sil",          L"Delete" },
    { IDC_TB_EXT,      ToolbarIcon::Extension, L"Tarayıcı",     L"Browser" },
    { IDC_TB_TOOLS,    ToolbarIcon::Tools,     L"Araçlar",      L"Tools" },
    { IDC_TB_SETTINGS, ToolbarIcon::Settings,  L"Ayarlar",      L"Settings" }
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

std::string TryExtractUrlFromInternetShortcut(const std::wstring& filePath) {
    if (!str::EndsWithIgnoreCase(str::ToUtf8(filePath), ".url")) return "";
    wchar_t buf[2048]{};
    DWORD n = GetPrivateProfileStringW(L"InternetShortcut", L"URL", L"", buf, 2048, filePath.c_str());
    if (n == 0) return "";
    std::string u = str::Trim(str::ToUtf8(std::wstring(buf, n)));
    return str::IsHttpUrl(u) ? u : "";
}

LRESULT CALLBACK SparklineProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<std::pair<UiContext*, std::vector<double>*>*>(dwRefData);
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PAINT && self) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        DrawBandwidthSparkline(hdc, rc, self->second->data(), self->second->size(), self->first->theme.Palette());
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, SparklineProc, uIdSubclass);
        delete self;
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
    int w = win7::ScaleForDpi(1140, dpi_);
    int h = win7::ScaleForDpi(700, dpi_);

    hwnd_ = CreateWindowExW(
        WS_EX_APPWINDOW | WS_EX_ACCEPTFILES,
        L"TurboDMCppMainClass",
        L"TurboDM C++ \x2022 Gelişmiş İndirme Yöneticisi",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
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
    bool tr = (ctx_->manager->GetSettingsSnapshot().language == AppLanguage::Turkish);
    HMENU bar = CreateMenu();

    HMENU tasks = CreatePopupMenu();
    AppendMenuW(tasks, MF_STRING, IDM_TASK_ADD, tr ? L"Yeni İndirme Ekle...\tCtrl+N" : L"New Download...\tCtrl+N");
    AppendMenuW(tasks, MF_STRING, IDM_TASK_BATCH, tr ? L"Toplu İndirme..." : L"Batch Download...");
    AppendMenuW(tasks, MF_STRING, IDM_TASK_GRABBER, tr ? L"Site Yakalayıcı..." : L"Site Grabber...");
    AppendMenuW(tasks, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tasks, MF_STRING, IDM_TASK_PAUSE_ALL, tr ? L"Tüm İndirmeleri Durdur" : L"Pause All Downloads");
    AppendMenuW(tasks, MF_STRING, IDM_TASK_CLEAR_DONE, tr ? L"Tamamlananları Listeden Temizle" : L"Clear Completed");
    AppendMenuW(tasks, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tasks, MF_STRING, IDM_TASK_EXIT, tr ? L"Çıkış" : L"Exit");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(tasks), tr ? L"Görevler" : L"Tasks");

    HMENU dls = CreatePopupMenu();
    AppendMenuW(dls, MF_STRING, IDM_DL_PROGRESS, tr ? L"İlerleme Penceresini Aç" : L"Open Progress Window");
    AppendMenuW(dls, MF_STRING, IDM_DL_RESUME, tr ? L"Devam Et / Başlat" : L"Start / Resume");
    AppendMenuW(dls, MF_STRING, IDM_DL_PAUSE, tr ? L"Durdur" : L"Pause");
    AppendMenuW(dls, MF_STRING, IDM_DL_REDOWNLOAD, tr ? L"Yeniden İndir" : L"Redownload");
    AppendMenuW(dls, MF_STRING, IDM_DL_PROPS, tr ? L"Özellikler / Adres Yenile..." : L"Properties / Refresh URL...");
    AppendMenuW(dls, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(dls, MF_STRING, IDM_DL_DELETE_LIST, tr ? L"Listeden Kaldır\tDel" : L"Remove from List\tDel");
    AppendMenuW(dls, MF_STRING, IDM_DL_DELETE_DISK, tr ? L"Diskten ve Listeden Sil" : L"Delete from Disk & List");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(dls), tr ? L"İndirmeler" : L"Downloads");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, IDM_VIEW_BASKET, tr ? L"Kayan Bırakma Kutusunu Göster/Gizle" : L"Toggle Floating Drop Basket");
    AppendMenuW(view, MF_STRING, IDM_VIEW_THEME, tr ? L"Tema Değiştir (Koyu / Açık)" : L"Switch Theme (Dark / Light)");
    AppendMenuW(view, MF_STRING, IDM_VIEW_LANGUAGE, tr ? L"Dil Değiştir (TR / EN)" : L"Switch Language (TR / EN)");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view), tr ? L"Görünüm" : L"View");

    HMENU tools = CreatePopupMenu();
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_SCHEDULER, tr ? L"Zamanlayıcı ve Kuyruklar..." : L"Scheduler & Queues...");
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_EXTENSION, tr ? L"Tarayıcı Eklentisi Kurulumu..." : L"Browser Extension Setup...");
    AppendMenuW(tools, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_LOGS, tr ? L"Tanı Logları Klasörünü Aç" : L"Open Diagnostic Logs Folder");
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_DUMP, tr ? L"Anlık Sistem Dökümü Oluştur" : L"Generate System Snapshot");
    AppendMenuW(tools, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_SETTINGS, tr ? L"Seçenekler / Ayarlar..." : L"Options / Settings...");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(tools), tr ? L"Araçlar" : L"Tools");

    SetMenu(hwnd_, bar);
    if (hMenuBar_) DestroyMenu(hMenuBar_);
    hMenuBar_ = bar;
}

void MainWindow::ApplyFonts() {
    const auto& th = ctx_->theme;
    SendMessageW(searchEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(th.FontNormal()), TRUE);
    SendMessageW(themeBtn_, WM_SETFONT, reinterpret_cast<WPARAM>(th.FontSmall()), TRUE);
    SendMessageW(treeView_, WM_SETFONT, reinterpret_cast<WPARAM>(th.FontNormal()), TRUE);
    SendMessageW(sidebarSpeedLbl_, WM_SETFONT, reinterpret_cast<WPARAM>(th.FontBold()), TRUE);
    SendMessageW(globalCapLbl_, WM_SETFONT, reinterpret_cast<WPARAM>(th.FontSmall()), TRUE);
    SendMessageW(listView_, WM_SETFONT, reinterpret_cast<WPARAM>(th.FontNormal()), TRUE);
    SendMessageW(statusLbl_, WM_SETFONT, reinterpret_cast<WPARAM>(th.FontSmall()), TRUE);
}

void MainWindow::CreateControls() {
    auto s = ctx_->manager->GetSettingsSnapshot();
    bool tr = (s.language == AppLanguage::Turkish);
    ctx_->theme.Update(s.theme, dpi_);
    const auto& pal = ctx_->theme.Palette();
    win7::TrySetDarkTitleBar(hwnd_, s.theme == AppTheme::Dark);
    win7::TrySetWindowCaptionColor(hwnd_, pal.toolbarBg, pal.textPrimary, pal.border);

    toolbarBtns_.clear();
    for (const auto& td : kToolbarDefs) {
        HWND b = CreateWindowExW(0, L"BUTTON", tr ? td.labelTr : td.labelEn,
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(td.id)), nullptr, nullptr);
        AttachHoverSubclass(b);
        toolbarBtns_.push_back(b);
    }

    searchEdit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SEARCH_EDIT)), nullptr, nullptr);
    SendMessageW(searchEdit_, EM_SETCUEBANNER, TRUE,
        reinterpret_cast<LPARAM>(tr ? L"Ara (dosya / URL)..." : L"Search (file / URL)..."));

    themeBtn_ = CreateWindowExW(0, L"BUTTON", tr ? (pal.isDark ? L"Koyu" : L"Açık") : (pal.isDark ? L"Dark" : L"Light"),
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_THEME_BTN)), nullptr, nullptr);
    AttachHoverSubclass(themeBtn_);

    treeView_ = CreateWindowExW(0, WC_TREEVIEWW, L"",
        WS_CHILD | WS_VISIBLE | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TREE)), nullptr, nullptr);
    TreeView_SetItemHeight(treeView_, win7::ScaleForDpi(26, dpi_));
    ApplyControlDarkTheme(treeView_, pal);

    sidebarSpeedLbl_ = CreateWindowExW(0, L"STATIC", tr ? L"Anlık Hız: 0 B/s" : L"Live Speed: 0 B/s",
        WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS,
        0, 0, 10, 10, hwnd_, nullptr, nullptr, nullptr);

    sparklineHost_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SPARK)), nullptr, nullptr);
    auto* sparkRef = new std::pair<UiContext*, std::vector<double>*>(ctx_, &speedHistory_);
    SetWindowSubclass(sparklineHost_, SparklineProc, 1, reinterpret_cast<DWORD_PTR>(sparkRef));

    globalCapLbl_ = CreateWindowExW(0, L"STATIC", tr ? L"Sınır: Sınırsız" : L"Limit: Unlimited",
        WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS,
        0, 0, 10, 10, hwnd_, nullptr, nullptr, nullptr);

    listView_ = CreateWindowExW(0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIST)), nullptr, nullptr);
    ListView_SetExtendedListViewStyle(listView_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    listRowImgList_ = ImageList_Create(1, win7::ScaleForDpi(32, dpi_), ILC_COLOR32, 1, 1);
    ListView_SetImageList(listView_, listRowImgList_, LVSIL_SMALL);
    ApplyControlDarkTheme(listView_, pal);

    struct Col { const wchar_t* nameTr; const wchar_t* nameEn; int w; };
    Col cols[8] = {
        { L"Dosya Adı",  L"File Name",  255 },
        { L"Boyut",      L"Size",        88 },
        { L"İndirilen",  L"Downloaded",  92 },
        { L"İlerleme",   L"Progress",   140 },
        { L"Hız",        L"Speed",       94 },
        { L"Kalan",      L"Remaining",   88 },
        { L"Durum",      L"Status",     128 },
        { L"Kuyruk",     L"Queue",       92 }
    };
    for (int i = 0; i < 8; ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.cx = win7::ScaleForDpi(cols[i].w, dpi_);
        col.pszText = const_cast<wchar_t*>(tr ? cols[i].nameTr : cols[i].nameEn);
        ListView_InsertColumn(listView_, i, &col);
    }

    statusLbl_ = CreateWindowExW(0, L"STATIC", tr ? L"Hazır" : L"Ready",
        WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS,
        0, 0, 10, 10, hwnd_, nullptr, nullptr, nullptr);

    ApplyFonts();
}

void MainWindow::LayoutControls() {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;
    auto S = [&](int px) { return win7::ScaleForDpi(px, dpi_); };

    int tbH = S(62);
    int btnW = S(68);
    int btnH = S(50);
    int bx = S(10);
    for (HWND b : toolbarBtns_) {
        MoveWindow(b, bx, S(6), btnW, btnH, TRUE);
        bx += btnW + S(4);
    }

    int rightPad = S(12);
    int themeW = S(76);
    int searchPillW = std::max(S(130), std::min(S(240), W - bx - themeW - rightPad * 2));
    int themeX = W - rightPad - themeW;
    int pillX = themeX - S(10) - searchPillW;
    int pillY = S(16);
    int pillH = S(30);

    searchPillRc_ = RECT{ pillX, pillY, pillX + searchPillW, pillY + pillH };
    MoveWindow(themeBtn_, themeX, pillY, themeW, pillH, TRUE);
    MoveWindow(searchEdit_, pillX + S(26), pillY + S(6), std::max(S(60), searchPillW - S(36)), S(18), TRUE);

    int statusH = S(28);
    int bodyTop = tbH + 1;
    int bodyH = std::max(S(120), H - bodyTop - statusH - 1);
    int sideW = S(224);
    int sparkAreaH = S(126);

    MoveWindow(treeView_, S(6), bodyTop + S(6), sideW - S(12), std::max(S(60), bodyH - sparkAreaH - S(10)), TRUE);
    int sy = bodyTop + bodyH - sparkAreaH + S(6);
    MoveWindow(sidebarSpeedLbl_, S(14), sy, sideW - S(28), S(18), TRUE);
    MoveWindow(sparklineHost_, S(12), sy + S(22), sideW - S(24), S(62), TRUE);
    MoveWindow(globalCapLbl_, S(14), sy + S(90), sideW - S(28), S(18), TRUE);

    MoveWindow(listView_, sideW + 1, bodyTop, std::max(S(200), W - sideW - 1), bodyH, TRUE);
    MoveWindow(statusLbl_, S(26), H - statusH + S(6), std::max(S(100), W - S(38)), statusH - S(10), TRUE);
}

void MainWindow::PaintChrome(HDC hdc) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;
    if (W <= 0 || H <= 0) return;

    auto S = [&](int px) { return win7::ScaleForDpi(px, dpi_); };
    const auto& pal = ctx_->theme.Palette();

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    int tbH = S(62);
    int statusH = S(28);
    int sideW = S(224);

    // Base fill
    FillRect(mem, &rc, ctx_->theme.BrushPrimary());

    // Toolbar band
    RECT tbRc{ 0, 0, W, tbH };
    HBRUSH tbBr = CreateSolidBrush(pal.toolbarBg);
    FillRect(mem, &tbRc, tbBr);
    DeleteObject(tbBr);

    // Sidebar band
    RECT sideRc{ 0, tbH + 1, sideW, H - statusH - 1 };
    FillRect(mem, &sideRc, ctx_->theme.BrushSecondary());

    // Status bar band
    RECT stRc{ 0, H - statusH, W, H };
    FillRect(mem, &stRc, ctx_->theme.BrushSecondary());

    // Dividers
    HPEN divPen = CreatePen(PS_SOLID, 1, pal.divider);
    HGDIOBJ oldPen = SelectObject(mem, divPen);
    MoveToEx(mem, 0, tbH, nullptr); LineTo(mem, W, tbH);
    MoveToEx(mem, sideW, tbH + 1, nullptr); LineTo(mem, sideW, H - statusH);
    MoveToEx(mem, 0, H - statusH - 1, nullptr); LineTo(mem, W, H - statusH - 1);
    SelectObject(mem, oldPen);
    DeleteObject(divPen);

    // Search pill + magnifying glass
    if (searchPillRc_.right > searchPillRc_.left) {
        DrawRoundedCard(mem, searchPillRc_, pal.bgInput, pal.border, 14.0f, 1.0f);
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::Pen iconPen(Gdiplus::Color(210, GetRValue(pal.textSecondary), GetGValue(pal.textSecondary), GetBValue(pal.textSecondary)), 1.6f);
        float gx = static_cast<float>(searchPillRc_.left) + S(12);
        float gy = static_cast<float>(searchPillRc_.top + searchPillRc_.bottom) * 0.5f - 1.0f;
        g.DrawEllipse(&iconPen, gx - 4.0f, gy - 4.0f, 8.0f, 8.0f);
        g.DrawLine(&iconPen, gx + 2.8f, gy + 2.8f, gx + 6.0f, gy + 6.0f);
    }

    // Live bridge indicator dot in status bar
    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        COLORREF dotCol = bridgeOnline_ ? pal.success : pal.warning;
        float dx = static_cast<float>(S(11));
        float dy = static_cast<float>(H - statusH + statusH / 2);
        Gdiplus::SolidBrush halo(Gdiplus::Color(70, GetRValue(dotCol), GetGValue(dotCol), GetBValue(dotCol)));
        g.FillEllipse(&halo, dx - 5.5f, dy - 5.5f, 11.0f, 11.0f);
        Gdiplus::SolidBrush dot(Gdiplus::Color(255, GetRValue(dotCol), GetGValue(dotCol), GetBValue(dotCol)));
        g.FillEllipse(&dot, dx - 3.2f, dy - 3.2f, 6.4f, 6.4f);
    }

    BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void MainWindow::PopulateSidebar() {
    bool tr = (ctx_->manager->GetSettingsSnapshot().language == AppLanguage::Turkish);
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

    hTreeAll_ = addItem(nullptr, tr ? L"Tüm İndirmeler" : L"All Downloads", "ALL");
    hTreeUnfin_ = addItem(nullptr, tr ? L"Tamamlanmayanlar" : L"Unfinished", "UNFINISHED");
    hTreeFin_ = addItem(nullptr, tr ? L"Tamamlananlar" : L"Completed", "FINISHED");
    hTreeCats_ = addItem(nullptr, tr ? L"Kategoriler" : L"Categories", "ALL");
    addItem(hTreeCats_, tr ? L"Sıkıştırılmış" : L"Compressed", "CAT_1");
    addItem(hTreeCats_, tr ? L"Belgeler" : L"Documents", "CAT_2");
    addItem(hTreeCats_, tr ? L"Müzik" : L"Music", "CAT_3");
    addItem(hTreeCats_, tr ? L"Programlar" : L"Programs", "CAT_4");
    addItem(hTreeCats_, L"Video", "CAT_5");
    addItem(hTreeCats_, tr ? L"Diğerleri" : L"Other", "CAT_6");
    hTreeQueues_ = addItem(nullptr, tr ? L"Kuyruklar" : L"Queues", "ALL");
    for (const auto& q : ctx_->manager->GetQueuesSnapshot()) {
        std::string tag = "QUEUE_" + q.id;
        addItem(hTreeQueues_, str::ToWide(q.name).c_str(), tag.c_str());
    }
    TreeView_Expand(treeView_, hTreeCats_, TVE_EXPAND);
    TreeView_Expand(treeView_, hTreeQueues_, TVE_EXPAND);
    TreeView_SelectItem(treeView_, hTreeAll_);
    lastCountTotal_ = -1;
    lastCountUnfin_ = -1;
    lastCountDone_ = -1;
    UpdateSidebarCounts();
}

void MainWindow::UpdateSidebarCounts() {
    auto items = ctx_->manager->GetItemsSnapshot();
    AppLanguage lang = ctx_->manager->GetSettingsSnapshot().language;
    bool tr = (lang == AppLanguage::Turkish);
    int total = static_cast<int>(items.size());
    int done = 0;
    for (const auto& d : items) {
        if (d.status == DownloadStatus::Completed) ++done;
    }
    int unfin = total - done;

    if (total == lastCountTotal_ && unfin == lastCountUnfin_ &&
        done == lastCountDone_ && lang == lastCountLang_) {
        return;
    }
    lastCountTotal_ = total;
    lastCountUnfin_ = unfin;
    lastCountDone_ = done;
    lastCountLang_ = lang;

    auto setText = [&](HTREEITEM hItem, const std::wstring& txt) {
        if (!hItem) return;
        TVITEMW tvi{};
        tvi.mask = TVIF_TEXT;
        tvi.hItem = hItem;
        tvi.pszText = const_cast<wchar_t*>(txt.c_str());
        TreeView_SetItem(treeView_, &tvi);
    };

    setText(hTreeAll_, (tr ? L"Tüm İndirmeler (" : L"All Downloads (") + std::to_wstring(total) + L")");
    setText(hTreeUnfin_, (tr ? L"Tamamlanmayanlar (" : L"Unfinished (") + std::to_wstring(unfin) + L")");
    setText(hTreeFin_, (tr ? L"Tamamlananlar (" : L"Completed (") + std::to_wstring(done) + L")");
}

namespace {

int ComputeItemProgressKey(const DownloadItem& d) {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(static_cast<uint64_t>(d.totalBytes));
    mix(static_cast<uint64_t>(d.downloadedBytes));
    mix(static_cast<uint64_t>(d.status));
    mix(d.isHlsStream ? 1ULL : 0ULL);
    mix(static_cast<uint64_t>(d.segments.size()));
    for (const auto& seg : d.segments) {
        mix(static_cast<uint64_t>(seg.startByte));
        mix(static_cast<uint64_t>(seg.downloadedBytes));
        mix(static_cast<uint64_t>(seg.status));
    }
    return static_cast<int>(h ^ (h >> 32));
}

std::array<std::wstring, 8> FormatItemColumns(const DownloadItem& d, AppLanguage lang, const std::map<std::string, std::string>& qNames) {
    std::array<std::wstring, 8> cols;
    cols[0] = str::ToWide(d.fileName);
    cols[1] = d.totalBytes > 0 ? str::ToWide(classify::FormatBytes(d.totalBytes)) : L"--";
    cols[2] = str::ToWide(classify::FormatBytes(d.downloadedBytes));
    char pbuf[24]{};
    std::snprintf(pbuf, sizeof(pbuf), "%.1f%%", d.ProgressPercent());
    cols[3] = str::ToWide(pbuf);
    cols[4] = str::ToWide(classify::FormatSpeed(d.speedBytesPerSec));
    cols[5] = str::ToWide(classify::FormatDurationSeconds(d.EstimatedRemainingSeconds()));
    cols[6] = str::ToWide(classify::StatusName(d.status, lang) +
        (d.transientStatusDetail.empty() ? "" : (" (" + d.transientStatusDetail + ")")));
    auto qIt = qNames.find(d.queueId);
    cols[7] = str::ToWide(qIt != qNames.end() ? qIt->second : d.queueId);
    return cols;
}

} // namespace

void MainWindow::UpdateRowTexts(int i, const DownloadItem& d) {
    auto lang = ctx_->manager->GetSettingsSnapshot().language;
    std::map<std::string, std::string> qNames;
    for (const auto& q : ctx_->manager->GetQueuesSnapshot()) qNames[q.id] = q.name;
    auto cols = FormatItemColumns(d, lang, qNames);
    for (int c = 0; c < 8; ++c) {
        ListView_SetItemText(listView_, i, c, cols[c].data());
    }
}

void MainWindow::RebuildList(bool forceImmediate) {
    std::string search = str::Trim(str::ToUtf8(GetEditText(searchEdit_)));
    auto all = ctx_->manager->GetItemsSnapshot();
    std::vector<DownloadItem> filtered;
    filtered.reserve(all.size());
    for (const auto& it : all) {
        if (MatchesFilterItem(it, activeFilterTag_, search)) filtered.push_back(it);
    }

    UpdateSidebarCounts();

    auto lang = ctx_->manager->GetSettingsSnapshot().language;
    std::map<std::string, std::string> qNames;
    for (const auto& q : ctx_->manager->GetQueuesSnapshot()) qNames[q.id] = q.name;

    bool sameOrder = (filtered.size() == visibleItems_.size()) &&
        (cachedRowTexts_.size() == filtered.size()) &&
        (cachedRowStatus_.size() == filtered.size()) &&
        (cachedRowProgKey_.size() == filtered.size());
    if (sameOrder) {
        for (size_t i = 0; i < filtered.size(); ++i) {
            if (filtered[i].id != visibleItems_[i].id) { sameOrder = false; break; }
        }
    }

    visibleItems_ = std::move(filtered);
    if (sameOrder) {
        for (int i = 0; i < static_cast<int>(visibleItems_.size()); ++i) {
            const auto& d = visibleItems_[i];
            auto cols = FormatItemColumns(d, lang, qNames);
            int progKey = ComputeItemProgressKey(d);

            for (int c : { 1, 2, 4, 5, 7 }) {
                if (cols[c] != cachedRowTexts_[i][c]) {
                    cachedRowTexts_[i][c] = cols[c];
                    ListView_SetItemText(listView_, i, c, cachedRowTexts_[i][c].data());
                }
            }

            if (cols[0] != cachedRowTexts_[i][0] || forceImmediate) {
                if (cols[0] != cachedRowTexts_[i][0]) {
                    cachedRowTexts_[i][0] = cols[0];
                    ListView_SetItemText(listView_, i, 0, cachedRowTexts_[i][0].data());
                }
                RECT rc0{};
                if (ListView_GetSubItemRect(listView_, i, 0, LVIR_BOUNDS, &rc0)) {
                    rc0.right = rc0.left + ListView_GetColumnWidth(listView_, 0);
                    InvalidateRect(listView_, &rc0, FALSE);
                }
            }

            if (progKey != cachedRowProgKey_[i] || forceImmediate) {
                cachedRowProgKey_[i] = progKey;
                cachedRowTexts_[i][3] = cols[3];
                RECT rc3{};
                if (ListView_GetSubItemRect(listView_, i, 3, LVIR_BOUNDS, &rc3)) {
                    InvalidateRect(listView_, &rc3, FALSE);
                }
            }

            if (cols[6] != cachedRowTexts_[i][6] || d.status != cachedRowStatus_[i] || forceImmediate) {
                cachedRowTexts_[i][6] = cols[6];
                cachedRowStatus_[i] = d.status;
                RECT rc6{};
                if (ListView_GetSubItemRect(listView_, i, 6, LVIR_BOUNDS, &rc6)) {
                    InvalidateRect(listView_, &rc6, FALSE);
                }
            }
        }
        return;
    }

    cachedRowTexts_.resize(visibleItems_.size());
    cachedRowStatus_.resize(visibleItems_.size());
    cachedRowProgKey_.resize(visibleItems_.size());

    SendMessageW(listView_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(listView_);
    for (int i = 0; i < static_cast<int>(visibleItems_.size()); ++i) {
        const auto& d = visibleItems_[i];
        auto cols = FormatItemColumns(d, lang, qNames);
        cachedRowTexts_[i] = cols;
        cachedRowStatus_[i] = d.status;
        cachedRowProgKey_[i] = ComputeItemProgressKey(d);

        LVITEMW lvi{};
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        lvi.pszText = cols[0].data();
        ListView_InsertItem(listView_, &lvi);
        for (int c = 1; c < 8; ++c) {
            if (c == 3 || c == 6) continue;
            ListView_SetItemText(listView_, i, c, cols[c].data());
        }
    }
    SendMessageW(listView_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(listView_, nullptr, FALSE);
}

void MainWindow::UpdateStatusBarAndSparkline(bool pushSparklineSample) {
    auto [active, spd] = ctx_->manager->GetLiveStats();
    auto s = ctx_->manager->GetSettingsSnapshot();
    bool tr = (s.language == AppLanguage::Turkish);

    if (pushSparklineSample) {
        speedHistory_.erase(speedHistory_.begin());
        speedHistory_.push_back(spd);
        InvalidateRect(sparklineHost_, nullptr, FALSE);
    }

    std::wstring speedTxt = str::ToWide((tr ? "Anlık Hız: " : "Live Speed: ") + classify::FormatSpeed(spd));
    if (speedTxt != lastSpeedLblText_) {
        lastSpeedLblText_ = std::move(speedTxt);
        SetWindowTextW(sidebarSpeedLbl_, lastSpeedLblText_.c_str());
    }

    std::wstring capTxt = (s.globalSpeedLimitKBps > 0)
        ? str::ToWide((tr ? "Sınır: " : "Limit: ") + std::to_string(s.globalSpeedLimitKBps) + " KB/s")
        : (tr ? L"Sınır: Sınırsız" : L"Limit: Unlimited");
    if (capTxt != lastCapLblText_) {
        lastCapLblText_ = std::move(capTxt);
        SetWindowTextW(globalCapLbl_, lastCapLblText_.c_str());
    }

    bool listening = (ctx_->bridge && ctx_->bridge->IsListening());
    if (listening != bridgeOnline_) {
        bridgeOnline_ = listening;
        RECT dotInvalid{ 0, 0, win7::ScaleForDpi(30, dpi_), 0 };
        RECT cli{}; GetClientRect(hwnd_, &cli);
        dotInvalid.top = cli.bottom - win7::ScaleForDpi(30, dpi_);
        dotInvalid.bottom = cli.bottom;
        InvalidateRect(hwnd_, &dotInvalid, FALSE);
    }

    std::string bridgeTxt = listening
        ? ((tr ? "Köprü: 127.0.0.1:" : "Bridge: 127.0.0.1:") + std::to_string(ctx_->bridge->GetPort()))
        : (tr ? "Köprü: Kapalı" : "Bridge: Offline");
    std::string status = (tr ? "Aktif: " : "Active: ") + std::to_string(active) +
        (tr ? "  •  Toplam Hız: " : "  •  Total Speed: ") + classify::FormatSpeed(spd) +
        (tr ? "  •  Kayıtlı: " : "  •  Items: ") + std::to_string(ctx_->manager->GetItemsSnapshot().size()) +
        "  •  " + bridgeTxt +
        "  •  " + str::ToUtf8(win7::GetRealOsVersion().description);
    std::wstring statusTxt = str::ToWide(status);
    if (statusTxt != lastStatusLblText_) {
        lastStatusLblText_ = std::move(statusTxt);
        SetWindowTextW(statusLbl_, lastStatusLblText_.c_str());
    }
    RefreshDropBasketWindow(ctx_);
}

void MainWindow::RefreshTheme() {
    auto s = ctx_->manager->GetSettingsSnapshot();
    bool tr = (s.language == AppLanguage::Turkish);
    ctx_->theme.Update(s.theme, dpi_);
    const auto& pal = ctx_->theme.Palette();

    win7::TrySetDarkTitleBar(hwnd_, s.theme == AppTheme::Dark);
    win7::TrySetWindowCaptionColor(hwnd_, pal.toolbarBg, pal.textPrimary, pal.border);
    ApplyFonts();
    SetWindowTextW(themeBtn_, tr ? (pal.isDark ? L"Koyu" : L"Açık") : (pal.isDark ? L"Dark" : L"Light"));
    ApplyControlDarkTheme(listView_, pal);
    ApplyControlDarkTheme(treeView_, pal);
    RefreshProgressThemes(ctx_);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void MainWindow::RefreshLanguage() {
    auto s = ctx_->manager->GetSettingsSnapshot();
    bool tr = (s.language == AppLanguage::Turkish);
    const auto& pal = ctx_->theme.Palette();

    SetWindowTextW(hwnd_, tr
        ? L"TurboDM C++ \x2022 Gelişmiş İndirme Yöneticisi"
        : L"TurboDM C++ \x2022 Advanced Download Manager");

    CreateMenus();

    for (size_t i = 0; i < toolbarBtns_.size() && i < 8; ++i) {
        SetWindowTextW(toolbarBtns_[i], tr ? kToolbarDefs[i].labelTr : kToolbarDefs[i].labelEn);
        InvalidateRect(toolbarBtns_[i], nullptr, FALSE);
    }
    SetWindowTextW(themeBtn_, tr ? (pal.isDark ? L"Koyu" : L"Açık") : (pal.isDark ? L"Dark" : L"Light"));
    SendMessageW(searchEdit_, EM_SETCUEBANNER, TRUE,
        reinterpret_cast<LPARAM>(tr ? L"Ara (dosya / URL)..." : L"Search (file / URL)..."));

    const wchar_t* colTr[8] = { L"Dosya Adı", L"Boyut", L"İndirilen", L"İlerleme", L"Hız", L"Kalan", L"Durum", L"Kuyruk" };
    const wchar_t* colEn[8] = { L"File Name", L"Size", L"Downloaded", L"Progress", L"Speed", L"Remaining", L"Status", L"Queue" };
    for (int i = 0; i < 8; ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT;
        col.pszText = const_cast<wchar_t*>(tr ? colTr[i] : colEn[i]);
        ListView_SetColumn(listView_, i, &col);
    }

    PopulateSidebar();
    RebuildList(true);
    UpdateStatusBarAndSparkline(false);
}

void MainWindow::WireManagerCallbacks() {
    HWND hMain = hwnd_;
    auto markDirty = [this, hMain]() {
        if (!stateDirtyPending_.exchange(true) && IsWindow(hMain)) {
            PostMessageW(hMain, WM_APP_STATE_DIRTY, 0, 0);
        }
    };

    ctx_->manager->onDownloadAdded = [hMain, markDirty](const DownloadItem& d) {
        markDirty();
        if (IsWindow(hMain)) {
            auto* idCopy = new std::string(d.id);
            PostMessageW(hMain, WM_APP_OPEN_PROGRESS, 0, reinterpret_cast<LPARAM>(idCopy));
        }
    };
    ctx_->manager->onDownloadUpdated = [markDirty](const DownloadItem&) { markDirty(); };
    ctx_->manager->onDownloadRemoved = [hMain, markDirty](const DownloadItem& d) {
        markDirty();
        if (IsWindow(hMain)) {
            PostMessageW(hMain, WM_APP_CLOSE_PROGRESS, 0, reinterpret_cast<LPARAM>(new std::string(d.id)));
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
    bool tr = (ctx_->manager->GetSettingsSnapshot().language == AppLanguage::Turkish);

    HMENU pop = CreatePopupMenu();
    AppendMenuW(pop, MF_STRING, IDM_DL_PROGRESS, tr ? L"İlerleme Penceresini Göster" : L"Show Progress Window");
    AppendMenuW(pop, MF_STRING, IDM_DL_RESUME, tr ? L"Başlat / Devam Et" : L"Start / Resume");
    AppendMenuW(pop, MF_STRING, IDM_DL_PAUSE, tr ? L"Durdur" : L"Pause");
    AppendMenuW(pop, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(pop, MF_STRING, IDM_DL_OPEN_FILE, tr ? L"Dosyayı Aç" : L"Open File");
    AppendMenuW(pop, MF_STRING, IDM_DL_OPEN_FOLDER, tr ? L"Klasörü Aç" : L"Open Folder");
    AppendMenuW(pop, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(pop, MF_STRING, IDM_DL_REDOWNLOAD, tr ? L"Yeniden İndir" : L"Redownload");
    AppendMenuW(pop, MF_STRING, IDM_DL_PROPS, tr ? L"Özellikler / Adres Yenile..." : L"Properties / Refresh URL...");
    AppendMenuW(pop, MF_STRING, IDM_DL_LOG_DUMP, tr ? L"Hata Dökümü Oluştur (.txt)" : L"Generate Error Dump (.txt)");
    AppendMenuW(pop, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(pop, MF_STRING, IDM_DL_DELETE_LIST, tr ? L"Listeden Kaldır" : L"Remove from List");
    AppendMenuW(pop, MF_STRING, IDM_DL_DELETE_DISK, tr ? L"Diskten ve Listeden Sil" : L"Delete from Disk & List");

    TrackPopupMenu(pop, TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    DestroyMenu(pop);
}

void MainWindow::HandleCommand(int cmdId) {
    auto ids = GetSelectedIds();
    bool tr = (ctx_->manager->GetSettingsSnapshot().language == AppLanguage::Turkish);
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
        if (!ids.empty() && MessageBoxW(hwnd_,
            tr ? L"Seçili dosyalar diskten kalıcı olarak silinsin mi?" : L"Permanently delete selected files from disk?",
            L"TurboDM", MB_YESNO | MB_ICONWARNING) == IDYES) {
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
        RefreshLanguage();
        break;
    }
    case IDC_TB_TOOLS: {
        RECT r{};
        GetWindowRect(toolbarBtns_[6], &r);
        HMENU tm = CreatePopupMenu();
        AppendMenuW(tm, MF_STRING, IDM_TASK_BATCH, tr ? L"Toplu İndirme..." : L"Batch Download...");
        AppendMenuW(tm, MF_STRING, IDM_TASK_GRABBER, tr ? L"Site Yakalayıcı..." : L"Site Grabber...");
        AppendMenuW(tm, MF_STRING, IDM_TOOLS_SCHEDULER, tr ? L"Zamanlayıcı ve Kuyruklar..." : L"Scheduler & Queues...");
        AppendMenuW(tm, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(tm, MF_STRING, IDM_TOOLS_LOGS, tr ? L"Tanı Logları Klasörünü Aç" : L"Open Diagnostic Logs Folder");
        AppendMenuW(tm, MF_STRING, IDM_TOOLS_DUMP, tr ? L"Anlık Sistem Dökümü Oluştur" : L"Generate System Snapshot");
        AppendMenuW(tm, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(tm, MF_STRING, IDM_VIEW_BASKET, tr ? L"Bırakma Kutusunu Göster/Gizle" : L"Toggle Floating Drop Basket");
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
    case IDM_TOOLS_SETTINGS: {
        auto oldLang = ctx_->manager->GetSettingsSnapshot().language;
        if (ShowSettingsDialog(ctx_, hwnd_)) {
            RefreshTheme();
            if (ctx_->manager->GetSettingsSnapshot().language != oldLang) {
                RefreshLanguage();
            } else {
                RebuildList();
            }
        }
        break;
    }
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
        UpdateStatusBarAndSparkline(false);
        return 0;

    case WM_SIZE:
        LayoutControls();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED: {
        UINT newDpi = HIWORD(wp);
        if (newDpi >= 72) {
            dpi_ = newDpi;
            if (listRowImgList_) {
                ImageList_Destroy(listRowImgList_);
                listRowImgList_ = nullptr;
            }
            listRowImgList_ = ImageList_Create(1, win7::ScaleForDpi(32, dpi_), ILC_COLOR32, 1, 1);
            ListView_SetImageList(listView_, listRowImgList_, LVSIL_SMALL);
            TreeView_SetItemHeight(treeView_, win7::ScaleForDpi(26, dpi_));
            RefreshTheme();
            if (auto* sug = reinterpret_cast<const RECT*>(lp)) {
                SetWindowPos(hwnd_, nullptr, sug->left, sug->top,
                    sug->right - sug->left, sug->bottom - sug->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            LayoutControls();
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd_, &ps);
        PaintChrome(hdc);
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        HWND ctrl = reinterpret_cast<HWND>(lp);
        SetBkMode(hdc, TRANSPARENT);
        const auto& pal = ctx_->theme.Palette();
        if (ctrl == globalCapLbl_ || ctrl == statusLbl_) {
            SetTextColor(hdc, pal.textSecondary);
        } else {
            SetTextColor(hdc, pal.textPrimary);
        }
        return reinterpret_cast<LRESULT>(ctx_->theme.BrushSecondary());
    }

    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkColor(hdc, ctx_->theme.Palette().bgInput);
        SetTextColor(hdc, ctx_->theme.Palette().textPrimary);
        return reinterpret_cast<LRESULT>(ctx_->theme.BrushInput());
    }

    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        bool tr = (ctx_->manager->GetSettingsSnapshot().language == AppLanguage::Turkish);
        const auto& pal = ctx_->theme.Palette();
        for (const auto& td : kToolbarDefs) {
            if (dis->CtlID == static_cast<UINT>(td.id)) {
                DrawToolbarIconButton(dis, pal, td.icon, tr ? td.labelTr : td.labelEn, ctx_->theme.FontSmall());
                return TRUE;
            }
        }
        if (dis->CtlID == IDC_THEME_BTN) {
            DrawThemeToggleButton(dis, pal,
                tr ? (pal.isDark ? L"Koyu" : L"Açık") : (pal.isDark ? L"Dark" : L"Light"),
                ctx_->theme.FontSmall());
            return TRUE;
        }
        return FALSE;
    }

    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        HWND lvHdr = listView_ ? ListView_GetHeader(listView_) : nullptr;
        if (lvHdr && nm->hwndFrom == lvHdr && nm->code == NM_CUSTOMDRAW) {
            auto* cd = reinterpret_cast<NMCUSTOMDRAW*>(lp);
            const auto& pal = ctx_->theme.Palette();
            if (cd->dwDrawStage == CDDS_PREPAINT) {
                HBRUSH bgBr = CreateSolidBrush(pal.toolbarBg);
                FillRect(cd->hdc, &cd->rc, bgBr);
                DeleteObject(bgBr);
                HPEN divPen = CreatePen(PS_SOLID, 1, pal.divider);
                HGDIOBJ oldP = SelectObject(cd->hdc, divPen);
                MoveToEx(cd->hdc, cd->rc.left, cd->rc.bottom - 1, nullptr);
                LineTo(cd->hdc, cd->rc.right, cd->rc.bottom - 1);
                SelectObject(cd->hdc, oldP);
                DeleteObject(divPen);
                return CDRF_NOTIFYITEMDRAW;
            }
            if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
                HBRUSH bgBr = CreateSolidBrush(pal.toolbarBg);
                FillRect(cd->hdc, &cd->rc, bgBr);
                DeleteObject(bgBr);

                HPEN divPen = CreatePen(PS_SOLID, 1, pal.divider);
                HGDIOBJ oldP = SelectObject(cd->hdc, divPen);
                MoveToEx(cd->hdc, cd->rc.right - 1, cd->rc.top + 3, nullptr);
                LineTo(cd->hdc, cd->rc.right - 1, cd->rc.bottom - 3);
                MoveToEx(cd->hdc, cd->rc.left, cd->rc.bottom - 1, nullptr);
                LineTo(cd->hdc, cd->rc.right, cd->rc.bottom - 1);
                SelectObject(cd->hdc, oldP);
                DeleteObject(divPen);

                wchar_t hdrTxt[128]{};
                HDITEMW hdi{};
                hdi.mask = HDI_TEXT;
                hdi.pszText = hdrTxt;
                hdi.cchTextMax = 128;
                Header_GetItem(lvHdr, static_cast<int>(cd->dwItemSpec), &hdi);

                RECT txtRc = cd->rc;
                txtRc.left += win7::ScaleForDpi(8, dpi_);
                txtRc.right -= win7::ScaleForDpi(6, dpi_);
                SetBkMode(cd->hdc, TRANSPARENT);
                SetTextColor(cd->hdc, pal.textSecondary);
                HGDIOBJ oldF = SelectObject(cd->hdc, ctx_->theme.FontBold());
                DrawTextW(cd->hdc, hdrTxt, -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                SelectObject(cd->hdc, oldF);
                return CDRF_SKIPDEFAULT;
            }
            return CDRF_DODEFAULT;
        }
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
        } else if (nm->idFrom == IDC_LIST && nm->code == LVN_KEYDOWN) {
            auto* lvk = reinterpret_cast<NMLVKEYDOWN*>(lp);
            if (lvk->wVKey == VK_DELETE) {
                HandleCommand(IDM_DL_DELETE_LIST);
            } else if (lvk->wVKey == VK_RETURN) {
                auto ids = GetSelectedIds();
                if (!ids.empty()) OpenOrFocusProgressWindow(ctx_, ids[0]);
            }
        } else if (nm->idFrom == IDC_LIST && nm->code == NM_CUSTOMDRAW) {
            auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lp);
            const auto& pal = ctx_->theme.Palette();
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                return CDRF_NOTIFYITEMDRAW | (visibleItems_.empty() ? CDRF_NOTIFYPOSTPAINT : 0);
            }
            if (cd->nmcd.dwDrawStage == CDDS_POSTPAINT && visibleItems_.empty()) {
                RECT rc{};
                GetClientRect(listView_, &rc);
                RECT hdrRc{};
                HWND hdr = ListView_GetHeader(listView_);
                if (hdr) GetClientRect(hdr, &hdrRc);
                rc.top += hdrRc.bottom;
                if (rc.bottom - rc.top > 120) {
                    bool tr = (ctx_->manager->GetSettingsSnapshot().language == AppLanguage::Turkish);
                    int cw = win7::ScaleForDpi(380, dpi_);
                    int ch = win7::ScaleForDpi(130, dpi_);
                    RECT card{
                        (rc.left + rc.right - cw) / 2,
                        (rc.top + rc.bottom - ch) / 2,
                        (rc.left + rc.right + cw) / 2,
                        (rc.top + rc.bottom + ch) / 2
                    };
                    DrawRoundedCard(cd->nmcd.hdc, card, pal.cardBg, pal.border, 12.0f, 1.0f);

                    Gdiplus::Graphics g(cd->nmcd.hdc);
                    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                    float cx = static_cast<float>(card.left + card.right) * 0.5f;
                    float cy = static_cast<float>(card.top) + win7::ScaleForDpi(34, dpi_);
                    Gdiplus::SolidBrush badge(Gdiplus::Color(35, GetRValue(pal.accent), GetGValue(pal.accent), GetBValue(pal.accent)));
                    g.FillEllipse(&badge, cx - 18.0f, cy - 18.0f, 36.0f, 36.0f);
                    Gdiplus::Pen ap(Gdiplus::Color(255, GetRValue(pal.accent), GetGValue(pal.accent), GetBValue(pal.accent)), 2.2f);
                    ap.SetStartCap(Gdiplus::LineCapRound);
                    ap.SetEndCap(Gdiplus::LineCapRound);
                    g.DrawLine(&ap, cx, cy - 8.0f, cx, cy + 5.0f);
                    g.DrawLine(&ap, cx - 5.0f, cy, cx, cy + 5.0f);
                    g.DrawLine(&ap, cx + 5.0f, cy, cx, cy + 5.0f);
                    g.DrawLine(&ap, cx - 7.0f, cy + 9.0f, cx + 7.0f, cy + 9.0f);

                    SetBkMode(cd->nmcd.hdc, TRANSPARENT);
                    SetTextColor(cd->nmcd.hdc, pal.textPrimary);
                    HGDIOBJ oldF = SelectObject(cd->nmcd.hdc, ctx_->theme.FontBold());
                    RECT t1 = card;
                    t1.top += win7::ScaleForDpi(62, dpi_);
                    t1.bottom = t1.top + win7::ScaleForDpi(22, dpi_);
                    DrawTextW(cd->nmcd.hdc,
                        tr ? L"Henüz indirme bulunmuyor" : L"No downloads yet",
                        -1, &t1, DT_CENTER | DT_SINGLELINE);

                    SetTextColor(cd->nmcd.hdc, pal.textSecondary);
                    SelectObject(cd->nmcd.hdc, ctx_->theme.FontSmall());
                    RECT t2 = card;
                    t2.top = t1.bottom + win7::ScaleForDpi(2, dpi_);
                    t2.left += win7::ScaleForDpi(16, dpi_);
                    t2.right -= win7::ScaleForDpi(16, dpi_);
                    DrawTextW(cd->nmcd.hdc,
                        tr ? L"Ctrl+N veya 'Yeni' ile bağlantı ekleyin ya da tarayıcıdan indirin."
                           : L"Press Ctrl+N or 'New' to add a URL, or start a download in your browser.",
                        -1, &t2, DT_CENTER | DT_WORDBREAK);
                    SelectObject(cd->nmcd.hdc, oldF);
                }
                return CDRF_DODEFAULT;
            }
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
            if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                int row = static_cast<int>(cd->nmcd.dwItemSpec);
                bool sel = (ListView_GetItemState(listView_, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
                cd->clrTextBk = sel ? pal.selectionBg : ((row % 2 == 1) ? pal.gridRowAlt : pal.bgSurface);
                cd->clrText = pal.textPrimary;

                if (row >= 0 && row < static_cast<int>(visibleItems_.size())) {
                    const auto& item = visibleItems_[row];
                    if (cd->iSubItem == 0) {
                        RECT cell{};
                        ListView_GetSubItemRect(listView_, row, 0, LVIR_BOUNDS, &cell);
                        cell.right = cell.left + ListView_GetColumnWidth(listView_, 0);
                        HBRUSH bgBr = CreateSolidBrush(cd->clrTextBk);
                        FillRect(cd->nmcd.hdc, &cell, bgBr);
                        DeleteObject(bgBr);

                        DrawCategoryDot(cd->nmcd.hdc, cell, item.category, pal);

                        RECT txtRc = cell;
                        txtRc.left += win7::ScaleForDpi(20, dpi_);
                        txtRc.right -= win7::ScaleForDpi(6, dpi_);
                        SetBkMode(cd->nmcd.hdc, TRANSPARENT);
                        SetTextColor(cd->nmcd.hdc, pal.textPrimary);
                        HGDIOBJ oldF = SelectObject(cd->nmcd.hdc, ctx_->theme.FontBold());
                        DrawTextW(cd->nmcd.hdc, str::ToWide(item.fileName).c_str(), -1, &txtRc,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(cd->nmcd.hdc, oldF);
                        return CDRF_SKIPDEFAULT;
                    }
                    if (cd->iSubItem == 3) {
                        RECT cell{};
                        ListView_GetSubItemRect(listView_, row, 3, LVIR_BOUNDS, &cell);
                        HBRUSH bgBr = CreateSolidBrush(cd->clrTextBk);
                        FillRect(cd->nmcd.hdc, &cell, bgBr);
                        DeleteObject(bgBr);

                        RECT barRc = cell;
                        barRc.left += 6; barRc.right -= 6; barRc.top += 6; barRc.bottom -= 6;
                        DrawSegmentedProgressBar(cd->nmcd.hdc, barRc, item, pal);

                        char buf[24]{};
                        double pct = item.ProgressPercent();
                        std::snprintf(buf, sizeof(buf), "%.1f%%", pct);
                        SetBkMode(cd->nmcd.hdc, TRANSPARENT);
                        SetTextColor(cd->nmcd.hdc, (pal.isDark || pct > 45.0) ? RGB(255, 255, 255) : pal.textPrimary);
                        HGDIOBJ oldF = SelectObject(cd->nmcd.hdc, ctx_->theme.FontSmall());
                        DrawTextW(cd->nmcd.hdc, str::ToWide(buf).c_str(), -1, &cell, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                        SelectObject(cd->nmcd.hdc, oldF);
                        return CDRF_SKIPDEFAULT;
                    }
                    if (cd->iSubItem == 6) {
                        RECT cell{};
                        ListView_GetSubItemRect(listView_, row, 6, LVIR_BOUNDS, &cell);
                        HBRUSH bgBr = CreateSolidBrush(cd->clrTextBk);
                        FillRect(cd->nmcd.hdc, &cell, bgBr);
                        DeleteObject(bgBr);

                        auto lang = ctx_->manager->GetSettingsSnapshot().language;
                        std::wstring stTxt = str::ToWide(classify::StatusName(item.status, lang) +
                            (item.transientStatusDetail.empty() ? "" : (" (" + item.transientStatusDetail + ")")));
                        DrawStatusBadge(cd->nmcd.hdc, cell, stTxt, item.status, pal, ctx_->theme.FontSmall());
                        return CDRF_SKIPDEFAULT;
                    }
                }
                return CDRF_NEWFONT;
            }
        }
        return 0;
    }

    case WM_TIMER:
        if (wp == 1) {
            lastDirtyRefreshTick_ = GetTickCount64();
            RebuildList(false);
            UpdateStatusBarAndSparkline(true);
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
            if (str::IsHttpUrl(utf)) {
                ShowAddUrl(utf);
            } else if (auto shortcutUrl = TryExtractUrlFromInternetShortcut(path); !shortcutUrl.empty()) {
                ShowAddUrl(shortcutUrl);
            }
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

    case WM_APP_STATE_DIRTY: {
        stateDirtyPending_.store(false);
        ULONGLONG now = GetTickCount64();
        if (now - lastDirtyRefreshTick_ < 200) {
            return 0;
        }
        lastDirtyRefreshTick_ = now;
        RebuildList(false);
        UpdateStatusBarAndSparkline(false);
        return 0;
    }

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

    case WM_APP_CLOSE_PROGRESS: {
        std::unique_ptr<std::string> idPtr(reinterpret_cast<std::string*>(lp));
        if (idPtr) CloseProgressWindowIfOpen(ctx_, *idPtr);
        return 0;
    }

    case WM_APP_DOWNLOAD_DONE: {
        std::unique_ptr<std::string> fnPtr(reinterpret_cast<std::string*>(lp));
        RebuildList();
        auto s = ctx_->manager->GetSettingsSnapshot();
        if (s.playSoundOnComplete) win7::PlayCompletionSoundSafe();
        bool tr = (s.language == AppLanguage::Turkish);
        if (fnPtr) {
            ShowTrayBalloon(
                tr ? L"İndirme Tamamlandı" : L"Download Completed",
                str::ToWide(*fnPtr) + (tr ? L" başarıyla indirildi." : L" downloaded successfully."));
        }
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
            bool tr = (ctx_->manager->GetSettingsSnapshot().language == AppLanguage::Turkish);
            POINT pt{}; GetCursorPos(&pt);
            HMENU tm = CreatePopupMenu();
            AppendMenuW(tm, MF_STRING, IDM_TRAY_SHOW, tr ? L"TurboDM'yi Göster" : L"Show TurboDM");
            AppendMenuW(tm, MF_STRING, IDM_TRAY_ADD, tr ? L"Yeni İndirme Ekle" : L"New Download");
            AppendMenuW(tm, MF_STRING, IDM_TRAY_PAUSE_ALL, tr ? L"Tümünü Durdur" : L"Pause All");
            AppendMenuW(tm, MF_STRING, IDM_TRAY_BASKET, tr ? L"Bırakma Kutusunu Göster/Gizle" : L"Toggle Drop Basket");
            AppendMenuW(tm, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(tm, MF_STRING, IDM_TRAY_EXIT, tr ? L"Çıkış" : L"Exit");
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
        if (listRowImgList_) {
            ImageList_Destroy(listRowImgList_);
            listRowImgList_ = nullptr;
        }
        if (ctx_->dropBasketHwnd && IsWindow(ctx_->dropBasketHwnd))
            DestroyWindow(ctx_->dropBasketHwnd);
        if (hMenuBar_) { DestroyMenu(hMenuBar_); hMenuBar_ = nullptr; }
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace turbodm::gui
