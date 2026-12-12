#include "add_dialog.hpp"
#include "category_classifier.hpp"
#include "str_utils.hpp"
#include "url_probe.hpp"
#include "video_site.hpp"
#include "win7_compat.hpp"

#include <commctrl.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace turbodm::gui {

namespace {

constexpr int IDC_URL_EDIT = 2001;
constexpr int IDC_PROBE_BTN = 2002;
constexpr int IDC_PROBE_STATUS = 2003;
constexpr int IDC_TOOLS_INSTALL_BTN = 2004;
constexpr int IDC_QUALITY_COMBO = 2005;
constexpr int IDC_FILENAME_EDIT = 2006;
constexpr int IDC_SAVEDIR_EDIT = 2007;
constexpr int IDC_BROWSE_BTN = 2008;
constexpr int IDC_DESC_EDIT = 2009;
constexpr int IDC_CONN_SLIDER = 2010;
constexpr int IDC_CONN_VAL = 2011;
constexpr int IDC_QUEUE_COMBO = 2012;
constexpr int IDC_START_BTN = 2013;
constexpr int IDC_LATER_BTN = 2014;
constexpr int IDC_CANCEL_BTN = 2015;

constexpr UINT WM_PROBE_DONE = WM_APP + 101;
constexpr UINT WM_TOOLS_DONE = WM_APP + 102;
constexpr UINT WM_TOOLS_PROG = WM_APP + 103;

struct AddDlgState {
    UiContext* ctx = nullptr;
    ExternalDownloadRequest initReq;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    ThemeResources res;

    HWND urlEdit = nullptr;
    HWND probeBtn = nullptr;
    HWND probeStatus = nullptr;
    HWND toolsLabel = nullptr;
    HWND installBtn = nullptr;
    HWND qualityLabel = nullptr;
    HWND qualityCombo = nullptr;
    HWND fileNameEdit = nullptr;
    HWND saveDirEdit = nullptr;
    HWND browseBtn = nullptr;
    HWND descEdit = nullptr;
    HWND connSlider = nullptr;
    HWND connValLabel = nullptr;
    HWND queueCombo = nullptr;
    HWND startBtn = nullptr;
    HWND laterBtn = nullptr;
    HWND cancelBtn = nullptr;

    std::vector<HWND> staticLabels;
    std::vector<DownloadQueue> queues;
    std::vector<VideoFormatInfo> videoFormats;
    std::vector<HlsVariantInfo> hlsVariants;
    bool usingHlsVariants = false;
    bool toolsMissing = false;
    bool hasProbe = false;
    UrlProbeResult lastProbe;
    bool userEditedName = false;

    std::atomic<bool> cancelAsync{ false };
    std::mutex workerMtx;
    std::thread workerThread;
    bool modalRunning = true;

