#include "theme.hpp"
#include "win7_compat.hpp"

#include <commctrl.h>
#include <uxtheme.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace turbodm::gui {

namespace {

ULONG_PTR g_gdipToken = 0;

Gdiplus::Color ToGdip(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

HFONT MakeFont(UINT dpi, int pt, int weight, const wchar_t* face) {
    int height = -MulDiv(pt, static_cast<int>(dpi), 72);
    return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, face);
}

void FillRoundRect(Gdiplus::Graphics& g, Gdiplus::Brush& br, float x, float y, float w, float h, float r) {
    Gdiplus::GraphicsPath path;
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
    g.FillPath(&br, &path);
}

void StrokeRoundRect(Gdiplus::Graphics& g, Gdiplus::Pen& pen, float x, float y, float w, float h, float r) {
    Gdiplus::GraphicsPath path;
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
    g.DrawPath(&pen, &path);
}

} // namespace

void InitGdiPlusOnce() {
    if (g_gdipToken == 0) {
        Gdiplus::GdiplusStartupInput input;
        GdiplusStartup(&g_gdipToken, &input, nullptr);
    }
}

void ShutdownGdiPlusOnce() {
    if (g_gdipToken != 0) {
        Gdiplus::GdiplusShutdown(g_gdipToken);
        g_gdipToken = 0;
    }
}

ThemePalette GetPalette(AppTheme theme) {
    ThemePalette p;
    if (theme == AppTheme::Light) {
        p.isDark = false;
        p.bgPrimary = RGB(248, 250, 252);
        p.bgSecondary = RGB(241, 245, 249);
        p.bgSurface = RGB(255, 255, 255);
        p.bgInput = RGB(255, 255, 255);
        p.bgHover = RGB(226, 232, 240);
        p.toolbarBg = RGB(241, 245, 249);
        p.border = RGB(203, 213, 225);
        p.accent = RGB(2, 132, 199);
        p.accentHover = RGB(3, 105, 161);
        p.success = RGB(5, 150, 105);
        p.warning = RGB(217, 119, 6);
        p.danger = RGB(220, 38, 38);
        p.textPrimary = RGB(15, 23, 42);
        p.textSecondary = RGB(71, 85, 105);
        p.gridRowAlt = RGB(248, 250, 252);
        p.selectionBg = RGB(186, 230, 253);
    }
    return p;
}

ThemeResources::~ThemeResources() {
    Destroy();
}

void ThemeResources::Destroy() {
    auto del = [](auto& h) { if (h) { DeleteObject(h); h = nullptr; } };
    del(brPrimary_);
    del(brSecondary_);
    del(brSurface_);
    del(brInput_);
    del(fontNormal_);
    del(fontBold_);
    del(fontSmall_);
    del(fontMono_);
    del(fontTitle_);
}

void ThemeResources::Update(AppTheme theme, UINT dpi) {
    Destroy();
    palette_ = GetPalette(theme);
    brPrimary_ = CreateSolidBrush(palette_.bgPrimary);
    brSecondary_ = CreateSolidBrush(palette_.bgSecondary);
    brSurface_ = CreateSolidBrush(palette_.bgSurface);
    brInput_ = CreateSolidBrush(palette_.bgInput);
    fontNormal_ = MakeFont(dpi, 9, FW_NORMAL, L"Segoe UI");
    fontBold_ = MakeFont(dpi, 9, FW_SEMIBOLD, L"Segoe UI");
    fontSmall_ = MakeFont(dpi, 8, FW_NORMAL, L"Segoe UI");
    fontMono_ = MakeFont(dpi, 9, FW_NORMAL, L"Consolas");
    fontTitle_ = MakeFont(dpi, 11, FW_BOLD, L"Segoe UI");
}

void DrawModernButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, bool isAccent, HFONT font) {
    if (!dis) return;
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;

    COLORREF bg = isAccent ? pal.accent : pal.bgSurface;
    COLORREF bd = isAccent ? pal.accent : pal.border;
    COLORREF fg = isAccent ? RGB(255, 255, 255) : pal.textPrimary;

    if (disabled) {
        bg = pal.bgSecondary;
        bd = pal.border;
        fg = pal.textSecondary;
    } else if (pressed) {
        bg = isAccent ? pal.accentHover : pal.bgHover;
    }

    // Paint backing
    HBRUSH parentBr = CreateSolidBrush(pal.bgPrimary);
    FillRect(hdc, &rc, parentBr);
    DeleteObject(parentBr);

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;
    if (w > 2 && h > 2) {
        Gdiplus::SolidBrush fill(ToGdip(bg));
        Gdiplus::Pen borderPen(ToGdip(bd), 1.0f);
        FillRoundRect(g, fill, static_cast<float>(rc.left), static_cast<float>(rc.top), w, h, 5.0f);
        StrokeRoundRect(g, borderPen, static_cast<float>(rc.left) + 0.5f, static_cast<float>(rc.top) + 0.5f, w - 1.0f, h - 1.0f, 5.0f);
    }

    wchar_t text[128]{};
    GetWindowTextW(dis->hwndItem, text, 128);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    HFONT oldFont = font ? reinterpret_cast<HFONT>(SelectObject(hdc, font)) : nullptr;
    DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (oldFont) SelectObject(hdc, oldFont);
}

void DrawToolbarIconButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, ToolbarIcon icon, const wchar_t* label, HFONT font) {
    if (!dis) return;
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;

    HBRUSH br = CreateSolidBrush(pressed ? pal.bgHover : pal.toolbarBg);
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    if (pressed) {
        Gdiplus::Pen pen(ToGdip(pal.border), 1.0f);
        StrokeRoundRect(g, pen, static_cast<float>(rc.left) + 1.5f, static_cast<float>(rc.top) + 1.5f,
            static_cast<float>(rc.right - rc.left) - 3.0f, static_cast<float>(rc.bottom - rc.top) - 3.0f, 5.0f);
    }

    float cx = static_cast<float>(rc.left + rc.right) * 0.5f;
    float cy = static_cast<float>(rc.top) + 18.0f;
    float s = 8.0f;

    COLORREF iconColor = pal.textPrimary;
    switch (icon) {
    case ToolbarIcon::Add: iconColor = pal.accent; break;
    case ToolbarIcon::Start: iconColor = pal.success; break;
    case ToolbarIcon::Pause: iconColor = pal.warning; break;
    case ToolbarIcon::StopAll: iconColor = pal.danger; break;
    case ToolbarIcon::Delete: iconColor = RGB(248, 113, 113); break;
    case ToolbarIcon::Extension: iconColor = RGB(45, 212, 191); break;
    case ToolbarIcon::Tools: iconColor = RGB(167, 139, 250); break;
    case ToolbarIcon::Settings: iconColor = pal.textSecondary; break;
    }
    if (disabled) iconColor = pal.textSecondary;

    Gdiplus::Pen p(ToGdip(iconColor), 2.1f);
    p.SetStartCap(Gdiplus::LineCapRound);
    p.SetEndCap(Gdiplus::LineCapRound);
    Gdiplus::SolidBrush sb(ToGdip(iconColor));

    switch (icon) {
    case ToolbarIcon::Add:
        g.DrawLine(&p, cx - s, cy, cx + s, cy);
        g.DrawLine(&p, cx, cy - s, cx, cy + s);
        break;
    case ToolbarIcon::Start: {
        Gdiplus::PointF pts[3] = {
            { cx - 5.0f, cy - 7.0f },
            { cx + 7.0f, cy },
            { cx - 5.0f, cy + 7.0f }
        };
        g.FillPolygon(&sb, pts, 3);
        break;
    }
    case ToolbarIcon::Pause:
        g.FillRectangle(&sb, cx - 6.0f, cy - 7.0f, 4.0f, 14.0f);
        g.FillRectangle(&sb, cx + 2.0f, cy - 7.0f, 4.0f, 14.0f);
        break;
    case ToolbarIcon::StopAll:
        g.FillRectangle(&sb, cx - 6.5f, cy - 6.5f, 13.0f, 13.0f);
        break;
    case ToolbarIcon::Delete:
        g.DrawLine(&p, cx - 7.0f, cy - 4.0f, cx + 7.0f, cy - 4.0f);
        g.DrawRectangle(&p, cx - 5.0f, cy - 4.0f, 10.0f, 11.0f);
        g.DrawLine(&p, cx - 3.0f, cy - 7.0f, cx + 3.0f, cy - 7.0f);
        break;
    case ToolbarIcon::Extension:
        g.DrawEllipse(&p, cx - 8.0f, cy - 8.0f, 16.0f, 16.0f);
        g.DrawLine(&p, cx - 8.0f, cy, cx + 8.0f, cy);
        g.DrawEllipse(&p, cx - 4.0f, cy - 8.0f, 8.0f, 16.0f);
        break;
    case ToolbarIcon::Tools:
        g.DrawLine(&p, cx - 8.0f, cy - 5.0f, cx + 8.0f, cy - 5.0f);
        g.DrawLine(&p, cx - 8.0f, cy, cx + 8.0f, cy);
        g.DrawLine(&p, cx - 8.0f, cy + 5.0f, cx + 8.0f, cy + 5.0f);
        break;
    case ToolbarIcon::Settings:
        g.DrawEllipse(&p, cx - 5.0f, cy - 5.0f, 10.0f, 10.0f);
        g.DrawEllipse(&p, cx - 8.5f, cy - 8.5f, 17.0f, 17.0f);
        break;
    }

    RECT textRc = rc;
    textRc.top = rc.top + 31;
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, disabled ? pal.textSecondary : pal.textPrimary);
    HFONT oldF = font ? reinterpret_cast<HFONT>(SelectObject(hdc, font)) : nullptr;
    DrawTextW(hdc, label ? label : L"", -1, &textRc, DT_CENTER | DT_TOP | DT_SINGLELINE);
    if (oldF) SelectObject(hdc, oldF);
}

