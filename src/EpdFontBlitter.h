#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <eenk/EenkMarkup.h>

#include "AppSettings.h"

namespace eenk_dsn {

// A single loaded .epdfont face whose glyph bitmaps have been pre-unpacked
// at load time into row-aligned 1-bit MSB-first bitmaps for fast blitting.
class EpdFontFace {
 public:
  static constexpr uint32_t kNotUnpacked = 0xFFFFFFFFu;

  struct Glyph {
    uint8_t width = 0;
    uint8_t height = 0;
    uint8_t advanceX = 0;
    uint8_t stride = 0;         // bytes per unpacked 1-bit row: (width + 7) / 8
    int16_t left = 0;
    int16_t top = 0;
    uint16_t srcLength = 0;     // byte length in _rawBitmap
    uint32_t srcOffset = 0;     // byte offset into _rawBitmap
    mutable uint32_t offset = kNotUnpacked;  // byte offset into _bitmap1b once unpacked
  };

  struct Interval {
    uint32_t first = 0;
    uint32_t last = 0;
    uint32_t offset = 0;
  };

  // Load an .epdfont file from SD via dsn_fs_read_at().
  // Glyphs are unpacked lazily into 1-bit row-aligned bitmaps on first draw so
  // multi-face Unicode fonts (e.g. Literata, 897 glyphs/face) load in ~0.2s.
  // `twoBitThreshold`: minimum raw 2-bit ink level (1..3) treated as black.
  bool load(const char* path, uint8_t twoBitThreshold = 2);

  // Load a single style section from a CrossPoint .cpfont v4 file in streaming
  // mode: preloads intervals + printable ASCII (0x20..0x7E) in 2-3 batched SD
  // reads and faults non-ASCII glyphs on demand via dsn_fs_read_at().
  bool loadCpfontStyle(const char* path, bool is2Bit, uint8_t twoBitThreshold,
                       uint8_t advanceY, int16_t ascender, int16_t descender,
                       uint32_t intervalCount, uint32_t glyphCount,
                       uint32_t intervalsFileOff, uint32_t glyphsFileOff,
                       uint32_t bitmapFileOff);
  void unload();

  bool isLoaded() const { return !_glyphs.empty() || (_streaming && !_intervals.empty()); }
  int advanceY() const { return _advanceY; }
  int ascender() const { return _ascender; }
  int descender() const { return _descender; }
  int asciiMaxTop() const { return _asciiMaxTop; }
  int asciiMinBot() const { return _asciiMinBot; }
  int allMaxTop() const { return _allMaxTop; }
  int allMinBot() const { return _allMinBot; }

  const Glyph* findGlyph(uint32_t cp) const;
  const uint8_t* glyphBitmap(const Glyph& g) const;
  size_t memoryBytes() const {
    return _intervals.size() * sizeof(Interval) + _glyphs.size() * sizeof(Glyph) +
           _rawBitmap.size() + _bitmap1b.size() + _streamCache.size() * sizeof(StreamEntry);
  }

 private:
  struct StreamEntry {
    uint32_t globalIdx = 0;
    int32_t localIdx = -1;
  };

  const uint8_t* unpackGlyphBitmap(const uint8_t* src, uint32_t maxSrcBytes,
                                   const Glyph& g) const;

  static constexpr int kAsciiMin = 0x20;
  static constexpr int kAsciiMax = 0x7E;
  static constexpr int kAsciiCount = kAsciiMax - kAsciiMin + 1;

