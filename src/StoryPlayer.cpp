#include "StoryPlayer.h"
#include "DessenFs.h"
#include "PerfLog.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

extern "C" {
uint32_t eenk_heap_used(void);
uint32_t eenk_heap_capacity(void);
}

namespace eenk_dsn {

namespace {

void drawTextClamped(int x, int y, int w, int h, const std::string& s,
                     int font, int align, int flags) {
  int len = static_cast<int>(s.size());
  if (len > 199) len = 199;
  dsn_text_box(x, y, w, h, s.c_str(), len, font, align, 1, flags);
  PerfLog::counters().textCalls++;
}

int measureNativeWidth(const char* s, int len, int font, int flags) {
  if (!s || len <= 0) return 0;
  if (len > 199) len = 199;
  unsigned packed = dsn_measure_text(s, len, font, flags);
  PerfLog::counters().measureCalls++;
  PerfLog::counters().measureBytes += static_cast<uint32_t>(len);
  return static_cast<int>(packed >> 16);
}

int measureNativeWidth(const std::string& s, int font, int flags) {
  return measureNativeWidth(s.c_str(), static_cast<int>(s.size()), font, flags);
}

std::string probeStoryTitle(const std::string& binPath) {
  uint8_t hdr[eenk::StoryMetadata::SIZE];
  const int got = dsn_fs_read_at(binPath.c_str(), static_cast<int>(binPath.size()),
                                 0, hdr, static_cast<int>(sizeof(hdr)));
  eenk::StoryMetadata meta{};
  if (got >= static_cast<int>(eenk::StoryMetadata::SIZE) &&
      eenk::StoryMetadata::parse(hdr, static_cast<size_t>(got), &meta) &&
      meta.title[0]) {
    return std::string(meta.title);
  }
  size_t slash = binPath.find_last_of('/');
  std::string base = (slash == std::string::npos) ? binPath : binPath.substr(slash + 1);
  size_t dot = base.find_last_of('.');
  if (dot != std::string::npos) base.resize(dot);
  return base.empty() ? std::string("Story") : base;
}

size_t countHistoryChars(const std::deque<eenk::Paragraph>& hist) {
  size_t n = 0;
  for (const auto& p : hist) {
    for (const auto& r : p.runs) n += r.text.size();
  }
  return n;
}

bool hitContains(int x, int y, int rx, int ry, int rw, int rh) {
  return rw > 0 && rh > 0 && x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

}  // namespace

int StoryPlayer::narrativeLineHeight() const {
  if (_font.isLoaded()) {
    return _font.lineHeight() + 4;
  }
  return dsn_line_height(DSN_FONT_BODY) + 4;
}

int StoryPlayer::viewportTop() const {
  const int barH = dsn_line_height(DSN_FONT_BODY) + 16;
  return 8 + barH + 12;
}

int StoryPlayer::viewportBottom(const dsn_device_info& dev) const {
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  return static_cast<int>(dev.height) - static_cast<int>(dev.hint_height) - smallH - 18;
}

void StoryPlayer::showLoadingScreen(const dsn_device_info& dev, const std::string& storyBinPath,
                                    bool isResume) const {
  const int w = dev.width;
  const int h = dev.height;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);

  const std::string title = probeStoryTitle(storyBinPath);
  const int cardW = std::min(w - kMarginX * 2, 380);
  const int cardH = bodyH + smallH + 46;
  const int cardX = (w - cardW) / 2;
  const int cardY = (h - cardH) / 2;

  dsn_set_clip(0, 0, -1, -1);
  dsn_back_button(0, 0, 0, 0);
  dsn_clear();

