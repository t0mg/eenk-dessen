#include "StoryCatalog.h"

#include "CatalogJson.h"
#include "DessenFs.h"
#include "EenkUnpacker.h"
#include "NeuUi.h"
#include "PerfLog.h"
#include "i18n/I18n.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <eenk/EenkMeta.h>
#include <eenk/EenkPackage.h>
#include <eenk/EenkZBlorb.h>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

namespace {

constexpr int kCardGap = 12;
constexpr int kShadowOff = 6;
constexpr size_t kCatalogBufCap = 65536;
constexpr size_t kMaxEenkArchiveBytes = 2560u * 1024;
constexpr const char* kThumbCacheName = "catimg";
constexpr int kThumbCacheSlots = 24;
constexpr int kThumbConvertHeight = 148;

inline int32_t readI32LE(const uint8_t* p) {
  return static_cast<int32_t>(
      static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
      (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24));
}

bool hasReadyThumb(const CatalogEntry& e) {
  return e.thumbSource != CatalogThumbSource::None && !e.thumbPath.empty();
}

void drawTextClamped(int x, int y, int w, int h, const std::string& s,
                     int font, int align, int flags) {
  if (w <= 0 || h <= 0 || s.empty()) return;
  const int len = std::min(199, static_cast<int>(s.size()));
  dsn_text_box(x, y, w, h, s.c_str(), len, font, align, 1, flags);
}

int measureTextW(const std::string& s, int font, int flags = 0) {
  if (s.empty()) return 0;
  const int len = std::min(199, static_cast<int>(s.size()));
  return static_cast<int>(dsn_measure_text(s.c_str(), len, font, flags) >> 16);
}

std::vector<std::string> wrapLines(const std::string& text, int maxW, int font,
                                   int flags, int maxLines = 0) {
  std::vector<std::string> out;
  if (text.empty() || maxW <= 0) return out;
  if (maxLines == 1 || measureTextW(text, font, flags) <= maxW) {
    out.push_back(text);
    return out;
  }

  std::vector<std::string> words;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
    size_t j = i;
    while (j < text.size() && text[j] != ' ' && text[j] != '\t') ++j;
    if (j > i) words.push_back(text.substr(i, j - i));
    i = j;
  }
  if (words.empty()) return out;

  std::string cur;
  for (size_t wi = 0; wi < words.size(); ++wi) {
    if (maxLines > 0 && static_cast<int>(out.size()) + 1 == maxLines) {
      std::string rest = cur;
      for (size_t k = wi; k < words.size(); ++k) {
        if (!rest.empty()) rest.push_back(' ');
        rest += words[k];
      }
      if (!rest.empty()) out.push_back(std::move(rest));
      cur.clear();
      break;
    }
    std::string cand = cur.empty() ? words[wi] : (cur + " " + words[wi]);
    if (!cur.empty() && measureTextW(cand, font, flags) > maxW) {
      out.push_back(std::move(cur));
      cur = words[wi];
    } else {
      cur = std::move(cand);
    }
  }
  if (!cur.empty() && (maxLines <= 0 || static_cast<int>(out.size()) < maxLines)) {
    out.push_back(std::move(cur));
  }
  return out;
}

std::string urlBasename(const std::string& url) {
  size_t q = url.find('?');
  std::string clean = (q == std::string::npos) ? url : url.substr(0, q);
  size_t slash = clean.find_last_of('/');
  return (slash == std::string::npos) ? clean : clean.substr(slash + 1);
}

bool endsWithAsciiCI(const std::string& s, const char* suf) {
  const size_t n = std::strlen(suf);
  if (s.size() < n) return false;
  const size_t off = s.size() - n;
  for (size_t i = 0; i < n; ++i) {
    char a = s[off + i];
    char b = suf[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + ('a' - 'A'));
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + ('a' - 'A'));
    if (a != b) return false;
  }
  return true;
}

std::string storyFolderOrStemKey(const std::string& binPath) {
  size_t lastSlash = binPath.find_last_of('/');
  std::string base = (lastSlash == std::string::npos) ? binPath : binPath.substr(lastSlash + 1);
  if (endsWithAsciiCI(base, ".bin") || eenk::isZStoryFilename(base.c_str())) {
    const size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base.resize(dot);
  }

  if (lastSlash != std::string::npos && lastSlash > 0) {
    size_t prevSlash = binPath.find_last_of('/', lastSlash - 1);
    std::string parent = (prevSlash == std::string::npos)
                             ? binPath.substr(0, lastSlash)
                             : binPath.substr(prevSlash + 1, lastSlash - prevSlash - 1);
    std::string app = appDir();
    size_t appSlash = app.find_last_of('/');
    std::string appLeaf = (appSlash == std::string::npos) ? app : app.substr(appSlash + 1);
    if (!parent.empty() && parent != "stories" && parent != "eenk" && parent != appLeaf) {
      return eenk::folderNameFromTitle(parent.c_str(), nullptr);
    }
  }
  return eenk::folderNameFromTitle(base.c_str(), nullptr);
}

void markInstalledEntries(std::vector<CatalogEntry>& catalog,
                          const std::vector<StoryEntry>& installed) {
  struct InstInfo {
    std::string key1;
    std::string key2;
    const StoryEntry* entry = nullptr;
  };
  std::vector<InstInfo> instInfos;
  instInfos.reserve(installed.size());
  for (const auto& s : installed) {
    InstInfo info;
    info.key1 = storyFolderOrStemKey(s.binPath);
    if (!s.title.empty()) {
      info.key2 = eenk::folderNameFromTitle(s.title.c_str(), nullptr);
    }
    info.entry = &s;
    instInfos.push_back(std::move(info));
  }

  for (auto& c : catalog) {
    c.installed = false;
    c.thumbSource = CatalogThumbSource::None;
    c.thumbPath.clear();
    c.thumbOffset = 0;
    c.thumbSize = 0;
    c.thumbW = 0;
    c.thumbH = 0;

    for (const auto& alias : c.aliasFolders) {
      for (const auto& info : instInfos) {
        if (alias == info.key1 || (!info.key2.empty() && alias == info.key2)) {
          c.installed = true;
          if (info.entry && info.entry->thumbSize > 0 && info.entry->thumbW > 0 &&
              info.entry->thumbH > 0 && !info.entry->mediaPath.empty()) {
            c.thumbSource = CatalogThumbSource::LocalMedia;
            c.thumbPath = info.entry->mediaPath;
            c.thumbOffset = info.entry->thumbOffset;
            c.thumbSize = info.entry->thumbSize;
            c.thumbW = info.entry->thumbW;
            c.thumbH = info.entry->thumbH;
          } else if (info.entry && !info.entry->cachedThumbBmpPath.empty()) {
            c.thumbSource = CatalogThumbSource::CachedBmp;
            c.thumbPath = info.entry->cachedThumbBmpPath;
          }
          break;
        }
      }
      if (c.installed) break;
    }

    // Check persistent 1-bit BMP LRU cache if no local .media thumbnail was found.
    if (c.thumbSource == CatalogThumbSource::None && !c.thumbnailUrl.empty()) {
      char bmpPath[256];
      const int n = dsn_cache_get(kThumbCacheName, kThumbCacheSlots,
                                  c.thumbnailUrl.c_str(), bmpPath, static_cast<int>(sizeof(bmpPath)));
      if (n > 0) {
        c.thumbSource = CatalogThumbSource::CachedBmp;
        c.thumbPath.assign(bmpPath, static_cast<size_t>(n));
      }
    }
  }
}