  std::vector<Interval> _intervals;
  mutable std::vector<Glyph> _glyphs;
  std::vector<uint8_t> _rawBitmap;
  mutable std::vector<uint8_t> _bitmap1b;
  bool _is2Bit = false;
  uint8_t _threshold = 2;
  bool _streaming = false;
  std::string _streamPath;
  uint32_t _streamGlyphsOff = 0;
  uint32_t _streamGlyphCount = 0;
  uint32_t _streamBitmapOff = 0;
  mutable std::vector<StreamEntry> _streamCache;
  int32_t _asciiLut[kAsciiCount] = {};  // glyph index or -1
  int _advanceY = 24;
  int _ascender = 18;
  int _descender = -6;
  int _asciiMaxTop = 0;
  int _asciiMinBot = 0;
  int _allMaxTop = 0;
  int _allMinBot = 0;
};

// A 4-variant .epdfont family (Regular, Bold, Italic, BoldItalic) with
// automatic synthetic bold / synthetic italic fallback and a reusable 1-bit
// line-strip compositor that blits rich-text lines via a single dsn_bitmap().
class EpdFontFamilyBlitter {
 public:
  // Resolve and load a font family following eenk's priority chain:
  //   - When `customFonts` is true:
  //       * built-in "sans" / "sans-medium" / "sans-small" -> native system font (returns false)
  //       * built-in "serif" / "serif-medium" / "serif-small" -> <storyDir> -> /fonts/ -> <appDir>/fonts/
  //       * custom stem -> <storyDir>/<stem> -> /fonts/<stem> -> <appDir>/fonts/<stem>
  //   - Fallback (no story font, or `customFonts` is false):
  //       * DefaultFont::Serif  -> serif-small / serif / serif-large per `fontSize`
  //       * DefaultFont::Reader -> CrossPoint SD .cpfont v4 (from /.crosspoint/settings.json)
  //                                or native DSN_FONT_READER (returns false if no .cpfont)
  //       * DefaultFont::Sans   -> <appDir>/default.epdfont (medium only, if present) else native
  // Returns true if at least a Regular face was loaded.
  bool loadFamily(const char* storyDir, const char* fontStem,
                  bool customFonts = true, DefaultFont defaultFont = DefaultFont::Reader,
                  FontSize fontSize = FontSize::Medium, uint8_t twoBitThreshold = 2);

  // Load a multi-style CrossPoint .cpfont v4 file directly into _faces[0..3].
  bool loadCpfont(const char* path, uint8_t twoBitThreshold = 2);
  void unload();

  bool isLoaded() const { return _faces[0].isLoaded(); }
  const std::string& loadedName() const { return _loadedName; }
  int lineHeight() const { return _lineHeight; }
  int ascender() const { return _ascender; }
  // Vertical offsets within a rendered line strip (matching drawRuns' baselineY = _ascender + 1):
  int baselineOffset() const { return _ascender + 1; }
  int capTopOffset() const { return std::max(0, (_ascender + 1) - _capHeight); }
  int capCenterOffset() const { return (_ascender + 1) - (_capHeight / 2); }
  size_t totalMemoryBytes() const;

  // Measure the pixel width of a single UTF-8 string in `style`.
  int measureText(const char* text, size_t len, eenk::TextStyle style) const;
  int measureText(const std::string& text, eenk::TextStyle style) const {
    return measureText(text.c_str(), text.size(), style);
  }

  // Measure the total pixel width of a sequence of styled runs.
  int measureRuns(const std::vector<eenk::StyledRun>& runs) const;

  // Composite a sequence of styled runs onto the 1-bit line buffer and blit
  // it at (x, y) in a single dsn_bitmap() call (`color` = DSN_BLACK or DSN_WHITE).
  // When `halftone` is true, applies a 50% checkerboard mask to dim older turns.
  void drawRuns(int x, int y, int maxWidth, const std::vector<eenk::StyledRun>& runs,
                int color = 1 /* DSN_BLACK */, bool halftone = false);

  // Convenience for drawing a single styled string.
  void drawText(int x, int y, int maxWidth, const char* text, size_t len,
                eenk::TextStyle style, int color = 1 /* DSN_BLACK */);

  // Word-wrap a paragraph's styled runs into visual lines fitting `maxWidth`.
  void wrapRuns(const std::vector<eenk::StyledRun>& runs, int maxWidth,
                std::vector<std::vector<eenk::StyledRun>>& outLines) const;

 private:
  struct ResolvedFace {
    const EpdFontFace* face = nullptr;
    bool synthBold = false;
    bool synthItalic = false;
  };

  ResolvedFace resolveStyle(eenk::TextStyle style) const;
  void finalizeMetrics();
  void blitGlyphToCanvas(const EpdFontFace& face, const EpdFontFace::Glyph& g,
                         int cursorX, int baselineY, bool synthBold, bool synthItalic,
                         int canvasW, int canvasH, int canvasStride);

  // 0: Regular, 1: Bold, 2: Italic, 3: BoldItalic
  EpdFontFace _faces[4];
  std::string _loadedName;
  int _lineHeight = 28;
  int _ascender = 20;
  int _capHeight = 16;
  std::vector<uint8_t> _lineCanvas;
};

}  // namespace eenk_dsn
