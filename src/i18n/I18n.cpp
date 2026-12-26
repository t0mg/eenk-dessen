#include "I18n.h"
#include "I18nTables.h"

#include <Utf8.h>

#include <cstdarg>
#include <cstdio>
#include <vector>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {
namespace i18n {

namespace {

const detail::Table* tableFor(Language lang) {
  switch (lang) {
    case Language::FR:
      return &detail::tableFr();
    case Language::EN:
    default:
      return &detail::tableEn();
  }
}

Language g_language = Language::EN;
const detail::Table* g_table = nullptr;  // nullptr -> English

bool matchesPrefixCI(const char* code, char c0, char c1) {
  if (!code || !code[0] || !code[1]) return false;
  auto lower = [](char c) -> char {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
  };
  if (lower(code[0]) != c0 || lower(code[1]) != c1) return false;
  const char next = code[2];
  return next == '\0' || next == '-' || next == '_';
}

}  // namespace

void setLanguage(Language lang) {
  if (static_cast<size_t>(lang) >= kLanguageCount) {
    lang = Language::EN;
  }
  g_language = lang;
  g_table = tableFor(lang);
}

void setLanguageCode(const char* code) {
  if (matchesPrefixCI(code, 'f', 'r')) {
    setLanguage(Language::FR);
  } else {
    setLanguage(Language::EN);
  }
}

void initFromHostLocale() {
  char code[16] = {};
  const int n = dsn_locale(code, static_cast<int>(sizeof(code)));
  if (n > 0) {
    code[sizeof(code) - 1] = '\0';
    setLanguageCode(code);
  } else {
    setLanguage(Language::EN);
  }
}

Language getLanguage() { return g_language; }

const char* tr(StrId id) {
  const size_t i = static_cast<size_t>(id);
  if (i >= kStrIdCount) return "";
  if (g_table) {
    const char* s = (*g_table)[i];
    if (s) return s;
  }
  return detail::tableEn()[i];
}

std::string format(const char* fmt, ...) {
  if (!fmt) return std::string();

  va_list args;
  va_start(args, fmt);
  va_list copy;
  va_copy(copy, args);
  char stackBuf[192];
  const int needed = std::vsnprintf(stackBuf, sizeof(stackBuf), fmt, args);
  va_end(args);

  std::string out;
  if (needed < 0) {
    va_end(copy);
    return out;
  }
  if (static_cast<size_t>(needed) < sizeof(stackBuf)) {
    out.assign(stackBuf, static_cast<size_t>(needed));
  } else {
    std::vector<char> heapBuf(static_cast<size_t>(needed) + 1);
    std::vsnprintf(heapBuf.data(), heapBuf.size(), fmt, copy);
    out.assign(heapBuf.data(), static_cast<size_t>(needed));
  }
  va_end(copy);
  return out;
}

void toUpper(std::string& s) {
  if (!s.empty()) {
    utf8ToUpperInPlace(&s[0], s.size());
  }
}

std::string toUpperCopy(const char* s) {
  std::string out = s ? std::string(s) : std::string();
  toUpper(out);
  return out;
}

}  // namespace i18n
}  // namespace eenk_dsn
