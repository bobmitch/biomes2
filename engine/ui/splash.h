#pragma once
// ---------------------------------------------------------------------------
// The loading screen before there is a renderer to draw it: the same wreath
// and word as game/ui/loading.rml, in the same places, painted by GDI into the
// bare window. It stands from the window's first moment to the first frame
// presented, and over the seconds between one process and the next. Keep its
// numbers those of loading.rml, or the picture jumps when the UI takes over.
// ---------------------------------------------------------------------------
#include "engine/ui/ornaments.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace engine {
namespace ui {

inline void paint_splash(HWND hwnd, HDC dc) {
    RECT cr;
    GetClientRect(hwnd, &cr);
    const int w = cr.right - cr.left, h = cr.bottom - cr.top;
    if (w < 1 || h < 1) return;
    FillRect(dc, &cr, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    const float dp = (std::max)(0.75f, float(h) / 1080.0f);   // ui.cpp's rule
    // Wreath 96 with 18 under it, then a line of 26 at RmlUi's 1.2.
    const float wreath = 96.0f * dp, line = 26.0f * 1.2f * dp;
    const float top = 0.5f * (float(h) - (wreath + 18.0f * dp + line));

    static std::vector<uint8_t> art;   // BGRX, tinted, over black
    static int aw = 0, ah = 0;
    static bool tried = false;
    if (!tried) {
        tried = true;
        std::string err;
        if (paint_ornament("game/data/ornaments.json", "wreath", art, aw, ah, err)) {
            const int tint[3] = {0x45, 0x8a, 0xb9};
            for (size_t i = 0; i + 3 < art.size(); i += 4) {
                const int a = art[i + 3];
                for (int k = 0; k < 3; ++k) art[i + size_t(k)] = uint8_t(a * tint[k] / 255);
                art[i + 3] = 0;
            }
        } else {
            art.clear();
        }
    }
    if (!art.empty()) {
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = aw;
        bi.bmiHeader.biHeight = -ah;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        const int d = int(wreath + 0.5f);
        StretchDIBits(dc, (w - d) / 2, int(top + 0.5f), d, d, 0, 0, aw, ah, art.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    }

    static const int added = AddFontResourceExA("game/ui/fonts/MarcellusSC-Regular.ttf", FR_PRIVATE, nullptr);
    (void)added;
    const HFONT font = CreateFontA(-int(26.0f * dp + 0.5f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE, "Marcellus SC");
    if (!font) return;
    const HGDIOBJ was = SelectObject(dc, font);
    SetTextCharacterExtra(dc, int(4.0f * dp + 0.5f));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0xcb, 0xbd, 0x9f));
    // Placed by hand: DrawText's centring leaves the letter spacing out.
    SIZE ext = {};
    GetTextExtentPoint32A(dc, "Loading", 7, &ext);
    TextOutA(dc, (w - ext.cx) / 2, int(top + wreath + 18.0f * dp + 0.5f * (line - float(ext.cy)) + 0.5f), "Loading", 7);
    SelectObject(dc, was);
    DeleteObject(font);
}

// The ornament and the font take a moment the first time: spent before the
// window is shown, or it opens black.
inline void prepare_splash(HWND hwnd) {
    const HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    paint_splash(hwnd, dc);
    DeleteDC(dc);
}

}  // namespace ui
}  // namespace engine