void drawCatalogThumb(const CatalogEntry& e, int boxX, int boxY, int boxW, int boxH) {
  if (boxW <= 0 || boxH <= 0) return;
  dsn_fill(boxX, boxY, boxW, boxH, DSN_WHITE);
  if (!hasReadyThumb(e)) return;

  if (e.thumbSource == CatalogThumbSource::LocalMedia) {
    if (e.thumbSize == 0 || e.thumbW == 0 || e.thumbH == 0) return;
    const int rowBytes = (static_cast<int>(e.thumbW) + 7) / 8;
    const int expected = rowBytes * static_cast<int>(e.thumbH);
    if (expected <= 0 || expected > 16384) return;
    std::vector<uint8_t> pixels(static_cast<size_t>(expected));
    const int got = dsn_fs_read_at(e.thumbPath.c_str(), static_cast<int>(e.thumbPath.size()),
                                   e.thumbOffset, pixels.data(), expected);
    if (got < expected) return;

    const int drawX = boxX - (static_cast<int>(e.thumbW) - boxW) / 2;
    const int drawY = boxY - (static_cast<int>(e.thumbH) - boxH) / 2;
    dsn_set_clip(boxX, boxY, boxW, boxH);
    dsn_bitmap(drawX, drawY, e.thumbW, e.thumbH, pixels.data(), expected,
               e.thumbW, e.thumbH, DSN_BITMAP_MASK, DSN_BITMAP_CENTER, DSN_BLACK, 0);
    dsn_set_clip(0, 0, -1, -1);
    return;
  }

  if (e.thumbSource == CatalogThumbSource::CachedBmp) {
    uint8_t hdr[26];
    const int got = dsn_fs_read_at(e.thumbPath.c_str(), static_cast<int>(e.thumbPath.size()),
                                   0, hdr, static_cast<int>(sizeof(hdr)));
    if (got < 26 || hdr[0] != 'B' || hdr[1] != 'M') return;
    const int bmpW = readI32LE(hdr + 18);
    const int rawH = readI32LE(hdr + 22);
    const int bmpH = rawH < 0 ? -rawH : rawH;
    if (bmpW <= 0 || bmpH <= 0) return;

    const int drawX = boxX - (bmpW - boxW) / 2;
    const int drawY = boxY - (bmpH - boxH) / 2;
    dsn_set_clip(boxX, boxY, boxW, boxH);
    dsn_image_draw(e.thumbPath.c_str(), drawX, drawY);
    dsn_set_clip(0, 0, -1, -1);
  }
}

