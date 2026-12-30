#include "ZStoryPlayer.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "DessenFs.h"
#include "PerfLog.h"
#include "SettingsModal.h"
#include "i18n/I18n.h"

namespace eenk_dsn {
namespace {

std::string parentDir(const std::string& path) {
  size_t slash = path.find_last_of('/');
  if (slash == std::string::npos || slash == 0) return "/";
  return path.substr(0, slash);
}

std::string stemTitle(const std::string& path) {
  size_t slash = path.find_last_of('/');
  std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
  size_t dot = base.find_last_of('.');
  if (dot != std::string::npos) base.resize(dot);
  for (char& c : base) {
    if (c == '_' || c == '-') c = ' ';
  }
  if (!base.empty()) {
    base[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(base[0])));
  }
  return base.empty() ? std::string("Story") : base;
}

std::string trimCopy(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

// Sanitize a value for dsn_describe (printable ASCII, no newlines; folds UTF-8 accents cleanly).
std::string descSafe(const std::string& s, size_t maxLen = 90) {
  std::string out;
  out.reserve(std::min(s.size(), maxLen));
  bool hasNonAscii = false;
  for (unsigned char u : s) {
    if (u >= 0x80u) { hasNonAscii = true; break; }
  }
  const std::string folded = hasNonAscii ? eenk::ZLexicon::foldAsciiLower(s) : s;
  for (char c : folded) {
    if (out.size() >= maxLen) break;
    unsigned char u = static_cast<unsigned char>(c);
    if (u >= 0x20 && u < 0x7F) out.push_back(c);
    else if (c == '\n' || c == '\t') out.push_back(' ');
  }
  return out;
}

void drawTextOneLine(int x, int y, int w, int h, const std::string& s,
                     int font, int align, int flags) {
  if (w <= 0 || h <= 0 || s.empty()) return;
  int len = std::min<int>(199, static_cast<int>(s.size()));
  dsn_text_box(x, y, w, h, s.c_str(), len, font, align, 1, flags);
}

int measureNativeTextW(const std::string& s, int font, int flags) {
  if (s.empty()) return 0;
  int len = std::min<int>(199, static_cast<int>(s.size()));
  return static_cast<int>(dsn_measure_text(s.c_str(), len, font, flags) >> 16);
}

// Crisp 20x14 1-bit backspace tag icon ([⌫], sharp corners, never ellipsizes).
static constexpr uint8_t kBackspaceIcon20x14[42] = {
    0x03, 0xFF, 0xF0,
    0x07, 0xFF, 0xF0,
    0x0C, 0x00, 0x30,
    0x18, 0x00, 0x30,
    0x30, 0x63, 0x30,
    0x60, 0x36, 0x30,
    0xC0, 0x1C, 0x30,
    0xC0, 0x1C, 0x30,
    0x60, 0x36, 0x30,
    0x30, 0x63, 0x30,
    0x18, 0x00, 0x30,
    0x0C, 0x00, 0x30,
    0x07, 0xFF, 0xF0,
    0x03, 0xFF, 0xF0,
};

// Crisp 18x14 1-bit Return/Enter arrow icon (↵, sharp corners, avoids confusion with "go").
static constexpr uint8_t kReturnIcon18x14[42] = {
    0x00, 0x01, 0xC0,
    0x00, 0x01, 0xC0,
    0x06, 0x01, 0xC0,
    0x0E, 0x01, 0xC0,
    0x1E, 0x01, 0xC0,
    0x3E, 0x01, 0xC0,
    0x7F, 0xFF, 0xC0,
    0xFF, 0xFF, 0xC0,
    0x7F, 0xFF, 0xC0,
    0x3E, 0x00, 0x00,
    0x1E, 0x00, 0x00,
    0x0E, 0x00, 0x00,
    0x06, 0x00, 0x00,
    0x00, 0x00, 0x00,
};

void drawIcon1Bit(int x, int y, int w, int h, const uint8_t* src, int bw, int bh,
                  bool halftone = false) {
  const int stride = (bw + 7) / 8;
  const int len = stride * bh;
  if (len <= 0 || len > 64) return;
  int ix = x + (w - bw) / 2;
  int iy = y + (h - bh) / 2;
  if (!halftone) {
    dsn_bitmap(ix, iy, bw, bh, src, len, bw, bh, DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BLACK, 0);
    return;
  }
  uint8_t masked[64];
  for (int row = 0; row < bh; ++row) {
    const uint8_t mask = (((iy + row) ^ ix) & 1) ? 0x55u : 0xAAu;
    for (int b = 0; b < stride; ++b) {
      masked[row * stride + b] = static_cast<uint8_t>(src[row * stride + b] & mask);
    }
  }
  dsn_bitmap(ix, iy, bw, bh, masked, len, bw, bh, DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BLACK, 0);
}

void drawBackspaceIcon(int x, int y, int w, int h, bool disabled = false) {
  drawIcon1Bit(x, y, w, h, kBackspaceIcon20x14, 20, 14, disabled);
}

void drawReturnIcon(int x, int y, int w, int h, bool disabled = false) {
  drawIcon1Bit(x, y, w, h, kReturnIcon18x14, 18, 14, disabled);
}

// Crisp 24x15 1-bit eye icon for the center LOOK button in the 3x3 compass rose.
static constexpr uint8_t kEyeIcon24x15[45] = {
    0x00, 0xFF, 0x00,
    0x07, 0xFF, 0xE0,
    0x1E, 0x00, 0x78,
    0x38, 0x00, 0x1C,
    0x70, 0x3C, 0x0E,
    0x60, 0x4E, 0x06,
    0xC0, 0x4E, 0x03,
    0xC0, 0x7E, 0x03,
    0xC0, 0x7E, 0x03,
    0x60, 0x7E, 0x06,
    0x70, 0x3C, 0x0E,
    0x38, 0x00, 0x1C,
    0x1E, 0x00, 0x78,
    0x07, 0xFF, 0xE0,
    0x00, 0xFF, 0x00,
};

void drawEyeIcon(int x, int y, int w, int h) {
  drawIcon1Bit(x, y, w, h, kEyeIcon24x15, 24, 15, /*halftone=*/false);
}

// Hand-crafted 10x8 1-bit halftoned return arrow bitmap (every lit pixel lies on
// a 50% checkerboard so it reads as a whisper-quiet gray-tone submit cue on e-ink).
static constexpr uint8_t kHalftoneReturn10x8[16] = {
    0x00, 0x80,  // ........#.
    0x10, 0x40,  // ...#.....#
    0x20, 0x80,  // ..#.....#.
    0x55, 0x40,  // .#.#.#.#.#
    0xAA, 0x80,  // #.#.#.#.#.
    0x50, 0x00,  // .#.#......
    0x20, 0x00,  // ..#.......
    0x10, 0x00,  // ...#......
};

void drawCornerReturnGlyph(int x, int y, int w, int h) {
  if (w < 22 || h < 18) return;
  dsn_bitmap(x + w - 14, y + h - 12, 10, 8, kHalftoneReturn10x8, sizeof(kHalftoneReturn10x8),
             10, 8, DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BLACK, 0);
}

// High-contrast dashed underline under tappable parser words:
// - Current turn: crisp 2px tall dashes (3px ink, 2px gap) — unmistakable on 227 DPI e-ink.
// - Prior turn:   lighter 1px tall dashes (2px ink, 3px gap) — clearly secondary yet tappable.
void drawProseUnderline(int x, int y, int w, bool isOld) {
  if (w <= 2) return;
  const int dashW = isOld ? 2 : 3;
  const int gapW  = isOld ? 3 : 2;
  const int h     = isOld ? 1 : 2;
  for (int dx = 0; dx < w; dx += dashW + gapW) {
    int seg = std::min(dashW, w - dx);
    dsn_fill(x + dx, y, seg, h, DSN_BLACK);
  }
}

// Borderless sharp-cornered white key tile on the black control deck (zero outer outlines):
// - `submit == true` stamps the halftoned 10x8 return glyph in the bottom-right corner
//   to signal immediate command submission without competing with the label.
// - `submit == false` draws clean white tile -> signals token-builder / append word.
// - Automatically drops bold if bold overflows the tile width (prevents ellipsis on Ubuntu Bold).
void drawChipButton(int x, int y, int w, int h, const std::string& label,
                    bool submit = false, int font = DSN_FONT_SMALL) {
  if (w <= 4 || h <= 4) return;
  dsn_fill(x, y, w, h, DSN_WHITE);
  const int rightPad = (submit && w >= 120) ? 14 : 4;
  const int innerW = std::max(1, w - 4 - rightPad);
  int flags = DSN_TEXT_BOLD;
  if (!label.empty() && measureNativeTextW(label, font, flags) > innerW) {
    flags = 0;
  }
  const int lh = dsn_line_height(font);
  const int ty = y + std::max(0, (h - lh) / 2 - (submit && w < 80 ? 1 : 0));
  drawTextOneLine(x + 4, ty, innerW, lh, label, font, DSN_ALIGN_CENTER, flags);
  if (submit) {
    drawCornerReturnGlyph(x, y, w, h);
  }
}

// Rare eenk white rounded pill on black background, reserved for Smart Strip suggestions.
void drawPillButton(int x, int y, int w, int h, const std::string& label,
                    bool submit = false, int font = DSN_FONT_SMALL) {
  if (w <= 8 || h <= 8) return;
  const int r = h / 2;
  dsn_fill_round(x, y, w, h, DSN_WHITE, r, DSN_CORNERS_ALL);
  const int padX = std::max(6, r / 2);
  const int innerW = std::max(1, w - padX * 2);
  int flags = DSN_TEXT_BOLD;
  if (!label.empty() && measureNativeTextW(label, font, flags) > innerW) {
    flags = 0;
  }
  const int lh = dsn_line_height(font);
  const int ty = y + std::max(0, (h - lh) / 2);
  drawTextOneLine(x + padX, ty, innerW, lh, label, font, DSN_ALIGN_CENTER, flags);
  if (submit && w >= 72) {
    dsn_bitmap(x + w - padX - 10, y + (h - 8) / 2, 10, 8, kHalftoneReturn10x8,
               sizeof(kHalftoneReturn10x8), 10, 8, DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BLACK, 0);
  }
}

// Non-submit pagination button for ACT / WORDS on the black deck: crisp 2px white-outlined
// black tile with bold white page fraction + white right triangle (distinct from word tiles).
void drawPagerButton(int x, int y, int w, int h, int page, int numPages) {
  if (w <= 8 || h <= 8) return;
  dsn_fill(x, y, w, h, DSN_BLACK);
  constexpr int kB = 2;
  dsn_fill(x, y, w, kB, DSN_WHITE);
  dsn_fill(x, y + h - kB, w, kB, DSN_WHITE);
  dsn_fill(x, y, kB, h, DSN_WHITE);
  dsn_fill(x + w - kB, y, kB, h, DSN_WHITE);
  char buf[24];
  std::snprintf(buf, sizeof(buf), "%d/%d", page, numPages);
  const std::string label(buf);
  const int textW = measureNativeTextW(label, DSN_FONT_SMALL, DSN_TEXT_BOLD);
  constexpr int kIconW = 8;
  constexpr int kGap = 6;
  const int groupW = textW + kGap + kIconW;
  const int gx = x + std::max(4, (w - groupW) / 2);
  const int lh = dsn_line_height(DSN_FONT_SMALL);
  const int ty = y + std::max(0, (h - lh) / 2);
  drawTextOneLine(gx, ty, std::min(textW + 2, w - 8), lh, label, DSN_FONT_SMALL, DSN_ALIGN_LEFT,
                  DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
  const int iconX = gx + textW + kGap;
  if (iconX + kIconW <= x + w - 4) {
    neu::drawRightTriangle(iconX, y + h / 2, DSN_WHITE);
  }
}

eenk::TextStyle toMarkupStyle(eenk::ZParagraphStyle st) {
  switch (st) {
    case eenk::ZParagraphStyle::Bold:       return eenk::TextStyle::Bold;
    case eenk::ZParagraphStyle::Italic:     return eenk::TextStyle::Italic;
    case eenk::ZParagraphStyle::BoldItalic: return eenk::TextStyle::BoldItalic;
    default:                                return eenk::TextStyle::Regular;
  }
}

int nativeStyleFlags(eenk::TextStyle style, bool italicSupported) {
  switch (style) {
    case eenk::TextStyle::Bold:
    case eenk::TextStyle::BoldItalic:
      return DSN_TEXT_BOLD;
    case eenk::TextStyle::Italic:
      return italicSupported ? DSN_TEXT_ITALIC : 0;
    default:
      return 0;
  }
}

}  // namespace

// ── Lifecycle & Persistence ──────────────────────────────────────────────────

void ZStoryPlayer::showLoadingScreen(const dsn_device_info& dev, const std::string& storyPath,
                                     bool isResume) const {
  neu::drawLoadingCard(dev, stemTitle(storyPath),
                       i18n::tr(isResume ? StrId::STORY_RESUMING : StrId::STORY_LOADING));
}

void ZStoryPlayer::loadStoryFont() {
  _font.unload();
  ++_fontGen;
  if (!_settings) return;

  // Match StoryPlayer::loadStoryFont() verbatim so every Settings option
  // (Reader .cpfont / Serif / Sans and Small / Medium / Large) takes effect properly!
  const DefaultFont effDefault = _settings->effectiveDefaultFont();
  const FontSize fontSize = _settings->fontSize;
  _font.loadFamily(_storyDir.c_str(), "", /*customFonts=*/false, effDefault, fontSize,
                   /*twoBitThreshold=*/2);

  int nativeFont = DSN_FONT_BODY;
  if (effDefault == DefaultFont::Reader && AppSettings::hostSupportsReaderFont()) {
    nativeFont = DSN_FONT_READER;
  } else if (fontSize == FontSize::Small) {
    nativeFont = DSN_FONT_SMALL;
  } else if (fontSize == FontSize::Large) {
    nativeFont = DSN_FONT_TITLE;
  } else {
    nativeFont = DSN_FONT_BODY;
  }
  _nativeStoryFont = nativeFont;
  _nativeStoryItalic = AppSettings::hostSupportsReaderFont();
}

void ZStoryPlayer::showTouchRequiredModal(const dsn_device_info& dev) const {
  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int baseW = std::min(w - kMarginX * 2 - neu::kModalShadow, 400);
  const int wrapW = baseW - neu::kModalBorder * 2 - 32;
  const int lineStep = bodyH + 4;

  // Simple word-wrap for touch-required notice
  std::string msg = i18n::tr(StrId::Z_TOUCH_REQUIRED_MSG);
  std::vector<std::string> lines;
  std::string cur;
  size_t i = 0;
  while (i < msg.size()) {
    while (i < msg.size() && msg[i] == ' ') ++i;
    size_t j = i;
    while (j < msg.size() && msg[j] != ' ') ++j;
    if (j > i) {
      std::string tok = msg.substr(i, j - i);
      std::string cand = cur.empty() ? tok : (cur + " " + tok);
      if (!cur.empty() && measureNativeTextW(cand, DSN_FONT_BODY, 0) > wrapW) {
        lines.push_back(std::move(cur));
        cur = std::move(tok);
      } else {
        cur = std::move(cand);
      }
    }
    i = j;
  }
  if (!cur.empty()) lines.push_back(std::move(cur));

  const int msgH = static_cast<int>(lines.size()) * lineStep;
  const int contentH = 24 + msgH + 24;

  neu::ModalBounds bounds{};
  bounds.topBarH = 8 + (bodyH + 16) + 1;
  bounds.topBarTitle = "eenk";
  neu::ModalRect modal = neu::drawCenteredModalFrame(dev, baseW, contentH, bounds,
                                                     i18n::tr(StrId::Z_TOUCH_REQUIRED_TITLE));
  int ty = modal.innerY + std::max(12, (contentH - msgH) / 2);
  for (const auto& ln : lines) {
    drawTextOneLine(modal.innerX + 16, ty, modal.innerW - 32, bodyH, ln,
                    DSN_FONT_BODY, DSN_ALIGN_CENTER, 0);
    ty += lineStep;
  }
  const char* hints = i18n::tr(StrId::HINT_STATUS_BACK);
  dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
  dsn_refresh();

  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK || type == DSN_EV_CONFIRM || type == DSN_EV_TAP) {
      return;
    }
  }
}