  dsn_stroke(cardX, cardY, cardW, cardH, DSN_BLACK, 2, 12, DSN_CORNERS_ALL);
  drawTextClamped(cardX + 18, cardY + 14, cardW - 36, bodyH, title,
                  DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
  drawTextClamped(cardX + 18, cardY + 22 + bodyH, cardW - 36, smallH,
                  isResume ? "Resuming story..." : "Loading story...",
                  DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);
  dsn_refresh();
}

bool StoryPlayer::loadStory(const std::string& storyBinPath) {
  _storyPath = storyBinPath;
  _turnCount = 0;
  std::string baseStem;
  eenk::parseStoryPath(storyBinPath.c_str(), baseStem, _storyDir);

  PerfLog::logf("STORY_OPEN path=%s", storyBinPath.c_str());

  const uint32_t tRead0 = PerfLog::nowSec();
  const PerfCounters cRead0 = PerfLog::snapshot();
  if (!readWholeFile(storyBinPath.c_str(), _storyBytes, 3u * 1024 * 1024)) {
    _errorMsg = "Could not read story file.";
    PerfLog::logf("LOAD_READ FAIL path=%s", storyBinPath.c_str());
    PerfLog::flush();
    return false;
  }
  const uint32_t dtRead = PerfLog::nowSec() - tRead0;
  const PerfCounters dcRead = PerfLog::snapshot() - cRead0;

  const uint32_t tInk0 = PerfLog::nowSec();
  if (!_runner.loadFromBuffer(_storyBytes.data(), _storyBytes.size(), _meta, dsn_random())) {
    _errorMsg = "Invalid or incompatible Ink story.";
    PerfLog::logf("LOAD_INK FAIL bytes=%u", static_cast<unsigned>(_storyBytes.size()));
    PerfLog::flush();
    return false;
  }
  const uint32_t dtInk = PerfLog::nowSec() - tInk0;

  // Load custom .epdfont family (story folder -> /fonts/ -> <appDir>/default.epdfont).
  const uint32_t tFont0 = PerfLog::nowSec();
  char fontStem[16] = {};
  _meta.getFontStem(fontStem, sizeof(fontStem));
  _font.loadFamily(_storyDir.c_str(), fontStem, /*twoBitThreshold=*/2);
  const uint32_t dtFont = PerfLog::nowSec() - tFont0;

  // Load .media ENKM illustration sidecar if present.
  const uint32_t tMedia0 = PerfLog::nowSec();
  _media.loadForStory(storyBinPath.c_str());
  const uint32_t dtMedia = PerfLog::nowSec() - tMedia0;

  // Initialize ENK3 save store inside appDir().
  _fsOps = makeEenkFileSystemOps();
  const uint32_t tHash0 = PerfLog::nowSec();
  const uint32_t storyHash = fastHash32(_storyBytes.data(), _storyBytes.size());
  const uint32_t dtHash = PerfLog::nowSec() - tHash0;
  _saveStore.init(makeAppSavePath(storyBinPath.c_str()), storyHash);

  const uint32_t tSave0 = PerfLog::nowSec();
  const PerfCounters cSave0 = PerfLog::snapshot();
  bool restored = false;
  if (_saveStore.load(_fsOps) && _saveStore.hasMainProgress()) {
    std::vector<uint8_t> snap;
    std::vector<eenk::Paragraph> savedHistory;
    if (_saveStore.takeMainProgress(snap, savedHistory) &&
        _runner.loadSnapshot(snap.data(), snap.size())) {
      _history.clear();
      invalidateWrapCache();
      for (auto& p : savedHistory) {
        _history.push_back(std::move(p));
        _wrappedHistory.emplace_back();
      }
      _runner.collectChoices(_choices);
      _storyEnded = _choices.empty();
      restored = true;
    }
  }
  const uint32_t dtSaveLoad = PerfLog::nowSec() - tSave0;
  const PerfCounters dcSaveLoad = PerfLog::snapshot() - cSave0;

  PerfLog::logf("LOAD_DONE bytes=%u read=%us(rd=%u) ink=%us font=%us(%s,%uKB) media=%us(%d) hash=%us save_load=%us(restored=%d,rd=%u,hist=%u) heap=%u/%uKB",
                static_cast<unsigned>(_storyBytes.size()),
                static_cast<unsigned>(dtRead), static_cast<unsigned>(dcRead.fsReadCalls),
                static_cast<unsigned>(dtInk),
                static_cast<unsigned>(dtFont),
                _font.isLoaded() ? _font.loadedName().c_str() : "native",
                static_cast<unsigned>(_font.totalMemoryBytes() / 1024),
                static_cast<unsigned>(dtMedia), _media.isLoaded() ? 1 : 0,
                static_cast<unsigned>(dtHash),
                static_cast<unsigned>(dtSaveLoad), restored ? 1 : 0,
                static_cast<unsigned>(dcSaveLoad.fsReadCalls),
                static_cast<unsigned>(_history.size()),
                static_cast<unsigned>(eenk_heap_used() / 1024),
                static_cast<unsigned>(eenk_heap_capacity() / 1024));

  if (!restored) {
    startFresh();
  }
  return true;
}

void StoryPlayer::invalidateWrapCache() {
  _wrappedHistory.clear();
  _wrapCacheWidth = 0;
}

void StoryPlayer::startFresh() {
  _history.clear();
  invalidateWrapCache();
  _choices.clear();
  _storyEnded = false;
  _scrollY = 0;
  _selectedChoice = 0;
  _pageHistory.clear();

  _runner.createFreshRunner(dsn_random());
  applyTurn(/*markPreviousOld=*/false);
  _needsSave = true;
}

void StoryPlayer::recordCheckpoint(const std::string& title) {
  const size_t snapLen = _runner.computeSnapshotSize();
  if (snapLen == 0) return;
  PerfLog::logf("CHECKPOINT title='%s' snap=%uB", title.c_str(), static_cast<unsigned>(snapLen));
  _saveStore.setCheckpointBorrowed(
      title, snapLen, _history,
      [this](eenk::IWriter& w) -> size_t { return _runner.streamSnapshotTo(w); });
}

void StoryPlayer::applyTurn(bool markPreviousOld) {
  if (markPreviousOld) {
    for (auto& p : _history) p.isOld = true;
  }

  const uint32_t t0 = PerfLog::nowSec();
  eenk::TurnResult turn;
  _runner.stepTurn(turn, [this](const std::string& cpTitle) {
    recordCheckpoint(cpTitle);
  });
  const uint32_t dt = PerfLog::nowSec() - t0;

  if (turn.runtimeError) {
    _errorMsg = turn.errorMessage.empty() ? "Story runtime error" : turn.errorMessage;
  }

  size_t newChars = 0;
  size_t newImgs = 0;
  for (auto& p : turn.paragraphs) {
    if (p.isImage) ++newImgs;
    for (const auto& r : p.runs) newChars += r.text.size();
    p.isOld = false;
    _history.push_back(std::move(p));
    _wrappedHistory.emplace_back();
  }
  while (_history.size() > kMaxHistoryParagraphs) {
    _history.pop_front();
    if (!_wrappedHistory.empty()) _wrappedHistory.pop_front();
  }

  _choices = std::move(turn.choices);
  _storyEnded = turn.storyEnded || _choices.empty();
  _selectedChoice = 0;
  ++_turnCount;

  PerfLog::logf("STEP turn=%u dt=%us new_paras=%u new_chars=%u new_imgs=%u choices=%u hist_paras=%u hist_chars=%u",
                static_cast<unsigned>(_turnCount), static_cast<unsigned>(dt),
                static_cast<unsigned>(turn.paragraphs.size()), static_cast<unsigned>(newChars),
                static_cast<unsigned>(newImgs), static_cast<unsigned>(_choices.size()),
                static_cast<unsigned>(_history.size()),
                static_cast<unsigned>(countHistoryChars(_history)));
}

void StoryPlayer::saveProgress() {
  const uint32_t t0 = PerfLog::nowSec();
  const PerfCounters c0 = PerfLog::snapshot();
  const size_t snapLen = _runner.computeSnapshotSize();
  if (snapLen == 0) return;
  _saveStore.setMainProgressStreaming(
      snapLen, _history,
      [this](eenk::IWriter& w) -> size_t { return _runner.streamSnapshotTo(w); });
  bool ok = _saveStore.write(_fsOps);
  const uint32_t dt = PerfLog::nowSec() - t0;
  const PerfCounters dc = PerfLog::snapshot() - c0;
  PerfLog::logf("SAVE ok=%d dt=%us snap=%uB wr=%u(%uB) rd=%u(%uB)",
                ok ? 1 : 0, static_cast<unsigned>(dt), static_cast<unsigned>(snapLen),
                static_cast<unsigned>(dc.fsWriteCalls), static_cast<unsigned>(dc.fsWriteBytes),
                static_cast<unsigned>(dc.fsReadCalls), static_cast<unsigned>(dc.fsReadBytes));
}

int StoryPlayer::measureNativeWord(const std::string& word) const {
  if (word.empty()) return 0;
  if (!_nativeCharCacheInit) {
    for (int i = 0; i < 96; ++i) _nativeCharW[i] = -1;
    _nativePipePipeW = measureNativeWidth("||", 2, DSN_FONT_BODY, 0);
    _nativeCharCacheInit = true;
  }

  // CrossPoint's GfxRenderer::getTextWidth() uses EpdFont::getTextDimensions()
  // (tight ink bbox maxX - minX, NOT advanceX, and 0 for a bare space " ").
  // Wrapping each ASCII char inside "|c|" and subtracting "||" yields its exact
  // advanceX, including space width, with zero trailing-ink undercount.
  int total = 0;
  for (unsigned char c : word) {
    if (c < 0x20 || c >= 0x7F) {
      // Measure non-ASCII words inside sentinels if short, else directly.
      return measureNativeWidth(word, DSN_FONT_BODY, 0);
    }
    int16_t& cached = _nativeCharW[c - 0x20];
    if (cached < 0) {
      char s[4] = {'|', static_cast<char>(c), '|', '\0'};
      int adv = measureNativeWidth(s, 3, DSN_FONT_BODY, 0) - _nativePipePipeW;
      if (adv <= 0) adv = measureNativeWidth(s + 1, 1, DSN_FONT_BODY, 0);
      if (adv <= 0) adv = 6;
      cached = static_cast<int16_t>(adv);
    }
    total += cached;
  }
  return total;
}

void StoryPlayer::wrapNativeText(const std::string& text, int maxWidth,
                                 std::vector<std::vector<eenk::StyledRun>>& outLines) const {
  outLines.clear();
  if (text.empty() || maxWidth <= 0) return;

  const int spaceW = measureNativeWord(" ");
  std::vector<std::string> lineWords;
  int curW = 0;

  auto joinWords = [](const std::vector<std::string>& ws) -> std::string {
    std::string s;
    for (size_t k = 0; k < ws.size(); ++k) {
      if (k > 0) s.push_back(' ');
      s += ws[k];
    }
    return s;
  };

  // Emit `lineWords`, verifying with a single exact host measureNativeWidth()
  // so kerning or glyph overhang can NEVER cause CrossPoint to ellipsize a line.
  auto flushLine = [&](std::vector<std::string>& carry) {
    while (!lineWords.empty()) {
      std::string joined = joinWords(lineWords);
      if (lineWords.size() == 1 || measureNativeWidth(joined, DSN_FONT_BODY, 0) <= maxWidth) {
        outLines.push_back({eenk::StyledRun(std::move(joined), eenk::TextStyle::Regular)});
        lineWords.clear();
        curW = 0;
        return;
      }
      // Actual host width exceeded maxWidth: push last word onto carry for next line.
      carry.push_back(std::move(lineWords.back()));
      lineWords.pop_back();
    }
    curW = 0;
  };

  auto pushWord = [&](std::string word) {
    int wordW = measureNativeWord(word);
    if (!lineWords.empty() && curW + spaceW + wordW > maxWidth) {
      std::vector<std::string> carry;
      flushLine(carry);
      // Re-insert any carried words (in original order) followed by `word`.
      for (auto it = carry.rbegin(); it != carry.rend(); ++it) {
        int cw = measureNativeWord(*it);
        curW = lineWords.empty() ? cw : (curW + spaceW + cw);
        lineWords.push_back(std::move(*it));
      }
      // If carried words + new word still overflow, flush once more.
      if (!lineWords.empty() && curW + spaceW + wordW > maxWidth) {
        std::vector<std::string> carry2;
        flushLine(carry2);
        for (auto it = carry2.rbegin(); it != carry2.rend(); ++it) {
          int cw = measureNativeWord(*it);
          curW = lineWords.empty() ? cw : (curW + spaceW + cw);
          lineWords.push_back(std::move(*it));
        }
      }
    }
    curW = lineWords.empty() ? wordW : (curW + spaceW + wordW);
    lineWords.push_back(std::move(word));
  };

  size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '\n') {
      std::vector<std::string> carry;
      flushLine(carry);
      while (!carry.empty()) {
        for (auto it = carry.rbegin(); it != carry.rend(); ++it) {
          lineWords.push_back(std::move(*it));
        }
        carry.clear();
        flushLine(carry);
      }
      ++i;
      continue;
    }
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
    size_t j = i;
    while (j < text.size() && text[j] != ' ' && text[j] != '\t' && text[j] != '\n') ++j;
    if (j == i) continue;