void drawCatalogTopBar(const dsn_device_info& dev, const std::string& title,
                       const std::string& rightText) {
  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int barH = bodyH + 16;

  dsn_set_clip(0, 0, -1, -1);
  dsn_clear();
  dsn_fill(0, 0, w, 8 + barH + 1, DSN_BLACK);
  neu::drawBackArrow(neu::kGutter, 8, barH, DSN_WHITE);

  int rightReserved = 0;
  if (!rightText.empty()) {
    const int countW = 104;
    drawTextClamped(w - neu::kGutter - countW, 8, countW, barH, rightText,
                    DSN_FONT_SMALL, DSN_ALIGN_RIGHT, DSN_TEXT_INVERTED);
    rightReserved = countW + 8;
  }
  const int titleMaxW = std::max(60, (w - neu::kGutter - rightReserved) - (neu::kGutter + 32));
  drawTextClamped(neu::kGutter + 32, 8, titleMaxW, barH, title,
                  DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
}

// Blocking status screen with clean neubrutalist progress box (drawn before
// Wi-Fi connect, catalog fetch, or file download per dessen guidelines).
void drawStatusBoxScreen(const dsn_device_info& dev, const std::string& topTitle,
                         const std::string& boxHeader, const std::string& line1,
                         const std::string& line2 = {}, const char* hints = nullptr) {
  if (!hints) hints = i18n::tr(StrId::HINT_STATUS_BACK);
  drawCatalogTopBar(dev, topTitle, "");

  const int w = dev.width;
  const int availH = dev.height - static_cast<int>(dev.hint_height);
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int hdrH = bodyH + 22;
  const int dlgW = std::min(w - neu::kGutter * 2 - neu::kModalShadow, 380);
  const int innerPad = 18;
  const int textW = dlgW - neu::kModalBorder * 2 - innerPad * 2;

  auto l1 = wrapLines(line1, textW, DSN_FONT_BODY, DSN_TEXT_BOLD, 2);
  auto l2 = wrapLines(line2, textW, DSN_FONT_SMALL, 0, 3);
  int bodyContentH = 20 + static_cast<int>(l1.size()) * (bodyH + 4);
  if (!l2.empty()) bodyContentH += 10 + static_cast<int>(l2.size()) * (smallH + 3);
  bodyContentH += 20;

  const int dlgH = hdrH + bodyContentH + neu::kModalBorder;
  const int x = (w - dlgW - neu::kModalShadow) / 2;
  const int y = 8 + (bodyH + 16) + std::max(24, (availH - (8 + bodyH + 16) - dlgH) / 2);

  neu::drawBox(x, y, dlgW, dlgH, neu::kModalBorder, neu::kModalShadow);
  dsn_fill(x, y, dlgW, hdrH, DSN_BLACK);
  const std::string upper = neu::utf8Upper(boxHeader.c_str());
  drawTextClamped(x + 12, y, dlgW - 24, hdrH, upper,
                  DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);

  int ty = y + hdrH + 20;
  for (const auto& s : l1) {
    drawTextClamped(x + neu::kModalBorder + innerPad, ty, textW, bodyH, s,
                    DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
    ty += bodyH + 4;
  }
  if (!l2.empty()) {
    ty += 10;
    for (const auto& s : l2) {
      drawTextClamped(x + neu::kModalBorder + innerPad, ty, textW, smallH, s,
                      DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);
      ty += smallH + 3;
    }
  }

  if (hints) {
    dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
  }
  dsn_refresh();
}

// Show an error or info screen with Back (and optional Retry) buttons.
// Returns true if user selected Retry, false for Back/Close.
bool runNoticeScreen(const dsn_device_info& dev, const std::string& topTitle,
                     const std::string& header, const std::string& heading,
                     const std::string& detail, bool offerRetry) {
  const int w = dev.width;
  const int availH = dev.height - static_cast<int>(dev.hint_height);
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int hdrH = bodyH + 22;
  const int btnH = std::max(46, bodyH + 18);
  const int dlgW = std::min(w - neu::kGutter * 2 - neu::kModalShadow, 390);
  const int innerPad = 18;
  const int textW = dlgW - neu::kModalBorder * 2 - innerPad * 2;

  auto hLines = wrapLines(heading, textW, DSN_FONT_BODY, DSN_TEXT_BOLD, 2);
  auto dLines = wrapLines(detail, textW, DSN_FONT_SMALL, 0, 5);
  int contentH = 18 + static_cast<int>(hLines.size()) * (bodyH + 4);
  if (!dLines.empty()) contentH += 10 + static_cast<int>(dLines.size()) * (smallH + 3);
  contentH += 18 + btnH + 16;

  const int dlgH = hdrH + contentH + neu::kModalBorder;
  const int x = (w - dlgW - neu::kModalShadow) / 2;
  const int topStart = 8 + (bodyH + 16);
  const int y = topStart + std::max(16, (availH - topStart - dlgH) / 2);

  int sel = 0;  // 0 = primary (Retry or OK), 1 = Back (when offerRetry)
  const int btnY = y + dlgH - neu::kModalBorder - 16 - btnH;
  const int btnX0 = x + neu::kModalBorder + innerPad;
  const int btnGap = 12;
  const int btnW = offerRetry ? (textW - btnGap) / 2 : textW;

  auto draw = [&]() {
    drawCatalogTopBar(dev, topTitle, "");
    neu::drawBox(x, y, dlgW, dlgH, neu::kModalBorder, neu::kModalShadow);
    dsn_fill(x, y, dlgW, hdrH, DSN_BLACK);
    const std::string upper = neu::utf8Upper(header.c_str());
    drawTextClamped(x + 12, y, dlgW - 24, hdrH, upper,
                    DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);

    int ty = y + hdrH + 18;
    for (const auto& s : hLines) {
      drawTextClamped(btnX0, ty, textW, bodyH, s, DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
      ty += bodyH + 4;
    }
    if (!dLines.empty()) {
      ty += 10;
      for (const auto& s : dLines) {
        drawTextClamped(btnX0, ty, textW, smallH, s, DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);
        ty += smallH + 3;
      }
    }

    auto drawBtn = [&](int bx, int bw, const char* label, bool selected) {
      if (selected) {
        dsn_fill(bx, btnY, bw, btnH, DSN_BLACK);
        drawTextClamped(bx + 6, btnY, bw - 12, btnH, label,
                        DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
      } else {
        neu::drawBox(bx, btnY, bw, btnH, 3, 0);
        drawTextClamped(bx + 6, btnY, bw - 12, btnH, label,
                        DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
      }
    };

    if (offerRetry) {
      drawBtn(btnX0, btnW, i18n::tr(StrId::BTN_RETRY), sel == 0);
      drawBtn(btnX0 + btnW + btnGap, btnW, i18n::tr(StrId::BTN_BACK), sel == 1);
      const char* hints = i18n::tr(StrId::HINT_NOTICE_RETRY);
      dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    } else {
      drawBtn(btnX0, btnW, i18n::tr(StrId::BTN_OK), true);
      const char* hints = i18n::tr(StrId::HINT_NOTICE_OK);
      dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    }
    dsn_refresh();
  };

  draw();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) return false;
    if (offerRetry && (type == DSN_EV_PREV || type == DSN_EV_NEXT)) {
      sel = 1 - sel;
      draw();
    } else if (type == DSN_EV_CONFIRM) {
      return offerRetry ? (sel == 0) : false;
    } else if (type == DSN_EV_TAP) {
      const int tx = static_cast<int>(DSN_EV_X(ev));
      const int ty = static_cast<int>(DSN_EV_Y(ev));
      if (ty >= btnY && ty < btnY + btnH) {
        if (offerRetry) {
          if (tx >= btnX0 && tx < btnX0 + btnW) return true;
          if (tx >= btnX0 + btnW + btnGap && tx < btnX0 + btnW * 2 + btnGap) return false;
        } else if (tx >= btnX0 && tx < btnX0 + btnW) {
          return false;
        }
      }
    }
  }
}

enum class InstallTier {
  StorySubdir,  // /stories/<folder>/story.bin
  FlatStories,  // /stories/<folder>.bin
  FlatAppDir,   // <appDir>/<folder>.bin
};

struct TargetLayout {
  InstallTier tier = InstallTier::StorySubdir;
  std::string folder;

  std::string pathFor(eenk::PackageEntryKind kind, const std::string& destFileName) const {
    if (tier == InstallTier::StorySubdir) {
      return "/stories/" + folder + "/" + destFileName;
    }
    const std::string dir = (tier == InstallTier::FlatStories) ? "/stories" : appDir();
    if (kind == eenk::PackageEntryKind::StoryBin) return dir + "/" + folder + ".bin";
    if (kind == eenk::PackageEntryKind::MediaSidecar) return dir + "/" + folder + ".media";
    return dir + "/" + destFileName;
  }
};

enum class InstallOutcome {
  Success,
  Cancelled,
  Error,
};

bool writeFileBytes(const std::string& path, const uint8_t* data, size_t size) {
  if (path.empty()) return false;
  return dsn_fs_write(path.c_str(), static_cast<int>(path.size()),
                      data, static_cast<int>(size)) >= 0;
}

int fetchUrlToPath(const std::string& url, const std::string& destPath) {
  char req[1024];
  int n = dsn_request_get(req, static_cast<int>(sizeof(req)), url.c_str());
  if (n < 0) return n;
  return dsn_request_save(req, n, destPath.c_str());
}

// Download a catalog story's JPEG/PNG thumbnail, convert it to a 1-bit BMP in
// the persistent bounded LRU cache ("catimg"), and remove the temporary image.
// Returns 0 on success, DSN_ERR_CANCELLED if stopped by Back, or negative error.
int fetchAndCacheThumb(CatalogEntry& e) {
  if (hasReadyThumb(e)) return 0;
  if (e.thumbFailed || e.thumbnailUrl.empty()) return DSN_ERR_IO;

  char bmpPath[256];
  int cachedLen = dsn_cache_get(kThumbCacheName, kThumbCacheSlots,
                                e.thumbnailUrl.c_str(), bmpPath, static_cast<int>(sizeof(bmpPath)));
  if (cachedLen > 0) {
    e.thumbSource = CatalogThumbSource::CachedBmp;
    e.thumbPath.assign(bmpPath, static_cast<size_t>(cachedLen));
    return 0;
  }

  const bool isPng = endsWithAsciiCI(urlBasename(e.thumbnailUrl), ".png");
  const std::string tmpPath = appDir() + (isPng ? "/cat_thumb.png" : "/cat_thumb.jpg");
  dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));

  const int frc = fetchUrlToPath(e.thumbnailUrl, tmpPath);
  if (frc == DSN_ERR_CANCELLED) {
    dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));
    return DSN_ERR_CANCELLED;
  }
  if (frc <= 0) {
    dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));
    e.thumbFailed = true;
    return frc < 0 ? frc : DSN_ERR_IO;
  }

  const int putLen = dsn_cache_put(kThumbCacheName, kThumbCacheSlots,
                                   e.thumbnailUrl.c_str(), bmpPath, static_cast<int>(sizeof(bmpPath)));
  if (putLen <= 0) {
    dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));
    e.thumbFailed = true;
    return DSN_ERR_IO;
  }

  const int crc = dsn_image_convert(tmpPath.c_str(), static_cast<int>(tmpPath.size()),
                                    bmpPath, putLen, kThumbConvertHeight);
  dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));
  if (crc < 0) {
    char rmBuf[256];
    dsn_cache_remove(kThumbCacheName, kThumbCacheSlots,
                     e.thumbnailUrl.c_str(), rmBuf, static_cast<int>(sizeof(rmBuf)));
    e.thumbFailed = true;
    return crc;
  }

  e.thumbSource = CatalogThumbSource::CachedBmp;
  e.thumbPath.assign(bmpPath, static_cast<size_t>(putLen));
  return 0;
}

void cleanupStaleLowerTier(InstallTier tier, const std::string& folder) {
  auto del = [](const std::string& p) {
    dsn_fs_delete(p.c_str(), static_cast<int>(p.size()));
  };
  if (tier == InstallTier::StorySubdir) {
    del("/stories/" + folder + ".bin");
    del("/stories/" + folder + ".media");
  }
  if (tier == InstallTier::StorySubdir || tier == InstallTier::FlatStories) {
    const std::string ad = appDir();
    del(ad + "/" + folder + ".bin");
    del(ad + "/" + folder + ".media");
  }
}

void cleanupOldSubdirBins(const std::string& folder, const std::string& keepBinName,
                          const std::string& keepMediaName) {
  const std::string dir = "/stories/" + folder;
  std::vector<std::string> entries;
  if (!listDir(dir.c_str(), entries)) return;
  for (const auto& name : entries) {
    if (name.empty() || name.back() == '/') continue;
    if (endsWithAsciiCI(name, ".bin") && name != keepBinName) {
      const std::string p = dir + "/" + name;
      dsn_fs_delete(p.c_str(), static_cast<int>(p.size()));
    } else if (!keepMediaName.empty() && endsWithAsciiCI(name, ".media") && name != keepMediaName) {
      const std::string p = dir + "/" + name;
      dsn_fs_delete(p.c_str(), static_cast<int>(p.size()));
    }
  }
}