void DrawSegmentedProgressBar(HDC hdc, RECT rc, const DownloadItem& item, const ThemePalette& pal) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float x = static_cast<float>(rc.left);
    float y = static_cast<float>(rc.top);
    float w = static_cast<float>(rc.right - rc.left);
    float h = static_cast<float>(rc.bottom - rc.top);
    if (w <= 4 || h <= 4) return;

    Gdiplus::SolidBrush bgBr(ToGdip(pal.bgSurface));
    FillRoundRect(g, bgBr, x, y, w, h, 4.0f);

    if (item.status == DownloadStatus::Completed) {
        Gdiplus::SolidBrush doneBr(ToGdip(pal.success));
        FillRoundRect(g, doneBr, x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, 3.0f);
    } else if (!item.segments.empty() && item.totalBytes > 0 && !item.isHlsStream) {
        for (const auto& seg : item.segments) {
            int64_t len = seg.TotalLength();
            if (len <= 0) continue;
            float sx = x + 1.0f + static_cast<float>(seg.startByte) / static_cast<float>(item.totalBytes) * (w - 2.0f);
            float sw = static_cast<float>(len) / static_cast<float>(item.totalBytes) * (w - 2.0f);
            double frac = std::clamp(static_cast<double>(seg.downloadedBytes) / static_cast<double>(len), 0.0, 1.0);
            float fillW = std::max(0.0f, static_cast<float>(frac) * sw);

            if (fillW >= 0.8f) {
                COLORREF col = pal.accent;
                if (seg.status == SegmentStatus::Completed) col = pal.success;
                else if (seg.status == SegmentStatus::Error) col = pal.danger;
                else if (seg.status == SegmentStatus::Paused) col = pal.warning;
                Gdiplus::SolidBrush segBr(ToGdip(col));
                g.FillRectangle(&segBr, sx, y + 1.0f, fillW, h - 2.0f);
            }
            if (sw > 4.0f) {
                Gdiplus::Pen sepPen(ToGdip(pal.bgPrimary, 140), 1.0f);
                g.DrawLine(&sepPen, sx + sw, y + 1.0f, sx + sw, y + h - 1.0f);
            }
        }
    } else if (!item.segments.empty() && item.isHlsStream) {
        float sw = (w - 2.0f) / static_cast<float>(item.segments.size());
        for (size_t i = 0; i < item.segments.size(); ++i) {
            const auto& seg = item.segments[i];
            if (seg.status == SegmentStatus::Pending) continue;
            COLORREF col = pal.accent;
            if (seg.status == SegmentStatus::Completed) col = pal.success;
            else if (seg.status == SegmentStatus::Error) col = pal.danger;
            else if (seg.status == SegmentStatus::Paused) col = pal.warning;
            Gdiplus::SolidBrush segBr(ToGdip(col));
            g.FillRectangle(&segBr, x + 1.0f + static_cast<float>(i) * sw, y + 1.0f, std::max(1.0f, sw - 0.5f), h - 2.0f);
        }
    } else {
        double frac = std::clamp(item.ProgressPercent() / 100.0, 0.0, 1.0);
        if (frac > 0.0) {
            Gdiplus::SolidBrush fill(ToGdip(pal.accent));
            g.FillRectangle(&fill, x + 1.0f, y + 1.0f, static_cast<float>(frac) * (w - 2.0f), h - 2.0f);
        }
    }

    Gdiplus::Pen bd(ToGdip(pal.border), 1.0f);
    StrokeRoundRect(g, bd, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 4.0f);
}

