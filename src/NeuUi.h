#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "i18n/I18n.h"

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
    len = std::snprintf(label, sizeof(label), i18n::tr(StrId::BATTERY_CHARGING_FMT), pct);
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
  int topBarH = 0;                   // Reserved crisp top status bar height
  const char* topBarTitle = nullptr; // If non-null, draw black eenk status bar + battery at y=0
  const char* topBarMeta = nullptr;  // Optional right-aligned metadata (e.g. Z-machine score/turns)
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
      int rightEdge = w - kGutter - battW - (battW > 0 ? 14 : 0);
      const int titleX = kGutter + 32;
      if (bounds.topBarMeta != nullptr && bounds.topBarMeta[0]) {
        const int mlen = std::min(199, static_cast<int>(std::strlen(bounds.topBarMeta)));
        const int metaW = static_cast<int>(dsn_measure_text(bounds.topBarMeta, mlen,
                                                            DSN_FONT_SMALL, DSN_TEXT_INVERTED) >>
                                           16) +
                          6;
        const int clampedW = std::min(metaW, std::max(0, rightEdge - titleX - 48));
        if (clampedW > 0) {
          const int smallH = dsn_line_height(DSN_FONT_SMALL);
          dsn_text_box(rightEdge - clampedW, 8 + (barH - smallH) / 2, clampedW, smallH,
                       bounds.topBarMeta, mlen, DSN_FONT_SMALL, DSN_ALIGN_RIGHT, 1,
                       DSN_TEXT_INVERTED);
          rightEdge -= clampedW + 12;
        }
      }
      const int titleMaxW = std::max(40, rightEdge - titleX);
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