bool validateBinFile(const std::string& binPath) {
  uint8_t hdr[eenk::StoryMetadata::SIZE];
  const int got = dsn_fs_read_at(binPath.c_str(), static_cast<int>(binPath.size()),
                                 0, hdr, static_cast<int>(sizeof(hdr)));
  eenk::StoryMetadata meta{};
  return got >= static_cast<int>(eenk::StoryMetadata::SIZE) &&
         eenk::StoryMetadata::parse(hdr, static_cast<size_t>(got), &meta);
}

bool validateZStoryFile(const std::string& zPath) {
  struct Ctx { const char* path; int plen; } ctx{zPath.c_str(), static_cast<int>(zPath.size())};
  auto readAt = +[](void* u, size_t off, uint8_t* dst, size_t len) -> size_t {
    auto* c = static_cast<Ctx*>(u);
    int n = dsn_fs_read_at(c->path, c->plen, static_cast<unsigned>(off), dst, static_cast<int>(len));
    return n > 0 ? static_cast<size_t>(n) : 0;
  };
  eenk::ZStoryProbe probe{};
  return eenk::probeZStoryMetadata(readAt, &ctx, 0, probe);
}

std::string errorCodeDescription(int rc) {
  switch (rc) {
    case DSN_ERR_DENIED: return i18n::tr(StrId::CAT_ERR_DENIED);
    case DSN_ERR_TOO_BIG: return i18n::tr(StrId::CAT_ERR_TOO_BIG);
    case DSN_ERR_UNAVAILABLE: return i18n::tr(StrId::CAT_ERR_UNAVAILABLE);
    case DSN_ERR_INVALID: return i18n::tr(StrId::CAT_ERR_INVALID_URL);
    default: return i18n::tr(StrId::CAT_ERR_DL_FAILED);
  }
}

InstallOutcome installZCodeStory(const dsn_device_info& dev, const CatalogEntry& entry,
                                 std::string& outStoryPath, std::string& outError) {
  struct ZJob {
    std::string url;
    std::string fileName;
    bool isStory = false;
  };
  std::vector<ZJob> jobs;
  for (const auto& url : entry.fileUrls) {
    const std::string base = urlBasename(url);
    if (eenk::isZStoryFilename(base.c_str())) {
      jobs.push_back({url, base, true});
    } else if (endsWithAsciiCI(base, ".epdfont")) {
      jobs.push_back({url, base, false});
    }
  }
  std::stable_sort(jobs.begin(), jobs.end(),
                   [](const ZJob& a, const ZJob& b) { return a.isStory && !b.isStory; });
  if (jobs.empty() || !jobs[0].isStory) {
    outError = i18n::tr(StrId::CAT_ERR_MISSING_BIN);
    return InstallOutcome::Error;
  }

  const std::string folder = entry.expectedFolder.empty()
                                 ? eenk::folderNameFromTitle(entry.title.c_str(), entry.slug.c_str())
                                 : entry.expectedFolder;
  std::vector<std::string> probeEntries;
  const bool subdirExists = listDir(("/stories/" + folder).c_str(), probeEntries);
  const bool storiesExists = subdirExists || listDir("/stories", probeEntries);

  InstallTier tier = InstallTier::StorySubdir;
  auto pathForJob = [&](const ZJob& j) -> std::string {
    if (tier == InstallTier::StorySubdir) return "/stories/" + folder + "/" + j.fileName;
    const std::string dir = (tier == InstallTier::FlatStories) ? "/stories" : appDir();
    return dir + "/" + j.fileName;
  };

  std::vector<std::string> writtenPaths;
  auto rollbackNewFiles = [&]() {
    if (entry.installed) return;
    for (const auto& p : writtenPaths) {
      dsn_fs_delete(p.c_str(), static_cast<int>(p.size()));
    }
  };

  const int total = static_cast<int>(jobs.size());
  for (int idx = 0; idx < total; ++idx) {
    const auto& job = jobs[static_cast<size_t>(idx)];
    const std::string sub =
        i18n::format(i18n::tr(StrId::CAT_DL_FILE_FMT), job.fileName.c_str(), idx + 1, total);
    drawStatusBoxScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_INSTALLING),
                        entry.title, sub, i18n::tr(StrId::HINT_STATUS_CANCEL));

    std::string dest = pathForJob(job);
    int rc = fetchUrlToPath(job.url, dest);
    if (idx == 0 && rc == DSN_ERR_IO && !subdirExists) {
      tier = storiesExists ? InstallTier::FlatStories : InstallTier::FlatAppDir;
      dest = pathForJob(job);
      rc = fetchUrlToPath(job.url, dest);
      if (rc == DSN_ERR_IO && tier == InstallTier::FlatStories) {
        tier = InstallTier::FlatAppDir;
        dest = pathForJob(job);
        rc = fetchUrlToPath(job.url, dest);
      }
    }

    if (rc == DSN_ERR_CANCELLED) {
      rollbackNewFiles();
      return InstallOutcome::Cancelled;
    }
    if (rc < 0) {
      rollbackNewFiles();
      outError = errorCodeDescription(rc);
      return InstallOutcome::Error;
    }
    writtenPaths.push_back(dest);
    if (job.isStory) {
      if (!validateZStoryFile(dest)) {
        rollbackNewFiles();
        outError = i18n::tr(StrId::CAT_ERR_INVALID_BIN);
        return InstallOutcome::Error;
      }
      outStoryPath = dest;
    }
  }

  PerfLog::logf("CATALOG_INSTALL_ZCODE slug=%s mode=%d files=%d dest=%s",
                entry.slug.c_str(), static_cast<int>(tier), total, outStoryPath.c_str());
  PerfLog::flush();
  return InstallOutcome::Success;
}

