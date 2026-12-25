#include "MediaRenderer.h"
#include "DessenFs.h"
#include "PerfLog.h"

#include <algorithm>
#include <cstring>
#include <vector>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

bool MediaRenderer::loadForStory(const char* storyBinPath) {
  unload();
  if (!storyBinPath || !storyBinPath[0]) return false;

  std::string mp = eenk::mediaPathForStory(storyBinPath);
  DessenFileReader reader(mp);
  if (!_index.load(reader)) {
    _index.clear();
    return false;
  }
  _mediaPath = std::move(mp);
  return true;
}

bool MediaRenderer::isLoadedFor(const char* storyBinPath) const {
  if (!isLoaded() || !storyBinPath || !storyBinPath[0]) return false;
  return _mediaPath == eenk::mediaPathForStory(storyBinPath);
}

void MediaRenderer::unload() {
  _mediaPath.clear();
  _index.clear();
}

bool MediaRenderer::drawCover(int screenW, int screenH) const {
  if (!isLoaded() || screenW <= 0 || screenH <= 0) return false;
  eenk::ImageMeta meta{};
  if (!_index.lookup("@cover", meta)) return false;
  if (meta.width == 0 || meta.height == 0 || meta.size == 0) return false;

  const size_t rowBytes = (static_cast<size_t>(meta.width) + 7u) / 8u;
  const size_t expectedBytes = rowBytes * static_cast<size_t>(meta.height);
  if (expectedBytes == 0 || expectedBytes > meta.size || expectedBytes > 128u * 1024u) {
    return false;
  }

  std::vector<uint8_t> buf(expectedBytes);
  const int plen = static_cast<int>(_mediaPath.size());
  size_t done = 0;
  while (done < expectedBytes) {
    const int want = static_cast<int>(std::min<size_t>(65536u, expectedBytes - done));
    const int got = dsn_fs_read_at(_mediaPath.c_str(), plen,
                                   meta.offset + static_cast<uint32_t>(done),
                                   buf.data() + done, want);
    PerfLog::counters().fsReadCalls++;
    if (got > 0) PerfLog::counters().fsReadBytes += static_cast<uint32_t>(got);
    if (got <= 0) return false;
    done += static_cast<size_t>(got);
  }

  dsn_bitmap(0, 0, screenW, screenH, buf.data(), static_cast<int>(buf.size()),
             static_cast<int>(meta.width), static_cast<int>(meta.height),
             DSN_BITMAP_MASK, DSN_BITMAP_CENTER, DSN_BLACK, 0);
  PerfLog::counters().bitmapCalls++;
  PerfLog::counters().bitmapBytes += static_cast<uint32_t>(buf.size());
  return true;
}

void MediaRenderer::draw(const char* imagePath, int x, int y, int maxWidth,
                         int clipTop, int clipBottom) const {
  if (!isLoaded() || !imagePath || !imagePath[0]) return;
  eenk::ImageMeta meta{};
  if (!_index.lookup(imagePath, meta)) return;
  if (meta.width == 0 || meta.height == 0 || meta.size == 0) return;

  const int imgW = static_cast<int>(meta.width);
  const int imgH = static_cast<int>(meta.height);
  const int drawW = std::min(imgW, maxWidth);
  const int drawX = (imgW < maxWidth) ? (x + (maxWidth - imgW) / 2) : x;

  int startRow = 0;
  int drawY = y;
  int drawH = imgH;

  if (drawY < clipTop) {
    startRow = clipTop - drawY;
    if (startRow >= drawH) return;
    drawH -= startRow;
    drawY = clipTop;
  }
  if (drawY + drawH > clipBottom) {
    drawH = clipBottom - drawY;
  }
  if (drawH <= 0 || drawW <= 0) return;

  const int fileRowBytes = (imgW + 7) / 8;
  const int drawRowBytes = (drawW + 7) / 8;
  constexpr int kStripTargetBytes = 2048;
  const int rowsPerStrip = std::max(1, std::min(drawH, kStripTargetBytes / std::max(1, fileRowBytes)));

  std::vector<uint8_t> strip(static_cast<size_t>(rowsPerStrip * fileRowBytes));
  const int plen = static_cast<int>(_mediaPath.size());

  int done = 0;
  while (done < drawH) {
    const int batch = std::min(rowsPerStrip, drawH - done);
    const uint32_t offset = meta.offset + static_cast<uint32_t>((startRow + done) * fileRowBytes);
    const int want = batch * fileRowBytes;
    const int got = dsn_fs_read_at(_mediaPath.c_str(), plen, offset, strip.data(), want);
    PerfLog::counters().fsReadCalls++;
    if (got > 0) PerfLog::counters().fsReadBytes += static_cast<uint32_t>(got);
    if (got < want) break;

    if (drawRowBytes < fileRowBytes) {
      for (int r = 1; r < batch; ++r) {
        std::memmove(strip.data() + r * drawRowBytes,
                     strip.data() + r * fileRowBytes,
                     static_cast<size_t>(drawRowBytes));
      }
    }

    // ENKM bitmaps follow the same 1-bit convention as ImageWidget (0 = black ink, 1 = white).
    const int bmpBytes = batch * drawRowBytes;
    dsn_bitmap(drawX, drawY + done, drawW, batch, strip.data(), bmpBytes,
               drawW, batch, DSN_BITMAP_MASK, DSN_BITMAP_CENTER, DSN_BLACK, 0);
    PerfLog::counters().bitmapCalls++;
    PerfLog::counters().bitmapBytes += static_cast<uint32_t>(bmpBytes);
    done += batch;
  }
}

}  // namespace eenk_dsn
