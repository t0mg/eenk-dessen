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
  defaultFont = DefaultFont::Sans;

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
      } else {
        defaultFont = DefaultFont::Sans;
      }
    }
    if (!nl) break;
    line = nl + 1;
  }
}

void AppSettings::save() const {
  const std::string p = settingsPath();
  char buf[128];
  const int n = std::snprintf(buf, sizeof(buf), "custom_fonts=%d\ndefault_font=%s\n",
                              customFonts ? 1 : 0,
                              defaultFont == DefaultFont::Serif ? "serif" : "sans");
  if (n <= 0) return;
  dsn_fs_write(p.c_str(), static_cast<int>(p.size()), buf, n);
  PerfLog::counters().fsWriteCalls++;
  PerfLog::counters().fsWriteBytes += static_cast<uint32_t>(n);
}

bool AppSettings::hasSerifFont() {
  const std::string appFont = appDir() + "/fonts/serif.epdfont";
  if (fileExists(appFont.c_str())) return true;
  if (fileExists("/fonts/serif.epdfont")) return true;
  return false;
}

}  // namespace eenk_dsn
