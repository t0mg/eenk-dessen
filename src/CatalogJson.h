#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace eenk_dsn {

constexpr const char* kCatalogUrl = "https://t0mg.github.io/eenk/catalog.json";
constexpr const char* kCatalogBaseUrl = "https://t0mg.github.io/eenk/stories/";

enum class CatalogInstallType {
  Files,        // Loose hosted files (.bin, .media, .epdfont)
  EenkPackage,  // Hosted .eenk ZIP archive
  ExternalOnly, // Showcase / local eenky Story Converter only
};

enum class CatalogThumbSource {
  None,
  LocalMedia,
  CachedBmp,
};

struct CatalogEntry {
  std::string slug;
  std::string title;
  std::string author;
  std::vector<std::string> paragraphs;
  std::string website;
  std::string thumbnailUrl;
  CatalogInstallType installType = CatalogInstallType::ExternalOnly;
  std::vector<std::string> fileUrls;
  std::string packageUrl;
  std::string actionLabel;
  std::string expectedFolder;
  std::vector<std::string> aliasFolders;
  bool isZCode = false;
  bool installed = false;

  // On-device 1-bit thumbnail (either local .media @thumbnail or dsn_image_convert BMP cache)
  CatalogThumbSource thumbSource = CatalogThumbSource::None;
  std::string thumbPath;
  uint32_t thumbOffset = 0;
  uint32_t thumbSize = 0;
  uint16_t thumbW = 0;
  uint16_t thumbH = 0;
  bool thumbFailed = false;
};

// Parse eenk's catalog.json into structured CatalogEntry records in catalog order.
bool parseCatalogJson(const char* json, size_t len, std::vector<CatalogEntry>& out);

// Resolve a relative URL (e.g. "../assets/stories/psyphon/core.bin") against baseUrl.
std::string resolveCatalogUrl(const std::string& baseUrl, const std::string& rel);

// Strip simple HTML (<br>, <i>, entities) into clean plain-text paragraphs.
std::vector<std::string> htmlToParagraphs(const std::string& html);

}  // namespace eenk_dsn
