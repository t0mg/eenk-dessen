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

#include "AppSettings.h"
#include "EpdFontBlitter.h"
#include "MediaRenderer.h"
#include "NeuUi.h"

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
  bool run(const dsn_device_info& dev, const std::string& storyBinPath,
           AppSettings& settings, bool isResume = false);

 private:
  struct VisualLine {
    // Non-owning pointer into _wrappedHistory[pi][li] (deque elements have stable
    // addresses across push_back/pop_front), avoiding ~450 vector/string copies per turn.
    const std::vector<eenk::StyledRun>* runs = nullptr;
    // Optional linkId -> active choiceIdx table for current-turn paragraphs with <a> links.
    const std::vector<int16_t>* linkChoices = nullptr;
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

  void showLoadingScreen(const dsn_device_info& dev, const std::string& storyBinPath,
                         bool isResume);
  bool loadStory(const std::string& storyBinPath);
  void loadStoryFont();
  void startFresh();
  size_t applyTurn(bool markPreviousOld, const std::string* skipCheckpointTitle = nullptr);
  void saveProgress();
  bool recordCheckpoint(const std::string& title,
                        const std::deque<eenk::Paragraph>* historyOverride = nullptr);
  bool restoreCheckpointByIndex(const dsn_device_info& dev, size_t cpIdx);

  void rebuildLayout(const dsn_device_info& dev);
  void invalidateWrapCache();
  void draw(const dsn_device_info& dev);
  void drawTopBar(const dsn_device_info& dev, int barH) const;
  void drawChoicePill(const dsn_device_info& dev, size_t idx, int cy,
                      bool isSelected, bool isPressed);
  void flashChoiceActivation(const dsn_device_info& dev, size_t idx);
  void flashInlineLinkActivation(const dsn_device_info& dev, size_t idx);
  int findInlineLinkAt(int tx, int ty) const;
  void updateChoiceHighlight(const dsn_device_info& dev, int oldIdx, int newIdx);
  int measureNativeWord(const std::string& word) const;
  void wrapNativeText(const std::string& text, int maxWidth,
                      std::vector<std::vector<eenk::StyledRun>>& outLines,
                      eenk::TextStyle lineStyle = eenk::TextStyle::Regular) const;
  void wrapNativeRuns(const std::vector<eenk::StyledRun>& runs, int maxWidth,
                      std::vector<std::vector<eenk::StyledRun>>& outLines) const;

  bool runStoryMenu(const dsn_device_info& dev);
  bool runChapterPicker(const dsn_device_info& dev, neu::ModalBounds& bounds);

  void pageForward(const dsn_device_info& dev);
  void pageBackward(const dsn_device_info& dev);
  void scrollToLatestTurn(const dsn_device_info& dev, bool showChoices);
  void revealChoices(const dsn_device_info& dev);
  void scrollToChoices(const dsn_device_info& dev);
  void scrollToSelectedChoice(const dsn_device_info& dev);
  void selectChoice(const dsn_device_info& dev, size_t idx, bool fromInlineLink = false);

  int narrativeLineHeight() const;
  int indicatorHeight() const;
  void updateContentHeight(const dsn_device_info& dev);
  int maxScrollY(const dsn_device_info& dev) const;
  bool isNarrativeEndReached(const dsn_device_info& dev) const;
  bool isAllChoicesVisible(const dsn_device_info& dev) const;
  bool isAnyChoiceVisible(const dsn_device_info& dev) const;
  bool isSelectedChoiceVisible(const dsn_device_info& dev) const;
  int viewportTop() const;
  int viewportBottom(const dsn_device_info& dev) const;

  // Bound old scrollback by wrapped visual lines (~6-7 screens on X4 Pro)
  // while never evicting current-turn lines.
  static constexpr size_t kHistoryTargetLines = 140;
  static constexpr size_t kHistoryAbsoluteMaxParagraphs = 120;
  static constexpr int kMarginX = neu::kGutter;
  static constexpr int kChoicePadY = 10;
  static constexpr int kChoiceIndicatorW = 24;
  static constexpr int kChoiceGap = 6;

  AppSettings* _settings = nullptr;
  std::string _storyPath;
  std::string _storyDir;
  std::vector<uint8_t> _storyBytes;
  eenk::StoryMetadata _meta{};
  bool _autoCheckpoint = false;
  bool _hasChapterTags = false;
  eenk::StoryRunner _runner;
  eenk::SaveStore _saveStore;
  eenk::FileSystemOps _fsOps;
  EpdFontFamilyBlitter _font;
  MediaRenderer _media;

  std::deque<eenk::Paragraph> _history;
  // Parallel per-paragraph wrap cache (1:1 with _history) so rebuildLayout()
  // only wraps newly added paragraphs instead of re-wrapping the whole history.
  std::deque<std::vector<std::vector<eenk::StyledRun>>> _wrappedHistory;
  int _wrapCacheWidth = 0;
  // Lazy true-advanceX single-char width cache for native `_nativeStoryFont` ASCII 0x20..0x7E
  // measured via measure("|c|") - measure("||") to match EpdFont::getTextDimensions().
  int _nativeStoryFont = DSN_FONT_BODY;
  bool _nativeStoryItalic = false;
  mutable int16_t _nativeCharW[96] = {};
  mutable int16_t _nativePipePipeW = -1;
  mutable bool _nativeCharCacheInit = false;

  std::vector<eenk::ChoiceInfo> _choices;
  bool _choicesRevealed = false;
  bool _loadedFromSave = false;
  bool _storyEnded = false;
  bool _needsSave = false;
  std::string _errorMsg;

  // Laid-out visual representation for the current screen width
  std::vector<std::vector<int16_t>> _paraLinkChoices;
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

  // Hit-testing rects & unclipped Y positions from the last draw()
  struct RectHit { int x, y, w, h; };
  struct InlineLinkHit {
    int x = 0;       // padded tap rect
    int y = 0;
    int w = 0;
    int h = 0;
    int drawX = 0;   // tight visual span rect
    int drawY = 0;
    int drawW = 0;
    int drawH = 0;
    int choiceIdx = -1;
    size_t lineIndex = 0;
  };
  std::vector<InlineLinkHit> _inlineLinkHits;
  std::vector<RectHit> _choiceHitRects;
  std::vector<int> _choiceDrawY;
  RectHit _menuBtnRect{0, 0, 0, 0};
  RectHit _endMenuBtnRect{0, 0, 0, 0};
  RectHit _inlineIndicatorRect{0, 0, 0, 0};
};

}  // namespace eenk_dsn