bool ZStoryPlayer::loadStory(const std::string& storyPath) {
  _storyPath = storyPath;
  _storyDir = parentDir(storyPath);
  _wrapCache.clear();

  std::vector<uint8_t> bytes;
  if (!readWholeFile(storyPath.c_str(), bytes, 1024u * 1024u)) {
    return false;
  }
  return _session.loadFromBuffer(std::move(bytes), stemTitle(storyPath), dsn_random(), 50, 20, 8);
}

bool ZStoryPlayer::saveProgress() {
  std::vector<uint8_t> quetzal;
  if (!_session.exportSave(quetzal)) return false;
  std::string savePath = makeAppSavePath(_storyPath.c_str());
  if (savePath.empty()) return false;
  int rc = dsn_fs_write(savePath.c_str(), static_cast<int>(savePath.size()),
                        quetzal.data(), static_cast<int>(quetzal.size()));
  if (rc >= 0) _dirtySave = false;
  return rc >= 0;
}

bool ZStoryPlayer::loadSavedProgress() {
  std::string savePath = makeAppSavePath(_storyPath.c_str());
  if (savePath.empty() || !fileExists(savePath.c_str())) return false;
  std::vector<uint8_t> saved;
  if (!readWholeFile(savePath.c_str(), saved, 256u * 1024u)) return false;
  return _session.importSave(saved.data(), saved.size());
}

// ── VM Execution (Delegated to Shared EenkZCore::ZSession) ───────────────────

void ZStoryPlayer::advanceVM(const dsn_device_info* dotDev) {
  struct CbCtx {
    ZStoryPlayer* self;
    const dsn_device_info* dev;
  } ctx{this, dotDev};

  eenk::ZSessionCallbacks cb{};
  cb.user = &ctx;
  cb.onBusy = dotDev ? +[](void* u) {
    auto* c = static_cast<CbCtx*>(u);
    c->self->showLoadingDot(*c->dev);
  } : nullptr;
  cb.onSave = +[](void* u) -> bool {
    return static_cast<CbCtx*>(u)->self->saveProgress();
  };
  cb.onRestore = +[](void* u) -> bool {
    return static_cast<CbCtx*>(u)->self->loadSavedProgress();
  };
  _session.advance(&cb);
}

void ZStoryPlayer::showLoadingDot(const dsn_device_info& dev) {
  SheetGeometry g = computeGeometry(dev);
  const int gap = 6;
  const int delW = 46;
  const int sendW = 48;
  const int sendX = dev.width - kSheetPadX - sendW;
  const int delX = sendX - gap - delW;
  const int boxX = kSheetPadX;
  const int boxW = std::max(80, delX - gap - boxX);

  // Crisp 8x8 neubrutalist loading square tucked inside the right end of the command box.
  // Clipped partial refresh (~18x18 px) gives immediate tactile feedback before VM + redraw.
  const int dotSize = 8;
  const int dx = boxX + boxW - 14 - dotSize;
  const int dy = g.cmdBarY + (g.cmdBarH - dotSize) / 2;
  dsn_set_clip(dx - 2, dy - 2, dotSize + 4, dotSize + 4);
  dsn_fill(dx, dy, dotSize, dotSize, DSN_BLACK);
  dsn_set_clip(0, 0, -1, -1);
  dsn_refresh();
}

void ZStoryPlayer::executeCommand(const dsn_device_info& dev, const std::string& rawCmd) {
  if (trimCopy(rawCmd).empty()) return;

  struct CbCtx {
    ZStoryPlayer* self;
    const dsn_device_info* dev;
  } ctx{this, &dev};

  eenk::ZSessionCallbacks cb{};
  cb.user = &ctx;
  cb.onBusy = +[](void* u) {
    auto* c = static_cast<CbCtx*>(u);
    c->self->showLoadingDot(*c->dev);
  };
  cb.onSave = +[](void* u) -> bool {
    return static_cast<CbCtx*>(u)->self->saveProgress();
  };
  cb.onRestore = +[](void* u) -> bool {
    return static_cast<CbCtx*>(u)->self->loadSavedProgress();
  };

  _actionsPage = 0;
  _wordsPage = 0;
  if (_session.submitCommand(rawCmd, i18n::tr(StrId::Z_NOTE_UNDID), &cb)) {
    _dirtySave = true;
  }
  drawFull(dev);
  // Persist Quetzal state right after redraw (zero perceived latency, survives Home/Sleep/power-cut!)
  if (_dirtySave) saveProgress();
}

