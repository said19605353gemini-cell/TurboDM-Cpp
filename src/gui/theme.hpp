#pragma once

#include "models.hpp"
#include <windows.h>
#include <string>

namespace turbodm::gui {

struct ThemePalette {
    bool isDark = true;
    COLORREF bgPrimary = RGB(15, 23, 42);
    COLORREF bgSecondary = RGB(20, 30, 50);
    COLORREF bgSurface = RGB(30, 41, 59);
    COLORREF bgInput = RGB(24, 34, 54);
    COLORREF bgHover = RGB(51, 65, 85);
    COLORREF toolbarBg = RGB(19, 28, 49);
    COLORREF border = RGB(51, 65, 85);
    COLORREF accent = RGB(56, 189, 248);
    COLORREF accentHover = RGB(14, 165, 233);
    COLORREF success = RGB(16, 185, 129);
    COLORREF warning = RGB(245, 158, 11);
    COLORREF danger = RGB(239, 68, 68);
    COLORREF textPrimary = RGB(248, 250, 252);
    COLORREF textSecondary = RGB(148, 163, 184);
    COLORREF gridRowAlt = RGB(24, 35, 57);
    COLORREF selectionBg = RGB(14, 116, 144);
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
    HFONT fontNormal_ = nullptr;
    HFONT fontBold_ = nullptr;
    HFONT fontSmall_ = nullptr;
    HFONT fontMono_ = nullptr;
    HFONT fontTitle_ = nullptr;
};

void InitGdiPlusOnce();
void ShutdownGdiPlusOnce();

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

void DrawModernButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, bool isAccent, HFONT font);
void DrawToolbarIconButton(const DRAWITEMSTRUCT* dis, const ThemePalette& pal, ToolbarIcon icon, const wchar_t* label, HFONT font);
void DrawSegmentedProgressBar(HDC hdc, RECT rc, const DownloadItem& item, const ThemePalette& pal);
void DrawBandwidthSparkline(HDC hdc, RECT rc, const double* samples, size_t count, const ThemePalette& pal);
void ApplyControlDarkTheme(HWND ctrl, const ThemePalette& pal);

} // namespace turbodm::gui