    pushWord(text.substr(i, j - i));
    i = j;
  }

  std::vector<std::string> carry;
  flushLine(carry);
  while (!carry.empty()) {
    for (auto it = carry.rbegin(); it != carry.rend(); ++it) {
      lineWords.push_back(std::move(*it));
    }
    carry.clear();
    flushLine(carry);
  }
}

void StoryPlayer::rebuildLayout(const dsn_device_info& dev) {
  const uint32_t t0 = PerfLog::nowSec();
  const PerfCounters c0 = PerfLog::snapshot();

  _lines.clear();
  _lineMetrics.clear();
  _choiceLayouts.clear();
  _choiceMetrics = eenk::ChoiceListMetrics{};

  const int contentW = static_cast<int>(dev.width) - kMarginX * 2;
  const int lh = narrativeLineHeight();
  const int paraGap = lh / 2;

  if (_wrapCacheWidth != contentW || _wrappedHistory.size() != _history.size()) {
    _wrappedHistory.assign(_history.size(), {});
    _wrapCacheWidth = contentW;
  }

  bool sawOld = false;
  bool insertedSep = false;
  size_t newlyWrapped = 0;

  for (size_t pi = 0; pi < _history.size(); ++pi) {
    const auto& para = _history[pi];
    if (para.isOld) {
      sawOld = true;
    } else if (sawOld && !insertedSep) {
      VisualLine sep;
      sep.isSeparator = true;
      sep.drawHeight = 16;
      sep.totalHeight = 24;
      _lines.push_back(std::move(sep));
      insertedSep = true;
    }

    if (para.isImage) {
      int imgH = _media.isLoaded() ? _media.getImageHeight(para.imagePath.c_str()) : 0;
      if (imgH > 0) {
        VisualLine vl;
        vl.isImage = true;
        vl.imagePath = para.imagePath;
        vl.isOld = para.isOld;
        vl.drawHeight = imgH;
        vl.totalHeight = imgH + paraGap;
        _lines.push_back(std::move(vl));
      }
      continue;
    }

    auto& cachedLines = _wrappedHistory[pi];
    if (cachedLines.empty() && !para.runs.empty()) {
      if (_font.isLoaded()) {
        _font.wrapRuns(para.runs, contentW, cachedLines);
      } else {
        wrapNativeText(para.plainText(), contentW, cachedLines);
      }
      ++newlyWrapped;
    }

    for (size_t li = 0; li < cachedLines.size(); ++li) {
      VisualLine vl;
      vl.runs = &cachedLines[li];
      vl.isOld = para.isOld;
      vl.drawHeight = lh;
      vl.totalHeight = lh + (li + 1 == cachedLines.size() ? paraGap : 0);
      _lines.push_back(std::move(vl));
    }
  }

  _lineMetrics.reserve(_lines.size());
  for (const auto& vl : _lines) {
    _lineMetrics.push_back({vl.totalHeight, vl.drawHeight});
  }
  _lineOffsets = eenk::buildLineStartOffsets(_lineMetrics);
  _totalNarrativeH = _lineOffsets.empty() ? 0 : _lineOffsets.back();

  // Lay out choices below narrative
  _choiceMetrics.marginY = 12;
  _choiceMetrics.choicePadding = kChoiceGap;
  const int choiceTextW = contentW - kChoicePadX * 2;
  int choicesSum = 0;

  for (const auto& ch : _choices) {
    ChoiceLayout cl;
    if (_font.isLoaded()) {
      _font.wrapRuns(ch.runs, choiceTextW, cl.lines);
    } else {
      wrapNativeText(ch.rawText, choiceTextW, cl.lines);
    }
    if (cl.lines.empty()) {
      cl.lines.push_back({eenk::StyledRun(ch.rawText, eenk::TextStyle::Regular)});
    }
    cl.height = std::max(44, static_cast<int>(cl.lines.size()) * lh + kChoicePadY * 2);
    _choiceMetrics.blockHeights.push_back(cl.height);
    choicesSum += cl.height + kChoiceGap;
    _choiceLayouts.push_back(std::move(cl));
  }

  if (!_choiceLayouts.empty()) {
    // Drop trailing gap after the final choice so a page that fits the last
    // choice doesn't report a phantom scroll offset.
    if (choicesSum >= kChoiceGap) choicesSum -= kChoiceGap;
    _choiceMetrics.totalHeight = _choiceMetrics.marginY + choicesSum;
  }
  _totalContentH = _totalNarrativeH + _choiceMetrics.totalHeight;

  const uint32_t dt = PerfLog::nowSec() - t0;
  const PerfCounters dc = PerfLog::snapshot() - c0;
  PerfLog::logf("LAYOUT dt=%us font=%s wrapped=%u/%u hist_chars=%u lines=%u choices=%u measure=%u(%uB) totalH=%d heap=%u/%uKB",
                static_cast<unsigned>(dt),
                _font.isLoaded() ? _font.loadedName().c_str() : "native",
                static_cast<unsigned>(newlyWrapped),
                static_cast<unsigned>(_history.size()),
                static_cast<unsigned>(countHistoryChars(_history)),
                static_cast<unsigned>(_lines.size()),
                static_cast<unsigned>(_choiceLayouts.size()),
                static_cast<unsigned>(dc.measureCalls),
                static_cast<unsigned>(dc.measureBytes),
                _totalContentH,
                static_cast<unsigned>(eenk_heap_used() / 1024),
                static_cast<unsigned>(eenk_heap_capacity() / 1024));
}

