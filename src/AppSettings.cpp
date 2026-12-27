#include "AppSettings.h"
#include "DessenFs.h"
#include "PerfLog.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

namespace {

std::string settingsPath() {
  return appDir() + "/settings.ini";
}

// Parse a JSON string literal starting at `p` (pointing at '"'). Advances `p`
// past the closing '"' and appends decoded UTF-8 bytes into `out`.
bool parseJsonString(const char*& p, const char* end, std::string& out) {
  out.clear();
  if (p >= end || *p != '"') return false;
  ++p;
  while (p < end) {
    const char c = *p++;
    if (c == '"') return true;
    if (c == '\\') {
      if (p >= end) return false;
      const char e = *p++;
      switch (e) {
        case '"':
        case '\\':
        case '/':
          out.push_back(e);
          break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u':
          // Skip 4 hex digits (font family names are ASCII/UTF-8 literals).
          if (p + 4 <= end) p += 4;
          break;
        default:
          out.push_back(e);
          break;
      }
    } else {
      out.push_back(c);
    }
  }
  return false;
}

void skipJsonWs(const char*& p, const char* end) {
  while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
}

void skipJsonValue(const char*& p, const char* end) {
  skipJsonWs(p, end);
  if (p >= end) return;
  if (*p == '"') {
    std::string dummy;
    parseJsonString(p, end, dummy);
    return;
  }
  if (*p == '{' || *p == '[') {
    int depth = 0;
    while (p < end) {
      if (*p == '"') {
        std::string dummy;
        parseJsonString(p, end, dummy);
        continue;
      }
      if (*p == '{' || *p == '[') {
        ++depth;
      } else if (*p == '}' || *p == ']') {
        --depth;
        ++p;
        if (depth <= 0) return;
        continue;
      }
      ++p;
    }
    return;
  }
  while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' &&
         *p != '\t' && *p != '\r' && *p != '\n') {
    ++p;
  }
}

bool parseJsonUint(const char*& p, const char* end, uint32_t& out) {
  skipJsonWs(p, end);
  if (p >= end || *p < '0' || *p > '9') return false;
  uint32_t v = 0;
  while (p < end && *p >= '0' && *p <= '9') {
    v = v * 10u + static_cast<uint32_t>(*p - '0');
    ++p;
  }
  out = v;
  return true;
}

bool isSafeFamilyName(const std::string& name) {
  if (name.empty() || name.size() > 63) return false;
  if (name == "." || name == "..") return false;
  for (char c : name) {
    if (c == '/' || c == '\\' || static_cast<unsigned char>(c) < 0x20) return false;
  }
  return true;
}

// Validate that `path` starts with the CrossPoint .cpfont v4 magic + version.
bool isCpfontV4File(const char* path) {
  uint8_t hdr[12];
  const int n = dsn_fs_read_at(path, static_cast<int>(std::strlen(path)), 0, hdr, sizeof(hdr));
  PerfLog::counters().fsReadCalls++;
  if (n < static_cast<int>(sizeof(hdr))) return false;
  PerfLog::counters().fsReadBytes += static_cast<uint32_t>(n);
  static constexpr uint8_t kMagic[8] = {'C', 'P', 'F', 'O', 'N', 'T', '\0', '\0'};
  if (std::memcmp(hdr, kMagic, 8) != 0) return false;
  const uint16_t ver = static_cast<uint16_t>(hdr[8] | (static_cast<uint16_t>(hdr[9]) << 8));
  return ver == 4;
}

// Parse "<stem>_<size>.cpfont" matching CrossPoint's SdCardFontRegistry::parseFilename().
bool parseCpfontFilenameSize(const std::string& filename, uint8_t& outSize) {
  static constexpr char kExt[] = ".cpfont";
  static constexpr size_t kExtLen = sizeof(kExt) - 1;
  if (filename.size() <= kExtLen) return false;
  if (filename.compare(filename.size() - kExtLen, kExtLen, kExt) != 0) return false;
  const size_t baseLen = filename.size() - kExtLen;
  const size_t us = filename.rfind('_', baseLen - 1);
  if (us == std::string::npos || us == 0 || us + 1 >= baseLen) return false;
  uint32_t val = 0;
  for (size_t i = us + 1; i < baseLen; ++i) {
    const char c = filename[i];
    if (c < '0' || c > '9') return false;
    val = val * 10u + static_cast<uint32_t>(c - '0');
    if (val > 255) return false;
  }
  if (val < 1) return false;
  outSize = static_cast<uint8_t>(val);
  return true;
}

