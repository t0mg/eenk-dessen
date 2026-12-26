// eenk-dessen — internal helpers shared by lang_<code>.cpp string tables.
// Mirrors eenk's src/i18n/I18nTables.h constexpr table validation.
#pragma once

#include "StringIds.h"

#include <array>

namespace eenk_dsn {
namespace i18n {
namespace detail {

struct Entry {
  StrId id;
  const char* text;
};

using Table = std::array<const char*, kStrIdCount>;

template <size_t N>
constexpr Table buildTable(const Entry (&entries)[N]) {
  Table table{};
  for (size_t i = 0; i < N; ++i) {
    table[static_cast<size_t>(entries[i].id)] = entries[i].text;
  }
  return table;
}

template <size_t N>
constexpr bool noDuplicates(const Entry (&entries)[N]) {
  for (size_t i = 0; i < N; ++i) {
    for (size_t j = i + 1; j < N; ++j) {
      if (entries[i].id == entries[j].id) return false;
    }
  }
  return true;
}

constexpr bool isComplete(const Table& table) {
  for (const char* s : table) {
    if (s == nullptr) return false;
  }
  return true;
}

const Table& tableEn();
const Table& tableFr();

}  // namespace detail
}  // namespace i18n
}  // namespace eenk_dsn