void StoryPlayer::drawTopBar(const dsn_device_info& dev, int barH) const {
  const int w = dev.width;
  const int barY = 8;

  // Back arrow (top-left) — matches dessen screen standard
  const int arrowX = kMarginX;
  const int arrowMidY = barY + barH / 2;
  dsn_line(arrowX, arrowMidY, arrowX + 12, arrowMidY - 9, 3, DSN_BLACK);
  dsn_line(arrowX, arrowMidY, arrowX + 12, arrowMidY + 9, 3, DSN_BLACK);
  dsn_line(arrowX + 2, arrowMidY, arrowX + 20, arrowMidY, 3, DSN_BLACK);
  dsn_back_button(0, 0, kMarginX + 44, barY + barH);

  // Story title
  const std::string title = _meta.title[0] ? std::string(_meta.title) : std::string("eenk");
  drawTextClamped(kMarginX + 32, barY, w - kMarginX * 2 - 84, barH, title,
                  DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);

  // Menu button (top-right: three horizontal bars)
  const int menuW = 44;
  const int menuX = w - kMarginX - menuW;
  for (int i = -1; i <= 1; ++i) {
    const int ly = arrowMidY + i * 7;
    dsn_line(menuX + 12, ly, menuX + 32, ly, 2, DSN_BLACK);
  }

  // Hairline rule under bar
  dsn_line(kMarginX, barY + barH, w - kMarginX, barY + barH, 1, DSN_LIGHT_GRAY);
}

void StoryPlayer::drawChoicePill(const dsn_device_info& dev, size_t idx, int cy,
                                 bool isSelected, bool isPressed) {
  if (idx >= _choiceLayouts.size()) return;
  const int contentW = static_cast<int>(dev.width) - kMarginX * 2;
  const int lh = narrativeLineHeight();
  const ChoiceLayout& cl = _choiceLayouts[idx];

  // Clear the pill rectangle first so in-place repaints leave zero stale ink.
  dsn_fill(kMarginX, cy, contentW, cl.height, DSN_WHITE);

  // Visual states:
  //   - Activated/pressed on an unselected pill -> solid black fill (instant tap highlight)
  //   - Activated/pressed on an already-selected pill -> inverted thick-border flash
  //   - Normal selected -> solid black fill, white text
  //   - Normal unselected -> 1px black outline, black text
  const bool filledBlack = isPressed ? !isSelected : isSelected;
  if (filledBlack) {
    dsn_fill_round(kMarginX, cy, contentW, cl.height, DSN_BLACK, 8, DSN_CORNERS_ALL);
  } else {
    const int strokeW = isPressed ? 3 : 1;
    dsn_stroke(kMarginX, cy, contentW, cl.height, DSN_BLACK, strokeW, 8, DSN_CORNERS_ALL);
  }

  const int textColor = filledBlack ? DSN_WHITE : DSN_BLACK;
  const int textFlags = filledBlack ? DSN_TEXT_INVERTED : 0;
  int ly = cy + kChoicePadY;
  for (const auto& lineRuns : cl.lines) {
    if (_font.isLoaded()) {
      _font.drawRuns(kMarginX + kChoicePadX, ly, contentW - kChoicePadX * 2, lineRuns, textColor);
    } else {
      std::string plain;
      for (const auto& r : lineRuns) plain += r.text;
      drawTextClamped(kMarginX + kChoicePadX, ly, contentW - kChoicePadX * 2, lh,
                      plain, DSN_FONT_BODY, DSN_ALIGN_LEFT, textFlags);
    }
    ly += lh;
  }
}

