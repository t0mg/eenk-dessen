#pragma once

#include <string>
#include <vector>

#include "StoryLibrary.h"

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

struct CatalogResult {
  bool installedAny = false;
  std::string lastInstalledBinPath;
};

// Connect to Wi-Fi, fetch the official eenk story catalog, browse stories, and
// install selected stories (.bin + sidecars or .eenk ZIP packages) to SD.
CatalogResult runStoryCatalog(const dsn_device_info& dev,
                              const std::vector<StoryEntry>& installedEntries);

}  // namespace eenk_dsn
