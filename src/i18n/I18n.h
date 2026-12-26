// eenk-dessen — runtime UI localization driven by dessen's host dsn_locale().
//
// All language tables live in .rodata inside the single app.bin bundle.
// initFromHostLocale() queries dsn_locale() once at startup so the app follows
// CrossPoint's configured UI language automatically, falling back to English
// for unsupported locales or untranslated keys.
#pragma once

#include "StringIds.h"

#include <cstdint>
#include <string>

namespace eenk_dsn {
namespace i18n {

enum class Language : uint8_t {
  EN = 0,
  FR = 1,
  COUNT
};

constexpr size_t kLanguageCount = static_cast<size_t>(Language::COUNT);

/// Detect language from dsn_locale() (e.g. "en", "fr", "fr-FR").
void initFromHostLocale();

/// Explicitly select active language.
void setLanguage(Language lang);
void setLanguageCode(const char* code);
Language getLanguage();

/// Localized string for `id` (falls back to English; never returns nullptr).
const char* tr(StrId id);

/// printf-style formatting into std::string.
std::string format(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

/// UTF-8 aware uppercase (ASCII, Latin-1 Supplement, œ→Œ) via deps/eenk/lib/Utf8.
void toUpper(std::string& s);
std::string toUpperCopy(const char* s);

}  // namespace i18n
}  // namespace eenk_dsn