void StoryPlayer::flashChoiceActivation(const dsn_device_info& dev, size_t idx) {
  if (idx >= _choiceLayouts.size() || idx >= _choiceDrawY.size()) return;
  const int vpTop = viewportTop();
  const int vpBot = viewportBottom(dev);
  const int vpH = std::max(1, vpBot - vpTop);
  const int w = dev.width;

  dsn_set_clip(0, vpTop, w, vpH);

  // If the user tapped a different choice than the currently highlighted one,
  // clear the old highlight first so the new choice snaps cleanly under their finger.
  const int prev = _selectedChoice;
  if (prev >= 0 && static_cast<size_t>(prev) != idx &&
      static_cast<size_t>(prev) < _choiceDrawY.size() &&
      _choiceHitRects[static_cast<size_t>(prev)].h > 0) {
    drawChoicePill(dev, static_cast<size_t>(prev), _choiceDrawY[static_cast<size_t>(prev)],
                   /*isSelected=*/false, /*isPressed=*/false);
  }

  if (_choiceHitRects[idx].h > 0) {
    const bool wasSelected = (prev >= 0 && static_cast<size_t>(prev) == idx);
    drawChoicePill(dev, idx, _choiceDrawY[idx], wasSelected, /*isPressed=*/true);
  }

  dsn_set_clip(0, 0, -1, -1);
  dsn_refresh();
}

void StoryPlayer::updateChoiceHighlight(const dsn_device_info& dev, int oldIdx, int newIdx) {
  if (oldIdx == newIdx) return;
  const int vpTop = viewportTop();
  const int vpBot = viewportBottom(dev);
  const int vpH = std::max(1, vpBot - vpTop);
  const int w = dev.width;
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int contentW = w - kMarginX * 2;

  dsn_set_clip(0, vpTop, w, vpH);
  if (oldIdx >= 0 && static_cast<size_t>(oldIdx) < _choiceDrawY.size() &&
      _choiceHitRects[static_cast<size_t>(oldIdx)].h > 0) {
    drawChoicePill(dev, static_cast<size_t>(oldIdx), _choiceDrawY[static_cast<size_t>(oldIdx)],
                   false, false);
  }
  if (newIdx >= 0 && static_cast<size_t>(newIdx) < _choiceDrawY.size() &&
      _choiceHitRects[static_cast<size_t>(newIdx)].h > 0) {
    drawChoicePill(dev, static_cast<size_t>(newIdx), _choiceDrawY[static_cast<size_t>(newIdx)],
                   true, false);
  }
  dsn_set_clip(0, 0, -1, -1);

  // Update footer counter in place as well.
  const int footerY = static_cast<int>(dev.height) - static_cast<int>(dev.hint_height) - smallH - 8;
  dsn_fill(kMarginX, footerY, contentW, smallH, DSN_WHITE);
  char foot[64];
  std::snprintf(foot, sizeof(foot), "Choice %d / %u", newIdx + 1,
                static_cast<unsigned>(_choices.size()));
  drawTextClamped(kMarginX, footerY, contentW, smallH, foot, DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);
  dsn_refresh();
}

