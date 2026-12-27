#pragma once

#include <cstdint>
#include <string>

extern "C" {
#include "dessen_abi.h"
}

// Forward-compatible ABI constants for the upstream dessen reader-font + italic
// extension. Safe on older hosts: AppSettings::hostSupportsReaderFont() probes
// runtime support before selecting DSN_FONT_READER or DSN_TEXT_ITALIC.
#ifndef DSN_FONT_READER
#define DSN_FONT_READER 8
#endif
#ifndef DSN_TEXT_ITALIC
#define DSN_TEXT_ITALIC 16
#endif

namespace eenk_dsn {

enum class DefaultFont : uint8_t {
  Reader = 0,  // CrossPoint reader font (.cpfont from settings.json or DSN_FONT_READER); else Sans
  Sans = 1,    // CrossPoint native UI sans (sized via FontSize)
  Serif = 2,   // Bundled eenk Literata serif (.epdfont, sized via FontSize)
};

enum class FontSize : uint8_t {
  Small = 0,
  Medium = 1,
  Large = 2,
};

// Persistent user preferences stored in <appDir>/settings.ini.
struct AppSettings {
  bool customFonts = true;                       // Use story-requested custom/serif fonts
  DefaultFont defaultFont = DefaultFont::Reader; // Fallback / override font family
  FontSize fontSize = FontSize::Medium;          // Fallback font size (when not Reader)

  void load();
  void save() const;

  // Resolves DefaultFont::Reader to DefaultFont::Sans when neither a CrossPoint
  // SD .cpfont reader font nor host DSN_FONT_READER is available.
  DefaultFont effectiveDefaultFont() const;

  // True if a bundled or global serif.epdfont is present on SD.
  static bool hasSerifFont();

  // True if a bundled or global serif-large.epdfont is present on SD.
  static bool hasSerifLargeFont();

  // Read /.crosspoint/settings.json and locate the configured CrossPoint SD
  // reader .cpfont v4 file under /.fonts/<family>/ or /fonts/<family>/.
  // Returns true and writes the full SD path to `outPath` when found.
  static bool resolveCrossPointReaderCpfont(std::string& outPath);

  // True when either a CrossPoint SD .cpfont reader font is configured on SD
  // or the host firmware exposes DSN_FONT_READER.
  static bool hasReaderFont();

  // True when the running dessen host binds DSN_FONT_READER (slot 8) distinctly
  // from the DSN_FONT_SMALL fallback used for unknown font IDs on older hosts.
  static bool hostSupportsReaderFont();
};

}  // namespace eenk_dsn