    void JoinWorker() {
        cancelAsync.store(true);
        std::thread t;
        {
            std::lock_guard<std::mutex> lk(workerMtx);
            t = std::move(workerThread);
        }
        if (t.joinable()) t.join();
    }
};

std::wstring GetWndText(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return L"";
    std::wstring s(len + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize(len);
    return s;
}

void SelectPreferredPreset(AddDlgState* st) {
    if (st->videoFormats.empty()) return;
    int bestIdx = 0;
    std::string pref = str::ToLowerAscii(st->initReq.preferredQuality);
    for (int i = 0; i < static_cast<int>(st->videoFormats.size()); ++i) {
        const auto& f = st->videoFormats[i];
        if (st->initReq.audioOnly) {
            if (pref == "mp3" && f.extension == "mp3") { bestIdx = i; break; }
            if (pref == "m4a" && f.extension == "m4a") { bestIdx = i; break; }
            if (f.isAudioOnly) { bestIdx = i; break; }
        } else if (!pref.empty() && pref != "best") {
            if (str::ContainsIgnoreCase(f.resolution, pref)) { bestIdx = i; break; }
        }
    }
    SendMessageW(st->qualityCombo, CB_SETCURSEL, bestIdx, 0);
}

void StartProbeAsync(AddDlgState* st) {
    std::string url = str::Trim(str::ToUtf8(GetWndText(st->urlEdit)));
    if (!str::IsHttpUrl(url)) {
        SetWindowTextW(st->probeStatus, L"Lutfen gecerli bir HTTP veya HTTPS baglantisi girin.");
        return;
    }

    st->JoinWorker();
    st->cancelAsync.store(false);
    SetWindowTextW(st->probeStatus, L"Baglanti ve dosya bilgisi kontrol ediliyor...");

    DownloadItem tpl;
    tpl.url = url;
    tpl.referer = st->initReq.referer;
    tpl.userAgent = st->initReq.userAgent;
    tpl.cookieHeader = st->initReq.cookie;
    tpl.customHeaders = st->initReq.headers;
    tpl.isVideoPage = st->initReq.isVideoPage || VideoSiteService::IsKnownVideoSiteUrl(url);

    AppSettings settingsCopy = st->ctx->manager->GetSettingsSnapshot();
    HWND dlg = st->hwnd;

    std::lock_guard<std::mutex> lk(st->workerMtx);
    st->workerThread = std::thread([st, dlg, url, tpl, settingsCopy]() {
        auto* probe = new UrlProbeResult(
            UrlProbeService::Probe(url, settingsCopy, &tpl, &st->cancelAsync));
        if (!st->cancelAsync.load() && IsWindow(dlg)) {
            PostMessageW(dlg, WM_PROBE_DONE, 0, reinterpret_cast<LPARAM>(probe));
        } else {
            delete probe;
        }
    });
}

void StartInstallToolsAsync(AddDlgState* st) {
    st->JoinWorker();
    st->cancelAsync.store(false);
    EnableWindow(st->installBtn, FALSE);
    SetWindowTextW(st->toolsLabel, L"yt-dlp ve FFmpeg indiriliyor...");

    AppSettings settingsCopy = st->ctx->manager->GetSettingsSnapshot();
    HWND dlg = st->hwnd;

    std::lock_guard<std::mutex> lk(st->workerMtx);
    st->workerThread = std::thread([st, dlg, settingsCopy]() {
        std::string err;
        VideoSiteService::InstallYtDlp(settingsCopy, [&](double pct) {
            if (!st->cancelAsync.load() && IsWindow(dlg)) {
                PostMessageW(dlg, WM_TOOLS_PROG, static_cast<WPARAM>(pct), 0);
            }
        }, &st->cancelAsync, &err);

        if (!st->cancelAsync.load() && VideoSiteService::FindFfmpegExecutable(settingsCopy).empty()) {
            VideoSiteService::InstallFfmpeg(settingsCopy, nullptr, &st->cancelAsync);
        }

        if (!st->cancelAsync.load() && IsWindow(dlg)) {
            auto* errPtr = new std::string(err);
            PostMessageW(dlg, WM_TOOLS_DONE, 0, reinterpret_cast<LPARAM>(errPtr));
        }
    });
}

void CommitAddDownload(AddDlgState* st, bool startNow) {
    std::string url = str::Trim(str::ToUtf8(GetWndText(st->urlEdit)));
    if (!str::IsHttpUrl(url)) {
        MessageBoxW(st->hwnd, L"Lutfen gecerli bir HTTP veya HTTPS adresi girin.", L"TurboDM", MB_OK | MB_ICONWARNING);
        return;
    }

    bool isVideoPage = st->initReq.isVideoPage ||
                       (st->hasProbe && st->lastProbe.isVideoPage) ||
                       VideoSiteService::IsKnownVideoSiteUrl(url);
    std::string fmtSel;
    bool audioOnly = st->initReq.audioOnly;

    if (IsWindowVisible(st->qualityCombo)) {
        int idx = static_cast<int>(SendMessageW(st->qualityCombo, CB_GETCURSEL, 0, 0));
        if (st->usingHlsVariants && idx >= 0 && idx < static_cast<int>(st->hlsVariants.size())) {
            url = st->hlsVariants[idx].url;
            isVideoPage = false;
        } else if (!st->usingHlsVariants && idx >= 0 && idx < static_cast<int>(st->videoFormats.size())) {
            const auto& f = st->videoFormats[idx];
            fmtSel = f.formatSelector;
            audioOnly = f.isAudioOnly;
            if (fmtSel == "direct" && !f.directUrl.empty()) {
                url = f.directUrl;
                isVideoPage = false;
            }
        }
    }

    std::string qId = "main";
    int qSel = static_cast<int>(SendMessageW(st->queueCombo, CB_GETCURSEL, 0, 0));
    if (qSel >= 0 && qSel < static_cast<int>(st->queues.size()))
        qId = st->queues[qSel].id;

    std::string fileName = str::Trim(str::ToUtf8(GetWndText(st->fileNameEdit)));
    std::string saveDir = str::Trim(str::ToUtf8(GetWndText(st->saveDirEdit)));
    std::string desc = str::Trim(str::ToUtf8(GetWndText(st->descEdit)));
    int conns = static_cast<int>(SendMessageW(st->connSlider, TBM_GETPOS, 0, 0));
    conns = std::clamp(conns, 1, 32);

    st->ctx->manager->AddDownload(
        url,
        fileName,
        saveDir,
        conns,
        qId,
        startNow,
        st->hasProbe && st->lastProbe.isHlsPlaylist,
        st->initReq.referer,
        st->initReq.userAgent,
        st->initReq.cookie,
        st->initReq.headers,
        desc,
        st->hasProbe ? st->lastProbe.totalBytes : -1,
        st->hasProbe ? st->lastProbe.isResumable : false,
        isVideoPage,
        fmtSel,
        audioOnly);

    st->modalRunning = false;
    DestroyWindow(st->hwnd);
}

LRESULT CALLBACK AddDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    AddDlgState* st = reinterpret_cast<AddDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = static_cast<AddDlgState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    auto S = [&](int px) { return win7::ScaleForDpi(px, st->dpi); };

    switch (msg) {
    case WM_CREATE: {
        st->dpi = win7::GetWindowDpiSafe(hwnd);
        auto settings = st->ctx->manager->GetSettingsSnapshot();
        st->res.Update(settings.theme, st->dpi);
        win7::TrySetDarkTitleBar(hwnd, settings.theme == AppTheme::Dark);

        auto mkLabel = [&](const wchar_t* text, int x, int y, int w, int h) -> HWND {
            HWND lbl = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                S(x), S(y), S(w), S(h), hwnd, nullptr, nullptr, nullptr);
            SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
            st->staticLabels.push_back(lbl);
            return lbl;
        };

        int y = 16;
        mkLabel(L"Indirme Baglantisi (Link):", 18, y, 300, 18);
        y += 22;
        st->urlEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(18), S(y), S(415), S(26), hwnd, reinterpret_cast<HMENU>(IDC_URL_EDIT), nullptr, nullptr);
        SendMessageW(st->urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        st->probeBtn = CreateWindowExW(0, L"BUTTON", L"Kontrol Et", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            S(441), S(y), S(95), S(26), hwnd, reinterpret_cast<HMENU>(IDC_PROBE_BTN), nullptr, nullptr);

        y += 32;
        st->probeStatus = mkLabel(L"Dosya veya video linkini yapistirin.", 18, y, 518, 18);
        SendMessageW(st->probeStatus, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontSmall()), TRUE);

        y += 22;
        st->toolsLabel = mkLabel(L"", 18, y, 420, 22);
        st->installBtn = CreateWindowExW(0, L"BUTTON", L"Video Engine Kur", WS_CHILD | BS_OWNERDRAW,
            S(441), S(y - 2), S(95), S(24), hwnd, reinterpret_cast<HMENU>(IDC_TOOLS_INSTALL_BTN), nullptr, nullptr);

        y += 28;
        st->qualityLabel = mkLabel(L"Video / Kalite Secimi:", 18, y, 220, 18);
        ShowWindow(st->qualityLabel, SW_HIDE);
        y += 20;
        st->qualityCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
            S(18), S(y), S(518), S(200), hwnd, reinterpret_cast<HMENU>(IDC_QUALITY_COMBO), nullptr, nullptr);
        SendMessageW(st->qualityCombo, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        ShowWindow(st->qualityCombo, SW_HIDE);

        y += 34;
        mkLabel(L"Dosya Adi:", 18, y, 200, 18);
        y += 20;
        st->fileNameEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(18), S(y), S(518), S(26), hwnd, reinterpret_cast<HMENU>(IDC_FILENAME_EDIT), nullptr, nullptr);
        SendMessageW(st->fileNameEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);

