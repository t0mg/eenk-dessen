#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <eenk/EenkPackage.h>

namespace eenk_dsn {

struct UnpackedFile {
  std::string sourceName;
  std::string destFileName;
  eenk::PackageEntryKind kind = eenk::PackageEntryKind::Skip;
  std::vector<uint8_t> data;
};

struct UnpackedStory {
  std::string title;
  std::string author;
  std::string folderName;
  std::vector<UnpackedFile> files;
};

// Unpack a .eenk (ZIP) archive in memory, filtering entries via
// eenk::planPackageEntry(..., TargetHost::Eenk) and validating the StoryMetadata header.
bool unpackEenkArchive(const uint8_t* zipBytes, size_t zipLen, const char* fallbackStem,
                       UnpackedStory& out, std::string& outError);

}  // namespace eenk_dsn
