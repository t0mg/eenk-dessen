#include "EenkUnpacker.h"
#include "i18n/I18n.h"

#include <algorithm>
#include <cstring>

#include <eenk/EenkMeta.h>

extern "C" {
#include "epub/MinizConfig.h"
}

namespace eenk_dsn {

namespace {

constexpr size_t kMaxSingleFileBytes = 2u * 1024 * 1024;
constexpr size_t kMaxTotalUnpackedBytes = 3u * 1024 * 1024;

inline uint16_t readU16LE(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

inline uint32_t readU32LE(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool equalsAsciiCI(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb + ('a' - 'A'));
    if (ca != cb) return false;
  }
  return true;
}

int kindRank(eenk::PackageEntryKind k) {
  switch (k) {
    case eenk::PackageEntryKind::StoryBin: return 0;
    case eenk::PackageEntryKind::MediaSidecar: return 1;
    case eenk::PackageEntryKind::EpdFont: return 2;
    default: return 9;
  }
}

}  // namespace

bool unpackEenkArchive(const uint8_t* zipBytes, size_t zipLen, const char* fallbackStem,
                       UnpackedStory& out, std::string& outError) {
  out = UnpackedStory{};
  outError.clear();

  if (!zipBytes || zipLen < 22) {
    outError = "Archive is too small";
    return false;
  }

  // 1. Locate End of Central Directory (0x06054b50).
  const size_t minOff = (zipLen > 65557u) ? (zipLen - 65557u) : 0u;
  size_t eocdOff = zipLen;
  for (size_t i = zipLen - 22; ; --i) {
    if (readU32LE(zipBytes + i) == 0x06054B50u) {
      const uint16_t commentLen = readU16LE(zipBytes + i + 20);
      if (i + 22u + commentLen == zipLen) {
        eocdOff = i;
        break;
      }
    }
    if (i == minOff) break;
  }

  if (eocdOff == zipLen) {
    outError = "Invalid .eenk archive (missing EOCD)";
    return false;
  }

  const uint16_t totalEntries = readU16LE(zipBytes + eocdOff + 10);
  const uint32_t cdOffset = readU32LE(zipBytes + eocdOff + 16);
  if (cdOffset >= zipLen) {
    outError = "Corrupted ZIP central directory";
    return false;
  }

  size_t cdPtr = cdOffset;
  size_t totalExtracted = 0;

  for (uint16_t i = 0; i < totalEntries; ++i) {
    if (cdPtr + 46u > zipLen || readU32LE(zipBytes + cdPtr) != 0x02014B50u) {
      outError = "Corrupted ZIP entry header";
      return false;
    }

    const uint16_t method = readU16LE(zipBytes + cdPtr + 10);
    const uint32_t compSize = readU32LE(zipBytes + cdPtr + 20);
    const uint32_t uncompSize = readU32LE(zipBytes + cdPtr + 24);
    const uint16_t nameLen = readU16LE(zipBytes + cdPtr + 28);
    const uint16_t extraLen = readU16LE(zipBytes + cdPtr + 30);
    const uint16_t commentLen = readU16LE(zipBytes + cdPtr + 32);
    const uint32_t localOff = readU32LE(zipBytes + cdPtr + 42);

    if (cdPtr + 46u + nameLen + extraLen + commentLen > zipLen) {
      outError = "Truncated ZIP entry metadata";
      return false;
    }

    const std::string fullName(reinterpret_cast<const char*>(zipBytes + cdPtr + 46u), nameLen);
    cdPtr += 46u + nameLen + extraLen + commentLen;

    const eenk::PlannedEntry plan =
        eenk::planPackageEntry(fullName.c_str(), eenk::TargetHost::Eenk);
    if (!plan.shouldExtract) continue;

    // Deduplicate destination filenames (case-insensitive)
    bool dup = false;
    for (const auto& f : out.files) {
      if (equalsAsciiCI(f.destFileName, plan.destFileName)) {
        dup = true;
        break;
      }
    }
    if (dup) continue;

    if (uncompSize > kMaxSingleFileBytes || totalExtracted + uncompSize > kMaxTotalUnpackedBytes) {
      outError = "Story package is too large for device memory";
      return false;
    }

    if (localOff + 30u > zipLen || readU32LE(zipBytes + localOff) != 0x04034B50u) {
      outError = "Invalid ZIP local file header";
      return false;
    }
    const uint16_t localNameLen = readU16LE(zipBytes + localOff + 26);
    const uint16_t localExtraLen = readU16LE(zipBytes + localOff + 28);
    const size_t dataOff = static_cast<size_t>(localOff) + 30u + localNameLen + localExtraLen;
    if (dataOff + compSize > zipLen) {
      outError = "Truncated ZIP file payload";
      return false;
    }

    std::vector<uint8_t> extracted(uncompSize);
    if (method == 0) {
      if (compSize != uncompSize) {
        outError = "Corrupted STORE entry size";
        return false;
      }
      if (uncompSize > 0) {
        std::memcpy(extracted.data(), zipBytes + dataOff, uncompSize);
      }
    } else if (method == 8) {
      const size_t got = tinfl_decompress_mem_to_mem(
          extracted.data(), extracted.size(), zipBytes + dataOff, compSize, 0);
      if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || got != uncompSize) {
        outError = "Failed to decompress .eenk entry";
        return false;
      }
    } else {
      outError = "Unsupported ZIP compression method";
      return false;
    }

    totalExtracted += extracted.size();

    size_t slash = fullName.find_last_of("/\\");
    UnpackedFile uf;
    uf.sourceName = (slash == std::string::npos) ? fullName : fullName.substr(slash + 1);
    uf.destFileName = plan.destFileName;
    uf.kind = plan.kind;
    uf.data = std::move(extracted);
    out.files.push_back(std::move(uf));
  }

  // Locate and validate story.bin metadata
  const UnpackedFile* binFile = nullptr;
  for (const auto& f : out.files) {
    if (f.kind == eenk::PackageEntryKind::StoryBin) {
      binFile = &f;
      break;
    }
  }
  if (!binFile) {
    outError = "No .bin story found in .eenk archive";
    return false;
  }

  eenk::StoryMetadata meta{};
  if (!eenk::StoryMetadata::parse(binFile->data.data(), binFile->data.size(), &meta)) {
    outError = "Invalid eenk story binary header";
    return false;
  }

  std::sort(out.files.begin(), out.files.end(),
            [](const UnpackedFile& a, const UnpackedFile& b) {
              return kindRank(a.kind) < kindRank(b.kind);
            });

  out.title = meta.title[0] ? std::string(meta.title) : std::string(i18n::tr(StrId::UNTITLED_STORY));
  out.author = meta.author[0] ? std::string(meta.author) : std::string();
  out.folderName = eenk::folderNameFromTitle(out.title.c_str(),
                                             fallbackStem ? fallbackStem : binFile->sourceName.c_str());
  return true;
}

}  // namespace eenk_dsn
