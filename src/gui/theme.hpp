#pragma once

#include "models.hpp"
#include <windows.h>
#include <string>

namespace turbodm::gui {

struct ThemePalette {
    bool isDark = true;
    COLORREF bgPrimary = RGB(15, 19, 30);
    COLORREF bgSecondary = RGB(20, 26, 40);
    COLORREF bgSurface = RGB(25, 33, 51);
    COLORREF bgInput = RGB(18, 24, 38);
    COLORREF bgHover = RGB(38, 49, 74);
    COLORREF toolbarBg = RGB(19, 25, 39);
    COLORREF border = RGB(44, 56, 82);
    COLORREF divider = RGB(35, 45, 68);
    COLORREF cardBg = RGB(23, 30, 47);
    COLORREF accent = RGB(56, 189, 248);
    COLORREF accentSecondary = RGB(139, 92, 246);
    COLORREF accentHover = RGB(14, 165, 233);
    COLORREF success = RGB(52, 211, 153);
    COLORREF warning = RGB(251, 191, 36);
    COLORREF danger = RGB(248, 113, 113);
    COLORREF textPrimary = RGB(248, 250, 252);
    COLORREF textSecondary = RGB(148, 163, 184);
    COLORREF pillTextOnAccent = RGB(255, 255, 255);
    COLORREF gridRowAlt = RGB(22, 29, 45);
    COLORREF selectionBg = RGB(30, 58, 95);
};

ThemePalette GetPalette(AppTheme theme);

class ThemeResources {
public:
    ~ThemeResources();

    void Update(AppTheme theme, UINT dpi);

    const ThemePalette& Palette() const { return palette_; }
    HBRUSH BrushPrimary() const { return brPrimary_; }
    HBRUSH BrushSecondary() const { return brSecondary_; }
    HBRUSH BrushSurface() const { return brSurface_; }
    HBRUSH BrushInput() const { return brInput_; }
    HBRUSH BrushCard() const { return brCard_; }
    HFONT FontNormal() const { return fontNormal_; }
    HFONT FontBold() const { return fontBold_; }
    HFONT FontSmall() const { return fontSmall_; }
    HFONT FontMono() const { return fontMono_; }
    HFONT FontTitle() const { return fontTitle_; }

private:
    void Destroy();

    ThemePalette palette_;
    HBRUSH brPrimary_ = nullptr;
    HBRUSH brSecondary_ = nullptr;
    HBRUSH brSurface_ = nullptr;
    HBRUSH brInput_ = nullptr;
    HBRUSH brCard_ = nullptr;
    HFONT fontNormal_ = nullptr;
    HFONT fontBold_ = nullptr;
    HFONT fontSmall_ = nullptr;
    HFONT fontMono_ = nullptr;
    HFONT fontTitle_ = nullptr;
};

void InitGdiPlusOnce();
void ShutdownGdiPlusOnce();

void AttachHoverSubclass(HWND ctrl);
bool IsControlHovered(HWND ctrl);

enum class ToolbarIcon {
    Add = 0,
    Start,
    Pause,
    StopAll,
    Delete,
    Extension,
    Tools,
    Settings
};

void DrawRoundedCard(HDC hdc, RECT rc, COLORREF fill, COLORREF border, float radius = 8.0f, float borderWidth = 1.0f);
void DrawModernButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, bool isAccent, HFONT font, COLORREF parentBg = CLR_INVALID);
void DrawToolbarIconButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, ToolbarIcon icon, const wchar_t* label, HFONT font);
void DrawThemeToggleButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, const wchar_t* label, HFONT font);
void DrawPillTabButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, bool active, HFONT font);
void DrawSegmentedProgressBar(HDC hdc, RECT rc, const DownloadItem& item, const ThemePalette& pal);
void DrawStatusBadge(HDC hdc, RECT rc, const std::wstring& text, DownloadStatus status, const ThemePalette& pal, HFONT font);
void DrawCategoryDot(HDC hdc, RECT rc, DownloadCategory cat, const ThemePalette& pal);
void DrawBandwidthSparkline(HDC hdc, RECT rc, const double* samples, size_t count, const ThemePalette& pal);
void ApplyControlDarkTheme(HWND ctrl, const ThemePalette& pal);

} // namespace turbodm::gui