void StoryPlayer::draw(const dsn_device_info& dev) {
  const uint32_t t0 = PerfLog::nowSec();
  const PerfCounters c0 = PerfLog::snapshot();

  const int w = dev.width;
  const int h = dev.height;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int smallH = dsn_line_height(DSN_FONT_SMALL);
  const int barH = bodyH + 16;
  const int vpTop = viewportTop();
  const int vpBot = viewportBottom(dev);
  const int vpH = std::max(1, vpBot - vpTop);
  const int contentW = w - kMarginX * 2;
  const int lh = narrativeLineHeight();

  const int maxScroll = std::max(0, _totalContentH - vpH);
  _scrollY = std::max(0, std::min(_scrollY, maxScroll));

  _menuBtnRect = {w - kMarginX - 52, 0, 52 + kMarginX, 8 + barH};
  _choiceHitRects.assign(_choiceLayouts.size(), {0, 0, 0, 0});
  _choiceDrawY.assign(_choiceLayouts.size(), 0);

  dsn_set_clip(0, 0, -1, -1);
  dsn_clear();
  drawTopBar(dev, barH);

  // Clip narrative + choices cleanly to the reading viewport
  dsn_set_clip(0, vpTop, w, vpH);

  for (size_t i = 0; i < _lines.size(); ++i) {
    const int lineY = vpTop + _lineOffsets[i] - _scrollY;
    const VisualLine& vl = _lines[i];
    if (lineY + vl.drawHeight <= vpTop) continue;
    if (lineY >= vpBot) break;

    if (vl.isImage) {
      _media.draw(vl.imagePath.c_str(), kMarginX, lineY, contentW, vpTop, vpBot);
    } else if (vl.isSeparator) {
      if (lineY >= vpTop && lineY + vl.drawHeight <= vpBot) {
        const int sy = lineY + vl.drawHeight / 2;
        dsn_line(kMarginX + 40, sy, w - kMarginX - 40, sy, 1, DSN_LIGHT_GRAY);
      }
    } else {
      // Never slice text lines horizontally across viewport edges.
      if (lineY < vpTop || lineY + vl.drawHeight > vpBot || !vl.runs) continue;
      if (_font.isLoaded()) {
        _font.drawRuns(kMarginX, lineY, contentW, *vl.runs, DSN_BLACK);
      } else {
        std::string plain;
        for (const auto& r : *vl.runs) plain += r.text;
        drawTextClamped(kMarginX, lineY, contentW, lh, plain, DSN_FONT_BODY, DSN_ALIGN_LEFT, 0);
      }
    }
  }

  // Draw choices below narrative
  int cy = vpTop + _totalNarrativeH + _choiceMetrics.marginY - _scrollY;
  for (size_t i = 0; i < _choiceLayouts.size(); ++i) {
    const ChoiceLayout& cl = _choiceLayouts[i];
    const bool isSel = (static_cast<int>(i) == _selectedChoice);
    _choiceDrawY[i] = cy;
    if (cy + cl.height > vpTop && cy < vpBot) {
      drawChoicePill(dev, i, cy, isSel, /*isPressed=*/false);

      // Record clipped hit rectangle for touch selection
      const int hitTop = std::max(vpTop, cy);
      const int hitBot = std::min(vpBot, cy + cl.height);
      if (hitBot > hitTop) {
        _choiceHitRects[i] = {kMarginX, hitTop, contentW, hitBot - hitTop};
      }
    }
    cy += cl.height + kChoiceGap;
  }

  if (_storyEnded && _choices.empty()) {
    const int endY = vpTop + _totalNarrativeH + 16 - _scrollY;
    if (endY + bodyH > vpTop && endY < vpBot) {
      drawTextClamped(kMarginX, endY, contentW, bodyH, "-- The End --",
                      DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
    }
  }

  // Lift clip and draw footer line + button hints
  dsn_set_clip(0, 0, -1, -1);
  const int footerY = h - static_cast<int>(dev.hint_height) - smallH - 8;
  char foot[96];
  const int curPage = (maxScroll == 0) ? 1 : ((_scrollY + vpH - 1) / vpH + 1);
  const int totPages = (maxScroll == 0) ? 1 : ((_totalContentH + vpH - 1) / vpH);
  if (_scrollY < maxScroll) {
    std::snprintf(foot, sizeof(foot), "Page %d / %d - More below", curPage, totPages);
  } else if (!_choices.empty()) {
    std::snprintf(foot, sizeof(foot), "Choice %d / %u", _selectedChoice + 1,
                  static_cast<unsigned>(_choices.size()));
  } else {
    std::snprintf(foot, sizeof(foot), "Story ended - Press Confirm for menu");
  }
  drawTextClamped(kMarginX, footerY, contentW, smallH, foot, DSN_FONT_SMALL, DSN_ALIGN_CENTER, 0);

  if (_scrollY < maxScroll) {
    static const char kHintsMore[] = "Back\nNext Pg\nPrev\nNext";
    dsn_button_hints(kHintsMore, static_cast<int>(sizeof(kHintsMore) - 1));
  } else {
    static const char kHintsChoose[] = "Back\nSelect\nPrev\nNext";
    dsn_button_hints(kHintsChoose, static_cast<int>(sizeof(kHintsChoose) - 1));
  }

  const uint32_t dtPreRefresh = PerfLog::nowSec() - t0;
  const PerfCounters dc = PerfLog::snapshot() - c0;
  dsn_refresh();
  const uint32_t dtTotal = PerfLog::nowSec() - t0;

  PerfLog::logf("DRAW dt=%us(build=%us) scroll=%d/%d txt=%u bmp=%u(%uB) rd=%u(%uB)",
                static_cast<unsigned>(dtTotal), static_cast<unsigned>(dtPreRefresh),
                _scrollY, maxScroll,
                static_cast<unsigned>(dc.textCalls),
                static_cast<unsigned>(dc.bitmapCalls), static_cast<unsigned>(dc.bitmapBytes),
                static_cast<unsigned>(dc.fsReadCalls), static_cast<unsigned>(dc.fsReadBytes));
  PerfLog::flush();
}

void StoryPlayer::pageForward(const dsn_device_info& dev) {
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  const int maxScroll = std::max(0, _totalContentH - vpH);
  if (_scrollY >= maxScroll) return;

  const int nextY = eenk::computeNextPageTop(
      _scrollY, maxScroll, vpH, !_choices.empty(),
      _lineMetrics, _lineOffsets, _choiceMetrics);
  if (nextY > _scrollY) {
    _pageHistory.push(_scrollY);
    _scrollY = nextY;
  }
}

void StoryPlayer::pageBackward(const dsn_device_info& dev) {
  if (_scrollY <= 0) return;
  int prevY = 0;
  if (_pageHistory.pop(prevY)) {
    _scrollY = prevY;
    return;
  }
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  _scrollY = eenk::computePrevPageTop(
      _scrollY, vpH, !_choices.empty(),
      _lineMetrics, _lineOffsets, _choiceMetrics);
}

void StoryPlayer::scrollToLatestTurn(const dsn_device_info& dev) {
  _pageHistory.clear();
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  const int maxScroll = std::max(0, _totalContentH - vpH);
  if (maxScroll <= 0) {
    _scrollY = 0;
    return;
  }

  int target = maxScroll;
  for (size_t i = 0; i < _lines.size(); ++i) {
    if (_lines[i].isSeparator) {
      target = _lineOffsets[i];
      break;
    }
  }
  if (target > maxScroll) {
    target = eenk::snapDownToLine(_lineOffsets, maxScroll);
    if (target > _totalNarrativeH) target = maxScroll;
  }
  _scrollY = std::min(target, maxScroll);
}

void StoryPlayer::selectChoice(const dsn_device_info& dev, size_t idx) {
  if (idx >= _choices.size()) return;

  const uint32_t t0 = PerfLog::nowSec();
  PerfLog::logf("CHOOSE idx=%u text='%.40s'", static_cast<unsigned>(idx),
                _choices[idx].rawText.c_str());

  // 1. Immediate visual acknowledgment before stepping Ink / laying out.
  flashChoiceActivation(dev, idx);

  eenk::ChooseResult res = _runner.choose(idx);
  if (!res.ok) return;
  if (res.hasCheckpointTag) {
    recordCheckpoint(res.checkpointTitle);
  }

  // 2. Advance story, incrementally lay out new paragraphs, and push frame to e-ink FIRST.
  applyTurn(/*markPreviousOld=*/true);
  rebuildLayout(dev);
  scrollToLatestTurn(dev);
  draw(dev);

  // 3. Persist ENK3 save silently after the new turn is already visible on screen.
  saveProgress();
  PerfLog::logf("CHOOSE_DONE dt=%us", static_cast<unsigned>(PerfLog::nowSec() - t0));
  PerfLog::flush();
}

bool StoryPlayer::runCheckpointPicker(const dsn_device_info& dev) {
  std::vector<std::pair<size_t, std::string>> items;
  if (_saveStore.hasUnnamedCheckpoint()) {
    int idx = _saveStore.unnamedCheckpointIndex();
    if (idx >= 0) items.push_back({static_cast<size_t>(idx), "Last Checkpoint"});
  }
  _saveStore.namedCheckpoints(items);
  if (items.empty()) return false;

  int sel = 0;
  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int barH = bodyH + 16;
  const int rowH = std::max(52, bodyH + 22);

  auto drawPicker = [&]() {
    dsn_set_clip(0, 0, -1, -1);
    dsn_clear();
    const int arrowMidY = 8 + barH / 2;
    dsn_line(kMarginX, arrowMidY, kMarginX + 12, arrowMidY - 9, 3, DSN_BLACK);
    dsn_line(kMarginX, arrowMidY, kMarginX + 12, arrowMidY + 9, 3, DSN_BLACK);
    dsn_line(kMarginX + 2, arrowMidY, kMarginX + 20, arrowMidY, 3, DSN_BLACK);
    dsn_back_button(0, 0, kMarginX + 44, 8 + barH);

    drawTextClamped(kMarginX + 32, 8, w - kMarginX * 2 - 32, barH, "Checkpoints",
                    DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);
    dsn_line(kMarginX, 8 + barH, w - kMarginX, 8 + barH, 1, DSN_LIGHT_GRAY);

    const int topY = 8 + barH + 16;
    for (size_t i = 0; i < items.size(); ++i) {
      const int y = topY + static_cast<int>(i) * (rowH + 10);
      const bool isSel = (static_cast<int>(i) == sel);
      if (isSel) {
        dsn_fill_round(kMarginX, y, w - kMarginX * 2, rowH, DSN_BLACK, 8, DSN_CORNERS_ALL);
      } else {
        dsn_stroke(kMarginX, y, w - kMarginX * 2, rowH, DSN_BLACK, 1, 8, DSN_CORNERS_ALL);
      }
      drawTextClamped(kMarginX + 16, y, w - kMarginX * 2 - 32, rowH, items[i].second,
                      DSN_FONT_BODY, DSN_ALIGN_LEFT, isSel ? DSN_TEXT_INVERTED : 0);
    }

    static const char kHints[] = "Back\nLoad\nUp\nDown";
    dsn_button_hints(kHints, static_cast<int>(sizeof(kHints) - 1));
    dsn_refresh();
  };

  drawPicker();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) return false;
    if (type == DSN_EV_PREV && sel > 0) {
      --sel;
      drawPicker();
    } else if (type == DSN_EV_NEXT && sel + 1 < static_cast<int>(items.size())) {
      ++sel;
      drawPicker();
    } else if (type == DSN_EV_CONFIRM || type == DSN_EV_TAP) {
      int pick = sel;
      if (type == DSN_EV_TAP) {
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        const int topY = 8 + barH + 16;
        pick = -1;
        for (size_t i = 0; i < items.size(); ++i) {
          const int y = topY + static_cast<int>(i) * (rowH + 10);
          if (ty >= y && ty < y + rowH) {
            pick = static_cast<int>(i);
            break;
          }
        }
        if (pick < 0) continue;
      }
      std::vector<uint8_t> snap;
      std::vector<eenk::Paragraph> hist;
      if (_saveStore.loadCheckpointAndPrune(items[static_cast<size_t>(pick)].first, _fsOps, snap, hist) &&
          _runner.loadSnapshot(snap.data(), snap.size())) {
        _history.clear();
        invalidateWrapCache();
        for (auto& p : hist) {
          _history.push_back(std::move(p));
          _wrappedHistory.emplace_back();
        }
        _runner.collectChoices(_choices);
        _storyEnded = _choices.empty();
        _selectedChoice = 0;
        _scrollY = 0;
        _pageHistory.clear();
        saveProgress();
        rebuildLayout(dev);
        return true;
      }
      return false;
    }
  }
}