void ZStoryPlayer::executeSingleChar(const dsn_device_info& dev, uint8_t zscii) {
  struct CbCtx {
    ZStoryPlayer* self;
    const dsn_device_info* dev;
  } ctx{this, &dev};

  eenk::ZSessionCallbacks cb{};
  cb.user = &ctx;
  cb.onBusy = +[](void* u) {
    auto* c = static_cast<CbCtx*>(u);
    c->self->showLoadingDot(*c->dev);
  };
  cb.onSave = +[](void* u) -> bool {
    return static_cast<CbCtx*>(u)->self->saveProgress();
  };
  cb.onRestore = +[](void* u) -> bool {
    return static_cast<CbCtx*>(u)->self->loadSavedProgress();
  };

  if (_session.submitChar(zscii, &cb)) {
    _dirtySave = true;
    drawFull(dev);
    if (_dirtySave) saveProgress();
  }
}

// ── Layout & Font Metrics ────────────────────────────────────────────────────

ZStoryPlayer::SheetGeometry ZStoryPlayer::computeGeometry(const dsn_device_info& dev) const {
  SheetGeometry g{};
  const int availH = dev.height - static_cast<int>(dev.hint_height);
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);

  // Match StoryLibrary, StoryPlayer, and NeuUi::ensureHalftoneBackdrop pixel-for-pixel:
  // 8px top inset + (bodyH + 16) bar height, with a 1px inset rule at y = g.topBarH.
  g.topBarH = 8 + (bodyH + 16);

  const bool charMode = (_session.vm().status() == eenk::ZStepStatus::NeedCharInput);

  // In single-keypress mode (Galatea prologue, Inform 6 menus/pauses), collapse to a
  // compact key deck (~154px) so more opening prose fits on screen at once.
  const int sheetH = charMode ? 154 : std::max(276, std::min(320, (availH * 40) / 100));
  g.sheetY = availH - sheetH;

  // For v4-v8, line 0 of upper window is shown in top bar; only reserve an extra band
  // when lines >= 1 actually contain non-whitespace text (prevents empty splits offsetting prose!).
  const auto& uLines = _session.vm().upperWindowLines();
  int lastNonEmpty = 0;
  for (size_t i = 1; i < uLines.size(); ++i) {
    if (!trimCopy(uLines[i]).empty()) lastNonEmpty = static_cast<int>(i);
  }
  const int maxUpperH = std::max(0, g.sheetY - (g.topBarH + 1) - 4);
  if (lastNonEmpty > 0) {
    int capLines = charMode ? lastNonEmpty : std::min(lastNonEmpty, 5);
    g.upperH = std::min(maxUpperH, capLines * (smallH + 2) + 6);
  } else {
    g.upperH = 0;
  }

  g.vpTop = g.topBarH + 1 + g.upperH + 6;
  g.vpBot = g.sheetY - 4;

  g.deckX = kSheetPadX;
  g.deckW = std::max(120, dev.width - kSheetPadX * 2);

  if (charMode) {
    g.cmdBarY = g.sheetY;
    g.cmdBarH = 0;
    g.autoStripY = g.sheetY;
    g.autoStripH = 0;
    g.tabBarY = g.sheetY + 6;
    g.tabBarH = std::max(28, smallH + 8);
    g.deckY = g.tabBarY + g.tabBarH;
    g.deckH = std::max(96, availH - g.deckY);
    g.gridX = g.deckX;
    g.gridW = g.deckW;
    g.gridY = g.deckY + 6;
    g.gridH = std::max(84, availH - g.gridY - 8);
    return g;
  }

  g.cmdBarY = g.sheetY + 8;
  g.cmdBarH = std::max(36, bodyH + 8);
  g.autoStripY = g.cmdBarY + g.cmdBarH + 7;
  g.autoStripH = std::max(32, smallH + 10);
  g.tabBarY = g.autoStripY + g.autoStripH + 6;
  g.tabBarH = std::max(30, smallH + 10);

  // Full black control deck directly below the active tab indicator bar.
  g.deckY = g.tabBarY + g.tabBarH;
  g.deckH = std::max(120, availH - g.deckY);
  g.gridX = kSheetPadX;
  g.gridW = std::max(120, dev.width - kSheetPadX * 2);
  g.gridY = g.deckY + 8;
  g.gridH = std::max(112, availH - g.gridY - 8);
  return g;
}

int ZStoryPlayer::narrativeLineHeight() const {
  if (_font.isLoaded()) {
    // Guarantee clean headroom for descenders AND our crisp 2px dashed underline!
    const int drawH = std::max(_font.lineHeight(), _font.baselineOffset() + 7);
    return drawH + 4;
  }
  return dsn_line_height(_nativeStoryFont) + 5;
}

int ZStoryPlayer::measureTextSpan(const std::string& text, eenk::TextStyle style) const {
  if (text.empty()) return 0;
  if (_font.isLoaded()) return _font.measureText(text, style);
  const int flags = nativeStyleFlags(style, _nativeStoryItalic);
  return measureNativeTextW(text, _nativeStoryFont, flags);
}

void ZStoryPlayer::wrapParagraph(const eenk::ZParagraph& p, int maxWidth,
                                 std::vector<VisualLine>& outLines) const {
  const int lh = narrativeLineHeight();
  const eenk::TextStyle mStyle = toMarkupStyle(p.style);
  if (p.text.empty()) {
    VisualLine blank{};
    blank.isBlank = true;
    blank.isOld = p.isOld;
    blank.height = lh / 2;
    outLines.push_back(std::move(blank));
    return;
  }

  // For native fonts (GfxRenderer), leave 6px safety margin against ink-box vs advance-width
  // rounding so rendered lines NEVER ellipsize on device!
  const int wrapLimit = _font.isLoaded() ? maxWidth : std::max(80, maxWidth - 6);

  std::vector<std::string> tokens;
  size_t i = 0;
  while (i < p.text.size()) {
    while (i < p.text.size() && p.text[i] == ' ') ++i;
    size_t j = i;
    while (j < p.text.size() && p.text[j] != ' ') ++j;
    if (j > i) tokens.push_back(p.text.substr(i, j - i));
    i = j;
  }

  VisualLine cur{};
  cur.isCommandEcho = p.isCommandEcho;
  cur.isOld = p.isOld;
  cur.height = lh;
  std::string curJoined;

  auto flushLine = [&]() {
    if (cur.words.empty()) return;
    std::string joined;
    // Measure exact cumulative prefix widths so underlines and touch hitboxes align
    // to the exact pixel with both FreeInkFont::drawRuns() and native dsn_text_box()!
    for (size_t wi = 0; wi < cur.words.size(); ++wi) {
      if (wi > 0) joined.push_back(' ');
      int startX = joined.empty() ? 0 : measureTextSpan(joined, mStyle);
      joined += cur.words[wi].text;
      int endX = measureTextSpan(joined, mStyle);
      cur.words[wi].xOffset = startX;
      cur.words[wi].width = std::max(4, endX - startX);
    }
    cur.runs.clear();
    cur.runs.push_back(eenk::StyledRun{std::move(joined), mStyle});
    outLines.push_back(std::move(cur));
    cur = VisualLine{};
    cur.isCommandEcho = p.isCommandEcho;
    cur.isOld = p.isOld;
    cur.height = lh;
    curJoined.clear();
  };

  for (const auto& tok : tokens) {
    std::string cand = curJoined.empty() ? tok : (curJoined + " " + tok);
    if (!cur.words.empty() && measureTextSpan(cand, mStyle) > wrapLimit) {
      flushLine();
      curJoined = tok;
    } else {
      curJoined = std::move(cand);
    }

    WordSpan ws{};
    ws.text = tok;
    ws.style = mStyle;
    if (!p.isCommandEcho) {
      ws.interactive = _session.lexicon().isInteractiveProseWord(_session.vm(), tok, ws.cleanWord);
      if (ws.cleanWord.empty()) ws.cleanWord = eenk::ZLexicon::normalizeToken(tok);
    } else {
      ws.cleanWord = eenk::ZLexicon::normalizeToken(tok);
    }
    cur.words.push_back(std::move(ws));
  }
  flushLine();
}

void ZStoryPlayer::rebuildTranscriptLayout(const dsn_device_info& dev) {
  const int maxW = std::max(120, dev.width - kMarginX * 2 - 14);
  _wrapWidth = maxW;
  _lines.clear();
  _lineY.clear();
  _lastTurnFirstLine = 0;

  const auto& paras = _session.paragraphs();
  std::vector<ParaWrapCache> nextCache;
  nextCache.reserve(paras.size());

  bool foundNew = false;
  for (const auto& p : paras) {
    if (!foundNew && !p.isOld) {
      _lastTurnFirstLine = _lines.size();
      foundNew = true;
    }
    ParaWrapCache* hit = nullptr;
    for (auto& ce : _wrapCache) {
      if (ce.paraId == p.id && ce.wrapW == maxW && ce.fontGen == _fontGen && !ce.lines.empty()) {
        hit = &ce;
        break;
      }
    }
    ParaWrapCache entry{};
    if (hit) {
      entry = std::move(*hit);
    } else {
      entry.paraId = p.id;
      entry.wrapW = maxW;
      entry.fontGen = _fontGen;
      wrapParagraph(p, maxW, entry.lines);
    }
    for (const auto& cl : entry.lines) {
      VisualLine copy = cl;
      copy.isOld = p.isOld;
      _lines.push_back(std::move(copy));
    }
    nextCache.push_back(std::move(entry));
  }
  _wrapCache = std::move(nextCache);

  int y = 0;
  _lineY.reserve(_lines.size());
  for (const auto& l : _lines) {
    _lineY.push_back(y);
    y += l.height;
  }
  _totalContentH = y;
}

void ZStoryPlayer::scrollToTurnStart(const dsn_device_info& dev, size_t firstNewLineIdx) {
  SheetGeometry g = computeGeometry(dev);
  int vpH = std::max(1, g.vpBot - g.vpTop);
  int maxScroll = std::max(0, _totalContentH - vpH);
  if (firstNewLineIdx < _lineY.size()) {
    int turnTop = _lineY[firstNewLineIdx];
    int turnH = _totalContentH - turnTop;
    if (turnH <= vpH) {
      _scrollY = maxScroll;
    } else {
      // Turn is taller than viewport: show the start of the new turn!
      _scrollY = std::min(turnTop, maxScroll);
    }
  } else {
    _scrollY = maxScroll;
  }
}

