#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include <eenk/EenkMarkup.h>
#include <eenk/EenkMeta.h>
#include <eenk/EenkPager.h>
#include <eenk/EenkSave.h>
#include <eenk/EenkStory.h>

#include "EpdFontBlitter.h"
#include "MediaRenderer.h"

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

// Full interactive fiction player screen built over EenkCore + EpdFontFamilyBlitter
// + MediaRenderer + EenkSave.
class StoryPlayer {
 public:
  // Run the player for `storyBinPath` until the user navigates back to the
  // library (returns true) or encounters a fatal load error (returns false).
  bool run(const dsn_device_info& dev, const std::string& storyBinPath);

 private:
  struct VisualLine {
    std::vector<eenk::StyledRun> runs;
    std::string imagePath;
    bool isImage = false;
    bool isSeparator = false;
    bool isOld = false;
    int drawHeight = 0;
    int totalHeight = 0;
  };

  struct ChoiceLayout {
    std::vector<std::vector<eenk::StyledRun>> lines;
    int height = 0;
  };

  bool loadStory(const std::string& storyBinPath);
  void startFresh();
  void applyTurn(bool markPreviousOld);
  void saveProgress();
  void recordCheckpoint(const std::string& title);

  void rebuildLayout(const dsn_device_info& dev);
  void draw(const dsn_device_info& dev);
  void drawTopBar(const dsn_device_info& dev, int barH) const;
  void drawNativeWrappedText(int x, int y, int w, const std::string& text,
                             int font, int flags) const;
  void wrapNativeText(const std::string& text, int maxWidth,
                      std::vector<std::vector<eenk::StyledRun>>& outLines) const;

  bool runStoryMenu(const dsn_device_info& dev);
  bool runCheckpointPicker(const dsn_device_info& dev);

  void pageForward(const dsn_device_info& dev);
  void pageBackward(const dsn_device_info& dev);
  void scrollToLatestTurn(const dsn_device_info& dev);
  void selectChoice(const dsn_device_info& dev, size_t idx);

  int narrativeLineHeight() const;
  int viewportTop() const;
  int viewportBottom(const dsn_device_info& dev) const;

  static constexpr size_t kMaxHistoryParagraphs = 60;
  static constexpr int kMarginX = 24;
  static constexpr int kChoicePadY = 10;
  static constexpr int kChoicePadX = 14;
  static constexpr int kChoiceGap = 10;

  std::string _storyPath;
  std::string _storyDir;
  std::vector<uint8_t> _storyBytes;
  eenk::StoryMetadata _meta{};
  eenk::StoryRunner _runner;
  eenk::SaveStore _saveStore;
  eenk::FileSystemOps _fsOps;
  EpdFontFamilyBlitter _font;
  MediaRenderer _media;

  std::deque<eenk::Paragraph> _history;
  std::vector<eenk::ChoiceInfo> _choices;
  bool _storyEnded = false;
  std::string _errorMsg;

  // Laid-out visual representation for the current screen width
  std::vector<VisualLine> _lines;
  std::vector<eenk::LineMetric> _lineMetrics;
  std::vector<int> _lineOffsets;
  std::vector<ChoiceLayout> _choiceLayouts;
  eenk::ChoiceListMetrics _choiceMetrics;
  int _totalNarrativeH = 0;
  int _totalContentH = 0;

  // Paging & selection state
  int _scrollY = 0;
  int _selectedChoice = 0;
  uint32_t _turnCount = 0;
  eenk::PageHistory _pageHistory;

  // Hit-testing rects from the last draw()
  struct RectHit { int x, y, w, h; };
  std::vector<RectHit> _choiceHitRects;
  RectHit _menuBtnRect{0, 0, 0, 0};
};

}  // namespace eenk_dsn
