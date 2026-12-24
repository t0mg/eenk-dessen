#include "StoryLibrary.h"
#include "DessenFs.h"
#include "PerfLog.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

extern "C" {
uint32_t eenk_heap_used(void);
uint32_t eenk_heap_capacity(void);
}

namespace eenk_dsn {

namespace {

constexpr int kGutter = 24;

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
  return base.empty() ? "Story" : base;
}

bool probeStoryEntry(const std::string& binPath, StoryEntry& out) {
  uint8_t hdr[eenk::StoryMetadata::SIZE];
  const int plen = static_cast<int>(binPath.size());
  const int got = dsn_fs_read_at(binPath.c_str(), plen, 0, hdr, static_cast<int>(sizeof(hdr)));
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
  return true;
}

void drawTextClamped(int x, int y, int w, int h, const std::string& s,
                     int font, int align, int flags) {
  int len = static_cast<int>(s.size());
  if (len > 199) len = 199;
  dsn_text_box(x, y, w, h, s.c_str(), len, font, align, 1, flags);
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

}  // namespace

void StoryLibrary::scan() {
  const uint32_t t0 = PerfLog::nowSec();
  const PerfCounters c0 = PerfLog::snapshot();

  _entries.clear();
  scanRoot("/stories", _entries);
  if (_entries.empty()) {
    scanRoot("/eenk", _entries);
  }
  std::sort(_entries.begin(), _entries.end(), [](const StoryEntry& a, const StoryEntry& b) {
    return a.title < b.title;
  });

  const uint32_t dt = PerfLog::nowSec() - t0;
  const PerfCounters dc = PerfLog::snapshot() - c0;
  PerfLog::logf("LIB_SCAN stories=%u dt=%us fs_reads=%u(%uB) heap=%u/%uKB",
                static_cast<unsigned>(_entries.size()), static_cast<unsigned>(dt),
                static_cast<unsigned>(dc.fsReadCalls), static_cast<unsigned>(dc.fsReadBytes),
                static_cast<unsigned>(eenk_heap_used() / 1024),
                static_cast<unsigned>(eenk_heap_capacity() / 1024));
  PerfLog::flush();
}

int StoryLibrary::rowHeight(const dsn_device_info& dev) const {
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int minTap = dev.min_touch > 0 ? static_cast<int>(dev.min_touch) : 56;
  return std::max(minTap, bodyH + smallH + 22);
}

int StoryLibrary::rowsPerPage(const dsn_device_info& dev) const {
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int barH = bodyH + 16;
  const int topY = 8 + barH + 14;
  const int bottomLimit = static_cast<int>(dev.height) - static_cast<int>(dev.hint_height) - smallH - 22;
  const int avail = bottomLimit - topY;
  const int rh = rowHeight(dev) + 8;
  return std::max(1, avail / rh);
}

void StoryLibrary::draw(const dsn_device_info& dev, int selected, int pageOffset,
                        const char* statusOverride) const {
  const int w = dev.width;
  const int h = dev.height;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int barH = bodyH + 16;

  dsn_set_clip(0, 0, -1, -1);
  dsn_back_button(0, 0, 0, 0);
  dsn_clear();

  // Top bar: bold root title + count detail on right + hairline rule
  drawTextClamped(kGutter, 8, w - kGutter * 2, barH, "eenk", DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);
  char countBuf[32];
  std::snprintf(countBuf, sizeof(countBuf), "%u %s", static_cast<unsigned>(_entries.size()),
                _entries.size() == 1 ? "story" : "stories");
  drawTextClamped(kGutter, 8, w - kGutter * 2, barH, countBuf, DSN_FONT_SMALL, DSN_ALIGN_RIGHT, 0);
  dsn_line(kGutter, 8 + barH, w - kGutter, 8 + barH, 1, DSN_LIGHT_GRAY);

  const int contentTop = 8 + barH + 14;
  const int footerY = h - static_cast<int>(dev.hint_height) - smallH - 10;

  if (_entries.empty()) {
    const int midY = contentTop + (footerY - contentTop) / 2 - bodyH;
    drawTextClamped(kGutter, midY, w - kGutter * 2, bodyH, "No stories found",
                    DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
    drawTextClamped(kGutter, midY + bodyH + 8, w - kGutter * 2, smallH,
                    "Add .bin stories to /stories/ on your SD card.",
                    DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);
  } else {
    const int rh = rowHeight(dev);
    const int perPage = rowsPerPage(dev);
    const int endIdx = std::min(static_cast<int>(_entries.size()), pageOffset + perPage);

    for (int i = pageOffset; i < endIdx; ++i) {
      const StoryEntry& e = _entries[static_cast<size_t>(i)];
      const int y = contentTop + (i - pageOffset) * (rh + 8);
      const bool isSel = (i == selected);

      if (isSel) {
        dsn_fill_round(kGutter, y, w - kGutter * 2, rh, DSN_BLACK, 10, DSN_CORNERS_ALL);
      } else {
        dsn_stroke(kGutter, y, w - kGutter * 2, rh, DSN_BLACK, 1, 10, DSN_CORNERS_ALL);
      }

      const int textFlags = isSel ? DSN_TEXT_INVERTED : 0;
      const int innerX = kGutter + 16;
      const int innerW = w - kGutter * 2 - 32;

      drawTextClamped(innerX, y + 8, innerW, bodyH, e.title,
                      DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD | textFlags);

      std::string subtitle = e.author.empty() ? "Interactive Fiction" : e.author;
      if (e.hasSave) subtitle += " - In progress";
      drawTextClamped(innerX, y + 10 + bodyH, innerW, smallH, subtitle,
                      DSN_FONT_SMALL, DSN_ALIGN_LEFT, textFlags);
    }

    // Footer status line
    const int totalPages = (static_cast<int>(_entries.size()) + perPage - 1) / perPage;
    const int curPage = pageOffset / perPage + 1;
    char foot[64];
    if (statusOverride && statusOverride[0]) {
      std::snprintf(foot, sizeof(foot), "%s", statusOverride);
    } else if (totalPages > 1) {
      std::snprintf(foot, sizeof(foot), "Page %d of %d", curPage, totalPages);
    } else {
      std::snprintf(foot, sizeof(foot), "Select a story to play");
    }
    drawTextClamped(kGutter, footerY, w - kGutter * 2, smallH, foot, DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);
  }

  static const char kHints[] = "Exit\nOpen\nUp\nDown";
  dsn_button_hints(kHints, static_cast<int>(sizeof(kHints) - 1));
  dsn_refresh();
}

int StoryLibrary::run(const dsn_device_info& dev, int initialSelection) {
  scan();

  int selected = initialSelection;
  if (_entries.empty()) {
    selected = 0;
  } else {
    selected = std::max(0, std::min(selected, static_cast<int>(_entries.size()) - 1));
  }

  const int perPage = rowsPerPage(dev);
  int pageOffset = _entries.empty() ? 0 : (selected / perPage) * perPage;

  draw(dev, selected, pageOffset);

  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);

    if (type == DSN_EV_BACK) {
      return -1;
    }

    if (_entries.empty()) continue;

    bool dirty = false;
    const int count = static_cast<int>(_entries.size());

    switch (type) {
      case DSN_EV_PREV:
      case DSN_EV_SWIPE_DOWN:
      case DSN_EV_SWIPE_RIGHT:
        if (selected > 0) {
          --selected;
          if (selected < pageOffset) pageOffset = (selected / perPage) * perPage;
          dirty = true;
        }
        break;

      case DSN_EV_NEXT:
      case DSN_EV_SWIPE_UP:
      case DSN_EV_SWIPE_LEFT:
        if (selected + 1 < count) {
          ++selected;
          if (selected >= pageOffset + perPage) pageOffset = (selected / perPage) * perPage;
          dirty = true;
        }
        break;

      case DSN_EV_CONFIRM:
        draw(dev, selected, pageOffset, "Loading story...");
        return selected;

      case DSN_EV_TAP: {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        const int bodyH = dsn_line_height(DSN_FONT_BODY);
        const int contentTop = 8 + (bodyH + 16) + 14;
        const int rh = rowHeight(dev);
        const int endIdx = std::min(count, pageOffset + perPage);
        if (tx >= kGutter && tx < static_cast<int>(dev.width) - kGutter) {
          for (int i = pageOffset; i < endIdx; ++i) {
            const int ry = contentTop + (i - pageOffset) * (rh + 8);
            if (ty >= ry && ty < ry + rh) {
              draw(dev, i, pageOffset, "Loading story...");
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
