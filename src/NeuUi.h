#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {
namespace neu {

// Single consistent horizontal gutter used across Library, Reader, and Menus
// (matches native eenk's 16px default margin while keeping dessen's one-gutter rule).
static constexpr int kGutter = 16;
static constexpr int kModalBorder = 4;
static constexpr int kModalShadow = 8;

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
inline void drawBackArrow(int barX, int barY, int barH, int color = DSN_BLACK,
                          bool registerFullCorner = true) {
  const int midY = barY + barH / 2;
  dsn_line(barX, midY, barX + 12, midY - 9, 3, color);
  dsn_line(barX, midY, barX + 12, midY + 9, 3, color);
  dsn_line(barX + 2, midY, barX + 20, midY, 3, color);
  if (registerFullCorner) {
    dsn_back_button(0, 0, barX + 44, barY + barH);
  } else {
    dsn_back_button(std::max(0, barX - 14), std::max(0, barY), 56, barH);
  }
}

// Crisp 3-bar hamburger menu icon (matches StoryPlayer's top bar).
inline void drawMenuIcon(int x, int barY, int barH, int color = DSN_BLACK) {
  const int midY = barY + barH / 2;
  dsn_fill(x, midY - 8, 22, 3, color);
  dsn_fill(x, midY - 1, 22, 3, color);
  dsn_fill(x, midY + 6, 22, 3, color);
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

// High-contrast neubrutalist primary CTA button: hard offset shadow, 4px black
// frame, crisp 3px white inset border, and solid black core with white bold text.
inline void drawPrimaryButton(int x, int y, int w, int h, const char* label,
                              int shadowOff = 6) {
  if (w <= 20 || h <= 20 || !label) return;
  drawBox(x, y, w, h, 4, shadowOff);
  dsn_fill(x + 7, y + 7, w - 14, h - 14, DSN_BLACK);
  drawRightTriangle(x + 18, y + h / 2, DSN_WHITE);
  const int len = std::min(199, static_cast<int>(std::strlen(label)));
  dsn_text_box(x + 34, y + 7, w - 48, h - 14, label, len,
               DSN_FONT_BODY, DSN_ALIGN_CENTER, 1, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
}

// Neubrutalist battery widget matching eenk's BatteryWidget (solid body + nub,
// right-side depletion cutout, and "%d%%" / "CHRG %d%%" label to its left).
// Right-aligned to `rightX` and vertically centered in [barY, barY + barH).
// Returns total horizontal pixels consumed (0 if dsn_battery() is unavailable).
inline int drawBatteryWidget(int rightX, int barY, int barH, bool inverted = false) {
  const int raw = dsn_battery();
  if (raw < 0) return 0;

  int pct = raw & 0xFF;
  if (pct > 100) pct = 100;
  const int pwr = (raw >> 8) & 0xFF;
  const bool charging = (pwr == DSN_PWR_CHARGING || pwr == DSN_PWR_EXTERNAL);

  constexpr int kBodyW = 28;
  constexpr int kBodyH = 14;
  constexpr int kStemW = 3;
  constexpr int kPad = 2;
  constexpr int kIconW = kBodyW + kStemW;
  constexpr int kGap = 6;

  const int fg = inverted ? DSN_WHITE : DSN_BLACK;
  const int bg = inverted ? DSN_BLACK : DSN_WHITE;
  const int iconX = rightX - kIconW;
  const int iconY = barY + (barH - kBodyH) / 2;

  // Solid battery shell + positive terminal nub.
  dsn_fill(iconX, iconY, kBodyW, kBodyH, fg);
  dsn_fill(iconX + kBodyW, iconY + 4, kStemW, kBodyH - 8, fg);

  // Depleted cutout from right edge inward.
  const int innerW = kBodyW - kPad * 2;
  const int deplW = (innerW * (100 - pct)) / 100;
  if (deplW > 0) {
    dsn_fill(iconX + kBodyW - kPad - deplW, iconY + kPad, deplW, kBodyH - kPad * 2, bg);
  }

  char label[24];
  int len = 0;
  if (charging) {
    len = std::snprintf(label, sizeof(label), "CHRG %d%%", pct);
  } else {
    len = std::snprintf(label, sizeof(label), "%d%%", pct);
  }
  if (len <= 0) return kIconW;

  const int textFlags = DSN_TEXT_BOLD | (inverted ? DSN_TEXT_INVERTED : 0);
  const int measuredW = static_cast<int>(dsn_measure_text(label, len, DSN_FONT_SMALL, textFlags) >> 16);
  const int labelW = std::max(measuredW + 6, 36);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int labelX = iconX - kGap - labelW;
  dsn_text_box(labelX, barY + (barH - smallH) / 2, labelW, smallH,
               label, len, DSN_FONT_SMALL, DSN_ALIGN_RIGHT, 1, textFlags);

  return kIconW + kGap + labelW;
}

// 50% white 2x2 halftone washout over the live framebuffer (matches eenk's
// GfxRenderer::fillHalftoneRect(..., false) and works identically on both
// desktop DisplayTarget and CrossPoint GfxRendererTarget via DSN_WHITE bitmap).
inline void drawHalftoneBackdrop(int w, int h, int startY = 0) {
  if (w <= 0 || h <= startY) return;
  if (startY < 0) startY = 0;
  constexpr int kStripH = 32;  // Multiple of 4 so pattern aligns seamlessly across strips
  const int stride = (w + 7) / 8;
  std::vector<uint8_t> strip(static_cast<size_t>(stride) * kStripH);
  for (int r = 0; r < kStripH; ++r) {
    const uint8_t pat = (((startY + r) % 4) < 2) ? 0xCCu : 0x33u;
    std::memset(strip.data() + r * stride, pat, static_cast<size_t>(stride));
  }
  for (int y = startY; y < h; y += kStripH) {
    const int sh = std::min(kStripH, h - y);
    dsn_bitmap(0, y, w, sh, strip.data(), sh * stride, w, sh,
               DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_WHITE, 0);
  }
}

// Shared monotone modal state passed across nested submenus (Story Menu ->
// Rewind to... / Settings / Confirm). Once expanded by a taller submenu, the
// modal never shrinks back while open, preventing stale edges on the halftoned
// background without ever needing to redraw the backdrop.
struct ModalBounds {
  int minW = 0;
  int minH = 0;
  int topBarH = 0;                  // Reserved crisp top status bar height
  const char* topBarTitle = nullptr; // If non-null, draw black eenk status bar + battery at y=0
  bool halftoneDrawn = false;
};

struct ModalRect {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  int hdrH = 0;
  int innerX = 0;
  int innerY = 0;
  int innerW = 0;

  bool contains(int px, int py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
};

inline void ensureHalftoneBackdrop(ModalBounds& bounds, int w, int h) {
  if (!bounds.halftoneDrawn) {
    dsn_set_clip(0, 0, -1, -1);
    if (bounds.topBarTitle != nullptr) {
      const int bodyH = dsn_line_height(DSN_FONT_BODY);
      const int barH = bodyH + 16;
      const int topH = std::max(bounds.topBarH, 8 + barH + 1);
      bounds.topBarH = topH;
      // Crisp solid black eenk menu status bar: title aligned pixel-for-pixel
      // with the Story/Library header (x = kGutter + 32, y = 8, h = barH) and
      // white-on-black battery widget on the right.
      dsn_fill(0, 0, w, topH, DSN_BLACK);
      const int battW = drawBatteryWidget(w - kGutter, 8, barH, /*inverted=*/true);
      const int titleX = kGutter + 32;
      const int titleMaxW = std::max(40, (w - kGutter - battW - (battW > 0 ? 12 : 0)) - titleX);
      const int tlen = std::min(199, static_cast<int>(std::strlen(bounds.topBarTitle)));
      if (tlen > 0) {
        dsn_text_box(titleX, 8, titleMaxW, barH, bounds.topBarTitle, tlen,
                     DSN_FONT_BODY, DSN_ALIGN_LEFT, 1, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
      }
      drawHalftoneBackdrop(w, h, topH);
    } else {
      drawHalftoneBackdrop(w, h, bounds.topBarH);
    }
    bounds.halftoneDrawn = true;
  }
}

inline int roundUpEven(int v) {
  return (v & 1) ? (v + 1) : v;
}

inline std::string asciiUpper(const char* s) {
  std::string out;
  if (!s) return out;
  while (*s) {
    char c = *s++;
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - ('a' - 'A'));
    out.push_back(c);
  }
  return out;
}

// Draw a centered neubrutalist modal frame with a solid black header band,
// white uppercase title, left-side white back arrow (visible way out), and
// optional right-aligned header badge (e.g. "1 / 2"). Grows `bounds`
// monotonically so nested submenus never shrink back over the halftone.
inline ModalRect drawCenteredModalFrame(const dsn_device_info& dev, int baseW, int contentH,
                                        ModalBounds& bounds, const char* title,
                                        const char* rightBadge = nullptr) {
  const int w = dev.width;
  const int availH = dev.height - static_cast<int>(dev.hint_height);
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int hdrH = bodyH + 24;

  ensureHalftoneBackdrop(bounds, dev.width, dev.height);

  const int areaTop = bounds.topBarH;
  const int areaH = std::max(hdrH + 80, availH - areaTop);
  const int maxW = std::max(200, (w - kGutter * 2 - kModalShadow) & ~1);
  const int maxH = std::max(hdrH + 64, (areaH - 24 - kModalShadow) & ~1);

  int dlgW = roundUpEven(std::max(baseW, bounds.minW));
  if (dlgW > maxW) dlgW = maxW;
  // 4px white gap below the black title bar (and matching bottom padding) keeps
  // selected rows cleanly framed inside the modal border.
  constexpr int kHeaderGap = 4;
  constexpr int kFooterGap = 4;
  int dlgH = roundUpEven(std::max(hdrH + kHeaderGap + contentH + kFooterGap + kModalBorder, bounds.minH));
  if (dlgH > maxH) dlgH = maxH;

  bounds.minW = std::max(bounds.minW, dlgW);
  bounds.minH = std::max(bounds.minH, dlgH);

  ModalRect r;
  r.w = dlgW;
  r.h = dlgH;
  r.x = (w - dlgW - kModalShadow) / 2;
  r.y = areaTop + std::max(8, (areaH - dlgH - kModalShadow) / 2);
  r.hdrH = hdrH;
  r.innerX = r.x + kModalBorder;
  r.innerY = r.y + hdrH + kHeaderGap;
  r.innerW = r.w - kModalBorder * 2;

  dsn_set_clip(0, 0, -1, -1);
  drawBox(r.x, r.y, r.w, r.h, kModalBorder, kModalShadow);
  dsn_fill(r.x, r.y, r.w, hdrH, DSN_BLACK);

  // White back arrow inside the black header bar (dessen visible way out).
  drawBackArrow(r.x + 14, r.y, hdrH, DSN_WHITE, /*registerFullCorner=*/false);

  const std::string upper = asciiUpper(title ? title : "");
  const int titleInset = (rightBadge && rightBadge[0]) ? 58 : 44;
  if (!upper.empty() && r.w > titleInset * 2) {
    dsn_text_box(r.x + titleInset, r.y, r.w - titleInset * 2, hdrH,
                 upper.c_str(), static_cast<int>(upper.size()),
                 DSN_FONT_BODY, DSN_ALIGN_CENTER, 1, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
  }

  if (rightBadge && rightBadge[0]) {
    const int badgeLen = static_cast<int>(std::strlen(rightBadge));
    dsn_text_box(r.x + r.w - 60, r.y + (hdrH - smallH) / 2, 48, smallH,
                 rightBadge, badgeLen, DSN_FONT_SMALL, DSN_ALIGN_RIGHT, 1, DSN_TEXT_INVERTED);
  }

  return r;
}

}  // namespace neu
}  // namespace eenk_dsn
