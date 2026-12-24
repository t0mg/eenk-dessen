#pragma once

#include <cstdint>
#include <string>

#include <eenk/EenkMeta.h>

namespace eenk_dsn {

// Streams pre-dithered 1-bit illustrations from an ENKM .media sidecar file
// directly to dsn_bitmap() in small row strips (zero full-image RAM spike).
class MediaRenderer {
 public:
  bool loadForStory(const char* storyBinPath);
  void unload();

  bool isLoaded() const { return !_mediaPath.empty() && !_index.empty(); }
  bool lookup(const char* imagePath, eenk::ImageMeta& outMeta) const {
    return _index.lookup(imagePath, outMeta);
  }
  int getImageHeight(const char* imagePath) const {
    return _index.getImageHeight(imagePath);
  }

  // Draw the image centered horizontally in [x, x + maxWidth), clipped vertically
  // to [clipTop, clipBottom).
  void draw(const char* imagePath, int x, int y, int maxWidth, int clipTop, int clipBottom) const;

 private:
  std::string _mediaPath;
  eenk::MediaIndex _index;
};

}  // namespace eenk_dsn
