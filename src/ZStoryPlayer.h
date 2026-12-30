#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <eenk/EenkMarkup.h>
#include <eenk/EenkZSession.h>

#include "AppSettings.h"
#include "EpdFontBlitter.h"
#include "NeuUi.h"

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

// Interactive Fiction parser player for Z-machine (.z1-.z5, .z7-.z8, .zblorb)
// stories built over shared EenkZCore::ZSession, EpdFontFamilyBlitter, and a
// neubrutalist bottom control deck with tappable prose words, Z-dictionary
// autocomplete, and clipped partial redraws.
class ZStoryPlayer {
 public:
  // Run the Z-machine player for `storyPath` until the user returns to the
  // library (returns true) or encounters a fatal load error (returns false).
  bool run(const dsn_device_info& dev, const std::string& storyPath,
           AppSettings& settings, bool isResume = false);

 private:
  enum class SheetTab : uint8_t {
    Move = 0,
    Actions = 1,
    Words = 2,
    History = 3
  };

  struct RectHit {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    bool contains(int px, int py) const {
      return w > 0 && h > 0 && px >= x && px < x + w && py >= y && py < y + h;
    }
  };

  struct WordSpan {
    std::string text;       // exact display token
    std::string cleanWord;  // normalized parser word (lowercase, punct stripped)
    eenk::TextStyle style = eenk::TextStyle::Regular;
    int xOffset = 0;        // pixel x relative to margin left
    int width = 0;          // pixel width
    bool interactive = false;  // recognized by story's Z-dictionary (not stop-word)
  };

  struct VisualLine {
    std::vector<WordSpan> words;
    std::vector<eenk::StyledRun> runs;
    bool isCommandEcho = false;
    bool isOld = false;
    bool isBlank = false;
    int height = 0;
  };

  // Per-paragraph wrap cache keyed by ZParagraph::id so turns only wrap newly appended paragraphs.
  struct ParaWrapCache {
    uint32_t paraId = 0;
    int wrapW = 0;
    uint32_t fontGen = 0;
    std::vector<VisualLine> lines;
  };

  struct ChipHit {
    RectHit rect;
    std::string role;   // "tab", "move", "verb", "word", "auto", "hist", "prep", "key", "more_act", "more_words", "kb", "bs", "send"
    std::string label;
    std::string value;
  };

  struct ProseWordHit {
    RectHit rect;
    std::string word;
  };

  struct SheetGeometry {
    int topBarH = 44;
    int upperH = 0;
    int vpTop = 46;
    int vpBot = 468;
    int sheetY = 472;
    int cmdBarY = 478;
    int cmdBarH = 42;
    int autoStripY = 524;
    int autoStripH = 34;
    int tabBarY = 562;
    int tabBarH = 34;
    int deckX = 4;
    int deckY = 594;
    int deckW = 472;
    int deckH = 200;
    int gridX = 10;
    int gridY = 600;
    int gridW = 460;
    int gridH = 188;
  };

  // Lifecycle & persistence
  void showLoadingScreen(const dsn_device_info& dev, const std::string& storyPath,
                         bool isResume) const;
  void showTouchRequiredModal(const dsn_device_info& dev) const;
  bool loadStory(const std::string& storyPath);
  void loadStoryFont();
  bool saveProgress();
  bool loadSavedProgress();

  // VM stepping & command execution (delegated to shared eenk::ZSession)
  void advanceVM(const dsn_device_info* dotDev = nullptr);
  void showLoadingDot(const dsn_device_info& dev);
  void executeCommand(const dsn_device_info& dev, const std::string& cmd);
  void executeSingleChar(const dsn_device_info& dev, uint8_t zscii);

  // Layout & rendering (with clipped partial redraws)
  SheetGeometry computeGeometry(const dsn_device_info& dev) const;
  int narrativeLineHeight() const;
  int measureTextSpan(const std::string& text, eenk::TextStyle style) const;
  void rebuildTranscriptLayout(const dsn_device_info& dev);
  void wrapParagraph(const eenk::ZParagraph& p, int maxWidth,
                     std::vector<VisualLine>& outLines) const;
  void scrollToTurnStart(const dsn_device_info& dev, size_t firstNewLineIdx);

  void drawFull(const dsn_device_info& dev);
  void drawTopBar(const dsn_device_info& dev, const SheetGeometry& g);
  void drawUpperWindow(const dsn_device_info& dev, const SheetGeometry& g);
  void drawTranscript(const dsn_device_info& dev, const SheetGeometry& g);
  void drawSheet(const dsn_device_info& dev, const SheetGeometry& g);
  void drawCommandAndAutoStrip(const dsn_device_info& dev, const SheetGeometry& g);
  void drawTabBar(const dsn_device_info& dev, const SheetGeometry& g);
  void drawPaletteGrid(const dsn_device_info& dev, const SheetGeometry& g);

  // Clipped partial redraw entry points
  void redrawSheetPartial(const dsn_device_info& dev);
  void redrawCommandBarPartial(const dsn_device_info& dev);

  // Modals & helpers
  bool runStoryMenu(const dsn_device_info& dev);
  void emitDescribe(int x, int y, int w, int h, const std::string& report) const;

  static constexpr int kMarginX = neu::kGutter;
  static constexpr int kSheetPadX = 4;  // Full safe-area width for bottom input deck!

  AppSettings* _settings = nullptr;
  std::string _storyPath;
  std::string _storyDir;
  eenk::ZSession _session;
  EpdFontFamilyBlitter _font;
  int _nativeStoryFont = DSN_FONT_BODY;
  bool _nativeStoryItalic = false;
  uint32_t _fontGen = 1;

  std::vector<ParaWrapCache> _wrapCache;
  std::vector<VisualLine> _lines;
  std::vector<int> _lineY;
  int _totalContentH = 0;
  int _scrollY = 0;
  int _wrapWidth = 0;
  size_t _lastTurnFirstLine = 0;

  // Input sheet state
  SheetTab _activeTab = SheetTab::Move;
  int _actionsPage = 0;
  int _wordsPage = 0;
  bool _dirtySave = false;

  // Hit rects from last draw
  RectHit _menuBtnRect{};
  RectHit _scrollUpRect{};
  RectHit _scrollDownRect{};
  std::vector<ProseWordHit> _proseHits;
  std::vector<ChipHit> _cmdBarHits;
  std::vector<ChipHit> _sheetHits;
};

}  // namespace eenk_dsn
