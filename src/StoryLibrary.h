#pragma once

#include <string>
#include <vector>

#include <eenk/EenkMeta.h>

#include "AppSettings.h"

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

struct StoryEntry {
  std::string binPath;
  std::string mediaPath;
  std::string cachedThumbBmpPath;
  std::string title;
  std::string author;
  std::string fontStem;
  uint32_t thumbOffset = 0;
  uint32_t thumbSize = 0;
  uint16_t thumbW = 0;
  uint16_t thumbH = 0;
  bool hasMedia = false;
  bool hasSave = false;
  bool isZCode = false;
};

// Scans /stories/ (and /eenk/ as fallback) for compiled .bin Ink stories and
// runs the library selection screen.
class StoryLibrary {
 public:
  void scan();
  const std::vector<StoryEntry>& entries() const { return _entries; }

  // Show the library UI and block until the user selects a story (returns its
  // index in entries()) or backs out to exit the app (returns -1).
  int run(const dsn_device_info& dev, AppSettings& settings, int initialSelection = 0);

 private:
  void draw(const dsn_device_info& dev, int selected, int pageOffset,
            const char* statusOverride = nullptr) const;
  int rowsPerPage(const dsn_device_info& dev) const;
  int rowHeight(const dsn_device_info& dev) const;

  std::vector<StoryEntry> _entries;
};

}  // namespace eenk_dsn