// Returns true if the player should exit back to the Library.
bool StoryPlayer::runStoryMenu(const dsn_device_info& dev) {
  std::vector<std::string> options;
  options.push_back("Resume Story");
  const bool hasCps = _saveStore.hasUnnamedCheckpoint() || _saveStore.hasNamedCheckpoints();
  if (hasCps) options.push_back("Load Checkpoint");
  options.push_back("Restart Story");
  options.push_back("Back to Library");

  int sel = 0;
  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int barH = bodyH + 16;
  const int rowH = std::max(52, bodyH + 22);

  auto drawMenu = [&]() {
    dsn_set_clip(0, 0, -1, -1);
    dsn_clear();
    const int arrowMidY = 8 + barH / 2;
    dsn_line(kMarginX, arrowMidY, kMarginX + 12, arrowMidY - 9, 3, DSN_BLACK);
    dsn_line(kMarginX, arrowMidY, kMarginX + 12, arrowMidY + 9, 3, DSN_BLACK);
    dsn_line(kMarginX + 2, arrowMidY, kMarginX + 20, arrowMidY, 3, DSN_BLACK);
    dsn_back_button(0, 0, kMarginX + 44, 8 + barH);

    drawTextClamped(kMarginX + 32, 8, w - kMarginX * 2 - 32, barH, "Story Menu",
                    DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD);
    dsn_line(kMarginX, 8 + barH, w - kMarginX, 8 + barH, 1, DSN_LIGHT_GRAY);

    const int topY = 8 + barH + 16;
    for (size_t i = 0; i < options.size(); ++i) {
      const int y = topY + static_cast<int>(i) * (rowH + 10);
      const bool isSel = (static_cast<int>(i) == sel);
      if (isSel) {
        dsn_fill_round(kMarginX, y, w - kMarginX * 2, rowH, DSN_BLACK, 8, DSN_CORNERS_ALL);
      } else {
        dsn_stroke(kMarginX, y, w - kMarginX * 2, rowH, DSN_BLACK, 1, 8, DSN_CORNERS_ALL);
      }
      drawTextClamped(kMarginX + 16, y, w - kMarginX * 2 - 32, rowH, options[i],
                      DSN_FONT_BODY, DSN_ALIGN_LEFT, isSel ? DSN_TEXT_INVERTED : 0);
    }

    static const char kHints[] = "Resume\nSelect\nUp\nDown";
    dsn_button_hints(kHints, static_cast<int>(sizeof(kHints) - 1));
    dsn_refresh();
  };

  drawMenu();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) return false;
    if (type == DSN_EV_PREV && sel > 0) {
      --sel;
      drawMenu();
    } else if (type == DSN_EV_NEXT && sel + 1 < static_cast<int>(options.size())) {
      ++sel;
      drawMenu();
    } else if (type == DSN_EV_CONFIRM || type == DSN_EV_TAP) {
      int pick = sel;
      if (type == DSN_EV_TAP) {
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        const int topY = 8 + barH + 16;
        pick = -1;
        for (size_t i = 0; i < options.size(); ++i) {
          const int y = topY + static_cast<int>(i) * (rowH + 10);
          if (ty >= y && ty < y + rowH) {
            pick = static_cast<int>(i);
            break;
          }
        }
        if (pick < 0) continue;
      }

      const std::string& chosen = options[static_cast<size_t>(pick)];
      if (chosen == "Resume Story") return false;
      if (chosen == "Load Checkpoint") {
        if (runCheckpointPicker(dev)) return false;
        drawMenu();
      } else if (chosen == "Restart Story") {
        _saveStore.clearAll(_fsOps);
        startFresh();
        rebuildLayout(dev);
        return false;
      } else if (chosen == "Back to Library") {
        saveProgress();
        return true;
      }
    }
  }
}