// ── Rendering & Describe ─────────────────────────────────────────────────────

void ZStoryPlayer::emitDescribe(int x, int y, int w, int h, const std::string& report) const {
  if (w <= 0 || h <= 0 || report.empty()) return;
  int len = std::min<int>(511, static_cast<int>(report.size()));
  dsn_describe(x, y, w, h, report.c_str(), len);
}

void ZStoryPlayer::drawTopBar(const dsn_device_info& dev, const SheetGeometry& g) {
  const int w = dev.width;
  constexpr int kBarY = 8;
  const int barH = std::max(24, g.topBarH - kBarY);
  // Always-black eenk top bar matching Library, StoryPlayer, and menu status bar.
  dsn_fill(0, 0, w, g.topBarH + 1, DSN_BLACK);

  neu::drawBackArrow(kMarginX, kBarY, barH, DSN_WHITE, /*registerFullCorner=*/true);

  // Right hamburger menu button
  const int menuIconX = w - kMarginX - 22;
  _menuBtnRect = RectHit{w - kMarginX - 44, 0, 44 + kMarginX, g.topBarH + 1};
  neu::drawMenuIcon(menuIconX, kBarY, barH, DSN_WHITE);

  // Location & score/moves
  std::string loc = _session.currentLocation();
  std::string rightMeta;
  int scoreVal = 0;
  int movesVal = 0;

  auto sl = _session.vm().getStatusLine();
  if (sl.valid) {
    scoreVal = sl.scoreOrHours;
    movesVal = sl.movesOrMins;
    char buf[32];
    if (sl.isTimeGame) {
      std::snprintf(buf, sizeof(buf), "%02d:%02d", static_cast<int>(sl.scoreOrHours),
                    static_cast<int>(sl.movesOrMins));
    } else {
      std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(sl.scoreOrHours));
    }
    rightMeta = buf;
  }

  int rightMetaW = 0;
  if (!rightMeta.empty()) {
    rightMetaW = measureNativeTextW(rightMeta, DSN_FONT_SMALL, DSN_TEXT_BOLD) + 10;
    drawTextOneLine(menuIconX - 14 - rightMetaW, kBarY, rightMetaW, barH,
                    rightMeta, DSN_FONT_SMALL, DSN_ALIGN_RIGHT, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
  }

  const int titleX = kMarginX + 32;
  const int rightEdge = rightMeta.empty() ? (menuIconX - 12) : (menuIconX - 14 - rightMetaW - 8);
  const int titleMaxW = std::max(60, rightEdge - titleX);
  drawTextOneLine(titleX, kBarY, titleMaxW, barH, loc,
                  DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);

  const char* modeStr = (_session.vm().status() == eenk::ZStepStatus::NeedCharInput) ? "char"
                        : (_session.vm().status() == eenk::ZStepStatus::Quit)        ? "quit"
                                                                                     : "line";
  char rep[256];
  std::snprintf(rep, sizeof(rep), "status\n%s\nscore=%d\nmoves=%d\nmode=%s\nlang=%s",
                descSafe(loc, 64).c_str(), scoreVal, movesVal, modeStr,
                _session.lexicon().languageCode());
  emitDescribe(0, 0, w, g.topBarH, rep);
}

void ZStoryPlayer::drawUpperWindow(const dsn_device_info& dev, const SheetGeometry& g) {
  if (g.upperH <= 0) return;
  const int w = dev.width;
  const int y0 = g.topBarH + 1;
  dsn_set_clip(0, y0, w, g.upperH);
  dsn_fill(0, y0, w, g.upperH, DSN_WHITE);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const auto& uLines = _session.vm().upperWindowLines();
  int y = y0 + 2;
  for (size_t i = 1; i < uLines.size() && y + smallH <= y0 + g.upperH; ++i) {
    std::string trimmed = trimCopy(uLines[i]);
    if (!trimmed.empty()) {
      drawTextOneLine(kMarginX, y, w - kMarginX * 2, smallH, trimmed,
                      DSN_FONT_SMALL, DSN_ALIGN_LEFT, 0);
    }
    y += smallH + 2;
  }
  dsn_line(kMarginX, y0 + g.upperH - 1, w - kMarginX, y0 + g.upperH - 1, 1, DSN_BLACK);
  dsn_set_clip(0, 0, -1, -1);
}

void ZStoryPlayer::drawTranscript(const dsn_device_info& dev, const SheetGeometry& g) {
  const int w = dev.width;
  const int bandTop = g.topBarH + 1 + g.upperH;
  const int bandH = std::max(0, g.sheetY - bandTop);
  const int vpH = std::max(1, g.vpBot - g.vpTop);
  const bool charMode = (_session.vm().status() == eenk::ZStepStatus::NeedCharInput);
  _proseHits.clear();

  // Clear the ENTIRE band between top bar/upper window and the sheet divider (zero 4-5px uncleared strip!)
  if (bandH > 0) {
    dsn_set_clip(0, bandTop, w, bandH);
    dsn_fill(0, bandTop, w, bandH, DSN_WHITE);
  }
  dsn_set_clip(0, g.vpTop, w, vpH);

  const int textX = kMarginX;
  const int maxW = _wrapWidth;
  const int fontBase = _font.isLoaded() ? _font.baselineOffset() : (dsn_line_height(_nativeStoryFont) - 3);

  for (size_t i = 0; i < _lines.size(); ++i) {
    int ly = g.vpTop + _lineY[i] - _scrollY;
    const VisualLine& line = _lines[i];
    // Never draw a horizontally half-sliced text line at either top OR bottom viewport edge!
    if (ly < g.vpTop) continue;
    if (ly + line.height > g.vpBot) break;
    if (line.isBlank) continue;

    if (_font.isLoaded()) {
      _font.drawRuns(textX, ly, maxW, line.runs, DSN_BLACK, /*halftone=*/line.isOld);
    } else {
      int flags = 0;
      std::string plain;
      for (const auto& r : line.runs) {
        plain += r.text;
        flags |= nativeStyleFlags(r.style, _nativeStoryItalic);
      }
      const int nativeH = dsn_line_height(_nativeStoryFont);
      // Give native text_box full right-edge headroom (already wrapped cleanly to maxW - 6)
      // so CrossPoint GfxRenderer never triggers trailing ellipsis!
      const int drawW = std::max(maxW, w - textX - 4);
      drawTextOneLine(textX, ly, drawW, nativeH, plain, _nativeStoryFont, DSN_ALIGN_LEFT, flags);
    }

    // Record clickable word hitboxes & crisp dashed underlines on visible parser-known words
    // (suppressed in single-keypress NeedCharInput mode since no command buffer is active).
    std::string joinedLine;
    for (const auto& ws : line.words) {
      if (!joinedLine.empty()) joinedLine.push_back(' ');
      joinedLine += ws.text;
      if (!charMode && ws.cleanWord.size() >= 2) {
        int wx = textX + ws.xOffset;
        int wy = std::max(g.vpTop, ly);
        int wh = std::min(g.vpBot, ly + line.height) - wy;
        if (wh >= 8 && ws.width >= 6) {
          if (ws.interactive && !line.isCommandEcho) {
            int uY = ly + fontBase + 2;
            if (uY + 2 <= g.vpBot) drawProseUnderline(wx, uY, ws.width, line.isOld);
            emitDescribe(wx, wy, ws.width, wh,
                         "prose_word\n" + descSafe(ws.cleanWord, 32) + "\nlp_send=1");
          }
          _proseHits.push_back(ProseWordHit{RectHit{wx - 2, wy, ws.width + 4, wh}, ws.cleanWord});
        }
      }
    }
    if (!line.isOld && !joinedLine.empty()) {
      emitDescribe(textX, std::max(g.vpTop, ly), maxW, std::max(1, std::min(g.vpBot, ly + line.height) - std::max(g.vpTop, ly)),
                   "prose\n" + descSafe(joinedLine, 120));
    }
  }

  // Right-edge scroll indicators (also tappable to page up/down!)
  _scrollUpRect = RectHit{};
  _scrollDownRect = RectHit{};
  if (_scrollY > 0) {
    _scrollUpRect = RectHit{w - 34, g.vpTop, 34, 44};
    neu::drawUpTriangle(w - 14, g.vpTop + 8, DSN_BLACK);
  }
  if (_scrollY + vpH < _totalContentH) {
    _scrollDownRect = RectHit{w - 34, g.vpBot - 44, 34, 44};
    neu::drawDownTriangle(w - 14, g.vpBot - 14, DSN_BLACK);
    emitDescribe(_scrollDownRect.x, _scrollDownRect.y, _scrollDownRect.w, _scrollDownRect.h,
                 "chip\nMore\nrole=scroll_down");
  }

  dsn_set_clip(0, 0, -1, -1);
}