InstallOutcome installLooseFilesStory(const dsn_device_info& dev, const CatalogEntry& entry,
                                      std::string& outBinPath, std::string& outError) {
  struct PlannedUrl {
    std::string url;
    std::string sourceName;
    eenk::PlannedEntry plan;
  };

  std::vector<PlannedUrl> jobs;
  for (const auto& url : entry.fileUrls) {
    const std::string base = urlBasename(url);
    const eenk::PlannedEntry plan =
        eenk::planPackageEntry(base.c_str(), eenk::TargetHost::Eenk);
    if (!plan.shouldExtract) continue;
    jobs.push_back({url, base, plan});
  }

  // Always download .bin first so we can establish the storage tier and verify header.
  auto rankOf = [](eenk::PackageEntryKind k) {
    if (k == eenk::PackageEntryKind::StoryBin) return 0;
    if (k == eenk::PackageEntryKind::MediaSidecar) return 1;
    if (k == eenk::PackageEntryKind::EpdFont) return 2;
    return 9;
  };
  std::sort(jobs.begin(), jobs.end(),
            [&](const PlannedUrl& a, const PlannedUrl& b) {
              return rankOf(a.plan.kind) < rankOf(b.plan.kind);
            });

  if (jobs.empty() || jobs[0].plan.kind != eenk::PackageEntryKind::StoryBin) {
    outError = i18n::tr(StrId::CAT_ERR_MISSING_BIN);
    return InstallOutcome::Error;
  }

  TargetLayout layout;
  layout.folder = entry.expectedFolder.empty()
                      ? eenk::folderNameFromTitle(entry.title.c_str(), entry.slug.c_str())
                      : entry.expectedFolder;

  // Check if /stories/<folder>/ already exists or if /stories exists.
  std::vector<std::string> probeEntries;
  const bool subdirExists = listDir(("/stories/" + layout.folder).c_str(), probeEntries);
  const bool storiesExists = subdirExists || listDir("/stories", probeEntries);

  std::vector<std::string> writtenPaths;
  auto rollbackNewFiles = [&]() {
    if (entry.installed) return;
    for (const auto& p : writtenPaths) {
      dsn_fs_delete(p.c_str(), static_cast<int>(p.size()));
    }
  };

  const int total = static_cast<int>(jobs.size());
  bool hasMedia = false;

  for (int idx = 0; idx < total; ++idx) {
    const auto& job = jobs[static_cast<size_t>(idx)];
    const std::string sub =
        i18n::format(i18n::tr(StrId::CAT_DL_FILE_FMT), job.sourceName.c_str(), idx + 1, total);
    drawStatusBoxScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_INSTALLING),
                        entry.title, sub, i18n::tr(StrId::HINT_STATUS_CANCEL));

    int rc = DSN_ERR_IO;
    std::string dest;

    if (idx == 0) {
      // Tier 1: /stories/<folder>/story.bin (works if folder exists OR host auto-creates dirs)
      layout.tier = InstallTier::StorySubdir;
      dest = layout.pathFor(job.plan.kind, job.plan.destFileName);
      rc = fetchUrlToPath(job.url, dest);

      // Tier 2/3 fallback when host does not auto-create parent directories
      if (rc == DSN_ERR_IO && !subdirExists) {
        layout.tier = storiesExists ? InstallTier::FlatStories : InstallTier::FlatAppDir;
        dest = layout.pathFor(job.plan.kind, job.plan.destFileName);
        rc = fetchUrlToPath(job.url, dest);
        if (rc == DSN_ERR_IO && layout.tier == InstallTier::FlatStories) {
          layout.tier = InstallTier::FlatAppDir;
          dest = layout.pathFor(job.plan.kind, job.plan.destFileName);
          rc = fetchUrlToPath(job.url, dest);
        }
      }
    } else {
      dest = layout.pathFor(job.plan.kind, job.plan.destFileName);
      rc = fetchUrlToPath(job.url, dest);
    }

    if (rc == DSN_ERR_CANCELLED) {
      rollbackNewFiles();
      return InstallOutcome::Cancelled;
    }
    if (rc < 0) {
      rollbackNewFiles();
      outError = errorCodeDescription(rc);
      return InstallOutcome::Error;
    }

    writtenPaths.push_back(dest);
    if (job.plan.kind == eenk::PackageEntryKind::StoryBin) {
      if (!validateBinFile(dest)) {
        rollbackNewFiles();
        outError = i18n::tr(StrId::CAT_ERR_INVALID_BIN);
        return InstallOutcome::Error;
      }
      outBinPath = dest;
    } else if (job.plan.kind == eenk::PackageEntryKind::MediaSidecar) {
      hasMedia = true;
    }
  }

  if (layout.tier == InstallTier::StorySubdir) {
    cleanupOldSubdirBins(layout.folder, "story.bin", hasMedia ? "story.media" : "");
  }
  cleanupStaleLowerTier(layout.tier, layout.folder);

  PerfLog::logf("CATALOG_INSTALL slug=%s mode=%d files=%d dest=%s",
                entry.slug.c_str(), static_cast<int>(layout.tier), total, outBinPath.c_str());
  PerfLog::flush();
  return InstallOutcome::Success;
}

InstallOutcome installEenkPackageStory(const dsn_device_info& dev, const CatalogEntry& entry,
                                       std::string& outBinPath, std::string& outError) {
  const std::string tmpPath = appDir() + "/catalog_tmp.eenk";
  dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));

  drawStatusBoxScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_INSTALLING),
                      entry.title, i18n::tr(StrId::CAT_DL_EENK),
                      i18n::tr(StrId::HINT_STATUS_CANCEL));

  const int rc = fetchUrlToPath(entry.packageUrl, tmpPath);
  if (rc == DSN_ERR_CANCELLED) {
    dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));
    return InstallOutcome::Cancelled;
  }
  if (rc < 0) {
    dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));
    outError = errorCodeDescription(rc);
    return InstallOutcome::Error;
  }

  drawStatusBoxScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_INSTALLING),
                      entry.title, i18n::tr(StrId::CAT_UNPACKING_EENK), "\n\n\n");

  std::vector<uint8_t> zipBytes;
  const bool readOk = readWholeFile(tmpPath.c_str(), zipBytes, kMaxEenkArchiveBytes);
  dsn_fs_delete(tmpPath.c_str(), static_cast<int>(tmpPath.size()));
  if (!readOk || zipBytes.empty()) {
    outError = i18n::tr(StrId::CAT_ERR_READ_ARCHIVE);
    return InstallOutcome::Error;
  }

  UnpackedStory unpacked;
  std::string unpackErr;
  const bool unpackOk = unpackEenkArchive(zipBytes.data(), zipBytes.size(),
                                          entry.slug.c_str(), unpacked, unpackErr);
  std::vector<uint8_t>().swap(zipBytes);  // Release archive RAM before writing files
  if (!unpackOk) {
    outError = unpackErr.empty() ? std::string(i18n::tr(StrId::CAT_ERR_UNPACK_FAILED)) : unpackErr;
    return InstallOutcome::Error;
  }

  TargetLayout layout;
  layout.folder = unpacked.folderName;

  std::vector<std::string> probeEntries;
  const bool subdirExists = listDir(("/stories/" + layout.folder).c_str(), probeEntries);
  const bool storiesExists = subdirExists || listDir("/stories", probeEntries);

  std::vector<std::string> writtenPaths;
  auto rollbackNewFiles = [&]() {
    if (entry.installed) return;
    for (const auto& p : writtenPaths) {
      dsn_fs_delete(p.c_str(), static_cast<int>(p.size()));
    }
  };

  const int total = static_cast<int>(unpacked.files.size());
  bool hasMedia = false;

  for (int idx = 0; idx < total; ++idx) {
    const auto& f = unpacked.files[static_cast<size_t>(idx)];
    const std::string sub =
        i18n::format(i18n::tr(StrId::CAT_SAVING_FILE_FMT), f.destFileName.c_str(), idx + 1, total);
    drawStatusBoxScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_INSTALLING),
                        unpacked.title, sub, "\n\n\n");

    bool ok = false;
    std::string dest;
    if (idx == 0) {
      layout.tier = InstallTier::StorySubdir;
      dest = layout.pathFor(f.kind, f.destFileName);
      ok = writeFileBytes(dest, f.data.data(), f.data.size());
      if (!ok && !subdirExists) {
        layout.tier = storiesExists ? InstallTier::FlatStories : InstallTier::FlatAppDir;
        dest = layout.pathFor(f.kind, f.destFileName);
        ok = writeFileBytes(dest, f.data.data(), f.data.size());
        if (!ok && layout.tier == InstallTier::FlatStories) {
          layout.tier = InstallTier::FlatAppDir;
          dest = layout.pathFor(f.kind, f.destFileName);
          ok = writeFileBytes(dest, f.data.data(), f.data.size());
        }
      }
    } else {
      dest = layout.pathFor(f.kind, f.destFileName);
      ok = writeFileBytes(dest, f.data.data(), f.data.size());
    }

    if (!ok) {
      rollbackNewFiles();
      outError = i18n::format(i18n::tr(StrId::CAT_ERR_WRITE_FILE_FMT), f.destFileName.c_str());
      return InstallOutcome::Error;
    }
    writtenPaths.push_back(dest);
    if (f.kind == eenk::PackageEntryKind::StoryBin) {
      outBinPath = dest;
    } else if (f.kind == eenk::PackageEntryKind::MediaSidecar) {
      hasMedia = true;
    }
  }

  if (layout.tier == InstallTier::StorySubdir) {
    cleanupOldSubdirBins(layout.folder, "story.bin", hasMedia ? "story.media" : "");
  }
  cleanupStaleLowerTier(layout.tier, layout.folder);

  PerfLog::logf("CATALOG_INSTALL_EENK slug=%s mode=%d files=%d dest=%s",
                entry.slug.c_str(), static_cast<int>(layout.tier), total, outBinPath.c_str());
  PerfLog::flush();
  return InstallOutcome::Success;
}