        y += 34;
        mkLabel(L"Kayit Klasoru:", 18, y, 200, 18);
        y += 20;
        st->saveDirEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", str::ToWide(settings.defaultSaveDirectory).c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(18), S(y), S(415), S(26), hwnd, reinterpret_cast<HMENU>(IDC_SAVEDIR_EDIT), nullptr, nullptr);
        SendMessageW(st->saveDirEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);
        st->browseBtn = CreateWindowExW(0, L"BUTTON", L"Gozat...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            S(441), S(y), S(95), S(26), hwnd, reinterpret_cast<HMENU>(IDC_BROWSE_BTN), nullptr, nullptr);

        y += 34;
        mkLabel(L"Aciklama (Istege Bagli):", 18, y, 200, 18);
        y += 20;
        st->descEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", str::ToWide(st->initReq.sourceTitle).c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(18), S(y), S(518), S(26), hwnd, reinterpret_cast<HMENU>(IDC_DESC_EDIT), nullptr, nullptr);
        SendMessageW(st->descEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);

        y += 36;
        mkLabel(L"Baglanti Sayisi:", 18, y + 4, 110, 18);
        st->connSlider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_AUTOTICKS,
            S(130), S(y), S(160), S(26), hwnd, reinterpret_cast<HMENU>(IDC_CONN_SLIDER), nullptr, nullptr);
        SendMessageW(st->connSlider, TBM_SETRANGE, TRUE, MAKELPARAM(1, 32));
        SendMessageW(st->connSlider, TBM_SETPOS, TRUE, std::clamp(settings.maxConnectionsPerDownload, 1, 32));