void ZStoryPlayer::drawCommandAndAutoStrip(const dsn_device_info& dev, const SheetGeometry& g) {
  const int w = dev.width;
  _cmdBarHits.clear();

  // Solid black control deck background is painted by drawSheet / redrawCommandBarPartial.

  // Full-width borderless white command bar on black: [ > Tap or type...      ] [⌫] [↵]
  const int gap = 6;
  const int delW = 46;
  const int sendW = 48;
  const int sendX = w - kSheetPadX - sendW;
  const int delX = sendX - gap - delW;
  const int boxX = kSheetPadX;
  const int boxW = std::max(80, delX - gap - boxX);

  dsn_fill(boxX, g.cmdBarY, boxW, g.cmdBarH, DSN_WHITE);
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int ty = g.cmdBarY + std::max(0, (g.cmdBarH - bodyH) / 2);
  const std::string& cmdBuf = _session.commandBuffer();
  std::string disp = cmdBuf.empty()
                         ? (std::string("> ") + i18n::tr(StrId::Z_PROMPT_PLACEHOLDER))
                         : ("> " + cmdBuf + "_");
  drawTextOneLine(boxX + 8, ty, boxW - 16, bodyH, disp, DSN_FONT_BODY, DSN_ALIGN_LEFT,
                  cmdBuf.empty() ? 0 : DSN_TEXT_BOLD);
  _cmdBarHits.push_back(ChipHit{RectHit{boxX, g.cmdBarY, boxW, g.cmdBarH}, "kb", "Type", ""});
  emitDescribe(boxX, g.cmdBarY, boxW, g.cmdBarH,
               "cmd_bar\n" + descSafe(cmdBuf, 80) + "\nrole=kb");

  const bool hasCmd = !trimCopy(cmdBuf).empty();

  // Backspace icon tile (white on black; halftoned icon when disabled)
  dsn_fill(delX, g.cmdBarY, delW, g.cmdBarH, DSN_WHITE);
  drawBackspaceIcon(delX, g.cmdBarY, delW, g.cmdBarH, /*disabled=*/cmdBuf.empty());
  _cmdBarHits.push_back(ChipHit{RectHit{delX, g.cmdBarY, delW, g.cmdBarH}, "bs", "DEL", ""});
  emitDescribe(delX, g.cmdBarY, delW, g.cmdBarH, "chip\nDEL\nrole=bs");

  // Return / Enter send tile (white on black; halftoned icon when disabled, solid black when ready)
  dsn_fill(sendX, g.cmdBarY, sendW, g.cmdBarH, DSN_WHITE);
  drawReturnIcon(sendX, g.cmdBarY, sendW, g.cmdBarH, /*disabled=*/!hasCmd);
  _cmdBarHits.push_back(ChipHit{RectHit{sendX, g.cmdBarY, sendW, g.cmdBarH}, "send", "GO", ""});
  emitDescribe(sendX, g.cmdBarY, sendW, g.cmdBarH, "chip\nGO\nrole=send");

  // Dynamic Autocomplete / Smart Grammar Strip: 4 rare eenk white rounded pills on black!
  auto stripWords = _session.buildSmartStripChips(4);
  if (!stripWords.empty()) {
    const int n = static_cast<int>(stripWords.size());
    const int totalW = w - kSheetPadX * 2;
    const int slotW = (totalW - gap * (n - 1)) / n;
    const bool isReplace = _session.isSmartStripReplaceMode();
    const std::string role = isReplace ? "auto" : "smart";
    for (int i = 0; i < n; ++i) {
      int sx = kSheetPadX + i * (slotW + gap);
      int sw = (i == n - 1) ? (kSheetPadX + totalW - sx) : slotW;
      const std::string& word = stripWords[static_cast<size_t>(i)];
      bool isInstantYN = (cmdBuf.empty() &&
                          (word == _session.lexicon().yesWord() || word == _session.lexicon().noWord()));
      drawPillButton(sx, g.autoStripY, sw, g.autoStripH, word,
                     /*submit=*/isInstantYN, DSN_FONT_SMALL);
      _cmdBarHits.push_back(ChipHit{RectHit{sx, g.autoStripY, sw, g.autoStripH},
                                    role, word, word});
      emitDescribe(sx, g.autoStripY, sw, g.autoStripH,
                   "chip\n" + descSafe(word, 24) +
                       "\nrole=" + role + "\nval=" + descSafe(word, 24) +
                       "\nlp_send=1");
    }
  }
}

void ZStoryPlayer::drawTabBar(const dsn_device_info& dev, const SheetGeometry& g) {
  const int w = dev.width;
  const int smallH = dsn_line_height(DSN_FONT_SMALL);

  struct TabSpec { SheetTab tab; StrId id; const char* key; };
  static constexpr TabSpec kTabs[4] = {
      {SheetTab::Move, StrId::Z_TAB_MOVE, "move"},
      {SheetTab::Actions, StrId::Z_TAB_ACTIONS, "actions"},
      {SheetTab::Words, StrId::Z_TAB_WORDS, "words"},
      {SheetTab::History, StrId::Z_TAB_HISTORY, "history"},
  };

  constexpr int kBarH = 4;   // Thick crisp white indicator bar under the active tab only
  constexpr int kTabGap = 6;
  const int slotW = (g.deckW - kTabGap * 3) / 4;
  const int labelAreaH = std::max(smallH, g.tabBarH - kBarH);

  for (int i = 0; i < 4; ++i) {
    const int x0 = g.deckX + i * (slotW + kTabGap);
    const int x1 = (i == 3) ? (g.deckX + g.deckW) : (x0 + slotW);
    const int tw = x1 - x0;
    const bool active = (_activeTab == kTabs[i].tab);
    const char* label = i18n::tr(kTabs[i].id);

    const int ty = g.tabBarY + std::max(0, (labelAreaH - smallH) / 2);
    drawTextOneLine(x0 + 4, ty, tw - 8, smallH, label, DSN_FONT_SMALL, DSN_ALIGN_CENTER,
                    DSN_TEXT_INVERTED | (active ? DSN_TEXT_BOLD : 0));
    if (active) {
      dsn_fill(x0 + 6, g.tabBarY + g.tabBarH - kBarH, std::max(8, tw - 12), kBarH, DSN_WHITE);
    }

    const int hitX0 = (i == 0) ? 0 : (x0 - kTabGap / 2);
    const int hitX1 = (i == 3) ? w : (x1 + (kTabGap - kTabGap / 2));
    _sheetHits.push_back(ChipHit{RectHit{hitX0, g.tabBarY, hitX1 - hitX0, g.tabBarH + 4},
                                 "tab", label, kTabs[i].key});
    emitDescribe(x0, g.tabBarY, tw, g.tabBarH,
                 std::string("chip\n") + label + "\nrole=tab\nval=" + kTabs[i].key +
                     (active ? "\nactive=1" : "\nactive=0"));
  }
}