// Story Detail view: full scrollable description + Install / Reinstall CTA.
void runStoryDetail(const dsn_device_info& dev, CatalogEntry& entry, CatalogResult& result) {
  const int w = dev.width;
  const int h = dev.height;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int barH = bodyH + 16;
  const int contentW = w - neu::kGutter * 2;
  const int contentTop = 8 + barH + 14;
  const int bottomLimit = h - static_cast<int>(dev.hint_height) - 16;

  // Build full wrapped description lines with clean paragraph breaks (empty line between paragraphs).
  std::vector<std::string> descLines;
  for (size_t pi = 0; pi < entry.paragraphs.size(); ++pi) {
    if (pi > 0) descLines.emplace_back();
    auto wrapped = wrapLines(entry.paragraphs[pi], contentW, DSN_FONT_SMALL, 0, 0);
    for (auto& l : wrapped) descLines.push_back(std::move(l));
  }
  if (descLines.empty()) {
    descLines.push_back(i18n::tr(StrId::CAT_NO_DESC));
  }

  const bool downloadable = (entry.installType == CatalogInstallType::Files ||
                             entry.installType == CatalogInstallType::EenkPackage);
  const int ctaH = downloadable ? std::max(54, bodyH + 22) : (smallH * 3 + 22);
  const int ctaW = contentW - kShadowOff;
  const int ctaY = bottomLimit - ctaH - (downloadable ? kShadowOff : 0);

  const int lineStep = smallH + 5;
  int scrollTop = 0;

  constexpr int kDetailThumbInner = kThumbConvertHeight;
  constexpr int kDetailThumbBorder = 3;
  constexpr int kDetailThumbBox = kDetailThumbInner + kDetailThumbBorder * 2;  // 154px

  auto headerLayout = [&](bool& outHasThumb, int& outTextX, int& outTextW,
                          std::vector<std::string>& outTitleLines, int& outRuleY,
                          int& outDescTop, int& outVisibleLines) {
    outHasThumb = hasReadyThumb(entry);
    outTextX = outHasThumb ? (neu::kGutter + kDetailThumbBox + 14) : neu::kGutter;
    outTextW = std::max(80, (w - neu::kGutter) - outTextX);
    outTitleLines = wrapLines(entry.title, outTextW, DSN_FONT_BODY, DSN_TEXT_BOLD, 3);

    int textBottom = contentTop + static_cast<int>(outTitleLines.size()) * (bodyH + 2);
    if (!entry.author.empty()) textBottom += 4 + smallH;
    textBottom += 8 + smallH;  // status line
    const int headerBottom = outHasThumb
                                 ? std::max(contentTop + kDetailThumbBox, textBottom)
                                 : textBottom;
    outRuleY = headerBottom + 10;
    outDescTop = outRuleY + 12;
    const int availDescH = std::max(lineStep, (ctaY - 16) - outDescTop);
    outVisibleLines = std::max(1, availDescH / lineStep);
  };

  auto draw = [&]() {
    drawCatalogTopBar(dev, i18n::tr(StrId::CAT_DETAIL_TITLE), "");

    bool showThumb = false;
    int textX = 0;
    int textW = 0;
    std::vector<std::string> titleLines;
    int ruleY = 0;
    int descTop = 0;
    int visLines = 1;
    headerLayout(showThumb, textX, textW, titleLines, ruleY, descTop, visLines);

    if (showThumb) {
      neu::drawBox(neu::kGutter, contentTop, kDetailThumbBox, kDetailThumbBox,
                   kDetailThumbBorder, 0);
      drawCatalogThumb(entry, neu::kGutter + kDetailThumbBorder,
                       contentTop + kDetailThumbBorder, kDetailThumbInner, kDetailThumbInner);
    }

    int y = contentTop;
    for (const auto& tl : titleLines) {
      drawTextClamped(textX, y, textW, bodyH, tl,
                      DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);
      y += bodyH + 2;
    }

    if (!entry.author.empty()) {
      y += 4;
      drawTextClamped(textX, y, textW, smallH,
                      i18n::format(i18n::tr(StrId::CAT_BY_AUTHOR_FMT), entry.author.c_str()),
                      DSN_FONT_SMALL, DSN_ALIGN_LEFT, 0);
      y += smallH;
    }

    y += 8;
    std::string statusLine;
    if (entry.installed) {
      statusLine = i18n::tr(StrId::CAT_STATUS_INSTALLED_SD);
    } else if (entry.installType == CatalogInstallType::Files && entry.isZCode) {
      statusLine = i18n::tr(StrId::CAT_STATUS_FREE_ZCODE);
    } else if (entry.installType == CatalogInstallType::Files) {
      statusLine = i18n::format(i18n::tr(StrId::CAT_STATUS_FREE_FILES_FMT),
                                static_cast<unsigned>(entry.fileUrls.size()));
    } else if (entry.installType == CatalogInstallType::EenkPackage) {
      statusLine = i18n::tr(StrId::CAT_STATUS_FREE_EENK);
    } else {
      statusLine = i18n::tr(StrId::CAT_STATUS_CONVERT_EENKY);
    }
    drawTextClamped(textX, y, textW, smallH, statusLine,
                    DSN_FONT_SMALL, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);

    dsn_line(neu::kGutter, ruleY, w - neu::kGutter, ruleY, 2, DSN_BLACK);

    const int maxScroll = std::max(0, static_cast<int>(descLines.size()) - visLines);
    if (scrollTop > maxScroll) scrollTop = maxScroll;

    if (scrollTop > 0) {
      neu::drawUpTriangle(w / 2, ruleY + 4);
    }

    const int endLine = std::min(static_cast<int>(descLines.size()), scrollTop + visLines);
    int dy = descTop;
    for (int li = scrollTop; li < endLine; ++li) {
      if (!descLines[static_cast<size_t>(li)].empty()) {
        drawTextClamped(neu::kGutter, dy, contentW, smallH, descLines[static_cast<size_t>(li)],
                        DSN_FONT_SMALL, DSN_ALIGN_LEFT, 0);
      }
      dy += lineStep;
    }

    if (endLine < static_cast<int>(descLines.size())) {
      neu::drawDownTriangle(w / 2, ctaY - 12);
    }

    // Bottom CTA button or external-only info box
    if (downloadable) {
      const char* label = i18n::tr(entry.installed ? StrId::CAT_BTN_REINSTALL
                                                   : StrId::CAT_BTN_INSTALL);
      neu::drawPrimaryButton(neu::kGutter, ctaY, ctaW, ctaH, label, kShadowOff);
      const char* hints = i18n::tr(entry.installed ? StrId::HINT_CAT_DETAIL_REINSTALL
                                                   : StrId::HINT_CAT_DETAIL_INSTALL);
      dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    } else {
      neu::drawBox(neu::kGutter, ctaY, contentW, ctaH, 3, 0);
      auto infoLines = wrapLines(
          i18n::tr(StrId::CAT_EXTERNAL_INFO),
          contentW - 24, DSN_FONT_SMALL, 0, 3);
      int iy = ctaY + std::max(8, (ctaH - static_cast<int>(infoLines.size()) * (smallH + 2)) / 2);
      for (const auto& il : infoLines) {
        drawTextClamped(neu::kGutter + 12, iy, contentW - 24, smallH, il,
                        DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);
        iy += smallH + 2;
      }
      const char* hints = i18n::tr(StrId::HINT_CAT_DETAIL_EXTERNAL);
      dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    }

    dsn_refresh();
  };

  auto triggerInstall = [&]() {
    if (entry.isZCode && !dev.has_touch) {
      runNoticeScreen(dev, i18n::tr(StrId::CAT_TITLE),
                      i18n::tr(StrId::Z_TOUCH_REQUIRED_TITLE),
                      entry.title, i18n::tr(StrId::Z_TOUCH_REQUIRED_MSG),
                      /*offerRetry=*/false);
      draw();
      return;
    }
    std::string binPath;
    std::string errMsg;
    InstallOutcome outcome = InstallOutcome::Error;
    if (entry.installType == CatalogInstallType::Files) {
      outcome = entry.isZCode ? installZCodeStory(dev, entry, binPath, errMsg)
                              : installLooseFilesStory(dev, entry, binPath, errMsg);
    } else if (entry.installType == CatalogInstallType::EenkPackage) {
      outcome = installEenkPackageStory(dev, entry, binPath, errMsg);
    }

    if (outcome == InstallOutcome::Cancelled) {
      // Do NOT return directly: dessen queues DSN_EV_BACK for the cancelling Back
      // press, so redraw (held off-screen by host) and let the loop consume Back.
      draw();
      return;
    }
    if (outcome == InstallOutcome::Success) {
      entry.installed = true;
      result.installedAny = true;
      if (!binPath.empty()) result.lastInstalledBinPath = binPath;
      runNoticeScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_INSTALLED_HEADER),
                      entry.title, i18n::tr(StrId::CAT_INSTALLED_DETAIL), /*offerRetry=*/false);
      draw();
      return;
    }
    runNoticeScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_INSTALL_FAIL_HEADER),
                    entry.title,
                    errMsg.empty() ? std::string(i18n::tr(StrId::CAT_INSTALL_FAIL_GENERIC))
                                   : errMsg,
                    /*offerRetry=*/false);
    draw();
  };

  draw();
  if (!hasReadyThumb(entry) && !entry.thumbFailed && !entry.thumbnailUrl.empty()) {
    if (fetchAndCacheThumb(entry) == 0) {
      draw();
    }
  }
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) return;

    bool showThumb = false;
    int textX = 0;
    int textW = 0;
    std::vector<std::string> titleLines;
    int ruleY = 0;
    int descTop = 0;
    int visLines = 1;
    headerLayout(showThumb, textX, textW, titleLines, ruleY, descTop, visLines);
    const int maxScroll = std::max(0, static_cast<int>(descLines.size()) - visLines);
    const int step = std::max(1, visLines - 1);

    if ((type == DSN_EV_PREV || type == DSN_EV_SWIPE_DOWN) && scrollTop > 0) {
      scrollTop = std::max(0, scrollTop - step);
      draw();
    } else if ((type == DSN_EV_NEXT || type == DSN_EV_SWIPE_UP) && scrollTop < maxScroll) {
      scrollTop = std::min(maxScroll, scrollTop + step);
      draw();
    } else if (type == DSN_EV_CONFIRM && downloadable) {
      triggerInstall();
    } else if (type == DSN_EV_TAP) {
      const int tx = static_cast<int>(DSN_EV_X(ev));
      const int ty = static_cast<int>(DSN_EV_Y(ev));
      if (downloadable && ty >= ctaY && ty < ctaY + ctaH + kShadowOff &&
          tx >= neu::kGutter && tx < neu::kGutter + ctaW) {
        triggerInstall();
      } else if (ty >= descTop && ty < ctaY && maxScroll > 0) {
        if (ty < descTop + (ctaY - descTop) / 2 && scrollTop > 0) {
          scrollTop = std::max(0, scrollTop - step);
          draw();
        } else if (scrollTop < maxScroll) {
          scrollTop = std::min(maxScroll, scrollTop + step);
          draw();
        }
      }
    }
  }
}

}  // namespace

