#include "AppSettings.h"
#include "DessenFs.h"
#include "PerfLog.h"

#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

namespace {

std::string settingsPath() {
  return appDir() + "/settings.ini";
}

}  // namespace

void AppSettings::load() {
  customFonts = true;
  defaultFont = DefaultFont::Reader;
  fontSize = FontSize::Medium;

  const std::string p = settingsPath();
  char buf[256];
  const int n = dsn_fs_read_at(p.c_str(), static_cast<int>(p.size()), 0, buf, sizeof(buf) - 1);
  PerfLog::counters().fsReadCalls++;
  if (n <= 0) return;
  PerfLog::counters().fsReadBytes += static_cast<uint32_t>(n);
  buf[n] = '\0';

  const char* line = buf;
  while (*line) {
    const char* nl = std::strchr(line, '\n');
    size_t len = nl ? static_cast<size_t>(nl - line) : std::strlen(line);
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ')) --len;
    if (len >= 13 && std::memcmp(line, "custom_fonts=", 13) == 0) {
      customFonts = (len > 13 && line[13] != '0');
    } else if (len >= 13 && std::memcmp(line, "default_font=", 13) == 0) {
      std::string val(line + 13, len - 13);
      if (val == "serif") {
        defaultFont = DefaultFont::Serif;
      } else if (val == "sans") {
        defaultFont = DefaultFont::Sans;
      } else {
        defaultFont = DefaultFont::Reader;
      }
    } else if (len >= 10 && std::memcmp(line, "font_size=", 10) == 0) {
      std::string val(line + 10, len - 10);
      if (val == "small") {
        fontSize = FontSize::Small;
      } else if (val == "large") {
        fontSize = FontSize::Large;
      } else {
        fontSize = FontSize::Medium;
      }
    }
    if (!nl) break;
    line = nl + 1;
  }
}

void AppSettings::save() const {
  const std::string p = settingsPath();
  const char* fontStr = "reader";
  if (defaultFont == DefaultFont::Serif) {
    fontStr = "serif";
  } else if (defaultFont == DefaultFont::Sans) {
    fontStr = "sans";
  }
  const char* sizeStr = "medium";
  if (fontSize == FontSize::Small) {
    sizeStr = "small";
  } else if (fontSize == FontSize::Large) {
    sizeStr = "large";
  }
  char buf[160];
  const int n = std::snprintf(buf, sizeof(buf),
                              "custom_fonts=%d\ndefault_font=%s\nfont_size=%s\n",
                              customFonts ? 1 : 0, fontStr, sizeStr);
  if (n <= 0) return;
  dsn_fs_write(p.c_str(), static_cast<int>(p.size()), buf, n);
  PerfLog::counters().fsWriteCalls++;
  PerfLog::counters().fsWriteBytes += static_cast<uint32_t>(n);
}

DefaultFont AppSettings::effectiveDefaultFont() const {
  if (defaultFont == DefaultFont::Reader && !hostSupportsReaderFont()) {
    return DefaultFont::Sans;
  }
  return defaultFont;
}

bool AppSettings::hasSerifFont() {
  const std::string appFont = appDir() + "/fonts/serif.epdfont";
  if (fileExists(appFont.c_str())) return true;
  if (fileExists("/fonts/serif.epdfont")) return true;
  return false;
}

bool AppSettings::hasSerifLargeFont() {
  const std::string appFont = appDir() + "/fonts/serif-large.epdfont";
  if (fileExists(appFont.c_str())) return true;
  if (fileExists("/fonts/serif-large.epdfont")) return true;
  return false;
}

bool AppSettings::hostSupportsReaderFont() {
  static int cached = -1;
  if (cached >= 0) return cached != 0;

  // Hosts without DSN_FONT_READER clamp unknown font IDs (> DSN_FONT_TITLE)
  // to DSN_FONT_SMALL. Compare line height and advance metrics of a varied
  // probe string against DSN_FONT_SMALL to detect real reader-font binding.
  if (dsn_line_height(DSN_FONT_READER) != dsn_line_height(DSN_FONT_SMALL)) {
    cached = 1;
    return true;
  }
  static constexpr char kProbe[] = "MWil10.,'\"";
  const int len = static_cast<int>(sizeof(kProbe) - 1);
  if (dsn_measure_text(kProbe, len, DSN_FONT_READER, 0) !=
      dsn_measure_text(kProbe, len, DSN_FONT_SMALL, 0)) {
    cached = 1;
    return true;
  }
  if (dsn_measure_text(kProbe, len, DSN_FONT_READER, DSN_TEXT_ITALIC) !=
      dsn_measure_text(kProbe, len, DSN_FONT_SMALL, DSN_TEXT_ITALIC)) {
    cached = 1;
    return true;
  }
  cached = 0;
  return false;
}

}  // namespace eenk_dsn