bool findCpfontInFamilyDir(const char* root, const std::string& family, uint8_t targetSize,
                           std::string& outPath) {
  const std::string dir = std::string(root) + "/" + family;

  // Fast path: canonical "<root>/<family>/<family>_<size>.cpfont" (1 read, no dir scan).
  char canonical[256];
  const int cn = std::snprintf(canonical, sizeof(canonical), "%s/%s_%u.cpfont",
                               dir.c_str(), family.c_str(), static_cast<unsigned>(targetSize));
  if (cn > 0 && static_cast<size_t>(cn) < sizeof(canonical) && isCpfontV4File(canonical)) {
    outPath = canonical;
    return true;
  }

  // Fallback: list directory to match non-canonical names (e.g. Bookerly-SD_12.cpfont)
  // or snap to the closest installed point size.
  std::vector<std::string> entries;
  if (!listDir(dir.c_str(), entries)) return false;

  std::string bestPath;
  int bestDist = 1000;
  uint8_t bestSize = 255;
  bool bestCanonical = false;

  for (const auto& entry : entries) {
    if (entry.empty() || entry.back() == '/' || entry[0] == '.') continue;
    uint8_t sz = 0;
    if (!parseCpfontFilenameSize(entry, sz)) continue;
    const int dist = std::abs(static_cast<int>(sz) - static_cast<int>(targetSize));
    const std::string full = dir + "/" + entry;
    char canonName[160];
    std::snprintf(canonName, sizeof(canonName), "%s_%u.cpfont", family.c_str(),
                  static_cast<unsigned>(sz));
    const bool isCanon = (entry == canonName);

    const bool better = bestPath.empty() || dist < bestDist ||
                        (dist == bestDist && isCanon && !bestCanonical) ||
                        (dist == bestDist && isCanon == bestCanonical && sz < bestSize);
    if (better && isCpfontV4File(full.c_str())) {
      bestPath = full;
      bestDist = dist;
      bestSize = sz;
      bestCanonical = isCanon;
      if (dist == 0 && isCanon) break;
    }
  }

  if (bestPath.empty()) return false;
  outPath = bestPath;
  return true;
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
  if (defaultFont == DefaultFont::Reader && !hasReaderFont()) {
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

bool AppSettings::resolveCrossPointReaderCpfont(std::string& outPath) {
  static bool probed = false;
  static std::string cachedPath;
  if (probed) {
    if (cachedPath.empty()) return false;
    outPath = cachedPath;
    return true;
  }
  probed = true;
  cachedPath.clear();

  std::vector<uint8_t> raw;
  if (!readWholeFile("/.crosspoint/settings.json", raw, 16u * 1024)) {
    return false;
  }

  std::string sdFamily;
  uint32_t fontSize = 14;
  uint32_t fontFamily = 1;  // STORED_NOTOSANS
  bool hasFontFamily = false;

  const char* p = reinterpret_cast<const char*>(raw.data());
  const char* const end = p + raw.size();
  skipJsonWs(p, end);
  if (p < end && *p == '{') {
    ++p;
    while (p < end) {
      skipJsonWs(p, end);
      if (p >= end || *p == '}') break;
      if (*p == ',') {
        ++p;
        continue;
      }
      std::string key;
      if (!parseJsonString(p, end, key)) break;
      skipJsonWs(p, end);
      if (p >= end || *p != ':') break;
      ++p;
      skipJsonWs(p, end);

      if (key == "sdFontFamilyName") {
        std::string val;
        if (parseJsonString(p, end, val)) {
          sdFamily = std::move(val);
        } else {
          skipJsonValue(p, end);
        }
      } else if (key == "fontSize") {
        uint32_t v = 0;
        if (parseJsonUint(p, end, v)) {
          fontSize = v;
        } else {
          skipJsonValue(p, end);
        }
      } else if (key == "fontFamily") {
        uint32_t v = 0;
        if (parseJsonUint(p, end, v)) {
          fontFamily = v;
          hasFontFamily = true;
        } else {
          skipJsonValue(p, end);
        }
      } else {
        skipJsonValue(p, end);
      }
    }
  }

  // Mirror CrossPointSettings::fromJson() legacy fontFamily / fontSize migration.
  if (sdFamily.empty() && hasFontFamily) {
    if (fontFamily == 0) {
      sdFamily = "NotoSerif";
    } else if (fontFamily == 2) {
      sdFamily = "OpenDyslexic";
    }
  }
  if (!isSafeFamilyName(sdFamily)) return false;

  if (fontSize <= 3) {
    fontSize = 12u + fontSize * 2u;  // legacy 0..3 -> 12, 14, 16, 18 pt
  }
  if (fontSize > 255) fontSize = 14;
  const uint8_t targetSize = static_cast<uint8_t>(fontSize);

  // Search CrossPoint's two SD font roots in CrossPoint's exact priority order.
  static constexpr const char* kRoots[] = {"/.fonts", "/fonts"};
  for (const char* root : kRoots) {
    if (findCpfontInFamilyDir(root, sdFamily, targetSize, cachedPath)) {
      outPath = cachedPath;
      return true;
    }
  }
  return false;
}

bool AppSettings::hasReaderFont() {
  std::string path;
  return resolveCrossPointReaderCpfont(path) || hostSupportsReaderFont();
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