CatalogResult runStoryCatalog(const dsn_device_info& dev,
                              const std::vector<StoryEntry>& installedEntries) {
  CatalogResult result;
  std::vector<CatalogEntry> entries;

  // 1. Connect Wi-Fi and download catalog.json (with Retry on transient failure).
  for (;;) {
    drawStatusBoxScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_WIFI_HEADER),
                        i18n::tr(StrId::CAT_WIFI_CONNECTING),
                        i18n::tr(StrId::CAT_WIFI_CONNECTING_SUB),
                        i18n::tr(StrId::HINT_STATUS_BACK));
    const int wrc = dsn_wifi_connect();
    if (wrc == DSN_ERR_UNAVAILABLE) {
      runNoticeScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_NO_WIFI_HEADER),
                      i18n::tr(StrId::CAT_NO_WIFI_TITLE),
                      i18n::tr(StrId::CAT_NO_WIFI_DETAIL),
                      /*offerRetry=*/false);
      return result;
    }
    if (wrc < 0) {
      if (!runNoticeScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_WIFI_ERR_HEADER),
                           i18n::tr(StrId::CAT_WIFI_ERR_TITLE),
                           i18n::tr(StrId::CAT_WIFI_ERR_DETAIL),
                           /*offerRetry=*/true)) {
        return result;
      }
      continue;
    }

    drawStatusBoxScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_TITLE),
                        i18n::tr(StrId::CAT_LOADING),
                        i18n::tr(StrId::CAT_LOADING_SUB),
                        i18n::tr(StrId::HINT_STATUS_BACK));

    std::vector<char> buf(kCatalogBufCap);
    int reqLen = dsn_request_get(buf.data(), static_cast<int>(buf.size()), kCatalogUrl);
    int httpStatus = 0;
    int bodyLen = dsn_request_send(buf.data(), static_cast<int>(buf.size()), reqLen, "", 0, &httpStatus);

    PerfLog::logf("CATALOG_FETCH status=%d bytes=%d", httpStatus, bodyLen);
    PerfLog::flush();

    if (bodyLen <= 0 || httpStatus != 200 ||
        !parseCatalogJson(buf.data(), static_cast<size_t>(bodyLen), entries) ||
        entries.empty()) {
      std::string detail;
      if (bodyLen < 0) {
        detail = i18n::format(i18n::tr(StrId::CAT_ERR_NET_FMT), bodyLen);
      } else if (httpStatus != 200) {
        detail = i18n::format(i18n::tr(StrId::CAT_ERR_HTTP_FMT), httpStatus);
      } else {
        detail = i18n::tr(StrId::CAT_ERR_PARSE);
      }
      if (!runNoticeScreen(dev, i18n::tr(StrId::CAT_TITLE), i18n::tr(StrId::CAT_ERR_HEADER),
                           i18n::tr(StrId::CAT_ERR_TITLE), detail, /*offerRetry=*/true)) {
        return result;
      }
      continue;
    }
    break;
  }

  markInstalledEntries(entries, installedEntries);

  // 2. Paged neubrutalist Catalog list.
  const int w = dev.width;
  const int h = dev.height;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int barH = bodyH + 16;
  const int contentTop = 8 + barH + 16;
  const int bottomLimit = h - static_cast<int>(dev.hint_height) - 24;
  const int avail = std::max(100, bottomLimit - contentTop);
  const int minCard = std::max(108, bodyH * 2 + smallH * 2 + 30);
  const int cardH = std::min(156, std::max(minCard, (avail - kCardGap * 3) / 4));
  const int perPage = std::max(1, (avail + kCardGap) / (cardH + kCardGap));
  const int cardX = neu::kGutter;
  const int cardW = w - neu::kGutter * 2 - kShadowOff;

  int selected = 0;
  int pageOffset = 0;

  auto drawList = [&]() {
    const int count = static_cast<int>(entries.size());
    const int totalPages = std::max(1, (count + perPage - 1) / perPage);
    const int curPage = pageOffset / perPage + 1;

    std::string rightText;
    if (totalPages > 1) {
      rightText = i18n::format("%d / %d", curPage, totalPages);
    } else {
      rightText = i18n::format(
          i18n::tr(count == 1 ? StrId::LIB_COUNT_ONE_FMT : StrId::LIB_COUNT_MANY_FMT),
          static_cast<unsigned>(count));
    }
    drawCatalogTopBar(dev, i18n::tr(StrId::CAT_TITLE), rightText);

    if (pageOffset > 0) {
      neu::drawUpTriangle(w / 2, 8 + barH + 5);
    }

    const int endIdx = std::min(count, pageOffset + perPage);
    for (int i = pageOffset; i < endIdx; ++i) {
      const CatalogEntry& e = entries[static_cast<size_t>(i)];
      const int y = contentTop + (i - pageOffset) * (cardH + kCardGap);
      const bool isSel = (i == selected);
      const int borderW = isSel ? 4 : 3;

      neu::drawBox(cardX, y, cardW, cardH, borderW, isSel ? kShadowOff : 0);

      const int boxInX = cardX + borderW;
      const int inY = y + borderW;
      const int boxInW = cardW - borderW * 2;
      const int inH = cardH - borderW * 2;

      int textX = boxInX + 14;
      const bool reserveThumbSlot = hasReadyThumb(e) || (!e.thumbnailUrl.empty() && !e.thumbFailed);
      if (reserveThumbSlot) {
        const int thumbW = std::min(inH, boxInW / 2);
        const int thumbH = inH;
        drawCatalogThumb(e, boxInX, inY, thumbW, thumbH);
        dsn_fill(boxInX + thumbW, inY, 2, inH, DSN_BLACK);
        textX = boxInX + thumbW + 14;
      }

      const int inW = (boxInX + boxInW - 12) - textX;
      if (inW <= 24) continue;
      const int lineGap = 2;
      const bool hasAuthor = !e.author.empty();
      const int badgeH = smallH + 6;
      const int metaH = (hasAuthor ? (4 + smallH) : 0) + 6 + badgeH;
      const int availTitleH = inH - 12 - metaH;
      const int maxTitleLines =
          std::max(1, std::min(2, (availTitleH + lineGap) / (bodyH + lineGap)));
      const auto titleLines =
          wrapLines(e.title, inW, DSN_FONT_BODY, DSN_TEXT_BOLD, maxTitleLines);

      int blockH = static_cast<int>(titleLines.size()) * (bodyH + lineGap) - lineGap + metaH;
      int ty = inY + std::max(6, (inH - blockH) / 2);

      for (size_t li = 0; li < titleLines.size(); ++li) {
        drawTextClamped(textX, ty, inW, bodyH, titleLines[li],
                        DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);
        ty += bodyH + (li + 1 < titleLines.size() ? lineGap : 0);
      }

      if (hasAuthor) {
        ty += 4;
        drawTextClamped(textX, ty, inW, smallH, e.author, DSN_FONT_SMALL, DSN_ALIGN_LEFT, 0);
        ty += smallH;
      }

      ty += 6;
      if (e.installed) {
        const std::string tag = i18n::tr(StrId::CAT_BADGE_INSTALLED);
        const int tagW = std::min(inW, measureTextW(tag, DSN_FONT_SMALL, DSN_TEXT_BOLD) + 16);
        dsn_fill(textX, ty, tagW, badgeH, DSN_BLACK);
        drawTextClamped(textX + 8, ty, tagW - 16, badgeH, tag,
                        DSN_FONT_SMALL, DSN_ALIGN_CENTER, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
      } else {
        std::string status;
        if (e.installType == CatalogInstallType::Files && e.isZCode) {
          status = i18n::tr(StrId::CAT_CARD_INSTALL_ZCODE);
        } else if (e.installType == CatalogInstallType::Files) {
          status = i18n::format(i18n::tr(StrId::CAT_CARD_INSTALL_FILES_FMT),
                                static_cast<unsigned>(e.fileUrls.size()));
        } else if (e.installType == CatalogInstallType::EenkPackage) {
          status = i18n::tr(StrId::CAT_CARD_INSTALL_EENK);
        } else {
          status = i18n::tr(StrId::CAT_CARD_CONVERT_EENKY);
        }
        drawTextClamped(textX, ty, inW, badgeH, status, DSN_FONT_SMALL, DSN_ALIGN_LEFT, 0);
      }
    }

    if (endIdx < count) {
      neu::drawDownTriangle(w / 2, bottomLimit + 8);
    }

    const char* hints = i18n::tr(StrId::HINT_CAT_LIST);
    dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    dsn_refresh();
  };

  auto loadVisiblePageThumbs = [&]() {
    const int count = static_cast<int>(entries.size());
    const int endIdx = std::min(count, pageOffset + perPage);
    for (int i = pageOffset; i < endIdx; ++i) {
      CatalogEntry& e = entries[static_cast<size_t>(i)];
      if (hasReadyThumb(e) || e.thumbFailed || e.thumbnailUrl.empty()) continue;
      const int rc = fetchAndCacheThumb(e);
      if (rc == DSN_ERR_CANCELLED) {
        // Leave pending DSN_EV_BACK for the main loop; redraw is held off-screen.
        drawList();
        return;
      }
      if (rc == 0) {
        drawList();
      }
    }
  };

  drawList();
  loadVisiblePageThumbs();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    const int count = static_cast<int>(entries.size());

    if (type == DSN_EV_BACK) return result;

    const int prevPageOffset = pageOffset;
    if (type == DSN_EV_PREV && selected > 0) {
      --selected;
      if (selected < pageOffset) pageOffset = (selected / perPage) * perPage;
      drawList();
      if (pageOffset != prevPageOffset) loadVisiblePageThumbs();
    } else if (type == DSN_EV_NEXT && selected + 1 < count) {
      ++selected;
      if (selected >= pageOffset + perPage) pageOffset = (selected / perPage) * perPage;
      drawList();
      if (pageOffset != prevPageOffset) loadVisiblePageThumbs();
    } else if (type == DSN_EV_SWIPE_DOWN || type == DSN_EV_SWIPE_RIGHT) {
      if (pageOffset > 0) {
        pageOffset = std::max(0, pageOffset - perPage);
        selected = pageOffset;
        drawList();
        loadVisiblePageThumbs();
      }
    } else if (type == DSN_EV_SWIPE_UP || type == DSN_EV_SWIPE_LEFT) {
      if (pageOffset + perPage < count) {
        pageOffset += perPage;
        selected = pageOffset;
        drawList();
        loadVisiblePageThumbs();
      }
    } else if (type == DSN_EV_CONFIRM) {
      runStoryDetail(dev, entries[static_cast<size_t>(selected)], result);
      drawList();
    } else if (type == DSN_EV_TAP) {
      const int tx = static_cast<int>(DSN_EV_X(ev));
      const int ty = static_cast<int>(DSN_EV_Y(ev));
      if (pageOffset > 0 && ty >= 8 + barH && ty < contentTop) {
        pageOffset = std::max(0, pageOffset - perPage);
        selected = pageOffset;
        drawList();
        loadVisiblePageThumbs();
        continue;
      }
      if (pageOffset + perPage < count && ty >= bottomLimit) {
        pageOffset += perPage;
        selected = pageOffset;
        drawList();
        loadVisiblePageThumbs();
        continue;
      }
      const int endIdx = std::min(count, pageOffset + perPage);
      if (tx >= cardX && tx < cardX + cardW) {
        for (int i = pageOffset; i < endIdx; ++i) {
          const int ry = contentTop + (i - pageOffset) * (cardH + kCardGap);
          if (ty >= ry && ty < ry + cardH) {
            selected = i;
            runStoryDetail(dev, entries[static_cast<size_t>(selected)], result);
            drawList();
            break;
          }
        }
      }
    }
  }
}

}  // namespace eenk_dsn
