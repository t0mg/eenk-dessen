#pragma once

#include <cstdint>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {
namespace neu {

// Single consistent horizontal gutter used across Library, Reader, and Menus
// (matches native eenk's 16px default margin while keeping dessen's one-gutter rule).
static constexpr int kGutter = 16;

// Crisp sharp-cornered neubrutalist frame: optional hard-offset solid black
// drop shadow, clean white interior, and pixel-exact border fills (using
// dsn_fill rather than thick dsn_line so desktop and CrossPoint match 1:1).
inline void drawBox(int x, int y, int w, int h, int borderW = 3, int shadowOff = 0) {
  if (w <= 0 || h <= 0) return;
  if (shadowOff > 0) {
    dsn_fill(x + shadowOff, y + shadowOff, w, h, DSN_BLACK);
  }
  dsn_fill(x, y, w, h, DSN_WHITE);
  if (borderW > 0) {
    const int b = (borderW * 2 > w) ? (w / 2) : ((borderW * 2 > h) ? (h / 2) : borderW);
    dsn_fill(x, y, w, b, DSN_BLACK);
    dsn_fill(x, y + h - b, w, b, DSN_BLACK);
    dsn_fill(x, y, b, h, DSN_BLACK);
    dsn_fill(x + w - b, y, b, h, DSN_BLACK);
  }
}

// Standard dessen 3-stroke 3px back arrow registered with dsn_back_button().
inline void drawBackArrow(int barX, int barY, int barH) {
  const int midY = barY + barH / 2;
  dsn_line(barX, midY, barX + 12, midY - 9, 3, DSN_BLACK);
  dsn_line(barX, midY, barX + 12, midY + 9, 3, DSN_BLACK);
  dsn_line(barX + 2, midY, barX + 20, midY, 3, DSN_BLACK);
  dsn_back_button(0, 0, barX + 44, barY + barH);
}

// 14x7 filled downward / upward triangles (matches eenk's GfxRenderer::drawDownTriangleIcon).
static constexpr uint8_t kDownTriangle14x7[14] = {
    0xFF, 0xFC,
    0x7F, 0xF8,
    0x3F, 0xF0,
    0x1F, 0xE0,
    0x0F, 0xC0,
    0x07, 0x80,
    0x03, 0x00,
};

static constexpr uint8_t kUpTriangle14x7[14] = {
    0x03, 0x00,
    0x07, 0x80,
    0x0F, 0xC0,
    0x1F, 0xE0,
    0x3F, 0xF0,
    0x7F, 0xF8,
    0xFF, 0xFC,
};

// 6x11 filled right-pointing selection triangle (matches eenk's drawTriangleIcon).
static constexpr uint8_t kRightTriangle8x11[11] = {
    0x80,
    0xC0,
    0xE0,
    0xF0,
    0xF8,
    0xFC,
    0xF8,
    0xF0,
    0xE0,
    0xC0,
    0x80,
};

// 14x14 crisp floppy-disk icon for saved/in-progress stories in the Library.
static constexpr uint8_t kSaveIcon14x14[28] = {
    0xFF, 0xE0,
    0xCF, 0x70,
    0xCF, 0x78,
    0xCF, 0x4C,
    0xCF, 0xCC,
    0xC0, 0x0C,
    0xDF, 0xEC,
    0xD0, 0x2C,
    0xD7, 0xAC,
    0xD0, 0x2C,
    0xD7, 0xAC,
    0xD0, 0x2C,
    0xDF, 0xEC,
    0xFF, 0xFC,
};

inline void drawDownTriangle(int centerX, int y, int color = DSN_BLACK) {
  dsn_bitmap(centerX - 7, y, 14, 7, kDownTriangle14x7, sizeof(kDownTriangle14x7),
             14, 7, DSN_BITMAP_BW, DSN_BITMAP_CENTER, color, 0);
}

inline void drawUpTriangle(int centerX, int y, int color = DSN_BLACK) {
  dsn_bitmap(centerX - 7, y, 14, 7, kUpTriangle14x7, sizeof(kUpTriangle14x7),
             14, 7, DSN_BITMAP_BW, DSN_BITMAP_CENTER, color, 0);
}

inline void drawRightTriangle(int x, int centerY, int color = DSN_WHITE) {
  dsn_bitmap(x, centerY - 5, 8, 11, kRightTriangle8x11, sizeof(kRightTriangle8x11),
             8, 11, DSN_BITMAP_BW, DSN_BITMAP_CENTER, color, 0);
}

inline void drawSaveIcon(int x, int y, int color = DSN_BLACK) {
  dsn_bitmap(x, y, 14, 14, kSaveIcon14x14, sizeof(kSaveIcon14x14),
             14, 14, DSN_BITMAP_BW, DSN_BITMAP_CENTER, color, 0);
}

}  // namespace neu
}  // namespace eenk_dsn
