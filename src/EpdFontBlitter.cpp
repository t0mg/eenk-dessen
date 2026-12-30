#include "EpdFontBlitter.h"
#include "DessenFs.h"
#include "PerfLog.h"

#include <algorithm>
#include <cstring>

#include <Utf8.h>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

namespace {

constexpr uint32_t kEpdfMagic = 0x46445045u;  // "EPDF"
constexpr uint16_t kEpdfVersion = 1;
constexpr size_t kGlyphBinarySize = 14;
constexpr size_t kMaxFontFileBytes = 512u * 1024;

// CrossPoint .cpfont v4 binary layout (mirrors CrossPoint SdCardFont.cpp).
constexpr uint8_t kCpfontMagic[8] = {'C', 'P', 'F', 'O', 'N', 'T', '\0', '\0'};
constexpr uint16_t kCpfontVersion = 4;
constexpr size_t kCpfontHeaderSize = 32;
constexpr size_t kCpfontTocEntrySize = 32;
constexpr size_t kCpfontGlyphSize = 16;
constexpr uint32_t kCpfontMaxIntervals = 4096;
constexpr uint32_t kCpfontMaxGlyphs = 65536;
constexpr uint32_t kCpfontAsciiBatchMaxBytes = 32u * 1024;
constexpr uint32_t kCpfontMaxSingleGlyphBytes = 8192;

inline uint16_t readU16LE(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

inline int16_t readI16LE(const uint8_t* p) {
  return static_cast<int16_t>(readU16LE(p));
}

inline uint32_t readU32LE(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool readExactAt(const char* path, uint32_t offset, uint8_t* dst, size_t len) {
  if (!path || !dst) return false;
  if (len == 0) return true;
  const int pathLen = static_cast<int>(std::strlen(path));
  size_t done = 0;
  while (done < len) {
    const int chunk = static_cast<int>(std::min<size_t>(len - done, 32768u));
    const int n = dsn_fs_read_at(path, pathLen, offset + static_cast<uint32_t>(done),
                                 dst + done, chunk);
    PerfLog::counters().fsReadCalls++;
    if (n <= 0) return false;
    PerfLog::counters().fsReadBytes += static_cast<uint32_t>(n);
    done += static_cast<size_t>(n);
  }
  return true;
}

// Parse a 16-byte CrossPoint .cpfont v4 EpdGlyph ("<BBHhhH2xI").
// CrossPoint stores advanceX in 12.4 unsigned fixed-point (fp4::toPixel rounds
// via (adv + 8) >> 4).
inline void parseCpfontGlyph(const uint8_t* p, EpdFontFace::Glyph& g) {
  g.width = p[0];
  g.height = p[1];
  const uint16_t advFp4 = readU16LE(p + 2);
  const uint32_t advPx = (static_cast<uint32_t>(advFp4) + 8u) >> 4;
  g.advanceX = static_cast<uint8_t>(advPx > 255u ? 255u : advPx);
  g.stride = static_cast<uint8_t>((g.width + 7u) / 8u);
  g.left = readI16LE(p + 4);
  g.top = readI16LE(p + 6);
  g.srcLength = readU16LE(p + 8);
  g.srcOffset = readU32LE(p + 12);
  g.offset = EpdFontFace::kNotUnpacked;
}

bool tryLoadVariant(EpdFontFace& face, const std::string& basePath, const char* suffix,
                    uint8_t threshold) {
  std::string p = basePath + suffix + ".epdfont";
  return face.load(p.c_str(), threshold);
}

std::string asciiLower(const char* s) {
  std::string out;
  if (!s) return out;
  while (*s) {
    char c = *s++;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    out.push_back(c);
  }
  return out;
}

}  // namespace

bool EpdFontFace::load(const char* path, uint8_t twoBitThreshold) {
  unload();
  if (!path || !path[0]) return false;

  std::vector<uint8_t> raw;
  if (!readWholeFile(path, raw, kMaxFontFileBytes)) return false;
  if (raw.size() < 16 + 18) return false;

  // Header (16 bytes): magic(4), version(2), flags(2), reserved(8)
  const uint32_t magic = readU32LE(raw.data() + 0);
  const uint16_t version = readU16LE(raw.data() + 4);
  const uint16_t flags = readU16LE(raw.data() + 6);
  if (magic != kEpdfMagic || version != kEpdfVersion) return false;
  const bool is2Bit = (flags & 0x01u) != 0;

  // Metrics (18 bytes): advanceY(1), pad(1), ascender(2), descender(2),
  //                     intervalCount(4), glyphCount(4), bitmapSize(4)
  const uint8_t* m = raw.data() + 16;
  _advanceY = m[0];
  _ascender = readI16LE(m + 2);
  _descender = readI16LE(m + 4);
  const uint32_t intervalCount = readU32LE(m + 6);
  const uint32_t glyphCount = readU32LE(m + 10);
  const uint32_t bitmapSize = readU32LE(m + 14);

  if (intervalCount == 0 || intervalCount > 4096 || glyphCount == 0 || glyphCount > 32768) {
    return false;
  }

  const size_t intervalsOff = 34;
  const size_t intervalsBytes = static_cast<size_t>(intervalCount) * 12;
  const size_t glyphsOff = intervalsOff + intervalsBytes;
  const size_t glyphsBytes = static_cast<size_t>(glyphCount) * kGlyphBinarySize;
  const size_t bitmapOff = glyphsOff + glyphsBytes;
  if (bitmapOff + bitmapSize > raw.size()) return false;

  // Parse intervals
  _intervals.resize(intervalCount);
  for (uint32_t i = 0; i < intervalCount; ++i) {
    const uint8_t* p = raw.data() + intervalsOff + static_cast<size_t>(i) * 12;
    _intervals[i].first = readU32LE(p + 0);
    _intervals[i].last = readU32LE(p + 4);
    _intervals[i].offset = readU32LE(p + 8);
  }

  // Parse glyph metrics only; bitmaps are unpacked lazily on first draw so
  // large Unicode fonts (897 glyphs/face) load near-instantly in the VM.
  _glyphs.resize(glyphCount);
  for (uint32_t i = 0; i < glyphCount; ++i) {
    const uint8_t* p = raw.data() + glyphsOff + static_cast<size_t>(i) * kGlyphBinarySize;
    Glyph& g = _glyphs[i];
    g.width = p[0];
    g.height = p[1];
    g.advanceX = p[2];
    g.stride = static_cast<uint8_t>((g.width + 7u) / 8u);
    g.left = readI16LE(p + 4);
    g.top = readI16LE(p + 6);
    g.srcLength = readU16LE(p + 8);
    g.srcOffset = readU32LE(p + 10);
    g.offset = kNotUnpacked;
  }

  _is2Bit = is2Bit;
  _threshold = twoBitThreshold < 1 ? 1 : (twoBitThreshold > 3 ? 3 : twoBitThreshold);
  _rawBitmap.assign(raw.data() + bitmapOff, raw.data() + bitmapOff + bitmapSize);
  _bitmap1b.clear();
  _bitmap1b.reserve(8192);

  // Populate O(1) ASCII lookup cache and measure actual rendered glyph vertical bounds.
  for (int c = 0; c < kAsciiCount; ++c) {
    _asciiLut[c] = -1;
  }
  for (const auto& iv : _intervals) {
    if (iv.last < static_cast<uint32_t>(kAsciiMin) || iv.first > static_cast<uint32_t>(kAsciiMax)) {
      continue;
    }
    const uint32_t lo = std::max(iv.first, static_cast<uint32_t>(kAsciiMin));
    const uint32_t hi = std::min(iv.last, static_cast<uint32_t>(kAsciiMax));
    for (uint32_t cp = lo; cp <= hi; ++cp) {
      const uint32_t idx = iv.offset + (cp - iv.first);
      if (idx < glyphCount) {
        _asciiLut[cp - kAsciiMin] = static_cast<int32_t>(idx);
      }
    }
  }

  _asciiMaxTop = 0;
  _asciiMinBot = 0;
  for (int c = 0; c < kAsciiCount; ++c) {
    const int32_t idx = _asciiLut[c];
    if (idx < 0) continue;
    const Glyph& g = _glyphs[static_cast<size_t>(idx)];
    if (g.height == 0) continue;
    if (g.top > _asciiMaxTop) _asciiMaxTop = g.top;
    const int bot = g.top - static_cast<int>(g.height);
    if (bot < _asciiMinBot) _asciiMinBot = bot;
  }

  _allMaxTop = _asciiMaxTop;
  _allMinBot = _asciiMinBot;
  for (const auto& g : _glyphs) {
    if (g.height == 0) continue;
    if (g.top > _allMaxTop) _allMaxTop = g.top;
    const int bot = g.top - static_cast<int>(g.height);
    if (bot < _allMinBot) _allMinBot = bot;
  }

  return true;
}

bool EpdFontFace::loadCpfontStyle(const char* path, bool is2Bit, uint8_t twoBitThreshold,
                                  uint8_t advanceY, int16_t ascender, int16_t descender,
                                  uint32_t intervalCount, uint32_t glyphCount,
                                  uint32_t intervalsFileOff, uint32_t glyphsFileOff,
                                  uint32_t bitmapFileOff) {
  unload();
  if (!path || !path[0]) return false;
  if (intervalCount == 0 || intervalCount > kCpfontMaxIntervals ||
      glyphCount == 0 || glyphCount > kCpfontMaxGlyphs) {
    return false;
  }

  std::vector<uint8_t> ivBuf(static_cast<size_t>(intervalCount) * 12u);
  if (!readExactAt(path, intervalsFileOff, ivBuf.data(), ivBuf.size())) {
    return false;
  }

  _intervals.resize(intervalCount);
  for (uint32_t i = 0; i < intervalCount; ++i) {
    const uint8_t* p = ivBuf.data() + static_cast<size_t>(i) * 12u;
    _intervals[i].first = readU32LE(p + 0);
    _intervals[i].last = readU32LE(p + 4);
    _intervals[i].offset = readU32LE(p + 8);
  }

  _advanceY = advanceY;
  _ascender = ascender;
  _descender = descender;
  _is2Bit = is2Bit;
  _threshold = twoBitThreshold < 1 ? 1 : (twoBitThreshold > 3 ? 3 : twoBitThreshold);
  _streaming = true;
  _streamPath = path;
  _streamGlyphsOff = glyphsFileOff;
  _streamGlyphCount = glyphCount;
  _streamBitmapOff = bitmapFileOff;
  _bitmap1b.reserve(8192);

  // Locate global glyph indices for printable ASCII (0x20..0x7E) so we can
  // preload them in a single batched SD read.
  int32_t asciiGlobal[kAsciiCount];
  for (int c = 0; c < kAsciiCount; ++c) {
    _asciiLut[c] = -1;
    asciiGlobal[c] = -1;
  }

  uint32_t minIdx = UINT32_MAX;
  uint32_t maxIdx = 0;
  for (const auto& iv : _intervals) {
    if (iv.last < static_cast<uint32_t>(kAsciiMin) || iv.first > static_cast<uint32_t>(kAsciiMax)) {
      continue;
    }
    const uint32_t lo = std::max(iv.first, static_cast<uint32_t>(kAsciiMin));
    const uint32_t hi = std::min(iv.last, static_cast<uint32_t>(kAsciiMax));
    for (uint32_t cp = lo; cp <= hi; ++cp) {
      const uint32_t gIdx = iv.offset + (cp - iv.first);
      if (gIdx < glyphCount) {
        asciiGlobal[cp - kAsciiMin] = static_cast<int32_t>(gIdx);
        if (gIdx < minIdx) minIdx = gIdx;
        if (gIdx > maxIdx) maxIdx = gIdx;
      }
    }
  }

  if (minIdx <= maxIdx) {
    const uint32_t span = maxIdx - minIdx + 1u;
    if (span <= 256u) {
      std::vector<uint8_t> gBuf(static_cast<size_t>(span) * kCpfontGlyphSize);
      if (readExactAt(path, glyphsFileOff + minIdx * kCpfontGlyphSize, gBuf.data(), gBuf.size())) {
        _glyphs.reserve(kAsciiCount + 32);
        for (int c = 0; c < kAsciiCount; ++c) {
          if (asciiGlobal[c] < 0) continue;
          const uint32_t rel = static_cast<uint32_t>(asciiGlobal[c]) - minIdx;
          Glyph g;
          parseCpfontGlyph(gBuf.data() + static_cast<size_t>(rel) * kCpfontGlyphSize, g);
          _asciiLut[c] = static_cast<int32_t>(_glyphs.size());
          _glyphs.push_back(g);
        }
      }
    } else {
      _glyphs.reserve(kAsciiCount + 32);
      uint8_t gRaw[kCpfontGlyphSize];
      for (int c = 0; c < kAsciiCount; ++c) {
        if (asciiGlobal[c] < 0) continue;
        const uint32_t gIdx = static_cast<uint32_t>(asciiGlobal[c]);
        if (!readExactAt(path, glyphsFileOff + gIdx * kCpfontGlyphSize, gRaw, sizeof(gRaw))) {
          continue;
        }
        Glyph g;
        parseCpfontGlyph(gRaw, g);
        _asciiLut[c] = static_cast<int32_t>(_glyphs.size());
        _glyphs.push_back(g);
      }
    }
  }

  // Batch-read & unpack ASCII bitmaps in one SD read when contiguous (typical
  // 12-18pt fonts use ~4-12 KB), avoiding per-character SD seeks on first page.
  uint32_t minBm = UINT32_MAX;
  uint32_t maxBmEnd = 0;
  _asciiMaxTop = 0;
  _asciiMinBot = 0;
  for (int c = 0; c < kAsciiCount; ++c) {
    const int32_t idx = _asciiLut[c];
    if (idx < 0) continue;
    const Glyph& g = _glyphs[static_cast<size_t>(idx)];
    if (g.height > 0) {
      if (g.top > _asciiMaxTop) _asciiMaxTop = g.top;
      const int bot = g.top - static_cast<int>(g.height);
      if (bot < _asciiMinBot) _asciiMinBot = bot;
    }
    if (g.width > 0 && g.height > 0 && g.srcLength > 0 && g.srcLength <= kCpfontMaxSingleGlyphBytes) {
      if (g.srcOffset < minBm) minBm = g.srcOffset;
      const uint32_t bmEnd = g.srcOffset + g.srcLength;
      if (bmEnd > maxBmEnd) maxBmEnd = bmEnd;
    }
  }

  if (minBm < maxBmEnd && (maxBmEnd - minBm) <= kCpfontAsciiBatchMaxBytes) {
    const uint32_t bmBytes = maxBmEnd - minBm;
    std::vector<uint8_t> bmBuf(bmBytes);
    if (readExactAt(path, bitmapFileOff + minBm, bmBuf.data(), bmBuf.size())) {
      for (int c = 0; c < kAsciiCount; ++c) {
        const int32_t idx = _asciiLut[c];
        if (idx < 0) continue;
        const Glyph& g = _glyphs[static_cast<size_t>(idx)];
        if (g.width == 0 || g.height == 0 || g.srcLength == 0 || g.srcOffset < minBm) continue;
        const uint32_t relOff = g.srcOffset - minBm;
        if (relOff + g.srcLength <= bmBytes) {
          unpackGlyphBitmap(bmBuf.data() + relOff, g.srcLength, g);
        }
      }
    }
  }

  _allMaxTop = std::max(_asciiMaxTop, _ascender);
  _allMinBot = std::min(_asciiMinBot, _descender);
  return true;
}

void EpdFontFace::unload() {
  std::vector<Interval>().swap(_intervals);
  std::vector<Glyph>().swap(_glyphs);
  std::vector<uint8_t>().swap(_rawBitmap);
  std::vector<uint8_t>().swap(_bitmap1b);
  std::vector<StreamEntry>().swap(_streamCache);
  _streamPath.clear();
  _streaming = false;
  _streamGlyphsOff = 0;
  _streamGlyphCount = 0;
  _streamBitmapOff = 0;
  _is2Bit = false;
  for (int i = 0; i < kAsciiCount; ++i) _asciiLut[i] = -1;
  _asciiMaxTop = 0;
  _asciiMinBot = 0;
  _allMaxTop = 0;
  _allMinBot = 0;
}

const uint8_t* EpdFontFace::unpackGlyphBitmap(const uint8_t* src, uint32_t maxSrcBytes,
                                              const Glyph& g) const {
  const size_t outBytes = static_cast<size_t>(g.stride) * static_cast<size_t>(g.height);
  const size_t baseOff = _bitmap1b.size();
  _bitmap1b.resize(baseOff + outBytes, 0);
  uint8_t* dst = _bitmap1b.data() + baseOff;

  for (int gy = 0; gy < g.height; ++gy) {
    uint8_t* dstRow = dst + gy * g.stride;
    const int rowPixelBase = gy * g.width;
    for (int gx = 0; gx < g.width; ++gx) {
      const int pixPos = rowPixelBase + gx;
      bool ink = false;
      if (_is2Bit) {
        const uint32_t byteIdx = static_cast<uint32_t>(pixPos >> 2);
        if (byteIdx < maxSrcBytes) {
          const uint8_t shift = static_cast<uint8_t>((3 - (pixPos & 3)) * 2);
          const uint8_t level = (src[byteIdx] >> shift) & 0x3u;
          ink = (level >= _threshold);
        }
      } else {
        const uint32_t byteIdx = static_cast<uint32_t>(pixPos >> 3);
        if (byteIdx < maxSrcBytes) {
          ink = ((src[byteIdx] >> (7 - (pixPos & 7))) & 1u) != 0;
        }
      }
      if (ink) {
        dstRow[gx >> 3] |= static_cast<uint8_t>(0x80u >> (gx & 7));
      }
    }
  }

  g.offset = static_cast<uint32_t>(baseOff);
  return _bitmap1b.data() + g.offset;
}

const uint8_t* EpdFontFace::glyphBitmap(const Glyph& g) const {
  if (g.width == 0 || g.height == 0 || g.stride == 0 || g.srcLength == 0) return nullptr;
  if (g.offset != kNotUnpacked) {
    return _bitmap1b.data() + g.offset;
  }

  if (_streaming) {
    if (g.srcLength > kCpfontMaxSingleGlyphBytes) return nullptr;
    uint8_t stackBuf[512];
    std::vector<uint8_t> heapBuf;
    uint8_t* buf = stackBuf;
    if (g.srcLength > sizeof(stackBuf)) {
      heapBuf.resize(g.srcLength);
      buf = heapBuf.data();
    }
    if (!readExactAt(_streamPath.c_str(), _streamBitmapOff + g.srcOffset, buf, g.srcLength)) {
      return nullptr;
    }
    return unpackGlyphBitmap(buf, g.srcLength, g);
  }

  if (g.srcOffset >= _rawBitmap.size()) return nullptr;
  const uint8_t* src = _rawBitmap.data() + g.srcOffset;
  const uint32_t maxSrcBytes = static_cast<uint32_t>(_rawBitmap.size() - g.srcOffset);
  return unpackGlyphBitmap(src, maxSrcBytes, g);
}

const EpdFontFace::Glyph* EpdFontFace::findGlyph(uint32_t cp) const {
  if (cp >= static_cast<uint32_t>(kAsciiMin) && cp <= static_cast<uint32_t>(kAsciiMax)) {
    const int32_t idx = _asciiLut[cp - kAsciiMin];
    return idx >= 0 ? &_glyphs[static_cast<size_t>(idx)] : nullptr;
  }

  // Binary search sorted Unicode intervals.
  size_t lo = 0;
  size_t hi = _intervals.size();
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    const Interval& iv = _intervals[mid];
    if (cp < iv.first) {
      hi = mid;
    } else if (cp > iv.last) {
      lo = mid + 1;
    } else {
      const uint32_t globalIdx = iv.offset + (cp - iv.first);
      if (!_streaming) {
        return globalIdx < _glyphs.size() ? &_glyphs[globalIdx] : nullptr;
      }
      if (globalIdx >= _streamGlyphCount) return nullptr;

      // Binary search materialized non-ASCII streaming cache.
      auto it = std::lower_bound(
          _streamCache.begin(), _streamCache.end(), globalIdx,
          [](const StreamEntry& e, uint32_t key) { return e.globalIdx < key; });
      if (it != _streamCache.end() && it->globalIdx == globalIdx) {
        return it->localIdx >= 0 ? &_glyphs[static_cast<size_t>(it->localIdx)] : nullptr;
      }

      uint8_t gRaw[kCpfontGlyphSize];
      int32_t localIdx = -1;
      if (readExactAt(_streamPath.c_str(), _streamGlyphsOff + globalIdx * kCpfontGlyphSize,
                      gRaw, sizeof(gRaw))) {
        Glyph g;
        parseCpfontGlyph(gRaw, g);
        localIdx = static_cast<int32_t>(_glyphs.size());
        _glyphs.push_back(g);
      }
      _streamCache.insert(it, StreamEntry{globalIdx, localIdx});
      return localIdx >= 0 ? &_glyphs[static_cast<size_t>(localIdx)] : nullptr;
    }
  }
  return nullptr;
}

bool EpdFontFamilyBlitter::loadCpfont(const char* path, uint8_t twoBitThreshold) {
  unload();
  if (!path || !path[0]) return false;

  uint8_t hdr[kCpfontHeaderSize];
  if (!readExactAt(path, 0, hdr, sizeof(hdr))) return false;
  if (std::memcmp(hdr, kCpfontMagic, sizeof(kCpfontMagic)) != 0) return false;
  if (readU16LE(hdr + 8) != kCpfontVersion) return false;

  const bool is2Bit = (readU16LE(hdr + 10) & 1u) != 0;
  const uint8_t styleCount = hdr[12];
  if (styleCount == 0 || styleCount > 4) return false;

  uint8_t tocBuf[4 * kCpfontTocEntrySize];
  if (!readExactAt(path, kCpfontHeaderSize, tocBuf,
                   static_cast<size_t>(styleCount) * kCpfontTocEntrySize)) {
    return false;
  }

  bool seenStyle[4] = {false, false, false, false};
  for (uint8_t i = 0; i < styleCount; ++i) {
    const uint8_t* t = tocBuf + static_cast<size_t>(i) * kCpfontTocEntrySize;
    const uint8_t styleId = t[0];
    if (styleId >= 4 || seenStyle[styleId]) {
      unload();
      return false;
    }
    seenStyle[styleId] = true;

    const uint32_t intervalCount = readU32LE(t + 4);
    const uint32_t glyphCount = readU32LE(t + 8);
    const uint8_t advanceY = t[12];
    const int16_t ascender = readI16LE(t + 13);
    const int16_t descender = readI16LE(t + 15);
    const uint16_t kernL = readU16LE(t + 17);
    const uint16_t kernR = readU16LE(t + 19);
    const uint8_t kernLCls = t[21];
    const uint8_t kernRCls = t[22];
    const uint8_t ligCount = t[23];
    const uint32_t dataOffset = readU32LE(t + 24);

    if (intervalCount == 0 || intervalCount > kCpfontMaxIntervals ||
        glyphCount == 0 || glyphCount > kCpfontMaxGlyphs) {
      continue;
    }

    const uint64_t intervalsOff = dataOffset;
    const uint64_t glyphsOff = intervalsOff + static_cast<uint64_t>(intervalCount) * 12u;
    const uint64_t kernLeftOff = glyphsOff + static_cast<uint64_t>(glyphCount) * kCpfontGlyphSize;
    const uint64_t kernRightOff = kernLeftOff + static_cast<uint64_t>(kernL) * 3u;
    const uint64_t kernMatrixOff = kernRightOff + static_cast<uint64_t>(kernR) * 3u;
    const uint64_t ligOff =
        kernMatrixOff + static_cast<uint64_t>(kernLCls) * static_cast<uint64_t>(kernRCls);
    const uint64_t bitmapOff = ligOff + static_cast<uint64_t>(ligCount) * 8u;
    if (bitmapOff > 0xFFFFFFFFull) continue;

    _faces[styleId].loadCpfontStyle(path, is2Bit, twoBitThreshold, advanceY, ascender, descender,
                                    intervalCount, glyphCount,
                                    static_cast<uint32_t>(intervalsOff),
                                    static_cast<uint32_t>(glyphsOff),
                                    static_cast<uint32_t>(bitmapOff));
  }

  if (!_faces[0].isLoaded()) {
    unload();
    return false;
  }

  const char* slash = std::strrchr(path, '/');
  _loadedName = slash ? std::string(slash + 1) : std::string(path);
  finalizeMetrics();
  return true;
}

bool EpdFontFamilyBlitter::loadFamily(const char* storyDir, const char* fontStem,
                                      bool customFonts, DefaultFont defaultFont,
                                      FontSize fontSize, uint8_t twoBitThreshold) {
  unload();

  const std::string appFontsDir = appDir() + "/fonts/";
  std::vector<std::string> candidateBases;
  std::string variantFallbackStem;

  if (customFonts && fontStem && fontStem[0]) {
    const std::string lower = asciiLower(fontStem);
    if (lower == "sans" || lower == "sans-medium" || lower == "sans-small") {
      // Built-in eenk sans token -> use CrossPoint's native font.
      return false;
    }

    if (lower == "serif" || lower == "serif-medium") {
      if (storyDir && storyDir[0]) {
        candidateBases.push_back(std::string(storyDir) + "/" + fontStem);
      }
      candidateBases.push_back("/fonts/serif");
      candidateBases.push_back(appFontsDir + "serif");
      variantFallbackStem = "serif";
    } else if (lower == "serif-small") {
      if (storyDir && storyDir[0]) {
        candidateBases.push_back(std::string(storyDir) + "/" + fontStem);
      }
      candidateBases.push_back("/fonts/serif-small");
      candidateBases.push_back(appFontsDir + "serif-small");
      candidateBases.push_back("/fonts/serif");
      candidateBases.push_back(appFontsDir + "serif");
      variantFallbackStem = "serif-small";
    } else {
      if (storyDir && storyDir[0]) {
        candidateBases.push_back(std::string(storyDir) + "/" + fontStem);
      }
      candidateBases.push_back(std::string("/fonts/") + fontStem);
      candidateBases.push_back(appFontsDir + fontStem);
      variantFallbackStem = fontStem;
    }
  }

  // First try any story-specific .epdfont candidates before falling back to
  // the user's configured DefaultFont (which may be a CrossPoint .cpfont).
  std::string chosenBase;
  for (const auto& base : candidateBases) {
    if (tryLoadVariant(_faces[0], base, "", twoBitThreshold)) {
      chosenBase = base;
      break;
    }
  }

  if (chosenBase.empty()) {
    // Fallback when story has no font hint, customFonts is disabled, or the
    // custom font could not be located on SD.
    if (defaultFont == DefaultFont::Reader) {
      std::string cpfontPath;
      if (AppSettings::resolveCrossPointReaderCpfont(cpfontPath) &&
          loadCpfont(cpfontPath.c_str(), twoBitThreshold)) {
        return true;
      }
      return false;
    }

    candidateBases.clear();
    variantFallbackStem.clear();
    if (defaultFont == DefaultFont::Serif) {
      if (fontSize == FontSize::Small) {
        candidateBases.push_back("/fonts/serif-small");
        candidateBases.push_back(appFontsDir + "serif-small");
        variantFallbackStem = "serif-small";
      } else if (fontSize == FontSize::Large) {
        candidateBases.push_back("/fonts/serif-large");
        candidateBases.push_back(appFontsDir + "serif-large");
        variantFallbackStem = "serif-large";
      }
      candidateBases.push_back("/fonts/serif");
      candidateBases.push_back(appFontsDir + "serif");
      if (variantFallbackStem.empty()) variantFallbackStem = "serif";
    } else if (defaultFont == DefaultFont::Sans && fontSize == FontSize::Medium) {
      candidateBases.push_back(appDir() + "/default");
    }

    for (const auto& base : candidateBases) {
      if (tryLoadVariant(_faces[0], base, "", twoBitThreshold)) {
        chosenBase = base;
        break;
      }
    }
    if (chosenBase.empty()) return false;
  }

  // Load optional style variants from the same base (or global /fonts/ fallback).
  const std::string chosenDir = [&]() -> std::string {
    const size_t sl = chosenBase.find_last_of('/');
    return (sl == std::string::npos) ? std::string() : chosenBase.substr(0, sl + 1);
  }();
  const std::string chosenStem = [&]() -> std::string {
    const size_t sl = chosenBase.find_last_of('/');
    return (sl == std::string::npos) ? chosenBase : chosenBase.substr(sl + 1);
  }();

  auto loadOptionalVariant = [&](EpdFontFace& face, const char* suffix) {
    if (tryLoadVariant(face, chosenBase, suffix, twoBitThreshold)) return;
    if (!variantFallbackStem.empty() && chosenDir != "/fonts/") {
      if (tryLoadVariant(face, std::string("/fonts/") + variantFallbackStem, suffix, twoBitThreshold)) {
        return;
      }
    }
    if (chosenStem != variantFallbackStem && !variantFallbackStem.empty()) {
      tryLoadVariant(face, appFontsDir + variantFallbackStem, suffix, twoBitThreshold);
    }
  };
  loadOptionalVariant(_faces[1], "-bold");
  loadOptionalVariant(_faces[2], "-italic");
  loadOptionalVariant(_faces[3], "-bolditalic");

  _loadedName = chosenStem;
  finalizeMetrics();
  return true;
}

void EpdFontFamilyBlitter::finalizeMetrics() {
  // Normalize fonts whose TTF OS/2 metrics bake large empty line-gap padding
  // above the glyphs (e.g. Quantico: advanceY=42, ascender=32 for 21px caps
  // with a 30px ASCII ink span) so line density stays consistent across stories.
  int effAdvY = std::max(16, _faces[0].advanceY());
  int effAsc = std::max(12, _faces[0].ascender());
  const int asciiTop = _faces[0].asciiMaxTop();
  const int asciiBot = _faces[0].asciiMinBot();
  const int asciiSpan = asciiTop - asciiBot;
  if (asciiTop > 0 && asciiSpan >= 16) {
    if (effAdvY > asciiSpan) {
      effAdvY = asciiSpan;
    }
    const int targetAsc = std::max(asciiTop + 2, std::min(_faces[0].allMaxTop(), asciiTop + 3));
    if (effAsc > targetAsc) {
      effAsc = targetAsc;
    }
  }
  _lineHeight = std::max(16, effAdvY);
  _ascender = std::max(12, effAsc);

  // Measure representative cap height from 'H' / 'M' / 'A' so choice-row
  // vertical centering and selection-arrow alignment are exact for any font.
  int capH = 0;
  for (uint32_t cp : {'H', 'M', 'A', 'X'}) {
    if (const auto* g = _faces[0].findGlyph(cp); g && g->top > 0) {
      capH = g->top;
      break;
    }
  }
  if (capH <= 0) capH = std::max(10, (_ascender * 3) / 4);
  _capHeight = capH;
}

void EpdFontFamilyBlitter::unload() {
  for (auto& f : _faces) f.unload();
  _loadedName.clear();
  std::vector<uint8_t>().swap(_lineCanvas);
}

size_t EpdFontFamilyBlitter::totalMemoryBytes() const {
  size_t sum = _lineCanvas.capacity();
  for (const auto& f : _faces) sum += f.memoryBytes();
  return sum;
}

EpdFontFamilyBlitter::ResolvedFace EpdFontFamilyBlitter::resolveStyle(eenk::TextStyle style) const {
  ResolvedFace r;
  switch (style) {
    case eenk::TextStyle::Bold:
      if (_faces[1].isLoaded()) {
        r.face = &_faces[1];
      } else {
        r.face = &_faces[0];
        r.synthBold = true;
      }
      break;
    case eenk::TextStyle::Italic:
      if (_faces[2].isLoaded()) {
        r.face = &_faces[2];
      } else {
        r.face = &_faces[0];
        r.synthItalic = true;
      }
      break;
    case eenk::TextStyle::BoldItalic:
      if (_faces[3].isLoaded()) {
        r.face = &_faces[3];
      } else if (_faces[1].isLoaded()) {
        r.face = &_faces[1];
        r.synthItalic = true;
      } else if (_faces[2].isLoaded()) {
        r.face = &_faces[2];
        r.synthBold = true;
      } else {
        r.face = &_faces[0];
        r.synthBold = true;
        r.synthItalic = true;
      }
      break;
    case eenk::TextStyle::Regular:
    default:
      r.face = &_faces[0];
      break;
  }
  return r;
}

int EpdFontFamilyBlitter::measureText(const char* text, size_t len, eenk::TextStyle style) const {
  if (!isLoaded() || !text || len == 0) return 0;
  const ResolvedFace rf = resolveStyle(style);
  const EpdFontFace* face = rf.face;
  if (!face || !face->isLoaded()) return 0;

  const auto* ptr = reinterpret_cast<const unsigned char*>(text);
  const auto* end = ptr + len;
  int width = 0;

  while (ptr < end && *ptr) {
    const uint32_t cp = utf8NextCodepoint(&ptr);
    if (cp == 0) break;
    if (utf8IsCombiningMark(cp)) continue;

    const EpdFontFace::Glyph* g = face->findGlyph(cp);
    if (!g) {
      if (cp == 0x2002 || cp == 0x2003 || cp == 0x00A0) {
        const EpdFontFace::Glyph* sp = face->findGlyph(' ');
        if (sp) width += (cp == 0x2003) ? sp->advanceX * 2 : sp->advanceX;
        continue;
      }
      g = face->findGlyph('?');
    }
    if (g) {
      width += g->advanceX + (rf.synthBold ? 1 : 0);
    }
  }
  return width;
}

int EpdFontFamilyBlitter::measureRuns(const std::vector<eenk::StyledRun>& runs) const {
  int total = 0;
  for (const auto& run : runs) {
    total += measureText(run.text, run.style);
  }
  return total;
}

__attribute__((optimize("O2")))
void EpdFontFamilyBlitter::blitGlyphToCanvas(const EpdFontFace& face, const EpdFontFace::Glyph& g,
                                             int cursorX, int baselineY, bool synthBold,
                                             bool synthItalic, int canvasW, int canvasH,
                                             int canvasStride) {
  if (g.width == 0 || g.height == 0 || g.stride == 0) return;

  const int logLeft = cursorX + g.left;
  const int logTop = baselineY - g.top;
  const uint8_t* srcBase = face.glyphBitmap(g);
  if (!srcBase) return;

  const int gyStart = std::max(0, -logTop);
  const int gyEnd = std::min(static_cast<int>(g.height), canvasH - logTop);
  if (gyStart >= gyEnd) return;

  for (int gy = gyStart; gy < gyEnd; ++gy) {
    const int dstY = logTop + gy;
    const int skewX = synthItalic ? ((g.height - gy) / 4) : 0;
    const int baseDstX = logLeft + skewX;
    uint8_t* dstRow = _lineCanvas.data() + dstY * canvasStride;
    const uint8_t* srcRow = srcBase + gy * g.stride;

    auto orRowAt = [&](int dstX) __attribute__((always_inline)) {
      if (dstX >= 0 && dstX + (g.stride << 3) <= canvasW) {
        const int db0 = dstX >> 3;
        const int bit = dstX & 7;
        if (bit == 0) {
          for (int sb = 0; sb < g.stride; ++sb) {
            dstRow[db0 + sb] |= srcRow[sb];
          }
        } else {
          const int rshift = bit;
          const int lshift = 8 - bit;
          for (int sb = 0; sb < g.stride; ++sb) {
            const uint8_t b = srcRow[sb];
            if (!b) continue;
            dstRow[db0 + sb] |= static_cast<uint8_t>(b >> rshift);
            if (db0 + sb + 1 < canvasStride) {
              dstRow[db0 + sb + 1] |= static_cast<uint8_t>(b << lshift);
            }
          }
        }
        return;
      }
      for (int sb = 0; sb < g.stride; ++sb) {
        const uint8_t b = srcRow[sb];
        if (!b) continue;
        const int px = dstX + (sb << 3);
        if (px >= canvasW || px + 8 <= 0) continue;
        if (px >= 0) {
          const int db = px >> 3;
          const int bit = px & 7;
          if (db < canvasStride) {
            dstRow[db] |= static_cast<uint8_t>(b >> bit);
          }
          if (bit && db + 1 < canvasStride) {
            dstRow[db + 1] |= static_cast<uint8_t>(b << (8 - bit));
          }
        } else {
          // Partially clipped at left edge (rare: negative left bearing at x=0)
          const int shift = -px;
          if (shift < 8) {
            dstRow[0] |= static_cast<uint8_t>(b << shift);
          }
        }
      }
    };

    orRowAt(baseDstX);
    if (synthBold) orRowAt(baseDstX + 1);
  }
}

void EpdFontFamilyBlitter::drawRuns(int x, int y, int maxWidth,
                                    const std::vector<eenk::StyledRun>& runs,
                                    int color, bool halftone) {
  if (!isLoaded() || runs.empty() || maxWidth <= 0) return;

  // Height covers ascender + descender (plus a little headroom for overhangs).
  const int desc = std::max(4, -_faces[0].descender());
  const int canvasH = std::max(_lineHeight, _ascender + desc + 2);
  const int canvasW = maxWidth;
  const int canvasStride = (canvasW + 7) / 8;
  const size_t needed = static_cast<size_t>(canvasStride) * static_cast<size_t>(canvasH);

  if (_lineCanvas.size() < needed) {
    _lineCanvas.resize(needed);
  }
  std::memset(_lineCanvas.data(), 0, needed);

  int cursorX = 0;
  const int baselineY = _ascender + 1;
  bool anyInk = false;

  for (const auto& run : runs) {
    const ResolvedFace rf = resolveStyle(run.style);
    const EpdFontFace* face = rf.face;
    if (!face || !face->isLoaded()) continue;

    const auto* ptr = reinterpret_cast<const unsigned char*>(run.text.c_str());
    const auto* end = ptr + run.text.size();

    while (ptr < end && *ptr && cursorX < canvasW) {
      const uint32_t cp = utf8NextCodepoint(&ptr);
      if (cp == 0) break;
      if (utf8IsCombiningMark(cp)) continue;

      const EpdFontFace::Glyph* g = face->findGlyph(cp);
      if (!g) {
        if (cp == 0x2002 || cp == 0x2003 || cp == 0x00A0) {
          const EpdFontFace::Glyph* sp = face->findGlyph(' ');
          if (sp) cursorX += (cp == 0x2003) ? sp->advanceX * 2 : sp->advanceX;
          continue;
        }
        g = face->findGlyph('?');
      }
      if (!g) continue;

      if (g->width > 0 && g->height > 0) {
        blitGlyphToCanvas(*face, *g, cursorX, baselineY, rf.synthBold, rf.synthItalic,
                          canvasW, canvasH, canvasStride);
        anyInk = true;
      }
      cursorX += g->advanceX + (rf.synthBold ? 1 : 0);
    }
  }

  if (!anyInk) return;

  // Blit only up to the actual rendered width (+ italic slant margin) so the
  // host skips scanning empty right-hand whitespace.
  const int blitW = std::min(canvasW, cursorX + 8);
  if (blitW <= 0) return;

  // When blitW < canvasW, pack rows tightly to blitStride so dsn_bitmap reads
  // the exact stride it expects ((blitW + 7) / 8).
  const int blitStride = (blitW + 7) / 8;
  if (blitStride < canvasStride) {
    for (int row = 1; row < canvasH; ++row) {
      std::memmove(_lineCanvas.data() + row * blitStride,
                   _lineCanvas.data() + row * canvasStride,
                   static_cast<size_t>(blitStride));
    }
  }

  if (halftone) {
    for (int row = 0; row < canvasH; ++row) {
      const uint8_t mask = (((y + row) ^ x) & 1) ? 0x55u : 0xAAu;
      uint8_t* rowPtr = _lineCanvas.data() + row * blitStride;
      for (int b = 0; b < blitStride; ++b) {
        rowPtr[b] &= mask;
      }
    }
  }

  const int bmpBytes = blitStride * canvasH;
  dsn_bitmap(x, y, blitW, canvasH, _lineCanvas.data(), bmpBytes,
             blitW, canvasH, DSN_BITMAP_BW, DSN_BITMAP_CENTER, color, 0);
  PerfLog::counters().bitmapCalls++;
  PerfLog::counters().bitmapBytes += static_cast<uint32_t>(bmpBytes);
}

void EpdFontFamilyBlitter::drawText(int x, int y, int maxWidth, const char* text, size_t len,
                                    eenk::TextStyle style, int color) {
  if (!text || len == 0) return;
  std::vector<eenk::StyledRun> one;
  one.emplace_back(std::string(text, len), style);
  drawRuns(x, y, maxWidth, one, color);
}

void EpdFontFamilyBlitter::wrapRuns(const std::vector<eenk::StyledRun>& runs, int maxWidth,
                                    std::vector<std::vector<eenk::StyledRun>>& outLines) const {
  outLines.clear();
  if (!isLoaded() || runs.empty() || maxWidth <= 0) return;

  // Split runs into word and space tokens, preserving styling and inline linkId across word boundaries.
  struct Token {
    std::string text;
    eenk::TextStyle style;
    uint16_t linkId = 0;
    int width = 0;
    bool isSpace = false;
    bool isNewline = false;
  };

  std::vector<Token> tokens;
  for (const auto& run : runs) {
    const std::string& s = run.text;
    size_t i = 0;
    while (i < s.size()) {
      if (s[i] == '\n') {
        tokens.push_back({"\n", run.style, run.linkId, 0, false, true});
        ++i;
      } else if (s[i] == ' ' || s[i] == '\t') {
        size_t j = i;
        while (j < s.size() && (s[j] == ' ' || s[j] == '\t')) ++j;
        Token t{" ", run.style, run.linkId, measureText(" ", 1, run.style), true, false};
        tokens.push_back(std::move(t));
        i = j;
      } else {
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t' && s[j] != '\n') ++j;
        std::string word = s.substr(i, j - i);
        int w = measureText(word, run.style);
        tokens.push_back({std::move(word), run.style, run.linkId, w, false, false});
        i = j;
      }
    }
  }

  std::vector<eenk::StyledRun> curLine;
  int curW = 0;

  auto flushLine = [&]() {
    // Strip trailing spaces on line (even if merged into the end of a styled/link run).
    while (!curLine.empty()) {
      auto& backText = curLine.back().text;
      while (!backText.empty() && backText.back() == ' ') {
        backText.pop_back();
      }
      if (backText.empty()) {
        curLine.pop_back();
      } else {
        break;
      }
    }
    if (!curLine.empty()) {
      outLines.push_back(std::move(curLine));
      curLine.clear();
    }
    curW = 0;
  };

  auto appendRun = [&](const std::string& text, eenk::TextStyle style, uint16_t linkId) {
    if (!curLine.empty() && curLine.back().style == style && curLine.back().linkId == linkId) {
      curLine.back().text += text;
    } else {
      curLine.emplace_back(text, style, linkId);
    }
  };

  for (const auto& tok : tokens) {
    if (tok.isNewline) {
      flushLine();
      continue;
    }
    if (tok.isSpace) {
      if (!curLine.empty()) {
        appendRun(tok.text, tok.style, tok.linkId);
        curW += tok.width;
      }
      continue;
    }
    if (curW > 0 && curW + tok.width > maxWidth) {
      flushLine();
    }
    appendRun(tok.text, tok.style, tok.linkId);
    curW += tok.width;
  }
  flushLine();
}

}  // namespace eenk_dsn
