#include "StoryLibrary.h"
#include "DessenFs.h"
#include "HelpModal.h"
#include "NeuUi.h"
#include "PerfLog.h"
#include "SettingsModal.h"
#include "StoryCatalog.h"
#include "i18n/I18n.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

extern "C" {
uint32_t eenk_heap_used(void);
uint32_t eenk_heap_capacity(void);
}

namespace eenk_dsn {

namespace {

constexpr int kCardGap = 14;
constexpr int kShadowOff = 6;

uint32_t readU32LE(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool hasBinExt(const std::string& name) {
  if (name.size() < 4) return false;
  const char* ext = name.c_str() + name.size() - 4;
  return (ext[0] == '.') &&
         (ext[1] == 'b' || ext[1] == 'B') &&
         (ext[2] == 'i' || ext[2] == 'I') &&
         (ext[3] == 'n' || ext[3] == 'N');
}

std::string stemFromPath(const std::string& path) {
  size_t slash = path.find_last_of('/');
  std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
  size_t dot = base.find_last_of('.');
  if (dot != std::string::npos) base.resize(dot);
  return base.empty() ? std::string(i18n::tr(StrId::STORY_FALLBACK_NAME)) : base;
}

void drawTextClamped(int x, int y, int w, int h, const std::string& s,
                     int font, int align, int flags) {
  if (w <= 0 || h <= 0 || s.empty()) return;
  int len = static_cast<int>(s.size());
  if (len > 199) len = 199;
  dsn_text_box(x, y, w, h, s.c_str(), len, font, align, 1, flags);
  PerfLog::counters().textCalls++;
}

int measureTextW(const std::string& s, int font, int flags) {
  if (s.empty()) return 0;
  int len = static_cast<int>(s.size());
  if (len > 199) len = 199;
  unsigned packed = dsn_measure_text(s.c_str(), len, font, flags);
  PerfLog::counters().measureCalls++;
  PerfLog::counters().measureBytes += static_cast<uint32_t>(len);
  return static_cast<int>(packed >> 16);
}

// Word-wrap a short title across up to `maxLines` lines using exact host metrics.
std::vector<std::string> wrapTitleLines(const std::string& title, int maxWidth,
                                        int font, int flags, int maxLines) {
  std::vector<std::string> out;
  if (title.empty() || maxWidth <= 0 || maxLines <= 0) return out;
  if (measureTextW(title, font, flags) <= maxWidth || maxLines == 1) {
    out.push_back(title);
    return out;
  }

  std::vector<std::string> words;
  size_t i = 0;
  while (i < title.size()) {
    while (i < title.size() && (title[i] == ' ' || title[i] == '\t')) ++i;
    size_t j = i;
    while (j < title.size() && title[j] != ' ' && title[j] != '\t') ++j;
    if (j > i) words.push_back(title.substr(i, j - i));
    i = j;
  }
  if (words.empty()) return out;

  std::string cur;
  for (size_t wi = 0; wi < words.size(); ++wi) {
    if (static_cast<int>(out.size()) + 1 == maxLines) {
      // Final allowed line: keep remaining words; host dsn_text_box ellipsizes cleanly if needed.
      std::string rest = cur;
      for (size_t k = wi; k < words.size(); ++k) {
        if (!rest.empty()) rest.push_back(' ');
        rest += words[k];
      }
      if (!rest.empty()) out.push_back(std::move(rest));
      cur.clear();
      break;
    }
    std::string candidate = cur.empty() ? words[wi] : (cur + " " + words[wi]);
    if (!cur.empty() && measureTextW(candidate, font, flags) > maxWidth) {
      out.push_back(std::move(cur));
      cur = words[wi];
    } else {
      cur = std::move(candidate);
    }
  }
  if (!cur.empty() && static_cast<int>(out.size()) < maxLines) {
    out.push_back(std::move(cur));
  }
  return out;
}

// Fast single-read probe of `@thumbnail` inside a story's ENKM `.media` sidecar.
void probeThumbnail(StoryEntry& out) {
  if (!out.hasMedia) return;
  std::string mp = eenk::mediaPathForStory(out.binPath.c_str());
  if (mp.empty()) return;

  // ENKM header is 8 bytes + 20 bytes per dictionary entry; 256 bytes covers up to 12 entries in 1 read.
  uint8_t buf[256];
  const int plen = static_cast<int>(mp.size());
  const int got = dsn_fs_read_at(mp.c_str(), plen, 0, buf, static_cast<int>(sizeof(buf)));
  PerfLog::counters().fsReadCalls++;
  if (got > 0) PerfLog::counters().fsReadBytes += static_cast<uint32_t>(got);
  if (got < 28 || readU32LE(buf) != 0x4D4B4E45u) return;  // "ENKM"

  const uint32_t numEntries = std::min<uint32_t>(readU32LE(buf + 4), 256u);
  const uint32_t targetHash = eenk::fnv1a32("@thumbnail");

  auto inspectEntry = [&](const uint8_t* p) -> bool {
    if (readU32LE(p) != targetHash) return false;
    const uint32_t offset = readU32LE(p + 4);
    const uint32_t size = readU32LE(p + 8);
    const uint32_t w = readU32LE(p + 12);
    const uint32_t h = readU32LE(p + 16);
    if (size > 0 && size <= 16384 && w > 0 && w <= 256 && h > 0 && h <= 256) {
      out.mediaPath = mp;
      out.thumbOffset = offset;
      out.thumbSize = size;
      out.thumbW = static_cast<uint16_t>(w);
      out.thumbH = static_cast<uint16_t>(h);
      return true;
    }
    return false;
  };

  const uint32_t inFirst = std::min<uint32_t>(numEntries, static_cast<uint32_t>((got - 8) / 20));
  for (uint32_t i = 0; i < inFirst; ++i) {
    if (inspectEntry(buf + 8 + i * 20)) return;
  }

  // Fallback for media sidecars with > 12 entries.
  for (uint32_t i = inFirst; i < numEntries; ) {
    const uint32_t batch = std::min<uint32_t>(12u, numEntries - i);
    const int want = static_cast<int>(batch * 20u);
    const int n = dsn_fs_read_at(mp.c_str(), plen, 8u + i * 20u, buf, want);
    PerfLog::counters().fsReadCalls++;
    if (n > 0) PerfLog::counters().fsReadBytes += static_cast<uint32_t>(n);
    if (n < 20) break;
    const uint32_t avail = static_cast<uint32_t>(n / 20);
    for (uint32_t j = 0; j < avail; ++j) {
      if (inspectEntry(buf + j * 20)) return;
    }
    i += avail;
  }
}

void drawThumbnail(const StoryEntry& e, int x, int y, int maxW, int maxH) {
  if (e.thumbSize == 0 || e.thumbW == 0 || e.thumbH == 0 || e.mediaPath.empty()) return;
  const int fileRowBytes = (static_cast<int>(e.thumbW) + 7) / 8;
  const int drawW = std::min<int>(e.thumbW, maxW);
  const int drawH = std::min<int>(e.thumbH, maxH);
  if (drawW <= 0 || drawH <= 0 || fileRowBytes <= 0) return;

  const int expectedBytes = fileRowBytes * drawH;
  if (expectedBytes <= 0 || expectedBytes > 16384) return;

  std::vector<uint8_t> pixels(static_cast<size_t>(expectedBytes));
  const int got = dsn_fs_read_at(e.mediaPath.c_str(), static_cast<int>(e.mediaPath.size()),
                                 e.thumbOffset, pixels.data(), expectedBytes);
  PerfLog::counters().fsReadCalls++;
  if (got > 0) PerfLog::counters().fsReadBytes += static_cast<uint32_t>(got);
  if (got < expectedBytes) return;

  const int drawRowBytes = (drawW + 7) / 8;
  if (drawRowBytes < fileRowBytes) {
    for (int r = 1; r < drawH; ++r) {
      std::memmove(pixels.data() + r * drawRowBytes,
                   pixels.data() + r * fileRowBytes,
                   static_cast<size_t>(drawRowBytes));
    }
  }

  const int bmpBytes = drawRowBytes * drawH;
  dsn_bitmap(x, y, drawW, drawH, pixels.data(), bmpBytes,
             drawW, drawH, DSN_BITMAP_MASK, DSN_BITMAP_CENTER, DSN_BLACK, 0);
  PerfLog::counters().bitmapCalls++;
  PerfLog::counters().bitmapBytes += static_cast<uint32_t>(bmpBytes);
}

bool probeStoryEntry(const std::string& binPath, StoryEntry& out) {
  uint8_t hdr[eenk::StoryMetadata::SIZE];
  const int plen = static_cast<int>(binPath.size());
  const int got = dsn_fs_read_at(binPath.c_str(), plen, 0, hdr, static_cast<int>(sizeof(hdr)));
  PerfLog::counters().fsReadCalls++;
  if (got > 0) PerfLog::counters().fsReadBytes += static_cast<uint32_t>(got);
  if (got < 16) return false;

  out = StoryEntry{};
  out.binPath = binPath;

  eenk::StoryMetadata meta{};
  if (got >= static_cast<int>(eenk::StoryMetadata::SIZE) &&
      eenk::StoryMetadata::parse(hdr, static_cast<size_t>(got), &meta)) {
    out.title = meta.title[0] ? std::string(meta.title) : stemFromPath(binPath);
    out.author = meta.author[0] ? std::string(meta.author) : std::string();
    char fbuf[16];
    if (meta.getFontStem(fbuf, sizeof(fbuf))) {
      out.fontStem = fbuf;
    }
    out.hasMedia = meta.hasMediaSidecar();
  } else {
    out.title = stemFromPath(binPath);
  }

  std::string savePath = makeAppSavePath(binPath.c_str());
  out.hasSave = fileExists(savePath.c_str());
  probeThumbnail(out);
  return true;
}

void scanRoot(const char* root, std::vector<StoryEntry>& out) {
  std::vector<std::string> entries;
  if (!listDir(root, entries)) return;

  for (const auto& name : entries) {
    if (name.empty() || name[0] == '.') continue;
    if (name.back() == '/') {
      std::string subDir = std::string(root) + "/" + name.substr(0, name.size() - 1);
      std::vector<std::string> subEntries;
      if (!listDir(subDir.c_str(), subEntries)) continue;
      for (const auto& sub : subEntries) {
        if (sub.empty() || sub[0] == '.' || sub.back() == '/') continue;
        if (!hasBinExt(sub)) continue;
        StoryEntry entry;
        if (probeStoryEntry(subDir + "/" + sub, entry)) {
          out.push_back(std::move(entry));
        }
      }
    } else if (hasBinExt(name)) {
      StoryEntry entry;
      if (probeStoryEntry(std::string(root) + "/" + name, entry)) {
        out.push_back(std::move(entry));
      }
    }
  }
}

void scanAppDirStories(std::vector<StoryEntry>& out) {
  const std::string dir = appDir();
  if (dir.empty()) return;
  std::vector<std::string> entries;
  if (!listDir(dir.c_str(), entries)) return;

  for (const auto& name : entries) {
    if (name.empty() || name[0] == '.' || name.back() == '/') continue;
    if (!hasBinExt(name)) continue;
    if (name == "app.bin" || name == "eenk_dl_tmp.bin") continue;
    const std::string fullPath = dir + "/" + name;

    // Require a valid "eenk" StoryMetadata header so host/plugin binaries are never listed.
    uint8_t hdr[16];
    const int got = dsn_fs_read_at(fullPath.c_str(), static_cast<int>(fullPath.size()),
                                   0, hdr, static_cast<int>(sizeof(hdr)));
    if (got < 8 || !eenk::StoryMetadata::hasHeader(hdr, static_cast<size_t>(got))) continue;

    StoryEntry entry;
    if (probeStoryEntry(fullPath, entry)) {
      bool dup = false;
      for (const auto& existing : out) {
        if (existing.title == entry.title && existing.author == entry.author) {
          dup = true;
          break;
        }
      }
      if (!dup) out.push_back(std::move(entry));
    }
  }
}

struct EmptyCtaBox {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  bool contains(int px, int py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
};

EmptyCtaBox computeEmptyCta(const dsn_device_info& dev, int textBlockBottomY) {
  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  EmptyCtaBox b;
  b.w = std::min(w - neu::kGutter * 2 - kShadowOff, 340);
  b.h = std::max(54, bodyH + 22);
  b.x = (w - b.w - kShadowOff) / 2;
  b.y = textBlockBottomY + 24;
  return b;
}

}  // namespace

void StoryLibrary::scan() {
  const uint32_t t0 = PerfLog::nowSec();
  const PerfCounters c0 = PerfLog::snapshot();

  _entries.clear();
  scanRoot("/stories", _entries);
  if (_entries.empty()) {
    scanRoot("/eenk", _entries);
  }
  scanAppDirStories(_entries);
  std::sort(_entries.begin(), _entries.end(), [](const StoryEntry& a, const StoryEntry& b) {
    return a.title < b.title;
  });

  size_t thumbs = 0;
  for (const auto& e : _entries) {
    if (e.thumbSize > 0) ++thumbs;
  }

  const uint32_t dt = PerfLog::nowSec() - t0;
  const PerfCounters dc = PerfLog::snapshot() - c0;
  PerfLog::logf("LIB_SCAN stories=%u thumbs=%u dt=%us fs_reads=%u(%uB) heap=%u/%uKB",
                static_cast<unsigned>(_entries.size()), static_cast<unsigned>(thumbs),
                static_cast<unsigned>(dt),
                static_cast<unsigned>(dc.fsReadCalls), static_cast<unsigned>(dc.fsReadBytes),
                static_cast<unsigned>(eenk_heap_used() / 1024),
                static_cast<unsigned>(eenk_heap_capacity() / 1024));
  PerfLog::flush();
}

int StoryLibrary::rowHeight(const dsn_device_info& dev) const {
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int minCard = std::max(108, bodyH * 2 + smallH * 2 + 28);
  const int barH = bodyH + 16;
  const int topY = 8 + barH + 16;
  const int bottomLimit = static_cast<int>(dev.height) - static_cast<int>(dev.hint_height) - 24;
  const int avail = std::max(minCard, bottomLimit - topY);

  // Target 160px tall cards (4px border + 152px native @thumbnail + 4px border),
  // matching native eenk's 4-card-per-page library layout on 466x788 / 480x800.
  constexpr int kIdealCardH = 160;
  if (avail >= kIdealCardH * 2 + kCardGap) {
    return kIdealCardH;
  }
  return std::min(kIdealCardH, std::max(minCard, avail));
}

int StoryLibrary::rowsPerPage(const dsn_device_info& dev) const {
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int barH = bodyH + 16;
  const int topY = 8 + barH + 16;
  const int bottomLimit = static_cast<int>(dev.height) - static_cast<int>(dev.hint_height) - 24;
  const int avail = bottomLimit - topY;
  const int rh = rowHeight(dev);
  return std::max(1, (avail + kCardGap) / (rh + kCardGap));
}

void StoryLibrary::draw(const dsn_device_info& dev, int selected, int pageOffset,
                        const char* statusOverride) const {
  (void)statusOverride;
  const int w = dev.width;
  const int h = dev.height;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int barH = bodyH + 16;

  dsn_set_clip(0, 0, -1, -1);
  dsn_clear();

  // Top bar (dessen screen standard): back arrow (exit to launcher on touch),
  // bold title, story/page counter, menu icon (≡), solid black rule.
  // Battery widget is shown only when the menu modal is open.
  neu::drawBackArrow(neu::kGutter, 8, barH);

  const int perPage = rowsPerPage(dev);
  const int totalPages = _entries.empty()
                             ? 1
                             : (static_cast<int>(_entries.size()) + perPage - 1) / perPage;
  const int curPage = _entries.empty() ? 1 : (pageOffset / perPage + 1);

  std::string rightText;
  if (totalPages > 1) {
    rightText = i18n::format("%d / %d", curPage, totalPages);
  } else {
    rightText = i18n::format(
        i18n::tr(_entries.size() == 1 ? StrId::LIB_COUNT_ONE_FMT : StrId::LIB_COUNT_MANY_FMT),
        static_cast<unsigned>(_entries.size()));
  }
  const int menuIconX = w - neu::kGutter - 22;
  neu::drawMenuIcon(menuIconX, 8, barH);
  const int countRightX = menuIconX - 14;
  const int countW = 104;
  drawTextClamped(countRightX - countW, 8, countW, barH, rightText,
                  DSN_FONT_SMALL, DSN_ALIGN_RIGHT, 0);
  const int titleMaxW = std::max(60, (countRightX - countW - 8) - (neu::kGutter + 32));
  drawTextClamped(neu::kGutter + 32, 8, titleMaxW, barH, "eenk",
                  DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);
  dsn_line(neu::kGutter, 8 + barH, w - neu::kGutter, 8 + barH, 1, DSN_BLACK);

  const int contentTop = 8 + barH + 16;
  const int bottomLimit = h - static_cast<int>(dev.hint_height) - 24;

  if (_entries.empty()) {
    const int textW = w - neu::kGutter * 2 - 24;
    const auto helpLines = wrapTitleLines(
        i18n::tr(StrId::LIB_EMPTY_HELP),
        textW, DSN_FONT_SMALL, 0, 4);
    const int helpH = static_cast<int>(helpLines.size()) * (smallH + 4);
    const int ctaH = std::max(54, bodyH + 22);
    const int totalBlockH = bodyH + 10 + helpH + 24 + ctaH + kShadowOff;
    int ty = contentTop + std::max(24, (bottomLimit - contentTop - totalBlockH) / 2);

    drawTextClamped(neu::kGutter + 12, ty, textW, bodyH, i18n::tr(StrId::LIB_EMPTY_TITLE),
                    DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
    ty += bodyH + 10;
    for (const auto& hl : helpLines) {
      drawTextClamped(neu::kGutter + 12, ty, textW, smallH, hl,
                      DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);
      ty += smallH + 4;
    }

    const EmptyCtaBox cta = computeEmptyCta(dev, ty);
    neu::drawPrimaryButton(cta.x, cta.y, cta.w, cta.h, i18n::tr(StrId::LIB_EMPTY_CTA), kShadowOff);

    const char* emptyHints = i18n::tr(StrId::HINT_LIB_EMPTY);
    dsn_button_hints(emptyHints, static_cast<int>(std::strlen(emptyHints)));
    dsn_refresh();
    return;
  } else {
    if (pageOffset > 0) {
      neu::drawUpTriangle(w / 2, 8 + barH + 5);
    }

    const int rh = rowHeight(dev);
    const int cardX = neu::kGutter;
    const int cardW = w - neu::kGutter * 2 - kShadowOff;
    const int endIdx = std::min(static_cast<int>(_entries.size()), pageOffset + perPage);

    for (int i = pageOffset; i < endIdx; ++i) {
      const StoryEntry& e = _entries[static_cast<size_t>(i)];
      const int y = contentTop + (i - pageOffset) * (rh + kCardGap);
      const bool isSel = (i == selected);
      const int borderW = isSel ? 4 : 3;

      // Neubrutalist card: thick sharp border, hard offset drop shadow on selection.
      neu::drawBox(cardX, y, cardW, rh, borderW, isSel ? kShadowOff : 0);

      const int inX = cardX + borderW;
      const int inY = y + borderW;
      const int inW = cardW - borderW * 2;
      const int inH = rh - borderW * 2;

      int textX = inX + 14;
      if (e.thumbSize > 0 && e.thumbW > 0 && e.thumbH > 0) {
        const int drawW = std::min<int>(e.thumbW, inH);
        const int drawH = std::min<int>(e.thumbH, inH);
        const int tx = inX;
        const int ty = inY + (inH - drawH) / 2;
        drawThumbnail(e, tx, ty, drawW, drawH);
        // Crisp 2px vertical separator between thumbnail and card copy
        dsn_fill(tx + drawW, inY, 2, inH, DSN_BLACK);
        textX = tx + drawW + 14;
      }

      const int textW = (inX + inW - 12) - textX;
      if (textW <= 16) continue;

      const bool hasAuthor = !e.author.empty();
      const int lineGap = 2;
      const int statusH = std::max(smallH, 16);
      int metaH = 0;
      if (hasAuthor) metaH += 4 + smallH;
      if (e.hasSave) metaH += 6 + statusH;
      // Reserve exact vertical budget for author + "In progress" so long titles
      // clamp cleanly to 2 lines (with ellipsis) instead of overflowing the card.
      const int availTitleH = inH - 12 - metaH;
      const int maxTitleLines =
          std::max(1, std::min(3, (availTitleH + lineGap) / (bodyH + lineGap)));
      const auto titleLines =
          wrapTitleLines(e.title, textW, DSN_FONT_BODY, DSN_TEXT_BOLD, maxTitleLines);

      int blockH = static_cast<int>(titleLines.size()) * (bodyH + lineGap) - lineGap;
      if (hasAuthor) blockH += 4 + smallH;
      if (e.hasSave) blockH += 6 + statusH;

      int ty = inY + std::max(6, (inH - blockH) / 2);
      for (size_t li = 0; li < titleLines.size(); ++li) {
        drawTextClamped(textX, ty, textW, bodyH, titleLines[li],
                        DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);
        ty += bodyH + (li + 1 < titleLines.size() ? lineGap : 0);
      }

      if (hasAuthor) {
        ty += 4;
        drawTextClamped(textX, ty, textW, smallH, e.author, DSN_FONT_SMALL, DSN_ALIGN_LEFT, 0);
        ty += smallH;
      }

      if (e.hasSave) {
        ty += 6;
        neu::drawSaveIcon(textX, ty + (statusH - 14) / 2, DSN_BLACK);
        drawTextClamped(textX + 20, ty, textW - 20, statusH, i18n::tr(StrId::LIB_IN_PROGRESS),
                        DSN_FONT_SMALL, DSN_ALIGN_LEFT, 0);
      }
    }

    if (endIdx < static_cast<int>(_entries.size())) {
      neu::drawDownTriangle(w / 2, bottomLimit + 8);
    }
  }

  const char* hints = i18n::tr(StrId::HINT_LIB);
  dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
  dsn_refresh();
}

namespace {

CatalogResult runLibraryMenu(const dsn_device_info& dev, AppSettings& settings,
                             const std::vector<StoryEntry>& entries) {
  static const StrId kItemIds[] = {
      StrId::LIB_MENU_CATALOG,
      StrId::LIB_MENU_SETTINGS,
      StrId::LIB_MENU_ABOUT_HELP,
  };
  constexpr int kCount = 3;
  CatalogResult catRes{};

  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int barH = bodyH + 16;
  const int rowH = std::max(54, bodyH + 22);
  const int baseW = std::min(static_cast<int>(dev.width) - neu::kGutter * 2 - neu::kModalShadow, 400);
  const int contentH = kCount * rowH;

  // Solid black menu top bar hides the inactive Library back arrow and shows
  // the battery widget while the modal is open, matching Story Menu.
  neu::ModalBounds bounds{};
  bounds.topBarH = 8 + barH + 1;
  bounds.topBarTitle = "eenk";
  neu::ModalRect modal{};
  int sel = 0;

  auto drawMenu = [&]() {
    modal = neu::drawCenteredModalFrame(dev, baseW, contentH, bounds, i18n::tr(StrId::LIB_MENU_TITLE));
    for (int i = 0; i < kCount; ++i) {
      const int y = modal.innerY + i * rowH;
      const bool isSel = (i == sel);
      if (isSel) {
        dsn_fill(modal.innerX, y, modal.innerW, rowH, DSN_BLACK);
        neu::drawRightTriangle(modal.innerX + 12, y + rowH / 2, DSN_WHITE);
      }
      const char* s = i18n::tr(kItemIds[i]);
      dsn_text_box(modal.innerX + 32, y, modal.innerW - 44, rowH,
                   s, static_cast<int>(std::strlen(s)),
                   DSN_FONT_BODY, DSN_ALIGN_LEFT, 1,
                   isSel ? (DSN_TEXT_BOLD | DSN_TEXT_INVERTED) : 0);
    }
    const char* hints = i18n::tr(StrId::HINT_MENU);
    dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    dsn_refresh();
  };

  drawMenu();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) return catRes;
    if (type == DSN_EV_PREV && sel > 0) {
      --sel;
      drawMenu();
    } else if (type == DSN_EV_NEXT && sel + 1 < kCount) {
      ++sel;
      drawMenu();
    } else if (type == DSN_EV_CONFIRM || type == DSN_EV_TAP) {
      int pick = sel;
      if (type == DSN_EV_TAP) {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        if (!modal.contains(tx, ty)) return catRes;
        pick = -1;
        for (int i = 0; i < kCount; ++i) {
          const int y = modal.innerY + i * rowH;
          if (ty >= y && ty < y + rowH) {
            pick = i;
            break;
          }
        }
        if (pick < 0) continue;
        sel = pick;
      }

      if (pick == 0) {
        return runStoryCatalog(dev, entries);
      } else if (pick == 1) {
        runSettingsModal(dev, settings, bounds);
      } else if (pick == 2) {
        runHelpModal(dev, bounds);
      }
      drawMenu();
    }
  }
}

}  // namespace

int StoryLibrary::run(const dsn_device_info& dev, AppSettings& settings, int initialSelection) {
  scan();

  int selected = initialSelection;
  if (_entries.empty()) {
    selected = 0;
  } else {
    selected = std::max(0, std::min(selected, static_cast<int>(_entries.size()) - 1));
  }

  const int perPage = rowsPerPage(dev);
  int pageOffset = _entries.empty() ? 0 : (selected / perPage) * perPage;

  auto refreshAfterCatalog = [&](const CatalogResult& cr) {
    if (!cr.installedAny) return;
    scan();
    selected = 0;
    if (!cr.lastInstalledBinPath.empty()) {
      for (size_t i = 0; i < _entries.size(); ++i) {
        if (_entries[i].binPath == cr.lastInstalledBinPath) {
          selected = static_cast<int>(i);
          break;
        }
      }
    }
    pageOffset = _entries.empty() ? 0 : (selected / perPage) * perPage;
  };

  draw(dev, selected, pageOffset);

  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    const bool held = (ev & DSN_EV_HELD) != 0;

    if (type == DSN_EV_BACK) {
      return -1;
    }

    // Long-press Confirm or tapping top-right ≡ opens the centered halftoned Library Menu.
    if (type == DSN_EV_CONFIRM && held) {
      CatalogResult cr = runLibraryMenu(dev, settings, _entries);
      refreshAfterCatalog(cr);
      draw(dev, selected, pageOffset);
      continue;
    }

    if (type == DSN_EV_TAP) {
      const int tx = static_cast<int>(DSN_EV_X(ev));
      const int ty = static_cast<int>(DSN_EV_Y(ev));
      const int bodyH = dsn_line_height(DSN_FONT_BODY);
      const int barH = bodyH + 16;
      if (ty < 8 + barH + 8 && tx >= static_cast<int>(dev.width) - neu::kGutter - 52) {
        CatalogResult cr = runLibraryMenu(dev, settings, _entries);
        refreshAfterCatalog(cr);
        draw(dev, selected, pageOffset);
        continue;
      }
    }

    if (_entries.empty()) {
      bool openCatalog = (type == DSN_EV_CONFIRM && !held);
      if (type == DSN_EV_TAP) {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        const int bodyH = dsn_line_height(DSN_FONT_BODY);
        const int smallH = dsn_line_height(DSN_FONT_SMALL);
        const int barH = bodyH + 16;
        const int contentTop = 8 + barH + 16;
        const int bottomLimit = static_cast<int>(dev.height) - static_cast<int>(dev.hint_height) - 24;
        const int textW = static_cast<int>(dev.width) - neu::kGutter * 2 - 24;
        const auto helpLines = wrapTitleLines(
            i18n::tr(StrId::LIB_EMPTY_HELP),
            textW, DSN_FONT_SMALL, 0, 4);
        const int helpH = static_cast<int>(helpLines.size()) * (smallH + 4);
        const int ctaH = std::max(54, bodyH + 22);
        const int totalBlockH = bodyH + 10 + helpH + 24 + ctaH + kShadowOff;
        const int textEndY = contentTop + std::max(24, (bottomLimit - contentTop - totalBlockH) / 2) +
                             bodyH + 10 + helpH;
        const EmptyCtaBox cta = computeEmptyCta(dev, textEndY);
        if (cta.contains(tx, ty)) openCatalog = true;
      }
      if (openCatalog) {
        CatalogResult cr = runStoryCatalog(dev, _entries);
        refreshAfterCatalog(cr);
        draw(dev, selected, pageOffset);
      }
      continue;
    }

    bool dirty = false;
    const int count = static_cast<int>(_entries.size());

    switch (type) {
      case DSN_EV_PREV:
        if (selected > 0) {
          --selected;
          if (selected < pageOffset) pageOffset = (selected / perPage) * perPage;
          dirty = true;
        }
        break;

      case DSN_EV_NEXT:
        if (selected + 1 < count) {
          ++selected;
          if (selected >= pageOffset + perPage) pageOffset = (selected / perPage) * perPage;
          dirty = true;
        }
        break;

      case DSN_EV_SWIPE_DOWN:
      case DSN_EV_SWIPE_RIGHT:
        if (pageOffset > 0) {
          pageOffset = std::max(0, pageOffset - perPage);
          selected = pageOffset;
          dirty = true;
        }
        break;

      case DSN_EV_SWIPE_UP:
      case DSN_EV_SWIPE_LEFT:
        if (pageOffset + perPage < count) {
          pageOffset += perPage;
          selected = pageOffset;
          dirty = true;
        }
        break;

      case DSN_EV_CONFIRM:
        return selected;

      case DSN_EV_TAP: {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        const int bodyH = dsn_line_height(DSN_FONT_BODY);
        const int barH = bodyH + 16;
        const int contentTop = 8 + barH + 16;
        const int bottomLimit = static_cast<int>(dev.height) - static_cast<int>(dev.hint_height) - 24;

        // Top chevron strip -> previous page
        if (pageOffset > 0 && ty >= 8 + barH && ty < contentTop) {
          pageOffset = std::max(0, pageOffset - perPage);
          selected = pageOffset;
          dirty = true;
          break;
        }
        // Bottom chevron strip -> next page
        if (pageOffset + perPage < count && ty >= bottomLimit) {
          pageOffset += perPage;
          selected = pageOffset;
          dirty = true;
          break;
        }

        const int rh = rowHeight(dev);
        const int endIdx = std::min(count, pageOffset + perPage);
        if (tx >= neu::kGutter && tx < static_cast<int>(dev.width) - neu::kGutter) {
          for (int i = pageOffset; i < endIdx; ++i) {
            const int ry = contentTop + (i - pageOffset) * (rh + kCardGap);
            if (ty >= ry && ty < ry + rh) {
              return i;
            }
          }
        }
        break;
      }

      default:
        break;
    }

    if (dirty) {
      draw(dev, selected, pageOffset);
    }
  }
}

}  // namespace eenk_dsn