void ZStoryPlayer::drawPaletteGrid(const dsn_device_info& dev, const SheetGeometry& g) {
  const int screenW = dev.width;
  const int availH = dev.height - static_cast<int>(dev.hint_height);
  const int gx = g.gridX;
  const int totalW = g.gridW;
  const int gap = 6;

  // Expand each grid cell's touch target across half the inter-cell gaps and all the way
  // to the outer screen edges on outer columns/bottom row (eliminates bezel-corner misses).
  auto makeGridHitRect = [&](int cx, int cy, int cw, int ch, int r, int c,
                             int rows, int cols, int cellGap, int deckTopY,
                             int sw, int ah) -> RectHit {
    const int halfGap = cellGap / 2;
    const int x0 = (c == 0) ? 0 : (cx - halfGap);
    const int x1 = (c == cols - 1) ? sw : (cx + cw + (cellGap - halfGap));
    const int y0 = (r == 0) ? (deckTopY + 2) : (cy - halfGap);
    const int y1 = (r == rows - 1) ? ah : (cy + ch + (cellGap - halfGap));
    return RectHit{x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
  };

  auto addSheetChip = [&](const RectHit& hit, int dx, int dy, int dw, int dh,
                          const char* role, const char* label, const char* val, bool lpSend) {
    _sheetHits.push_back(ChipHit{hit, role, label, val});
    char rep[160];
    std::string sl = descSafe(label, 32);
    std::string sv = descSafe(val, 32);
    if (lpSend) {
      std::snprintf(rep, sizeof(rep), "chip\n%s\nrole=%s\nval=%s\nlp_send=1",
                    sl.c_str(), role, sv.c_str());
    } else if (!sv.empty()) {
      std::snprintf(rep, sizeof(rep), "chip\n%s\nrole=%s\nval=%s",
                    sl.c_str(), role, sv.c_str());
    } else {
      std::snprintf(rep, sizeof(rep), "chip\n%s\nrole=%s", sl.c_str(), role);
    }
    emitDescribe(dx, dy, dw, dh, rep);
  };

  // Special mode: story is awaiting a single keypress (v4-v8 read_char) — compact,
  // unmistakable key deck with prominent CONTINUE + Y/N on row 0 and SPACE/1/2/3/Q on row 1.
  if (_session.vm().status() == eenk::ZStepStatus::NeedCharInput) {
    const auto& lex = _session.lexicon();
    char yesChar[2] = {
        lex.yesWord().empty() ? 'y' : static_cast<char>(std::tolower(static_cast<unsigned char>(lex.yesWord()[0]))),
        '\0'};
    char yesLabel[2] = {
        static_cast<char>(std::toupper(static_cast<unsigned char>(yesChar[0]))), '\0'};

    const int row0H = std::max(40, (g.gridH - gap) * 52 / 100);
    const int row1H = std::max(36, g.gridH - gap - row0H);
    const int row0Y = g.gridY;
    const int row1Y = g.gridY + row0H + gap;

    // Row 0: [ CONTINUE (wide primary submit) ] [ Y ] [ N ]
    const int ynW = std::max(72, (totalW - gap * 2) * 22 / 100);
    const int contW = totalW - gap * 2 - ynW * 2;
    const int x0 = gx;
    const int x1 = x0 + contW + gap;
    const int x2 = x1 + ynW + gap;
    const int w2 = gx + totalW - x2;
    const char* contLabel = i18n::tr(StrId::Z_BTN_CONTINUE);

    struct Row0Cell { int x; int w; const char* label; const char* val; };
    const Row0Cell row0[3] = {
        {x0, contW, contLabel, "\r"},
        {x1, ynW, yesLabel, yesChar},
        {x2, w2, "N", "n"},
    };
    for (int c = 0; c < 3; ++c) {
      drawChipButton(row0[c].x, row0Y, row0[c].w, row0H, row0[c].label, /*submit=*/true, DSN_FONT_BODY);
      RectHit hit = makeGridHitRect(row0[c].x, row0Y, row0[c].w, row0H, 0, c, 2, 3, gap,
                                    g.deckY, screenW, availH);
      addSheetChip(hit, row0[c].x, row0Y, row0[c].w, row0H, "key",
                   row0[c].label, row0[c].val, false);
    }

    // Row 1: [ SPACE ] [ 1 ] [ 2 ] [ 3 ] [ Q ]
    struct Row1Cell { const char* label; const char* val; };
    static constexpr Row1Cell kRow1[5] = {
        {"SPACE", " "}, {"1", "1"}, {"2", "2"}, {"3", "3"}, {"Q", "q"},
    };
    const int cols1 = 5;
    const int cellW1 = (totalW - gap * (cols1 - 1)) / cols1;
    for (int c = 0; c < cols1; ++c) {
      int cx = gx + c * (cellW1 + gap);
      int cw = (c == cols1 - 1) ? (gx + totalW - cx) : cellW1;
      drawChipButton(cx, row1Y, cw, row1H, kRow1[c].label, /*submit=*/true, DSN_FONT_SMALL);
      RectHit hit = makeGridHitRect(cx, row1Y, cw, row1H, 1, c, 2, cols1, gap,
                                    g.deckY, screenW, availH);
      addSheetChip(hit, cx, row1Y, cw, row1H, "key", kRow1[c].label, kRow1[c].val, false);
    }
    return;
  }

  if (_activeTab == SheetTab::Move) {
    const auto& slots = _session.lexicon().movePalette();
    const bool immediateMove = _session.commandBuffer().empty();

    // Left: true square 3x3 compass rose (NW/N/NE, W/LOOK/E, SW/S/SE)
    static constexpr int kCompassIdx[9] = {0, 1, 2, 4, 5, 6, 8, 9, 10};
    const int sq = std::max(44, (g.gridH - gap * 2) / 3);
    const int compassW = sq * 3 + gap * 2;
    const int compassX = gx;
    const int sepGap = 18;
    const int splitMidX = compassX + compassW + sepGap / 2;
    const int rightX = compassX + compassW + sepGap;
    const int rightW = std::max(120, (gx + totalW) - rightX);

    for (int i = 0; i < 9; ++i) {
      const size_t si = static_cast<size_t>(kCompassIdx[i]);
      if (si >= slots.size()) continue;
      const auto& slot = slots[si];
      const bool cardinal = (i == 1 || i == 3 || i == 5 || i == 7);
      const int r = i / 3, c = i % 3;
      const int cx = compassX + c * (sq + gap);
      const int cy = g.gridY + r * (sq + gap);
      if (i == 4) {
        // Center LOOK tile: borderless white square + crisp eye icon + halftoned submit glyph.
        dsn_fill(cx, cy, sq, sq, DSN_WHITE);
        drawEyeIcon(cx, cy, sq, sq - (immediateMove ? 2 : 0));
        if (immediateMove) {
          drawCornerReturnGlyph(cx, cy, sq, sq);
        }
      } else {
        drawChipButton(cx, cy, sq, sq, slot.label, /*submit=*/immediateMove,
                       cardinal ? DSN_FONT_BODY : DSN_FONT_SMALL);
      }
      RectHit hit = makeGridHitRect(cx, cy, sq, sq, r, c, 3, 3, gap,
                                    g.deckY, splitMidX, availH);
      addSheetChip(hit, cx, cy, sq, sq, "move", slot.label, slot.command.c_str(), false);
    }

    // Right: separated vertical/portal actions (Row 0: UP | IN, Row 1: DOWN | OUT)
    // and utility row (Row 2: INV | WAIT | AGAIN), aligned to the 3 compass rows.
    static constexpr int kRightTopIdx[4] = {3, 11, 7, 15};
    const int col2W = (rightW - gap) / 2;
    for (int i = 0; i < 4; ++i) {
      const size_t si = static_cast<size_t>(kRightTopIdx[i]);
      if (si >= slots.size()) continue;
      const auto& slot = slots[si];
      const int r = i / 2, c = i % 2;
      const int cx = rightX + c * (col2W + gap);
      const int cw = (c == 1) ? (rightX + rightW - cx) : col2W;
      const int cy = g.gridY + r * (sq + gap);
      drawChipButton(cx, cy, cw, sq, slot.label, /*submit=*/immediateMove, DSN_FONT_SMALL);
      RectHit hit = makeGridHitRect(cx, cy, cw, sq, r, c, 3, 2, gap,
                                    g.deckY, screenW, availH);
      if (c == 0) {
        const int x1 = hit.x + hit.w;
        hit.x = splitMidX;
        hit.w = std::max(1, x1 - hit.x);
      }
      addSheetChip(hit, cx, cy, cw, sq, "move", slot.label, slot.command.c_str(), false);
    }

    static constexpr int kRightBotIdx[3] = {12, 13, 14};
    const int col3W = (rightW - gap * 2) / 3;
    const int row2Y = g.gridY + 2 * (sq + gap);
    for (int c = 0; c < 3; ++c) {
      const size_t si = static_cast<size_t>(kRightBotIdx[c]);
      if (si >= slots.size()) continue;
      const auto& slot = slots[si];
      const int cx = rightX + c * (col3W + gap);
      const int cw = (c == 2) ? (rightX + rightW - cx) : col3W;
      drawChipButton(cx, row2Y, cw, sq, slot.label, /*submit=*/immediateMove, DSN_FONT_SMALL);
      RectHit hit = makeGridHitRect(cx, row2Y, cw, sq, 2, c, 3, 3, gap,
                                    g.deckY, screenW, availH);
      if (c == 0) {
        const int x1 = hit.x + hit.w;
        hit.x = splitMidX;
        hit.w = std::max(1, x1 - hit.x);
      }
      addSheetChip(hit, cx, row2Y, cw, sq, "move", slot.label, slot.command.c_str(), false);
    }
    return;
  }

  if (_activeTab == SheetTab::Actions) {
    const auto& lex = _session.lexicon();
    std::vector<std::string> allVerbs = lex.coreActions();
    for (const auto& v : lex.extraActions()) allVerbs.push_back(v);

    const int cols = 4, rows = 4;
    const int cellW = (totalW - gap * (cols - 1)) / cols;
    const int cellH = std::max(36, (g.gridH - gap * (rows - 1)) / rows);
    const int perPage = 12;
    int numPages = std::max(1, static_cast<int>((allVerbs.size() + perPage - 1) / perPage));
    if (_actionsPage >= numPages) _actionsPage = 0;

    size_t startIdx = static_cast<size_t>(_actionsPage * perPage);
    for (int i = 0; i < perPage && startIdx + static_cast<size_t>(i) < allVerbs.size(); ++i) {
      int r = i / cols, c = i % cols;
      int cx = gx + c * (cellW + gap);
      int cw = (c == cols - 1) ? (gx + totalW - cx) : cellW;
      int cy = g.gridY + r * (cellH + gap);
      const std::string& verb = allVerbs[startIdx + static_cast<size_t>(i)];
      drawChipButton(cx, cy, cw, cellH, verb, /*submit=*/false, DSN_FONT_SMALL);
      RectHit hit = makeGridHitRect(cx, cy, cw, cellH, r, c, rows, cols, gap,
                                    g.deckY, screenW, availH);
      addSheetChip(hit, cx, cy, cw, cellH, "verb", verb.c_str(), verb.c_str(), true);
    }

    const auto& preps = lex.prepositions();
    int prepSlots = (numPages > 1) ? 3 : 4;
    size_t prepPageCount = (prepSlots > 0 && !preps.empty())
                               ? (preps.size() + static_cast<size_t>(prepSlots) - 1) /
                                     static_cast<size_t>(prepSlots)
                               : 1;
    size_t prepStart =
        (numPages > 1) ? (static_cast<size_t>(_actionsPage) % prepPageCount) *
                             static_cast<size_t>(prepSlots)
                       : 0;
    int rowY = g.gridY + 3 * (cellH + gap);
    for (int c = 0; c < prepSlots && prepStart + static_cast<size_t>(c) < preps.size(); ++c) {
      int cx = gx + c * (cellW + gap);
      int cw = (c == cols - 1) ? (gx + totalW - cx) : cellW;
      const char* pStr = preps[prepStart + static_cast<size_t>(c)].c_str();
      drawChipButton(cx, rowY, cw, cellH, pStr, /*submit=*/false, DSN_FONT_SMALL);
      RectHit hit = makeGridHitRect(cx, rowY, cw, cellH, 3, c, rows, cols, gap,
                                    g.deckY, screenW, availH);
      addSheetChip(hit, cx, rowY, cw, cellH, "prep", pStr, pStr, false);
    }
    if (numPages > 1) {
      int cx = gx + 3 * (cellW + gap);
      int cw = gx + totalW - cx;
      drawPagerButton(cx, rowY, cw, cellH, _actionsPage + 1, numPages);
      RectHit hit = makeGridHitRect(cx, rowY, cw, cellH, 3, 3, rows, cols, gap,
                                    g.deckY, screenW, availH);
      char buf[24];
      std::snprintf(buf, sizeof(buf), "%d/%d", _actionsPage + 1, numPages);
      addSheetChip(hit, cx, rowY, cw, cellH, "more_act", buf, "", false);
    }
    return;
  }

  if (_activeTab == SheetTab::Words) {
    const auto& lex = _session.lexicon();
    const auto& vm = _session.vm();
    std::vector<std::string> words = lex.rankedWordsForPalette(vm, _session.commandBuffer());
    for (const char* u : {"all", "it"}) {
      if (lex.isDictionaryWord(vm, u)) {
        if (std::find(words.begin(), words.end(), u) == words.end()) words.emplace_back(u);
      }
    }

    const int cols = 3, rows = 4;
    const int cellW = (totalW - gap * (cols - 1)) / cols;
    const int cellH = std::max(36, (g.gridH - gap * (rows - 1)) / rows);
    const int perPage = 11;
    bool paged = words.size() > 12;
    int slotCount = paged ? perPage : 12;
    int numPages = std::max(1, static_cast<int>((words.size() + slotCount - 1) / slotCount));
    if (_wordsPage >= numPages) _wordsPage = 0;

    size_t startIdx = static_cast<size_t>(_wordsPage * slotCount);
    for (int i = 0; i < slotCount && startIdx + static_cast<size_t>(i) < words.size(); ++i) {
      int r = i / cols, c = i % cols;
      int cx = gx + c * (cellW + gap);
      int cw = (c == cols - 1) ? (gx + totalW - cx) : cellW;
      int cy = g.gridY + r * (cellH + gap);
      const std::string& wStr = words[startIdx + static_cast<size_t>(i)];
      drawChipButton(cx, cy, cw, cellH, wStr, /*submit=*/false, DSN_FONT_SMALL);
      RectHit hit = makeGridHitRect(cx, cy, cw, cellH, r, c, rows, cols, gap,
                                    g.deckY, screenW, availH);
      addSheetChip(hit, cx, cy, cw, cellH, "word", wStr.c_str(), wStr.c_str(), true);
    }
    if (paged) {
      int cx = gx + 2 * (cellW + gap);
      int cw = gx + totalW - cx;
      int cy = g.gridY + 3 * (cellH + gap);
      drawPagerButton(cx, cy, cw, cellH, _wordsPage + 1, numPages);
      RectHit hit = makeGridHitRect(cx, cy, cw, cellH, 3, 2, rows, cols, gap,
                                    g.deckY, screenW, availH);
      char buf[24];
      std::snprintf(buf, sizeof(buf), "%d/%d", _wordsPage + 1, numPages);
      addSheetChip(hit, cx, cy, cw, cellH, "more_words", buf, "", false);
    }
    return;
  }

  // SheetTab::History — all 8 slots for 1-tap instant re-run (UNDO lives in the Story Menu).
  const auto hist = _session.lexicon().rankedHistoryForRoom(8);
  const int cols = 2, rows = 4;
  const int cellW = (totalW - gap) / cols;
  const int cellH = std::max(36, (g.gridH - gap * (rows - 1)) / rows);

  for (int i = 0; i < 8 && static_cast<size_t>(i) < hist.size(); ++i) {
    int r = i / cols, c = i % cols;
    int cx = gx + c * (cellW + gap);
    int cw = (c == cols - 1) ? (gx + totalW - cx) : cellW;
    int cy = g.gridY + r * (cellH + gap);
    const std::string& hCmd = hist[static_cast<size_t>(i)];
    drawChipButton(cx, cy, cw, cellH, hCmd, /*submit=*/true, DSN_FONT_SMALL);
    RectHit hit = makeGridHitRect(cx, cy, cw, cellH, r, c, rows, cols, gap,
                                  g.deckY, screenW, availH);
    addSheetChip(hit, cx, cy, cw, cellH, "hist", hCmd.c_str(), hCmd.c_str(), false);
  }
}

void ZStoryPlayer::drawSheet(const dsn_device_info& dev, const SheetGeometry& g) {
  const int w = dev.width;
  const int availH = dev.height - static_cast<int>(dev.hint_height);
  _cmdBarHits.clear();
  _sheetHits.clear();

  // Solid black control deck (zero outer rectangle outlines across both char & line modes).
  dsn_fill(0, g.sheetY, w, availH - g.sheetY, DSN_BLACK);

  if (_session.vm().status() == eenk::ZStepStatus::NeedCharInput) {
    const char* prompt = i18n::tr(StrId::Z_CHAR_PROMPT);
    const int smallH = dsn_line_height(DSN_FONT_SMALL);
    const int ty = g.tabBarY + std::max(0, (g.tabBarH - smallH) / 2);
    drawTextOneLine(g.deckX + 8, ty, g.deckW - 16, smallH, prompt, DSN_FONT_SMALL,
                    DSN_ALIGN_CENTER, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
    drawPaletteGrid(dev, g);
    return;
  }

  drawCommandAndAutoStrip(dev, g);
  drawTabBar(dev, g);
  drawPaletteGrid(dev, g);
}

void ZStoryPlayer::drawFull(const dsn_device_info& dev) {
  rebuildTranscriptLayout(dev);
  scrollToTurnStart(dev, _lastTurnFirstLine);
  SheetGeometry g = computeGeometry(dev);

  dsn_set_clip(0, 0, -1, -1);
  dsn_clear();
  drawTopBar(dev, g);
  drawUpperWindow(dev, g);
  drawTranscript(dev, g);
  drawSheet(dev, g);
  const char* hints = i18n::tr(StrId::HINT_PLAYER_END);
  dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
  dsn_refresh();
}

void ZStoryPlayer::redrawSheetPartial(const dsn_device_info& dev) {
  SheetGeometry g = computeGeometry(dev);
  const int availH = dev.height - static_cast<int>(dev.hint_height);
  dsn_set_clip(0, g.sheetY, dev.width, availH - g.sheetY);
  drawSheet(dev, g);
  dsn_set_clip(0, 0, -1, -1);
  dsn_refresh();
}

void ZStoryPlayer::redrawCommandBarPartial(const dsn_device_info& dev) {
  SheetGeometry g = computeGeometry(dev);
  const int stripH = std::max(0, g.tabBarY - g.sheetY);
  dsn_set_clip(0, g.sheetY, dev.width, stripH);
  dsn_fill(0, g.sheetY, dev.width, stripH, DSN_BLACK);
  drawCommandAndAutoStrip(dev, g);
  dsn_set_clip(0, 0, -1, -1);
  dsn_refresh();
}

// ── Story Menu (Pixel-for-Pixel Match with StoryPlayer) ──────────────────────

bool ZStoryPlayer::runStoryMenu(const dsn_device_info& dev) {
  enum class MenuAction { Resume, Undo, Restart, Settings, BackToLibrary };
  std::vector<std::string> options;
  std::vector<MenuAction> actions;
  auto addOption = [&](StrId id, MenuAction act) {
    options.emplace_back(i18n::tr(id));
    actions.push_back(act);
  };

  addOption(StrId::STORY_MENU_RESUME, MenuAction::Resume);
  if (_session.vm().canAutoUndo()) {
    addOption(StrId::Z_MENU_UNDO, MenuAction::Undo);
  }
  addOption(StrId::STORY_MENU_RESTART, MenuAction::Restart);
  if (_settings) {
    addOption(StrId::STORY_MENU_SETTINGS, MenuAction::Settings);
  }
  addOption(StrId::STORY_MENU_BACK_TO_LIB, MenuAction::BackToLibrary);

  int sel = 0;
  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  // Exact same geometry & neubrutalist styling as StoryPlayer::runStoryMenu & SettingsModal!
  const int baseW = std::min(w - kMarginX * 2 - neu::kModalShadow, 400);
  const int rowH = std::max(54, bodyH + 22);
  const int contentH = static_cast<int>(options.size()) * rowH;

  const std::string menuHeaderTitle =
      _session.storyTitle().empty() ? std::string("eenk") : _session.storyTitle();
  char menuMetaBuf[64] = {};
  auto sl = _session.vm().getStatusLine();
  if (sl.valid) {
    if (sl.isTimeGame) {
      std::snprintf(menuMetaBuf, sizeof(menuMetaBuf), "%02d:%02d",
                    static_cast<int>(sl.scoreOrHours), static_cast<int>(sl.movesOrMins));
    } else {
      std::snprintf(menuMetaBuf, sizeof(menuMetaBuf), i18n::tr(StrId::Z_MENU_SCORE_TURNS_FMT),
                    static_cast<int>(sl.scoreOrHours), static_cast<int>(sl.movesOrMins));
    }
  }
  neu::ModalBounds bounds{};
  bounds.topBarH = 8 + (bodyH + 16) + 1;
  bounds.topBarTitle = menuHeaderTitle.c_str();
  bounds.topBarMeta = menuMetaBuf[0] ? menuMetaBuf : nullptr;
  neu::ModalRect modal{};

  auto drawMenu = [&]() {
    modal = neu::drawCenteredModalFrame(dev, baseW, contentH, bounds,
                                        i18n::tr(StrId::STORY_MENU_TITLE));
    for (size_t i = 0; i < options.size(); ++i) {
      const int y = modal.innerY + static_cast<int>(i) * rowH;
      const bool isSel = (static_cast<int>(i) == sel);
      if (isSel) {
        dsn_fill(modal.innerX, y, modal.innerW, rowH, DSN_BLACK);
        neu::drawRightTriangle(modal.innerX + 12, y + rowH / 2, DSN_WHITE);
      }
      drawTextOneLine(modal.innerX + 32, y + std::max(0, (rowH - bodyH) / 2),
                      modal.innerW - 44, bodyH, options[i],
                      DSN_FONT_BODY, DSN_ALIGN_LEFT,
                      isSel ? (DSN_TEXT_BOLD | DSN_TEXT_INVERTED) : 0);
    }
    const char* hints = i18n::tr(StrId::HINT_STORY_MENU);
    dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    dsn_refresh();
  };

  drawMenu();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) return false;
    if (type == DSN_EV_PREV && sel > 0) {
      --sel;
      drawMenu();
    } else if (type == DSN_EV_NEXT && sel + 1 < static_cast<int>(options.size())) {
      ++sel;
      drawMenu();
    } else if (type == DSN_EV_CONFIRM || type == DSN_EV_TAP) {
      int pick = sel;
      if (type == DSN_EV_TAP) {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        if (!modal.contains(tx, ty)) return false;
        pick = -1;
        for (size_t i = 0; i < options.size(); ++i) {
          const int y = modal.innerY + static_cast<int>(i) * rowH;
          if (ty >= y && ty < y + rowH) {
            pick = static_cast<int>(i);
            break;
          }
        }
        if (pick < 0) continue;
        sel = pick;
      }

      switch (actions[static_cast<size_t>(pick)]) {
        case MenuAction::Resume:
          return false;

        case MenuAction::Undo:
          if (_session.performUndo(i18n::tr(StrId::Z_NOTE_UNDID))) {
            _dirtySave = true;
            saveProgress();
          }
          return false;

        case MenuAction::Restart:
          if (neu::runConfirmDialog(dev, i18n::tr(StrId::CONFIRM_RESTART_TITLE),
                                    i18n::tr(StrId::CONFIRM_RESTART_MSG),
                                    i18n::tr(StrId::BTN_RESTART), bounds)) {
            std::string savePath = makeAppSavePath(_storyPath.c_str());
            if (!savePath.empty()) {
              dsn_fs_delete(savePath.c_str(), static_cast<int>(savePath.size()));
            }
            _wrapCache.clear();
            _session.restart();
            _dirtySave = false;
            return false;
          }
          drawMenu();
          break;

        case MenuAction::Settings:
          if (_settings && runSettingsModal(dev, *_settings, bounds, [&]() {
                loadStoryFont();
                rebuildTranscriptLayout(dev);
                scrollToTurnStart(dev, _lastTurnFirstLine);
              })) {
            return false;  // Dismiss modal immediately so the new font is visible (matches StoryPlayer!)
          }
          drawMenu();
          break;

        case MenuAction::BackToLibrary:
          return true;
      }
    }
  }
}