bool StoryPlayer::run(const dsn_device_info& dev, const std::string& storyBinPath, bool isResume) {
  showLoadingScreen(dev, storyBinPath, isResume);

  if (!loadStory(storyBinPath)) {
    dsn_set_clip(0, 0, -1, -1);
    dsn_clear();
    const int bodyH = dsn_line_height(DSN_FONT_BODY);
    drawTextClamped(kMarginX, dev.height / 2 - bodyH, dev.width - kMarginX * 2, bodyH,
                    _errorMsg.empty() ? "Failed to open story" : _errorMsg,
                    DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
    dsn_refresh();
    dsn_wait_event();
    return false;
  }

  rebuildLayout(dev);
  scrollToLatestTurn(dev);
  draw(dev);
  if (_needsSave) {
    saveProgress();
    PerfLog::flush();
    _needsSave = false;
  }

  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    const bool sideways = (ev & DSN_EV_SIDEWAYS) != 0;
    const bool held = (ev & DSN_EV_HELD) != 0;

    if (type == DSN_EV_BACK) {
      saveProgress();
      PerfLog::flush();
      return true;
    }

    const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
    const int maxScroll = std::max(0, _totalContentH - vpH);
    const bool atBottom = (_scrollY >= maxScroll);

    if (type == DSN_EV_CONFIRM && held) {
      if (runStoryMenu(dev)) return true;
      draw(dev);
      if (_needsSave) {
        saveProgress();
        PerfLog::flush();
        _needsSave = false;
      }
      continue;
    }

    switch (type) {
      case DSN_EV_SWIPE_UP:
      case DSN_EV_SWIPE_LEFT:
        pageForward(dev);
        draw(dev);
        break;

      case DSN_EV_SWIPE_DOWN:
      case DSN_EV_SWIPE_RIGHT:
        pageBackward(dev);
        draw(dev);
        break;

      case DSN_EV_PREV:
        if (sideways || !atBottom || _choices.empty()) {
          pageBackward(dev);
          draw(dev);
        } else if (_selectedChoice > 0) {
          const int prevSel = _selectedChoice;
          --_selectedChoice;
          updateChoiceHighlight(dev, prevSel, _selectedChoice);
        } else {
          pageBackward(dev);
          draw(dev);
        }
        break;

      case DSN_EV_NEXT:
        if (sideways || !atBottom || _choices.empty()) {
          pageForward(dev);
          draw(dev);
        } else if (_selectedChoice + 1 < static_cast<int>(_choices.size())) {
          const int prevSel = _selectedChoice;
          ++_selectedChoice;
          updateChoiceHighlight(dev, prevSel, _selectedChoice);
        }
        break;

      case DSN_EV_CONFIRM:
        if (!atBottom) {
          pageForward(dev);
          draw(dev);
        } else if (!_choices.empty()) {
          selectChoice(dev, static_cast<size_t>(_selectedChoice));
        } else {
          if (runStoryMenu(dev)) return true;
          draw(dev);
          if (_needsSave) {
            saveProgress();
            PerfLog::flush();
            _needsSave = false;
          }
        }
        break;

      case DSN_EV_TAP: {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));

        if (hitContains(tx, ty, _menuBtnRect.x, _menuBtnRect.y, _menuBtnRect.w, _menuBtnRect.h)) {
          if (runStoryMenu(dev)) return true;
          draw(dev);
          if (_needsSave) {
            saveProgress();
            PerfLog::flush();
            _needsSave = false;
          }
          break;
        }

        // Check visible choices first
        bool picked = false;
        for (size_t i = 0; i < _choiceHitRects.size(); ++i) {
          const RectHit& r = _choiceHitRects[i];
          if (hitContains(tx, ty, r.x, r.y, r.w, r.h)) {
            selectChoice(dev, i);
            picked = true;
            break;
          }
        }
        if (picked) break;

        // Tap left third = previous page; tap right two-thirds = next page
        if (ty >= viewportTop() && ty < viewportBottom(dev)) {
          if (tx < static_cast<int>(dev.width) / 3) {
            pageBackward(dev);
          } else {
            pageForward(dev);
          }
          draw(dev);
        }
        break;
      }

      case DSN_EV_LONG_PRESS:
        if (runStoryMenu(dev)) return true;
        draw(dev);
        if (_needsSave) {
          saveProgress();
          PerfLog::flush();
          _needsSave = false;
        }
        break;

      default:
        break;
    }
  }
}

}  // namespace eenk_dsn
