#include "HelpModal.h"
#include "EenkQr.h"

#include <algorithm>
#include <string>
#include <vector>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

namespace {

int measureSmallW(const std::string& s, int flags = 0) {
  if (s.empty()) return 0;
  const int len = std::min(199, static_cast<int>(s.size()));
  return static_cast<int>(dsn_measure_text(s.c_str(), len, DSN_FONT_SMALL, flags) >> 16);
}

std::vector<std::string> wrapSmallParagraph(const std::string& text, int maxW) {
  std::vector<std::string> lines;
  if (text.empty() || maxW <= 0) return lines;

  std::string cur;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && text[i] == ' ') ++i;
    size_t j = i;
    while (j < text.size() && text[j] != ' ') ++j;
    if (j == i) break;
    std::string word = text.substr(i, j - i);
    i = j;

    std::string cand = cur.empty() ? word : (cur + " " + word);
    if (!cur.empty() && measureSmallW(cand) > maxW) {
      lines.push_back(std::move(cur));
      cur = std::move(word);
    } else {
      cur = std::move(cand);
    }
  }
  if (!cur.empty()) lines.push_back(std::move(cur));
  return lines;
}

void drawSmallCentered(int x, int y, int w, int h, const std::string& s, int flags = 0) {
  if (s.empty() || w <= 0 || h <= 0) return;
  const int len = std::min(199, static_cast<int>(s.size()));
  dsn_text_box(x, y, w, h, s.c_str(), len, DSN_FONT_SMALL, DSN_ALIGN_CENTER, 1, flags);
}

}  // namespace

void runHelpModal(const dsn_device_info& dev, neu::ModalBounds& bounds) {
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int lineStep = smallH + 3;
  const int baseW = std::min(static_cast<int>(dev.width) - neu::kGutter * 2 - neu::kModalShadow, 400);
  const int textW = std::max(baseW, bounds.minW) - neu::kModalBorder * 2 - 36;

  const auto p1 = wrapSmallParagraph(
      "eenk plays Ink interactive fiction stories on your e-reader.", textW);
  const auto p2 = wrapSmallParagraph(
      "Install stories from the built-in Story Catalog over Wi-Fi, or upload .eenk packages in CrossPoint's File Manager.",
      textW);
  const auto p3 = wrapSmallParagraph(
      "Browse more stories or write your own with eenky:", textW);

  // 4x exact integer scaling of 29x29 Version 3-M QR -> 116x116 sharp modules
  // with clean white quiet zone around it.
  constexpr int kQrScale = 4;
  constexpr int kQrDrawSize = kEenkQrSize * kQrScale;  // 116 px
  constexpr int kQrQuiet = 10;

  const int para1H = static_cast<int>(p1.size()) * lineStep;
  const int para2H = static_cast<int>(p2.size()) * lineStep;
  const int para3H = static_cast<int>(p3.size()) * lineStep;
  const int contentH = 8 + para1H + 8 + para2H + 8 + para3H + 8 + kQrQuiet + kQrDrawSize + kQrQuiet + smallH + 8;

  const neu::ModalRect modal =
      neu::drawCenteredModalFrame(dev, baseW, contentH, bounds, "About & Help");

  int y = modal.innerY + 8;
  const int padX = modal.innerX + 18;
  const int padW = modal.innerW - 36;

  for (const auto& l : p1) {
    drawSmallCentered(padX, y, padW, smallH, l, DSN_TEXT_BOLD);
    y += lineStep;
  }
  y += 8;
  for (const auto& l : p2) {
    drawSmallCentered(padX, y, padW, smallH, l, 0);
    y += lineStep;
  }
  y += 8;
  for (const auto& l : p3) {
    drawSmallCentered(padX, y, padW, smallH, l, 0);
    y += lineStep;
  }

  y += 8 + kQrQuiet;
  const int qrX = modal.innerX + (modal.innerW - kQrDrawSize) / 2;
  dsn_bitmap(qrX, y, kQrDrawSize, kQrDrawSize,
             kEenkQrBitmap, static_cast<int>(sizeof(kEenkQrBitmap)),
             kEenkQrSize, kEenkQrSize,
             DSN_BITMAP_BW, DSN_BITMAP_STRETCH, DSN_BLACK, 0);

  y += kQrDrawSize + kQrQuiet;
  drawSmallCentered(padX, y, padW, smallH, "https://t0mg.github.io/eenk/", DSN_TEXT_BOLD);

  static const char kHints[] = "Back\nClose\n\n";
  dsn_button_hints(kHints, static_cast<int>(sizeof(kHints) - 1));
  dsn_refresh();

  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK || type == DSN_EV_CONFIRM) return;
    if (type == DSN_EV_TAP) {
      const int tx = static_cast<int>(DSN_EV_X(ev));
      const int ty = static_cast<int>(DSN_EV_Y(ev));
      if (!modal.contains(tx, ty)) return;
    }
  }
}

}  // namespace eenk_dsn