        st->connValLabel = mkLabel(std::to_wstring(settings.maxConnectionsPerDownload).c_str(), 296, y + 4, 34, 18);

        mkLabel(L"Kuyruk:", 336, y + 4, 54, 18);
        st->queueCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
            S(392), S(y), S(144), S(160), hwnd, reinterpret_cast<HMENU>(IDC_QUEUE_COMBO), nullptr, nullptr);
        SendMessageW(st->queueCombo, WM_SETFONT, reinterpret_cast<WPARAM>(st->res.FontNormal()), TRUE);

        st->queues = st->ctx->manager->GetQueuesSnapshot();
        for (const auto& q : st->queues) {
            SendMessageW(st->queueCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str::ToWide(q.name).c_str()));
        }
        if (!st->queues.empty()) SendMessageW(st->queueCombo, CB_SETCURSEL, 0, 0);

        y += 42;
        st->startBtn = CreateWindowExW(0, L"BUTTON", L"Indirmeyi Baslat", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            S(18), S(y), S(150), S(32), hwnd, reinterpret_cast<HMENU>(IDC_START_BTN), nullptr, nullptr);
        st->laterBtn = CreateWindowExW(0, L"BUTTON", L"Sonra Indir", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            S(178), S(y), S(120), S(32), hwnd, reinterpret_cast<HMENU>(IDC_LATER_BTN), nullptr, nullptr);
        st->cancelBtn = CreateWindowExW(0, L"BUTTON", L"Iptal", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            S(436), S(y), S(100), S(32), hwnd, reinterpret_cast<HMENU>(IDC_CANCEL_BTN), nullptr, nullptr);

        // Pre-populate initial URL / filename / video presets
        if (!st->initReq.fileName.empty()) {
            std::string san = classify::SanitizeFileName(st->initReq.fileName);
            SetWindowTextW(st->fileNameEdit, str::ToWide(san).c_str());
            st->userEditedName = true;
            auto cat = classify::Classify(san);
            SetWindowTextW(st->saveDirEdit, str::ToWide(settings.GetTargetDirectory(cat)).c_str());
        } else if (!st->initReq.sourceTitle.empty()) {
            std::string ext = str::EqualsIgnoreCase(st->initReq.preferredQuality, "mp3") ? ".mp3"
                : ((str::EqualsIgnoreCase(st->initReq.preferredQuality, "m4a") || st->initReq.audioOnly) ? ".m4a" : ".mp4");
            std::string fn = classify::SanitizeFileName(st->initReq.sourceTitle) + ext;
            SetWindowTextW(st->fileNameEdit, str::ToWide(fn).c_str());
            auto cat = classify::Classify(fn);
            SetWindowTextW(st->saveDirEdit, str::ToWide(settings.GetTargetDirectory(cat)).c_str());
        }

        if (!st->initReq.url.empty()) {
            SetWindowTextW(st->urlEdit, str::ToWide(st->initReq.url).c_str());
            bool isVid = st->initReq.isVideoPage || VideoSiteService::IsKnownVideoSiteUrl(st->initReq.url);
            if (isVid) {
                st->videoFormats = VideoSiteService::CreateStandardPresets();
                st->usingHlsVariants = false;
                SendMessageW(st->qualityCombo, CB_RESETCONTENT, 0, 0);
                for (const auto& f : st->videoFormats) {
                    SendMessageW(st->qualityCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str::ToWide(f.displayName).c_str()));
                }
                SelectPreferredPreset(st);
                ShowWindow(st->qualityLabel, SW_SHOW);
                ShowWindow(st->qualityCombo, SW_SHOW);
            }
            PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_PROBE_BTN, BN_CLICKED), 0);
        }
        return 0;
    }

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
        SetTextColor(hdc, (ctrl == st->probeStatus) ? st->res.Palette().accent :
                          (ctrl == st->toolsLabel) ? st->res.Palette().warning :
                          st->res.Palette().textPrimary);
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
        bool accent = (dis->CtlID == IDC_START_BTN || dis->CtlID == IDC_TOOLS_INSTALL_BTN);
        DrawModernButton(dis, st->res.Palette(), accent, accent ? st->res.FontBold() : st->res.FontNormal());
        return TRUE;
    }

    case WM_HSCROLL: {
        if (reinterpret_cast<HWND>(lp) == st->connSlider) {
            int pos = static_cast<int>(SendMessageW(st->connSlider, TBM_GETPOS, 0, 0));
            SetWindowTextW(st->connValLabel, std::to_wstring(pos).c_str());
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == IDC_FILENAME_EDIT && code == EN_CHANGE && GetFocus() == st->fileNameEdit) {
            st->userEditedName = true;
        } else if (id == IDC_PROBE_BTN && code == BN_CLICKED) {
            StartProbeAsync(st);
        } else if (id == IDC_TOOLS_INSTALL_BTN && code == BN_CLICKED) {
            StartInstallToolsAsync(st);
        } else if (id == IDC_BROWSE_BTN && code == BN_CLICKED) {
            std::wstring cur = GetWndText(st->saveDirEdit);
            if (win7::PickFolderDialog(hwnd, L"Indirme Klasorunu Secin", cur)) {
                SetWindowTextW(st->saveDirEdit, cur.c_str());
            }
        } else if (id == IDC_START_BTN && code == BN_CLICKED) {
            CommitAddDownload(st, true);
        } else if (id == IDC_LATER_BTN && code == BN_CLICKED) {
            CommitAddDownload(st, false);
        } else if (id == IDC_CANCEL_BTN && code == BN_CLICKED) {
            st->modalRunning = false;
            DestroyWindow(hwnd);
        } else if (id == IDC_QUALITY_COMBO && code == CBN_SELCHANGE && !st->usingHlsVariants) {
            int sel = static_cast<int>(SendMessageW(st->qualityCombo, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->videoFormats.size())) {
                std::string curName = str::ToUtf8(GetWndText(st->fileNameEdit));
                std::string stem = str::GetFileNameWithoutExtension(curName);
                if (stem.empty()) stem = "video";
                std::string newName = stem + "." + st->videoFormats[sel].extension;
                SetWindowTextW(st->fileNameEdit, str::ToWide(newName).c_str());
                auto settings = st->ctx->manager->GetSettingsSnapshot();
                SetWindowTextW(st->saveDirEdit, str::ToWide(settings.GetTargetDirectory(classify::Classify(newName))).c_str());
            }
        }
        return 0;
    }

    case WM_PROBE_DONE: {
        std::unique_ptr<UrlProbeResult> probe(reinterpret_cast<UrlProbeResult*>(lp));
        if (!probe) return 0;
        st->lastProbe = *probe;
        st->hasProbe = true;
        auto settings = st->ctx->manager->GetSettingsSnapshot();

        if (probe->videoToolsMissing) {
            st->toolsMissing = true;
            SetWindowTextW(st->toolsLabel, L"YouTube / video icin yt-dlp eklentisi kurulu degil:");
            ShowWindow(st->installBtn, SW_SHOW);
        }

        if (probe->isVideoPage) {
            st->usingHlsVariants = false;
            if (!probe->videoFormats.empty()) st->videoFormats = probe->videoFormats;
            SendMessageW(st->qualityCombo, CB_RESETCONTENT, 0, 0);
            for (const auto& f : st->videoFormats)
                SendMessageW(st->qualityCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str::ToWide(f.displayName).c_str()));
            SelectPreferredPreset(st);
            ShowWindow(st->qualityLabel, SW_SHOW);
            ShowWindow(st->qualityCombo, SW_SHOW);

            if (!probe->success) {
                std::wstring stTxt = L"Hazir (secilen kalite indirilebilir): " + str::ToWide(probe->errorMessage);
                SetWindowTextW(st->probeStatus, stTxt.c_str());
            } else {
                std::wstring stTxt = L"Video hazir: " + str::ToWide(probe->videoTitle);
                SetWindowTextW(st->probeStatus, stTxt.c_str());
                if (!st->userEditedName && !probe->fileName.empty()) {
                    SetWindowTextW(st->fileNameEdit, str::ToWide(probe->fileName).c_str());
                    SetWindowTextW(st->saveDirEdit, str::ToWide(settings.GetTargetDirectory(classify::Classify(probe->fileName))).c_str());
                }
            }
            return 0;
        }

        if (!probe->success) {
            SetWindowTextW(st->probeStatus, str::ToWide("Kontrol uyarisi: " + probe->errorMessage).c_str());
            return 0;
        }

        if (probe->isHlsPlaylist && !probe->hlsVariants.empty()) {
            st->usingHlsVariants = true;
            st->hlsVariants = probe->hlsVariants;
            SendMessageW(st->qualityCombo, CB_RESETCONTENT, 0, 0);
            for (const auto& v : st->hlsVariants)
                SendMessageW(st->qualityCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str::ToWide(v.DisplayName()).c_str()));
            SendMessageW(st->qualityCombo, CB_SETCURSEL, 0, 0);
            ShowWindow(st->qualityLabel, SW_SHOW);
            ShowWindow(st->qualityCombo, SW_SHOW);
        }

        std::string sizeTxt = probe->totalBytes > 0 ? classify::FormatBytes(probe->totalBytes) : "Bilinmeyen boyut";
        std::string resTxt = probe->isResumable ? "Durdurup Devam Destekli (Parcali)" : "Tek Baglanti";
        SetWindowTextW(st->probeStatus, str::ToWide(sizeTxt + "  |  " + resTxt).c_str());

        if (!st->userEditedName && !probe->fileName.empty()) {
            SetWindowTextW(st->fileNameEdit, str::ToWide(probe->fileName).c_str());
            auto cat = classify::Classify(probe->fileName, probe->contentType);
            SetWindowTextW(st->saveDirEdit, str::ToWide(settings.GetTargetDirectory(cat)).c_str());
        }
        return 0;
    }

    case WM_TOOLS_PROG: {
        std::wstring stTxt = L"Video araclari kuruluyor: %" + std::to_wstring(static_cast<int>(wp));
        SetWindowTextW(st->toolsLabel, stTxt.c_str());
        return 0;
    }

    case WM_TOOLS_DONE: {
        std::unique_ptr<std::string> err(reinterpret_cast<std::string*>(lp));
        EnableWindow(st->installBtn, TRUE);
        auto settings = st->ctx->manager->GetSettingsSnapshot();
        if (!VideoSiteService::FindYtDlpExecutable(settings).empty()) {
            SetWindowTextW(st->toolsLabel, L"yt-dlp ve FFmpeg basariyla kuruldu!");
            ShowWindow(st->installBtn, SW_HIDE);
            StartProbeAsync(st);
        } else {
            std::wstring stTxt = L"Kurulum tamamlanamadi: " + str::ToWide(err ? *err : "");
            SetWindowTextW(st->toolsLabel, stTxt.c_str());
        }
        return 0;
    }

    case WM_CLOSE:
        st->modalRunning = false;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        st->JoinWorker();
        st->modalRunning = false;
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RegisterAddClassOnce() {
    static bool reg = false;
    if (reg) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = AddDlgProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
    wc.lpszClassName = L"TurboDMCppAddDlgClass";
    RegisterClassExW(&wc);
    reg = true;
}

} // namespace

