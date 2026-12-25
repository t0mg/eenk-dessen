#pragma once

#include <cstdint>

namespace eenk_dsn {

enum class DefaultFont : uint8_t {
  Sans = 0,   // CrossPoint native system font
  Serif = 1,  // Bundled eenk Literata serif (.epdfont)
};

// Persistent user preferences stored in <appDir>/settings.ini.
struct AppSettings {
  bool customFonts = true;                  // Use story-requested custom/serif fonts
  DefaultFont defaultFont = DefaultFont::Sans;

  void load();
  void save() const;

  // True if a bundled or global serif.epdfont is present on SD.
  static bool hasSerifFont();
};

}  // namespace eenk_dsn