void DrawBandwidthSparkline(HDC hdc, RECT rc, const double* samples, size_t count, const ThemePalette& pal) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float x = static_cast<float>(rc.left);
    float y = static_cast<float>(rc.top);
    float w = static_cast<float>(rc.right - rc.left);
    float h = static_cast<float>(rc.bottom - rc.top);
    if (w <= 6 || h <= 6) return;

    Gdiplus::SolidBrush bg(ToGdip(pal.bgSecondary));
    FillRoundRect(g, bg, x, y, w, h, 4.0f);

    if (count >= 2 && samples) {
        double maxV = 1024.0;
        for (size_t i = 0; i < count; ++i) maxV = std::max(maxV, samples[i]);

        std::vector<Gdiplus::PointF> pts(count);
        for (size_t i = 0; i < count; ++i) {
            float px = x + 3.0f + static_cast<float>(i) / static_cast<float>(count - 1) * (w - 6.0f);
            double norm = std::clamp(samples[i] / maxV, 0.0, 1.0);
            float py = y + h - 4.0f - static_cast<float>(norm) * (h - 8.0f);
            pts[i] = Gdiplus::PointF(px, py);
        }

        Gdiplus::GraphicsPath fillPath;
        fillPath.AddLines(pts.data(), static_cast<INT>(count));
        fillPath.AddLine(pts.back().X, pts.back().Y, pts.back().X, y + h - 2.0f);
        fillPath.AddLine(pts.back().X, y + h - 2.0f, pts.front().X, y + h - 2.0f);
        fillPath.CloseFigure();

        Gdiplus::SolidBrush areaBr(ToGdip(pal.accent, 55));
        g.FillPath(&areaBr, &fillPath);

        Gdiplus::Pen linePen(ToGdip(pal.accent), 1.6f);
        g.DrawLines(&linePen, pts.data(), static_cast<INT>(count));
    }

    Gdiplus::Pen bd(ToGdip(pal.border), 1.0f);
    StrokeRoundRect(g, bd, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 4.0f);
}

void ApplyControlDarkTheme(HWND ctrl, const ThemePalette& pal) {
    if (!ctrl) return;
    wchar_t cls[64]{};
    GetClassNameW(ctrl, cls, 64);
    if (_wcsicmp(cls, WC_LISTVIEWW) == 0) {
        ListView_SetBkColor(ctrl, pal.bgSurface);
        ListView_SetTextBkColor(ctrl, pal.bgSurface);
        ListView_SetTextColor(ctrl, pal.textPrimary);
        SetWindowTheme(ctrl, L"Explorer", nullptr);
    } else if (_wcsicmp(cls, WC_TREEVIEWW) == 0) {
        TreeView_SetBkColor(ctrl, pal.bgSecondary);
        TreeView_SetTextColor(ctrl, pal.textPrimary);
        SetWindowTheme(ctrl, L"Explorer", nullptr);
    }
}

} // namespace turbodm::gui