void ShowAddDownloadDialog(
    UiContext* ctx,
    HWND owner,
    const ExternalDownloadRequest& req) {

    if (!ctx || !ctx->manager) return;
    RegisterAddClassOnce();

    auto* st = new AddDlgState();
    st->ctx = ctx;
    st->initReq = req;

    UINT dpi = win7::GetWindowDpiSafe(owner);
    int w = win7::ScaleForDpi(566, dpi);
    int h = win7::ScaleForDpi(455, dpi);

    // Only bind owner when MainWindow is actually active/visible in foreground
    HWND effectiveOwner = nullptr;
    if (owner && IsWindowVisible(owner) && !IsIconic(owner) && GetForegroundWindow() == owner) {
        effectiveOwner = owner;
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW | WS_EX_DLGMODALFRAME,
        L"TurboDMCppAddDlgClass",
        L"Yeni Indirme - TurboDM C++",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, w, h,
        effectiveOwner, nullptr, GetModuleHandleW(nullptr), st);

    if (!hwnd) {
        delete st;
        return;
    }

    if (effectiveOwner) EnableWindow(effectiveOwner, FALSE);
    win7::BringWindowToForegroundSafe(hwnd, true);

    MSG msg{};
    while (st->modalRunning && IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageW(hwnd, WM_CLOSE, 0, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetFocus() != st->urlEdit) {
            CommitAddDownload(st, true);
            continue;
        }
        if (IsDialogMessageW(hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (effectiveOwner && IsWindow(effectiveOwner)) {
        EnableWindow(effectiveOwner, TRUE);
        SetForegroundWindow(effectiveOwner);
    }
    delete st;
}

} // namespace turbodm::gui