// ── Main Interactive Event Loop ──────────────────────────────────────────────

bool ZStoryPlayer::run(const dsn_device_info& dev, const std::string& storyPath,
                       AppSettings& settings, bool isResume) {
  if (!dev.has_touch) {
    showTouchRequiredModal(dev);
    return true;
  }

  _settings = &settings;
  _wrapCache.clear();
  _activeTab = SheetTab::Move;
  _actionsPage = 0;
  _wordsPage = 0;
  _dirtySave = false;

  // Show the shared neubrutalist loading card immediately BEFORE SD reads, font load, and VM init!
  const bool hasSaved = isResume || fileExists(makeAppSavePath(storyPath.c_str()).c_str());
  showLoadingScreen(dev, storyPath, hasSaved);

  if (!loadStory(storyPath)) {
    return false;
  }
  loadStoryFont();

  bool resumed = false;
  if (hasSaved) {
    if (loadSavedProgress()) {
      resumed = true;
      // Re-step prompt opcode cleanly, then show current room via story-language "look".
      advanceVM();
      if (_session.vm().status() == eenk::ZStepStatus::NeedLineInput) {
        _session.appendNote(i18n::tr(StrId::Z_NOTE_RESUMED));
        if (_session.vm().submitLine(_session.lexicon().lookCommand())) advanceVM();
      }
    }
  }
  if (!resumed) {
    advanceVM();
  }

  drawFull(dev);

  for (;;) {
    uint32_t ev = dsn_wait_event();
    int kind = static_cast<int>(ev & 0xFFu);

    if (kind == DSN_EV_BACK) {
      if (_dirtySave) saveProgress();
      return true;
    }

    if (kind == DSN_EV_CONFIRM && (ev & DSN_EV_HELD)) {
      if (runStoryMenu(dev)) {
        if (_dirtySave) saveProgress();
        return true;
      }
      drawFull(dev);
      continue;
    }

    // Physical Confirm press advances single-keypress pauses (e.g. Galatea prologue / menus).
    if (kind == DSN_EV_CONFIRM && _session.vm().status() == eenk::ZStepStatus::NeedCharInput) {
      executeSingleChar(dev, '\r');
      continue;
    }

    // Transcript scrolling via buttons or vertical swipes
    if (kind == DSN_EV_PREV || kind == DSN_EV_SWIPE_DOWN) {
      SheetGeometry g = computeGeometry(dev);
      int pageStep = std::max(40, (g.vpBot - g.vpTop) - narrativeLineHeight());
      int nextY = std::max(0, _scrollY - pageStep);
      if (nextY != _scrollY) {
        _scrollY = nextY;
        drawTranscript(dev, g);
        dsn_refresh();
      }
      continue;
    }
    if (kind == DSN_EV_NEXT || kind == DSN_EV_SWIPE_UP) {
      SheetGeometry g = computeGeometry(dev);
      int vpH = std::max(1, g.vpBot - g.vpTop);
      int pageStep = std::max(40, vpH - narrativeLineHeight());
      int maxS = std::max(0, _totalContentH - vpH);
      int nextY = std::min(maxS, _scrollY + pageStep);
      if (nextY != _scrollY) {
        _scrollY = nextY;
        drawTranscript(dev, g);
        dsn_refresh();
      }
      continue;
    }

    // Horizontal swipe on bottom sheet cycles sheet palettes (disabled in single-key mode).
    if ((kind == DSN_EV_SWIPE_LEFT || kind == DSN_EV_SWIPE_RIGHT) &&
        _session.vm().status() != eenk::ZStepStatus::NeedCharInput) {
      int cur = static_cast<int>(_activeTab);
      cur = (kind == DSN_EV_SWIPE_LEFT) ? ((cur + 1) % 4) : ((cur + 3) % 4);
      _activeTab = static_cast<SheetTab>(cur);
      redrawSheetPartial(dev);
      continue;
    }

    if (kind != DSN_EV_TAP && kind != DSN_EV_LONG_PRESS) continue;
    int tx = static_cast<int>((ev >> 8) & 0xFFFu);
    int ty = static_cast<int>((ev >> 20) & 0xFFFu);

    // 1. Top-right menu button
    if (_menuBtnRect.contains(tx, ty)) {
      if (runStoryMenu(dev)) {
        if (_dirtySave) saveProgress();
        return true;
      }
      drawFull(dev);
      continue;
    }

    // 2. Scroll triangles in narrative viewport
    if (_scrollUpRect.contains(tx, ty)) {
      SheetGeometry g = computeGeometry(dev);
      int pageStep = std::max(40, (g.vpBot - g.vpTop) - narrativeLineHeight());
      _scrollY = std::max(0, _scrollY - pageStep);
      drawTranscript(dev, g);
      dsn_refresh();
      continue;
    }
    if (_scrollDownRect.contains(tx, ty)) {
      SheetGeometry g = computeGeometry(dev);
      int vpH = std::max(1, g.vpBot - g.vpTop);
      int pageStep = std::max(40, vpH - narrativeLineHeight());
      _scrollY = std::min(std::max(0, _totalContentH - vpH), _scrollY + pageStep);
      drawTranscript(dev, g);
      dsn_refresh();
      continue;
    }

    // 3. Command bar & smart strip chips (checked before sheet grid)
    bool handled = false;
    for (const auto& ch : _cmdBarHits) {
      if (!ch.rect.contains(tx, ty)) continue;
      handled = true;
      if (ch.role == "send") {
        if (!trimCopy(_session.commandBuffer()).empty()) {
          executeCommand(dev, _session.commandBuffer());
        }
      } else if (ch.role == "bs") {
        if (_session.commandBuffer().empty()) break;  // Disabled when buffer is empty (no redundant refresh!)
        if (kind == DSN_EV_LONG_PRESS) _session.clearCommand();
        else _session.backspaceToken();
        if (_activeTab == SheetTab::Words ||
            (_activeTab == SheetTab::Move && _session.commandBuffer().empty())) {
          redrawSheetPartial(dev);
        } else {
          redrawCommandBarPartial(dev);
        }
      } else if (ch.role == "kb") {
        char buf[128] = {};
        int n = dsn_text_input(i18n::tr(StrId::Z_KB_PROMPT),
                               static_cast<int>(std::strlen(i18n::tr(StrId::Z_KB_PROMPT))),
                               buf, static_cast<int>(sizeof(buf) - 1));
        // Always reset clip and force full panel clear after CrossPoint's modal OSK returns!
        dsn_set_clip(0, 0, -1, -1);
        if (n > 0) {
          if (n >= static_cast<int>(sizeof(buf))) n = static_cast<int>(sizeof(buf)) - 1;
          buf[n] = '\0';
          for (int ci = 0; ci < n; ++ci) {
            if (static_cast<unsigned char>(buf[ci]) < 0x20) buf[ci] = ' ';
          }
          std::string entered = trimCopy(buf);
          if (!entered.empty()) {
            // Insert typed text into command box and return to main UI WITHOUT auto-submitting!
            _session.appendToken(entered);
          }
        }
        drawFull(dev);
      } else if (ch.role == "auto") {
        bool wasEmpty = _session.commandBuffer().empty();
        _session.replaceLastToken(ch.value);
        if (kind == DSN_EV_LONG_PRESS) {
          executeCommand(dev, _session.commandBuffer());
        } else if (_activeTab == SheetTab::Words ||
                   (_activeTab == SheetTab::Move && wasEmpty != _session.commandBuffer().empty())) {
          redrawSheetPartial(dev);
        } else {
          redrawCommandBarPartial(dev);
        }
      } else if (ch.role == "smart") {
        const auto& lex = _session.lexicon();
        if (_session.commandBuffer().empty() &&
            (ch.value == lex.yesWord() || ch.value == lex.noWord())) {
          executeCommand(dev, ch.value);
        } else {
          bool wasEmpty = _session.commandBuffer().empty();
          _session.appendToken(ch.value);
          if (kind == DSN_EV_LONG_PRESS) {
            executeCommand(dev, _session.commandBuffer());
          } else if (_activeTab == SheetTab::Words ||
                     (_activeTab == SheetTab::Move && wasEmpty != _session.commandBuffer().empty())) {
            redrawSheetPartial(dev);
          } else {
            redrawCommandBarPartial(dev);
          }
        }
      }
      break;
    }
    if (handled) continue;

    // 4. Bottom sheet tabs & palette grid
    for (const auto& ch : _sheetHits) {
      if (!ch.rect.contains(tx, ty)) continue;
      handled = true;
      if (ch.role == "tab") {
        SheetTab next = _activeTab;
        if (ch.value == "move") next = SheetTab::Move;
        else if (ch.value == "actions") next = SheetTab::Actions;
        else if (ch.value == "words") next = SheetTab::Words;
        else if (ch.value == "history") next = SheetTab::History;
        if (next != _activeTab) {
          _activeTab = next;
          redrawSheetPartial(dev);
        }
      } else if (ch.role == "key") {
        uint8_t k = ch.value.empty() ? 13 : static_cast<uint8_t>(ch.value[0]);
        executeSingleChar(dev, k);
      } else if (ch.role == "move") {
        if (_session.commandBuffer().empty()) {
          executeCommand(dev, ch.value);
        } else {
          _session.appendToken(ch.value);
          redrawCommandBarPartial(dev);
        }
      } else if (ch.role == "hist") {
        executeCommand(dev, ch.value);
      } else if (ch.role == "verb" || ch.role == "prep" || ch.role == "word") {
        _session.appendToken(ch.value);
        if (kind == DSN_EV_LONG_PRESS) {
          executeCommand(dev, _session.commandBuffer());
        } else {
          redrawCommandBarPartial(dev);
        }
      } else if (ch.role == "more_act") {
        ++_actionsPage;
        redrawSheetPartial(dev);
      } else if (ch.role == "more_words") {
        ++_wordsPage;
        redrawSheetPartial(dev);
      }
      break;
    }
    if (handled) continue;

    // 5. Tappable words directly inside the narrative prose! (Hold to append & execute!)
    for (const auto& pw : _proseHits) {
      if (pw.rect.contains(tx, ty)) {
        bool wasEmpty = _session.commandBuffer().empty();
        _session.appendToken(pw.word);
        if (kind == DSN_EV_LONG_PRESS) {
          executeCommand(dev, _session.commandBuffer());
        } else if (_activeTab == SheetTab::Words ||
                   (_activeTab == SheetTab::Move && wasEmpty != _session.commandBuffer().empty())) {
          redrawSheetPartial(dev);
        } else {
          redrawCommandBarPartial(dev);
        }
        handled = true;
        break;
      }
    }
    if (handled) continue;
  }
}

}  // namespace eenk_dsn