inline std::string utf8Upper(const char* s) {
  return i18n::toUpperCopy(s);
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

  const std::string upper = utf8Upper(title ? title : "");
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

// Draw the shared centered neubrutalist loading card used by both StoryPlayer
// (Ink) and ZStoryPlayer (Z-machine): clears panel white, draws solid black
// title header + status message below, and refreshes immediately.
inline void drawLoadingCard(const dsn_device_info& dev, const std::string& title,
                            const char* subtitle) {
  const int w = dev.width;
  const int h = dev.height;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);

  dsn_set_clip(0, 0, -1, -1);
  dsn_back_button(0, 0, 0, 0);
  dsn_clear();

  constexpr int kBorder = 4;
  constexpr int kShadow = 8;
  const int cardW = std::min(w - kGutter * 2 - kShadow, 380);
  const int hdrH = bodyH + 24;
  const int botH = smallH + 28;
  const int cardH = hdrH + botH + kBorder;
  const int cardX = (w - cardW - kShadow) / 2;
  const int cardY = (h - cardH - kShadow) / 2;

  drawBox(cardX, cardY, cardW, cardH, kBorder, kShadow);
  dsn_fill(cardX, cardY, cardW, hdrH, DSN_BLACK);
  const std::string upper = utf8Upper(title.c_str());
  const int titleLen = std::min(199, static_cast<int>(upper.size()));
  if (titleLen > 0) {
    dsn_text_box(cardX + 16, cardY, cardW - 32, hdrH, upper.c_str(), titleLen,
                 DSN_FONT_BODY, DSN_ALIGN_CENTER, 1, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
  }
  if (subtitle && subtitle[0]) {
    const int subLen = std::min(199, static_cast<int>(std::strlen(subtitle)));
    dsn_text_box(cardX + 16, cardY + hdrH, cardW - 32, botH, subtitle, subLen,
                 DSN_FONT_SMALL, DSN_ALIGN_CENTER, 1, 0);
  }
  dsn_refresh();
}

// Shared centered neubrutalist confirmation modal used by both StoryPlayer and
// ZStoryPlayer (two equal Cancel / Confirm buttons, safe default = Cancel).
inline bool runConfirmDialog(const dsn_device_info& dev, const char* title,
                             const std::string& message, const char* confirmLabel,
                             ModalBounds& bounds) {
  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int baseW = std::min(w - kGutter * 2 - kModalShadow, 400);
  const int wrapW = std::max(baseW, bounds.minW) - kModalBorder * 2 - 32;
  const int lineStep = bodyH + 4;

  auto measureBodyW = [](const std::string& s) -> int {
    if (s.empty()) return 0;
    const int len = std::min(199, static_cast<int>(s.size()));
    return static_cast<int>(dsn_measure_text(s.c_str(), len, DSN_FONT_BODY, 0) >> 16);
  };

  std::vector<std::string> msgLines;
  size_t pos = 0;
  while (pos <= message.size()) {
    const size_t nl = message.find('\n', pos);
    std::string para = (nl == std::string::npos) ? message.substr(pos)
                                                 : message.substr(pos, nl - pos);
    if (para.empty()) {
      msgLines.emplace_back();
    } else {
      std::string cur;
      size_t i = 0;
      while (i < para.size()) {
        while (i < para.size() && para[i] == ' ') ++i;
        size_t j = i;
        while (j < para.size() && para[j] != ' ') ++j;
        if (j > i) {
          std::string tok = para.substr(i, j - i);
          std::string cand = cur.empty() ? tok : (cur + " " + tok);
          if (!cur.empty() && measureBodyW(cand) > wrapW) {
            msgLines.push_back(std::move(cur));
            cur = std::move(tok);
          } else {
            cur = std::move(cand);
          }
        }
        i = j;
      }
      if (!cur.empty()) msgLines.push_back(std::move(cur));
    }
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }

  int msgH = 0;
  for (const auto& ml : msgLines) {
    msgH += ml.empty() ? (bodyH / 2) : lineStep;
  }
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int footH = std::max(58, bodyH + 26);
  const int contentH = 20 + msgH + 20 + footH;

  struct BtnRect {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const {
      return px >= x && px < x + w && py >= y && py < y + h;
    }
  };

  const std::string cancelUpper = utf8Upper(i18n::tr(StrId::BTN_CANCEL));
  const std::string confirmUpper =
      utf8Upper(confirmLabel ? confirmLabel : i18n::tr(StrId::BTN_CONFIRM));

  int sel = 0;  // Default to Cancel (safe)
  ModalRect modal{};
  BtnRect cancelRect{};
  BtnRect confirmRect{};

  auto drawDlg = [&]() {
    modal = drawCenteredModalFrame(dev, baseW, contentH, bounds,
                                   title ? title : i18n::tr(StrId::BTN_CONFIRM));
    const int innerPadW = modal.innerW - 32;
    const int footY = modal.y + modal.h - footH;
    const int halfW = modal.w / 2;
    cancelRect = {modal.x, footY, halfW, footH};
    confirmRect = {modal.x + halfW, footY, modal.w - halfW, footH};

    const int msgAreaH = std::max(0, (footY - 10) - (modal.innerY + 10));
    int ty = modal.innerY + 10 + std::max(0, (msgAreaH - msgH) / 2);
    for (const auto& ml : msgLines) {
      if (ty + bodyH > footY - 8) break;
      if (ml.empty()) {
        ty += bodyH / 2;
      } else {
        const int len = std::min(199, static_cast<int>(ml.size()));
        dsn_text_box(modal.innerX + 16, ty, innerPadW, bodyH, ml.c_str(), len,
                     DSN_FONT_BODY, DSN_ALIGN_CENTER, 1, 0);
        ty += lineStep;
      }
    }

    // Native eenk black action footer bar attached to bottom of modal; focused choice
    // wears the signature white rounded pill, unfocused choice is bold white on black.
    dsn_fill(modal.x, footY, modal.w, footH, DSN_BLACK);
    const int pillH = std::max(smallH + 10, std::min(footH - 20, 38));
    const int pillR = pillH / 2;
    const int pillY = footY + (footH - pillH) / 2;

    auto drawAction = [&](const BtnRect& r, const std::string& label, bool isSel) {
      const int len = std::min(199, static_cast<int>(label.size()));
      if (isSel) {
        const int pillW = std::max(pillH + 16, r.w - 24);
        const int px = r.x + (r.w - pillW) / 2;
        dsn_fill_round(px, pillY, pillW, pillH, DSN_WHITE, pillR, DSN_CORNERS_ALL);
        if (len > 0) {
          const int padX = std::max(8, pillR / 2);
          dsn_text_box(px + padX, pillY, std::max(1, pillW - padX * 2), pillH,
                       label.c_str(), len, DSN_FONT_SMALL, DSN_ALIGN_CENTER, 1, DSN_TEXT_BOLD);
        }
      } else if (len > 0) {
        dsn_text_box(r.x + 8, r.y, r.w - 16, r.h, label.c_str(), len, DSN_FONT_SMALL,
                     DSN_ALIGN_CENTER, 1, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
      }
    };

    drawAction(cancelRect, cancelUpper, sel == 0);
    drawAction(confirmRect, confirmUpper, sel == 1);

    const char* hints = i18n::tr(StrId::HINT_CONFIRM);
    dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    dsn_refresh();
  };

  drawDlg();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) return false;
    if (type == DSN_EV_PREV && sel != 0) {
      sel = 0;
      drawDlg();
    } else if (type == DSN_EV_NEXT && sel != 1) {
      sel = 1;
      drawDlg();
    } else if (type == DSN_EV_CONFIRM) {
      return sel == 1;
    } else if (type == DSN_EV_TAP) {
      const int tx = static_cast<int>(DSN_EV_X(ev));
      const int ty = static_cast<int>(DSN_EV_Y(ev));
      if (!modal.contains(tx, ty)) return false;
      if (cancelRect.contains(tx, ty)) return false;
      if (confirmRect.contains(tx, ty)) return true;
    }
  }
}

}  // namespace neu
}  // namespace eenk_dsn
