#include "theme.hpp"
#include "win7_compat.hpp"

#include <commctrl.h>
#include <uxtheme.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace turbodm::gui {

namespace {

ULONG_PTR g_gdipToken = 0;
const wchar_t* kHoverProp = L"TDM_HOVER";

Gdiplus::Color ToGdip(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

COLORREF BlendColor(COLORREF a, COLORREF b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    int r = static_cast<int>(GetRValue(a) * (1.0f - t) + GetRValue(b) * t);
    int g = static_cast<int>(GetGValue(a) * (1.0f - t) + GetGValue(b) * t);
    int bl = static_cast<int>(GetBValue(a) * (1.0f - t) + GetBValue(b) * t);
    return RGB(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(bl, 0, 255));
}

HFONT MakeFont(UINT dpi, int pt, int weight, const wchar_t* face) {
    int height = -MulDiv(pt, static_cast<int>(dpi), 72);
    return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, face);
}

void BuildRoundRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    if (d <= 0.1f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRoundRect(Gdiplus::Graphics& g, Gdiplus::Brush& br, float x, float y, float w, float h, float r) {
    Gdiplus::GraphicsPath path;
    BuildRoundRectPath(path, x, y, w, h, r);
    g.FillPath(&br, &path);
}

void StrokeRoundRect(Gdiplus::Graphics& g, Gdiplus::Pen& pen, float x, float y, float w, float h, float r) {
    Gdiplus::GraphicsPath path;
    BuildRoundRectPath(path, x, y, w, h, r);
    g.DrawPath(&pen, &path);
}

struct ScopedMemDc {
    HDC target = nullptr;
    RECT rc{};
    int w = 0;
    int h = 0;
    HDC memDc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;

    ScopedMemDc(HDC hdc, const RECT& r) : target(hdc), rc(r) {
        w = r.right - r.left;
        h = r.bottom - r.top;
        if (w > 0 && h > 0) {
            memDc = CreateCompatibleDC(hdc);
            if (memDc) {
                bmp = CreateCompatibleBitmap(hdc, w, h);
                if (bmp) {
                    oldBmp = SelectObject(memDc, bmp);
                    SetViewportOrgEx(memDc, -r.left, -r.top, nullptr);
                } else {
                    DeleteDC(memDc);
                    memDc = nullptr;
                }
            }
        }
    }

    HDC Dc() const { return memDc ? memDc : target; }

    void Flush() {
        if (memDc && bmp) {
            SetViewportOrgEx(memDc, 0, 0, nullptr);
            BitBlt(target, rc.left, rc.top, w, h, memDc, 0, 0, SRCCOPY);
        }
    }

    ~ScopedMemDc() {
        if (memDc) {
            if (oldBmp) SelectObject(memDc, oldBmp);
            if (bmp) DeleteObject(bmp);
            DeleteDC(memDc);
        }
    }
};

LRESULT CALLBACK HoverSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uIdSubclass, DWORD_PTR) {
    switch (msg) {
    case WM_MOUSEMOVE:
        if (!GetPropW(hwnd, kHoverProp)) {
            SetPropW(hwnd, kHoverProp, reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (GetPropW(hwnd, kHoverProp)) {
            RemovePropW(hwnd, kHoverProp);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_NCDESTROY:
        RemovePropW(hwnd, kHoverProp);
        RemoveWindowSubclass(hwnd, HoverSubclassProc, uIdSubclass);
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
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

void AttachHoverSubclass(HWND ctrl) {
    if (!ctrl || !IsWindow(ctrl)) return;
    SetWindowSubclass(ctrl, HoverSubclassProc, 0x4856, 0);
}

bool IsControlHovered(HWND ctrl) {
    return ctrl && GetPropW(ctrl, kHoverProp) != nullptr;
}

ThemePalette GetPalette(AppTheme theme) {
    ThemePalette p;
    if (theme == AppTheme::Light) {
        p.isDark = false;
        p.bgPrimary = RGB(245, 248, 252);
        p.bgSecondary = RGB(238, 243, 250);
        p.bgSurface = RGB(255, 255, 255);
        p.bgInput = RGB(255, 255, 255);
        p.bgHover = RGB(226, 234, 246);
        p.toolbarBg = RGB(250, 252, 255);
        p.border = RGB(209, 219, 232);
        p.divider = RGB(221, 229, 240);
        p.cardBg = RGB(255, 255, 255);
        p.accent = RGB(14, 165, 233);
        p.accentSecondary = RGB(99, 102, 241);
        p.accentHover = RGB(2, 132, 199);
        p.success = RGB(16, 185, 129);
        p.warning = RGB(217, 119, 6);
        p.danger = RGB(225, 29, 72);
        p.textPrimary = RGB(15, 23, 42);
        p.textSecondary = RGB(82, 98, 122);
        p.pillTextOnAccent = RGB(255, 255, 255);
        p.gridRowAlt = RGB(249, 251, 254);
        p.selectionBg = RGB(219, 234, 254);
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
    del(brCard_);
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
    brCard_ = CreateSolidBrush(palette_.cardBg);
    fontNormal_ = MakeFont(dpi, 9, FW_NORMAL, L"Segoe UI");
    fontBold_ = MakeFont(dpi, 9, FW_SEMIBOLD, L"Segoe UI");
    fontSmall_ = MakeFont(dpi, 8, FW_NORMAL, L"Segoe UI");
    fontMono_ = MakeFont(dpi, 9, FW_NORMAL, L"Consolas");
    fontTitle_ = MakeFont(dpi, 11, FW_BOLD, L"Segoe UI");
}

void DrawRoundedCard(HDC hdc, RECT rc, COLORREF fill, COLORREF border, float radius, float borderWidth) {
    float x = static_cast<float>(rc.left);
    float y = static_cast<float>(rc.top);
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;
    if (w <= 2.0f || h <= 2.0f) return;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush fillBr(ToGdip(fill));
    FillRoundRect(g, fillBr, x, y, w, h, radius);
    if (border != CLR_INVALID && borderWidth > 0.0f) {
        Gdiplus::Pen bdPen(ToGdip(border), borderWidth);
        StrokeRoundRect(g, bdPen, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, radius);
    }
}

void DrawModernButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, bool isAccent, HFONT font, COLORREF parentBg) {
    if (!dis) return;
    RECT rc = dis->rcItem;
    ScopedMemDc mem(dis->hDC, rc);
    HDC hdc = mem.Dc();

    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool hovered = !disabled && IsControlHovered(dis->hwndItem);

    COLORREF backdrop = (parentBg != CLR_INVALID) ? parentBg : pal.bgPrimary;
    HBRUSH parentBr = CreateSolidBrush(backdrop);
    FillRect(hdc, &rc, parentBr);
    DeleteObject(parentBr);

    float x = static_cast<float>(rc.left);
    float y = static_cast<float>(rc.top);
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;

    COLORREF fg = isAccent ? pal.pillTextOnAccent : pal.textPrimary;
    if (disabled) {
        fg = pal.textSecondary;
    }

    if (w > 2.0f && h > 2.0f) {
        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        if (isAccent && !disabled) {
            COLORREF c1 = pressed ? BlendColor(pal.accentHover, RGB(0, 0, 0), 0.15f)
                                  : (hovered ? BlendColor(pal.accent, RGB(255, 255, 255), 0.12f) : pal.accent);
            COLORREF c2 = pressed ? BlendColor(pal.accentSecondary, RGB(0, 0, 0), 0.15f)
                                  : (hovered ? BlendColor(pal.accentSecondary, RGB(255, 255, 255), 0.10f) : pal.accentSecondary);
            Gdiplus::LinearGradientBrush grad(
                Gdiplus::PointF(x, y),
                Gdiplus::PointF(x + w, y + h),
                ToGdip(c1), ToGdip(c2));
            FillRoundRect(g, grad, x, y, w, h, 7.0f);
            Gdiplus::Pen bd(ToGdip(hovered ? BlendColor(pal.accent, RGB(255, 255, 255), 0.35f) : pal.accentHover, 180), 1.0f);
            StrokeRoundRect(g, bd, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 7.0f);
        } else {
            COLORREF bg = disabled ? pal.bgSecondary
                                   : (pressed ? BlendColor(pal.bgHover, pal.accent, 0.10f)
                                              : (hovered ? pal.bgHover : pal.bgSurface));
            COLORREF bd = disabled ? pal.border : (hovered ? pal.accent : pal.border);
            Gdiplus::SolidBrush fill(ToGdip(bg));
            FillRoundRect(g, fill, x, y, w, h, 7.0f);
            Gdiplus::Pen borderPen(ToGdip(bd), 1.0f);
            StrokeRoundRect(g, borderPen, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 7.0f);
        }
    }

    wchar_t text[128]{};
    GetWindowTextW(dis->hwndItem, text, 128);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    HFONT oldFont = font ? reinterpret_cast<HFONT>(SelectObject(hdc, font)) : nullptr;
    RECT txtRc = rc;
    if (pressed && !disabled) OffsetRect(&txtRc, 0, 1);
    DrawTextW(hdc, text, -1, &txtRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (oldFont) SelectObject(hdc, oldFont);

    mem.Flush();
}

void DrawToolbarIconButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, ToolbarIcon icon, const wchar_t* label, HFONT font) {
    if (!dis) return;
    RECT rc = dis->rcItem;
    ScopedMemDc mem(dis->hDC, rc);
    HDC hdc = mem.Dc();

    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool hovered = !disabled && IsControlHovered(dis->hwndItem);

    HBRUSH br = CreateSolidBrush(pal.toolbarBg);
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    float fx = static_cast<float>(rc.left) + 1.0f;
    float fy = static_cast<float>(rc.top) + 1.0f;
    float fw = static_cast<float>(rc.right - rc.left) - 2.0f;
    float fh = static_cast<float>(rc.bottom - rc.top) - 2.0f;

    if (pressed || hovered) {
        COLORREF cardBg = pressed ? BlendColor(pal.bgHover, pal.accent, 0.14f) : pal.bgHover;
        Gdiplus::SolidBrush cardBr(ToGdip(cardBg, pressed ? 245 : 195));
        FillRoundRect(g, cardBr, fx, fy, fw, fh, 8.0f);
        Gdiplus::Pen pen(ToGdip(pressed ? pal.accent : pal.border, 190), 1.0f);
        StrokeRoundRect(g, pen, fx + 0.5f, fy + 0.5f, fw - 1.0f, fh - 1.0f, 8.0f);
    }

    float cx = static_cast<float>(rc.left + rc.right) * 0.5f;
    float cy = static_cast<float>(rc.top) + static_cast<float>(rc.bottom - rc.top) * 0.38f;
    float s = 6.8f;

    COLORREF iconColor = pal.textPrimary;
    switch (icon) {
    case ToolbarIcon::Add:       iconColor = pal.accent; break;
    case ToolbarIcon::Start:     iconColor = pal.success; break;
    case ToolbarIcon::Pause:     iconColor = pal.warning; break;
    case ToolbarIcon::StopAll:   iconColor = pal.danger; break;
    case ToolbarIcon::Delete:    iconColor = RGB(244, 114, 182); break;
    case ToolbarIcon::Extension: iconColor = RGB(45, 212, 191); break;
    case ToolbarIcon::Tools:     iconColor = pal.accentSecondary; break;
    case ToolbarIcon::Settings:  iconColor = pal.isDark ? RGB(180, 192, 212) : RGB(71, 85, 105); break;
    }
    if (disabled) iconColor = pal.textSecondary;

    // Soft tinted squircle badge behind icon
    float badgeSize = 26.0f;
    Gdiplus::SolidBrush badgeBr(ToGdip(iconColor, hovered ? 52 : 34));
    FillRoundRect(g, badgeBr, cx - badgeSize * 0.5f, cy - badgeSize * 0.5f, badgeSize, badgeSize, 8.0f);

    Gdiplus::Pen p(ToGdip(iconColor), 1.9f);
    p.SetStartCap(Gdiplus::LineCapRound);
    p.SetEndCap(Gdiplus::LineCapRound);
    p.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::SolidBrush sb(ToGdip(iconColor));

    switch (icon) {
    case ToolbarIcon::Add:
        g.DrawLine(&p, cx - s, cy, cx + s, cy);
        g.DrawLine(&p, cx, cy - s, cx, cy + s);
        break;
    case ToolbarIcon::Start: {
        Gdiplus::PointF pts[3] = {
            { cx - 4.2f, cy - 6.0f },
            { cx + 6.2f, cy },
            { cx - 4.2f, cy + 6.0f }
        };
        g.FillPolygon(&sb, pts, 3);
        break;
    }
    case ToolbarIcon::Pause:
        FillRoundRect(g, sb, cx - 5.2f, cy - 5.8f, 3.6f, 11.6f, 1.2f);
        FillRoundRect(g, sb, cx + 1.6f, cy - 5.8f, 3.6f, 11.6f, 1.2f);
        break;
    case ToolbarIcon::StopAll:
        FillRoundRect(g, sb, cx - 5.5f, cy - 5.5f, 11.0f, 11.0f, 2.2f);
        break;
    case ToolbarIcon::Delete:
        g.DrawLine(&p, cx - 6.0f, cy - 3.5f, cx + 6.0f, cy - 3.5f);
        g.DrawLine(&p, cx - 2.5f, cy - 6.0f, cx + 2.5f, cy - 6.0f);
        StrokeRoundRect(g, p, cx - 4.5f, cy - 3.5f, 9.0f, 9.8f, 1.6f);
        break;
    case ToolbarIcon::Extension:
        g.DrawEllipse(&p, cx - 6.8f, cy - 6.8f, 13.6f, 13.6f);
        g.DrawLine(&p, cx - 6.8f, cy, cx + 6.8f, cy);
        g.DrawEllipse(&p, cx - 3.4f, cy - 6.8f, 6.8f, 13.6f);
        break;
    case ToolbarIcon::Tools:
        g.DrawLine(&p, cx - 6.5f, cy - 4.2f, cx + 6.5f, cy - 4.2f);
        g.DrawLine(&p, cx - 6.5f, cy, cx + 6.5f, cy);
        g.DrawLine(&p, cx - 6.5f, cy + 4.2f, cx + 6.5f, cy + 4.2f);
        g.FillEllipse(&sb, cx + 2.0f, cy - 5.8f, 3.2f, 3.2f);
        g.FillEllipse(&sb, cx - 4.5f, cy - 1.6f, 3.2f, 3.2f);
        g.FillEllipse(&sb, cx + 1.0f, cy + 2.6f, 3.2f, 3.2f);
        break;
    case ToolbarIcon::Settings:
        g.DrawEllipse(&p, cx - 3.6f, cy - 3.6f, 7.2f, 7.2f);
        g.DrawEllipse(&p, cx - 6.8f, cy - 6.8f, 13.6f, 13.6f);
        break;
    }

    RECT textRc = rc;
    textRc.top = static_cast<LONG>(cy + badgeSize * 0.5f + 2.0f);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, disabled ? pal.textSecondary : pal.textPrimary);
    HFONT oldF = font ? reinterpret_cast<HFONT>(SelectObject(hdc, font)) : nullptr;
    DrawTextW(hdc, label ? label : L"", -1, &textRc, DT_CENTER | DT_TOP | DT_SINGLELINE);
    if (oldF) SelectObject(hdc, oldF);

    mem.Flush();
}

void DrawThemeToggleButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, const wchar_t* label, HFONT font) {
    if (!dis) return;
    RECT rc = dis->rcItem;
    ScopedMemDc mem(dis->hDC, rc);
    HDC hdc = mem.Dc();

    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool hovered = IsControlHovered(dis->hwndItem);

    HBRUSH pbr = CreateSolidBrush(pal.toolbarBg);
    FillRect(hdc, &rc, pbr);
    DeleteObject(pbr);

    float x = static_cast<float>(rc.left);
    float y = static_cast<float>(rc.top);
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    COLORREF bg = pressed ? pal.bgHover : (hovered ? pal.bgHover : pal.bgSurface);
    COLORREF bd = hovered ? pal.accent : pal.border;
    if (w > 2.0f && h > 2.0f) {
        Gdiplus::SolidBrush fill(ToGdip(bg));
        FillRoundRect(g, fill, x, y, w, h, h * 0.45f);
        Gdiplus::Pen pen(ToGdip(bd), 1.0f);
        StrokeRoundRect(g, pen, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, h * 0.45f);
    }

    float ix = x + 14.0f;
    float iy = y + h * 0.5f + 0.5f;
    if (pal.isDark) {
        // Warm Moon icon for dark theme
        Gdiplus::SolidBrush moonBr(ToGdip(pal.warning));
        g.FillEllipse(&moonBr, ix - 5.5f, iy - 5.5f, 11.0f, 11.0f);
        Gdiplus::SolidBrush cutBr(ToGdip(bg));
        g.FillEllipse(&cutBr, ix - 1.5f, iy - 6.5f, 9.0f, 9.0f);
    } else {
        // Warm Sun icon for light theme
        Gdiplus::SolidBrush sunBr(ToGdip(pal.warning));
        Gdiplus::Pen rayPen(ToGdip(pal.warning), 1.4f);
        g.FillEllipse(&sunBr, ix - 3.3f, iy - 3.3f, 6.6f, 6.6f);
        for (int k = 0; k < 8; ++k) {
            double ang = k * 0.78539816;
            float rx1 = ix + static_cast<float>(std::cos(ang)) * 4.8f;
            float ry1 = iy + static_cast<float>(std::sin(ang)) * 4.8f;
            float rx2 = ix + static_cast<float>(std::cos(ang)) * 6.5f;
            float ry2 = iy + static_cast<float>(std::sin(ang)) * 6.5f;
            g.DrawLine(&rayPen, rx1, ry1, rx2, ry2);
        }
    }

    RECT textRc = rc;
    textRc.left += 22;
    textRc.right -= 6;
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, pal.textPrimary);
    HFONT oldF = font ? reinterpret_cast<HFONT>(SelectObject(hdc, font)) : nullptr;
    DrawTextW(hdc, label ? label : L"", -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (oldF) SelectObject(hdc, oldF);

    mem.Flush();
}

void DrawPillTabButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, bool active, HFONT font) {
    if (!dis) return;
    RECT rc = dis->rcItem;
    ScopedMemDc mem(dis->hDC, rc);
    HDC hdc = mem.Dc();

    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool hovered = IsControlHovered(dis->hwndItem);

    HBRUSH pbr = CreateSolidBrush(pal.bgPrimary);
    FillRect(hdc, &rc, pbr);
    DeleteObject(pbr);

    float x = static_cast<float>(rc.left);
    float y = static_cast<float>(rc.top);
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    if (w > 2.0f && h > 2.0f) {
        if (active) {
            Gdiplus::LinearGradientBrush grad(
                Gdiplus::PointF(x, y), Gdiplus::PointF(x + w, y + h),
                ToGdip(pal.accent), ToGdip(pal.accentSecondary));
            FillRoundRect(g, grad, x, y, w, h, 7.0f);
        } else {
            COLORREF bg = pressed ? pal.bgHover : (hovered ? pal.bgHover : pal.bgSecondary);
            COLORREF bd = hovered ? pal.accent : pal.border;
            Gdiplus::SolidBrush fill(ToGdip(bg));
            FillRoundRect(g, fill, x, y, w, h, 7.0f);
            Gdiplus::Pen pen(ToGdip(bd), 1.0f);
            StrokeRoundRect(g, pen, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 7.0f);
        }
    }

    wchar_t text[64]{};
    GetWindowTextW(dis->hwndItem, text, 64);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, active ? pal.pillTextOnAccent : pal.textSecondary);
    HFONT oldF = font ? reinterpret_cast<HFONT>(SelectObject(hdc, font)) : nullptr;
    DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (oldF) SelectObject(hdc, oldF);

    mem.Flush();
}

void DrawSegmentedProgressBar(HDC hdc, RECT rc, const DownloadItem& item, const ThemePalette& pal) {
    float x = static_cast<float>(rc.left);
    float y = static_cast<float>(rc.top);
    float w = static_cast<float>(rc.right - rc.left);
    float h = static_cast<float>(rc.bottom - rc.top);
    if (w <= 4.0f || h <= 4.0f) return;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    float radius = std::min(6.0f, h * 0.45f);
    Gdiplus::SolidBrush bgBr(ToGdip(pal.isDark ? RGB(17, 23, 36) : RGB(229, 236, 245)));
    FillRoundRect(g, bgBr, x, y, w, h, radius);

    Gdiplus::GraphicsPath innerClip;
    BuildRoundRectPath(innerClip, x + 1.0f, y + 1.0f, std::max(1.0f, w - 2.0f), std::max(1.0f, h - 2.0f), std::max(1.0f, radius - 1.0f));
    g.SetClip(&innerClip);

    float innerW = w - 2.0f;
    float innerH = h - 2.0f;

    if (item.status == DownloadStatus::Completed) {
        Gdiplus::LinearGradientBrush doneBr(
            Gdiplus::PointF(x, y), Gdiplus::PointF(x + w, y),
            ToGdip(pal.success), ToGdip(BlendColor(pal.success, pal.accent, 0.25f)));
        g.FillRectangle(&doneBr, x + 1.0f, y + 1.0f, innerW, innerH);
    } else if (!item.segments.empty() && item.totalBytes > 0 && !item.isHlsStream) {
        for (const auto& seg : item.segments) {
            int64_t len = seg.TotalLength();
            if (len <= 0) continue;
            float sx = x + 1.0f + static_cast<float>(seg.startByte) / static_cast<float>(item.totalBytes) * innerW;
            float sw = static_cast<float>(len) / static_cast<float>(item.totalBytes) * innerW;
            double frac = std::clamp(static_cast<double>(seg.downloadedBytes) / static_cast<double>(len), 0.0, 1.0);
            float fillW = std::max(0.0f, static_cast<float>(frac) * sw);

            if (fillW >= 0.8f) {
                if (seg.status == SegmentStatus::Completed) {
                    Gdiplus::SolidBrush segBr(ToGdip(pal.success));
                    g.FillRectangle(&segBr, sx, y + 1.0f, fillW, innerH);
                } else if (seg.status == SegmentStatus::Error) {
                    Gdiplus::SolidBrush segBr(ToGdip(pal.danger));
                    g.FillRectangle(&segBr, sx, y + 1.0f, fillW, innerH);
                } else if (seg.status == SegmentStatus::Paused) {
                    Gdiplus::SolidBrush segBr(ToGdip(pal.warning));
                    g.FillRectangle(&segBr, sx, y + 1.0f, fillW, innerH);
                } else {
                    Gdiplus::LinearGradientBrush segBr(
                        Gdiplus::PointF(x, y), Gdiplus::PointF(x + w, y),
                        ToGdip(pal.accent), ToGdip(pal.accentSecondary));
                    g.FillRectangle(&segBr, sx, y + 1.0f, fillW, innerH);
                }
            }
            if (sw > 4.0f) {
                Gdiplus::Pen sepPen(ToGdip(pal.bgPrimary, 130), 1.0f);
                g.DrawLine(&sepPen, sx + sw, y + 1.0f, sx + sw, y + h - 1.0f);
            }
        }
    } else if (!item.segments.empty() && item.isHlsStream) {
        float sw = innerW / static_cast<float>(item.segments.size());
        for (size_t i = 0; i < item.segments.size(); ++i) {
            const auto& seg = item.segments[i];
            if (seg.status == SegmentStatus::Pending) continue;
            COLORREF col = pal.accent;
            if (seg.status == SegmentStatus::Completed) col = pal.success;
            else if (seg.status == SegmentStatus::Error) col = pal.danger;
            else if (seg.status == SegmentStatus::Paused) col = pal.warning;
            Gdiplus::SolidBrush segBr(ToGdip(col));
            g.FillRectangle(&segBr, x + 1.0f + static_cast<float>(i) * sw, y + 1.0f, std::max(1.0f, sw - 0.4f), innerH);
        }
    } else {
        double frac = std::clamp(item.ProgressPercent() / 100.0, 0.0, 1.0);
        if (frac > 0.0) {
            Gdiplus::LinearGradientBrush fill(
                Gdiplus::PointF(x, y), Gdiplus::PointF(x + w, y),
                ToGdip(pal.accent), ToGdip(pal.accentSecondary));
            g.FillRectangle(&fill, x + 1.0f, y + 1.0f, static_cast<float>(frac) * innerW, innerH);
        }
    }

    g.ResetClip();
    Gdiplus::Pen bd(ToGdip(pal.border), 1.0f);
    StrokeRoundRect(g, bd, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, radius);
}

void DrawStatusBadge(HDC hdc, RECT rc, const std::wstring& text, DownloadStatus status, const ThemePalette& pal, HFONT font) {
    COLORREF tone = pal.textSecondary;
    switch (status) {
    case DownloadStatus::Completed:   tone = pal.success; break;
    case DownloadStatus::Downloading:
    case DownloadStatus::Probing:     tone = pal.accent; break;
    case DownloadStatus::Merging:     tone = pal.accentSecondary; break;
    case DownloadStatus::Paused:      tone = pal.warning; break;
    case DownloadStatus::Error:       tone = pal.danger; break;
    case DownloadStatus::Queued:      tone = pal.textSecondary; break;
    }

    float x = static_cast<float>(rc.left) + 5.0f;
    float y = static_cast<float>(rc.top) + 4.0f;
    float w = static_cast<float>(rc.right - rc.left) - 10.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 8.0f;
    if (w <= 16.0f || h <= 10.0f) return;

    {
        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        BYTE fillAlpha = pal.isDark ? 36 : 30;
        BYTE bdAlpha = pal.isDark ? 95 : 85;
        float radius = std::min(9.0f, h * 0.48f);

        Gdiplus::SolidBrush pillBr(ToGdip(tone, fillAlpha));
        FillRoundRect(g, pillBr, x, y, w, h, radius);
        Gdiplus::Pen pillPen(ToGdip(tone, bdAlpha), 1.0f);
        StrokeRoundRect(g, pillPen, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, radius);

        float dotR = 5.5f;
        Gdiplus::SolidBrush dotBr(ToGdip(tone));
        g.FillEllipse(&dotBr, x + 7.0f, y + (h - dotR) * 0.5f, dotR, dotR);
    }

    RECT textRc = rc;
    textRc.left = static_cast<LONG>(x + 17.0f);
    textRc.right = static_cast<LONG>(x + w - 5.0f);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, pal.isDark ? BlendColor(tone, RGB(255, 255, 255), 0.35f) : BlendColor(tone, RGB(15, 23, 42), 0.25f));
    HFONT oldF = font ? reinterpret_cast<HFONT>(SelectObject(hdc, font)) : nullptr;
    DrawTextW(hdc, text.c_str(), -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (oldF) SelectObject(hdc, oldF);
}

void DrawCategoryDot(HDC hdc, RECT rc, DownloadCategory cat, const ThemePalette& pal) {
    COLORREF col = pal.textSecondary;
    switch (cat) {
    case DownloadCategory::Compressed: col = pal.warning; break;
    case DownloadCategory::Documents:  col = pal.accent; break;
    case DownloadCategory::Music:      col = RGB(236, 72, 153); break;
    case DownloadCategory::Programs:   col = pal.accentSecondary; break;
    case DownloadCategory::Video:      col = pal.success; break;
    case DownloadCategory::Other:
    case DownloadCategory::All:        col = pal.textSecondary; break;
    }

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float cy = static_cast<float>(rc.top + rc.bottom) * 0.5f;
    float cx = static_cast<float>(rc.left) + 10.0f;
    Gdiplus::SolidBrush br(ToGdip(col));
    g.FillEllipse(&br, cx - 3.5f, cy - 3.5f, 7.0f, 7.0f);
}

void DrawBandwidthSparkline(HDC hdc, RECT rc, const double* samples, size_t count, const ThemePalette& pal) {
    ScopedMemDc mem(hdc, rc);
    HDC dc = mem.Dc();

    HBRUSH pbr = CreateSolidBrush(pal.bgSecondary);
    FillRect(dc, &rc, pbr);
    DeleteObject(pbr);

    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float x = static_cast<float>(rc.left);
    float y = static_cast<float>(rc.top);
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;
    if (w <= 6.0f || h <= 6.0f) return;

    Gdiplus::SolidBrush bg(ToGdip(pal.cardBg));
    FillRoundRect(g, bg, x, y, w, h, 8.0f);

    Gdiplus::Pen guidePen(ToGdip(pal.border, 85), 1.0f);
    g.DrawLine(&guidePen, x + 6.0f, y + h * 0.33f, x + w - 6.0f, y + h * 0.33f);
    g.DrawLine(&guidePen, x + 6.0f, y + h * 0.66f, x + w - 6.0f, y + h * 0.66f);

    if (count >= 2 && samples) {
        double maxV = 1024.0;
        for (size_t i = 0; i < count; ++i) maxV = std::max(maxV, samples[i]);

        std::vector<Gdiplus::PointF> pts(count);
        for (size_t i = 0; i < count; ++i) {
            float px = x + 4.0f + static_cast<float>(i) / static_cast<float>(count - 1) * (w - 8.0f);
            double norm = std::clamp(samples[i] / maxV, 0.0, 1.0);
            float py = y + h - 5.0f - static_cast<float>(norm) * (h - 10.0f);
            pts[i] = Gdiplus::PointF(px, py);
        }

        Gdiplus::GraphicsPath fillPath;
        fillPath.AddLines(pts.data(), static_cast<INT>(count));
        fillPath.AddLine(pts.back().X, pts.back().Y, pts.back().X, y + h - 3.0f);
        fillPath.AddLine(pts.back().X, y + h - 3.0f, pts.front().X, y + h - 3.0f);
        fillPath.CloseFigure();

        Gdiplus::LinearGradientBrush areaBr(
            Gdiplus::PointF(x, y + 2.0f),
            Gdiplus::PointF(x, y + h - 2.0f),
            ToGdip(pal.accent, 80),
            ToGdip(pal.accent, 8));
        g.FillPath(&areaBr, &fillPath);

        Gdiplus::Pen linePen(ToGdip(pal.accent), 1.8f);
        linePen.SetLineJoin(Gdiplus::LineJoinRound);
        g.DrawLines(&linePen, pts.data(), static_cast<INT>(count));

        if (samples[count - 1] > 1.0) {
            const auto& lastPt = pts.back();
            Gdiplus::SolidBrush glow(ToGdip(pal.accent, 85));
            g.FillEllipse(&glow, lastPt.X - 4.5f, lastPt.Y - 4.5f, 9.0f, 9.0f);
            Gdiplus::SolidBrush dot(ToGdip(pal.accent));
            g.FillEllipse(&dot, lastPt.X - 2.3f, lastPt.Y - 2.3f, 4.6f, 4.6f);
        }
    }

    Gdiplus::Pen bd(ToGdip(pal.border), 1.0f);
    StrokeRoundRect(g, bd, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 8.0f);
    mem.Flush();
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
