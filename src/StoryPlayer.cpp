#include "StoryPlayer.h"
#include "DessenFs.h"
#include "PerfLog.h"
#include "SettingsModal.h"
#include "i18n/I18n.h"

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
  return base.empty() ? std::string(i18n::tr(StrId::STORY_FALLBACK_NAME)) : base;
}

size_t countHistoryChars(const std::deque<eenk::Paragraph>& hist) {
  size_t n = 0;
  for (const auto& p : hist) {
    for (const auto& r : p.runs) n += r.text.size();
  }
  return n;
}

bool storyMayHaveChapterTags(const std::vector<uint8_t>& buf) {
  if (buf.size() < 7) return false;
  const uint8_t* p = buf.data();
  const size_t limit = buf.size() - 7;
  for (size_t i = 0; i <= limit; ++i) {
    if ((p[i] | 0x20u) != 'c') continue;
    if ((p[i + 1] | 0x20u) != 'h') continue;
    if ((p[i + 2] | 0x20u) == 'a' && (p[i + 3] | 0x20u) == 'p' &&
        (p[i + 4] | 0x20u) == 't' && (p[i + 5] | 0x20u) == 'e' &&
        (p[i + 6] | 0x20u) == 'r') {
      return true;
    }
    if (i + 10 <= buf.size() && (p[i + 2] | 0x20u) == 'e' &&
        (p[i + 3] | 0x20u) == 'c' && (p[i + 4] | 0x20u) == 'k' &&
        (p[i + 5] | 0x20u) == 'p' && (p[i + 6] | 0x20u) == 'o' &&
        (p[i + 7] | 0x20u) == 'i' && (p[i + 8] | 0x20u) == 'n' &&
        (p[i + 9] | 0x20u) == 't') {
      return true;
    }
  }
  return false;
}

int nativeStyleFlags(eenk::TextStyle st, bool allowItalic) {
  int f = 0;
  if (st == eenk::TextStyle::Bold || st == eenk::TextStyle::BoldItalic) {
    f |= DSN_TEXT_BOLD;
  }
  if (allowItalic && (st == eenk::TextStyle::Italic || st == eenk::TextStyle::BoldItalic)) {
    f |= DSN_TEXT_ITALIC;
  }
  return f;
}

std::string asciiLowerStr(const char* s) {
  std::string out;
  if (!s) return out;
  for (; *s; ++s) {
    char c = *s;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    out.push_back(c);
  }
  return out;
}

// Format parsed StyledRuns for CrossPoint's native font rendering.
//   - Strips all markdown/HTML tags via `runs` so raw `_` / `*` / `<i>` never leak.
//   - Uniformly Bold / Italic / BoldItalic lines set `outLineStyle` directly (when
//     the host supports `DSN_TEXT_ITALIC`, pure italic choices/lines render natively
//     without synthetic quotes).
//   - Mixed inline italic spans are wrapped in double quotes `"..."` (or single
//     quotes `'...'` inside dialogue) since `dsn_text_box` carries one style per call.
std::string formatRunsForNative(const std::vector<eenk::StyledRun>& runs, bool allowItalic,
                                eenk::TextStyle& outLineStyle) {
  outLineStyle = eenk::TextStyle::Regular;
  if (runs.empty()) return {};

  bool anyNonWs = false;
  bool allBold = true;
  bool allItalic = true;
  bool anyRegular = false;
  for (const auto& r : runs) {
    bool hasNonWs = false;
    for (char c : r.text) {
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        hasNonWs = true;
        break;
      }
    }
    if (!hasNonWs) continue;
    anyNonWs = true;
    if (r.style != eenk::TextStyle::Bold && r.style != eenk::TextStyle::BoldItalic) {
      allBold = false;
    }
    if (r.style != eenk::TextStyle::Italic && r.style != eenk::TextStyle::BoldItalic) {
      allItalic = false;
    }
    if (r.style == eenk::TextStyle::Regular || r.style == eenk::TextStyle::Bold) {
      anyRegular = true;
    }
  }

  auto trimPlain = [&]() {
    std::string out;
    for (const auto& r : runs) out += r.text;
    size_t s = 0;
    while (s < out.size() && (out[s] == ' ' || out[s] == '\t')) ++s;
    size_t e = out.size();
    while (e > s && (out[e - 1] == ' ' || out[e - 1] == '\t')) --e;
    return out.substr(s, e - s);
  };

  if (anyNonWs && allBold) {
    outLineStyle = (allItalic && allowItalic) ? eenk::TextStyle::BoldItalic
                                              : eenk::TextStyle::Bold;
    return trimPlain();
  }
  if (anyNonWs && allItalic && allowItalic) {
    outLineStyle = eenk::TextStyle::Italic;
    return trimPlain();
  }

  auto isItalicStyle = [](eenk::TextStyle st) {
    return st == eenk::TextStyle::Italic || st == eenk::TextStyle::BoldItalic;
  };
  auto isQuoteChar = [](char c) {
    return c == '"' || c == '\'';
  };

  std::string out;
  bool inDoubleQuotes = false;
  size_t i = 0;
  while (i < runs.size()) {
    if (!isItalicStyle(runs[i].style)) {
      for (char c : runs[i].text) {
        if (c == '"') inDoubleQuotes = !inDoubleQuotes;
        out.push_back(c);
      }
      ++i;
      continue;
    }

    std::string span;
    while (i < runs.size() && isItalicStyle(runs[i].style)) {
      span += runs[i].text;
      ++i;
    }

    size_t lead = 0;
    while (lead < span.size() && (span[lead] == ' ' || span[lead] == '\t' || span[lead] == '\n')) {
      ++lead;
    }
    size_t trail = span.size();
    while (trail > lead &&
           (span[trail - 1] == ' ' || span[trail - 1] == '\t' || span[trail - 1] == '\n')) {
      --trail;
    }

    if (lead >= trail) {
      out += span;
      continue;
    }

    out.append(span, 0, lead);
    const std::string core = span.substr(lead, trail - lead);
    const bool alreadyQuoted =
        core.size() >= 2 && isQuoteChar(core.front()) && isQuoteChar(core.back());
    if (alreadyQuoted) {
      out += core;
    } else {
      const char q = (anyRegular && inDoubleQuotes) ? '\'' : '"';
      out.push_back(q);
      out += core;
      out.push_back(q);
    }
    out.append(span, trail, span.size() - trail);
  }

  return out;
}

bool hitContains(int x, int y, int rx, int ry, int rw, int rh) {
  return rw > 0 && rh > 0 && x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

}  // namespace

int StoryPlayer::narrativeLineHeight() const {
  if (_font.isLoaded()) {
    return _font.lineHeight() + 4;
  }
  return dsn_line_height(_nativeStoryFont) + 4;
}

int StoryPlayer::viewportTop() const {
  const int barH = dsn_line_height(DSN_FONT_BODY) + 16;
  return 8 + barH + 12;
}

int StoryPlayer::viewportBottom(const dsn_device_info& dev) const {
  // Compact 24px bottom strip for the centered down-chevron when more text is below.
  return static_cast<int>(dev.height) - static_cast<int>(dev.hint_height) - 24;
}

int StoryPlayer::indicatorHeight() const {
  if (_choices.empty() && !_storyEnded) return 0;
  // Matches native eenk InkDisplayManager::getIndicatorHeight():
  // 12px top margin + 2px rule + 8px gap + 7px down triangle + 12px bottom margin.
  return 41;
}

void StoryPlayer::updateContentHeight(const dsn_device_info& dev) {
  (void)dev;
  if (!_choicesRevealed) {
    _totalContentH = _totalNarrativeH + indicatorHeight();
    return;
  }
  if (!_choiceLayouts.empty()) {
    _totalContentH = _totalNarrativeH + _choiceMetrics.totalHeight;
  } else if (_storyEnded) {
    const int bodyH = dsn_line_height(DSN_FONT_BODY);
    const int endBtnH = std::max(52, bodyH + 22);
    _totalContentH = _totalNarrativeH + 16 + bodyH + 16 + endBtnH + 12;
  } else {
    _totalContentH = _totalNarrativeH;
  }
}

int StoryPlayer::maxScrollY(const dsn_device_info& dev) const {
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  if (_totalContentH <= vpH) return 0;
  // Match native eenk InkDisplayManager::updateMaxScrollY():
  // Allow prose paging to open the final short page at its exact first unread
  // line without repeating earlier lines, and stay in-place when choices reveal.
  const int bottomPinnedMax = _totalContentH - vpH;
  const int lastLineTop = (!_lines.empty() && _lineOffsets.size() > _lines.size() - 1)
                              ? _lineOffsets[_lines.size() - 1]
                              : 0;
  return std::max(bottomPinnedMax, lastLineTop);
}

bool StoryPlayer::isNarrativeEndReached(const dsn_device_info& dev) const {
  if (_lines.empty()) return true;
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  const size_t lastIdx = _lines.size() - 1;
  return (_scrollY + vpH >= _lineOffsets[lastIdx] + _lines[lastIdx].drawHeight);
}

bool StoryPlayer::isAllChoicesVisible(const dsn_device_info& dev) const {
  if (_choices.empty() && !_storyEnded) return true;
  if (!_choicesRevealed) return false;
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  return (_scrollY <= _totalNarrativeH + 2) && (_scrollY + vpH >= _totalContentH - 2);
}

bool StoryPlayer::isAnyChoiceVisible(const dsn_device_info& dev) const {
  if (!_choicesRevealed || _choiceLayouts.empty()) return false;
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  int choiceTop = _totalNarrativeH + _choiceMetrics.marginY;
  for (size_t i = 0; i < _choiceLayouts.size(); ++i) {
    if (i > 0) choiceTop += kChoiceGap;
    const int blockH = _choiceLayouts[i].height;
    const int choiceBot = choiceTop + blockH;
    const bool visible = (blockH > vpH)
                             ? (choiceBot > _scrollY && choiceTop < _scrollY + vpH)
                             : (choiceTop >= _scrollY && choiceBot <= _scrollY + vpH);
    if (visible) return true;
    choiceTop = choiceBot;
  }
  return false;
}

bool StoryPlayer::isSelectedChoiceVisible(const dsn_device_info& dev) const {
  if (!_choicesRevealed || _choiceLayouts.empty()) return false;
  if (_selectedChoice < 0 || static_cast<size_t>(_selectedChoice) >= _choiceLayouts.size()) {
    return false;
  }
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  int choiceTop = _totalNarrativeH + _choiceMetrics.marginY;
  for (int i = 0; i < _selectedChoice; ++i) {
    choiceTop += _choiceLayouts[static_cast<size_t>(i)].height + kChoiceGap;
  }
  const int blockH = _choiceLayouts[static_cast<size_t>(_selectedChoice)].height;
  const int choiceBot = choiceTop + blockH;
  if (blockH > vpH) {
    return (choiceBot > _scrollY && choiceTop < _scrollY + vpH);
  }
  return (choiceTop >= _scrollY && choiceBot <= _scrollY + vpH);
}

void StoryPlayer::showLoadingScreen(const dsn_device_info& dev, const std::string& storyBinPath,
                                    bool isResume) {
  const int w = dev.width;
  const int h = dev.height;
  const int smallH = dsn_line_height(DSN_FONT_SMALL);

  dsn_set_clip(0, 0, -1, -1);
  dsn_back_button(0, 0, 0, 0);
  dsn_clear();

  // If the story bundles a full-screen `@cover` in its ENKM .media sidecar,
  // showcase it during story loading with a discrete white-on-black status tab.
  _media.loadForStory(storyBinPath.c_str());
  if (_media.drawCover(w, h)) {
    const char* label = i18n::tr(isResume ? StrId::STORY_RESUMING_SHORT : StrId::STORY_LOADING_SHORT);
    const int labelLen = static_cast<int>(std::strlen(label));
    const int textW = measureNativeWidth(label, labelLen, DSN_FONT_SMALL, DSN_TEXT_BOLD);
    const int badgeW = std::min(w - 24, std::max(110, textW + 36));
    const int badgeH = smallH + 10;
    const int badgeX = (w - badgeW) / 2;
    const int badgeY = h - badgeH;

    // 2px white frame on top & sides separates the black tab on dark covers.
    dsn_fill(badgeX - 2, badgeY - 2, badgeW + 4, badgeH + 2, DSN_WHITE);
    dsn_fill(badgeX, badgeY, badgeW, badgeH, DSN_BLACK);
    drawTextClamped(badgeX + 10, badgeY, badgeW - 20, badgeH, label,
                    DSN_FONT_SMALL, DSN_ALIGN_CENTER, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
    dsn_refresh();
    return;
  }

  const std::string title = probeStoryTitle(storyBinPath);
  neu::drawLoadingCard(dev, title,
                       i18n::tr(isResume ? StrId::STORY_RESUMING : StrId::STORY_LOADING));
}

void StoryPlayer::loadStoryFont() {
  char fontStem[16] = {};
  _meta.getFontStem(fontStem, sizeof(fontStem));
  const bool customFonts = _settings ? _settings->customFonts : true;
  const DefaultFont effDefault = _settings ? _settings->effectiveDefaultFont() : DefaultFont::Sans;
  const FontSize fontSize = _settings ? _settings->fontSize : FontSize::Medium;
  _font.loadFamily(_storyDir.c_str(), fontStem, customFonts, effDefault, fontSize,
                   /*twoBitThreshold=*/2);

  // Select the native font slot used whenever no .epdfont family is active.
  int nativeFont = DSN_FONT_BODY;
  const std::string lowerStem = customFonts ? asciiLowerStr(fontStem) : std::string();
  if (lowerStem == "sans-small") {
    nativeFont = DSN_FONT_SMALL;
  } else if (lowerStem == "sans" || lowerStem == "sans-medium") {
    nativeFont = DSN_FONT_BODY;
  } else if (effDefault == DefaultFont::Reader && AppSettings::hostSupportsReaderFont()) {
    nativeFont = DSN_FONT_READER;
  } else if (fontSize == FontSize::Small) {
    nativeFont = DSN_FONT_SMALL;
  } else if (fontSize == FontSize::Large) {
    nativeFont = DSN_FONT_TITLE;
  } else {
    nativeFont = DSN_FONT_BODY;
  }

  _nativeStoryFont = nativeFont;
  _nativeStoryItalic = AppSettings::hostSupportsReaderFont();
  _nativeCharCacheInit = false;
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
    _errorMsg = i18n::tr(StrId::STORY_ERR_READ);
    PerfLog::logf("LOAD_READ FAIL path=%s", storyBinPath.c_str());
    PerfLog::flush();
    return false;
  }
  const uint32_t dtRead = PerfLog::nowSec() - tRead0;
  const PerfCounters dcRead = PerfLog::snapshot() - cRead0;

  const uint32_t tInk0 = PerfLog::nowSec();
  if (!_runner.loadFromBuffer(_storyBytes.data(), _storyBytes.size(), _meta, dsn_random())) {
    _errorMsg = i18n::tr(StrId::STORY_ERR_INVALID);
    PerfLog::logf("LOAD_INK FAIL bytes=%u", static_cast<unsigned>(_storyBytes.size()));
    PerfLog::flush();
    return false;
  }
  const uint32_t dtInk = PerfLog::nowSec() - tInk0;
  _autoCheckpoint = _meta.hasAutoCheckpoint();
  _hasChapterTags = storyMayHaveChapterTags(_storyBytes);

  // Load custom / serif .epdfont family according to user AppSettings.
  const uint32_t tFont0 = PerfLog::nowSec();
  loadStoryFont();
  const uint32_t dtFont = PerfLog::nowSec() - tFont0;

  // Load .media ENKM illustration sidecar if not already preloaded by showLoadingScreen.
  const uint32_t tMedia0 = PerfLog::nowSec();
  if (!_media.isLoadedFor(storyBinPath.c_str())) {
    _media.loadForStory(storyBinPath.c_str());
  }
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
  _loadedFromSave = false;
  if (_saveStore.load(_fsOps)) {
    if (_saveStore.hasMainProgress()) {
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
        _loadedFromSave = true;
        restored = true;
      }
    } else if (!_saveStore.checkpoints().empty()) {
      // Fallback: if main progress is absent (e.g. legacy checkpoint-only save),
      // restore the latest checkpoint just like native eenk.
      int cpIdx = _saveStore.unnamedCheckpointIndex();
      if (cpIdx < 0) cpIdx = static_cast<int>(_saveStore.checkpoints().size()) - 1;
      const std::string cpTitle = _saveStore.checkpoints()[static_cast<size_t>(cpIdx)].title;
      std::vector<uint8_t> snap;
      std::vector<eenk::Paragraph> savedHistory;
      if (_saveStore.loadCheckpointAndPrune(static_cast<size_t>(cpIdx), _fsOps, snap, savedHistory) &&
          _runner.loadSnapshot(snap.data(), snap.size())) {
        _history.clear();
        invalidateWrapCache();
        for (auto& p : savedHistory) {
          _history.push_back(std::move(p));
          _wrappedHistory.emplace_back();
        }
        const size_t added = applyTurn(/*markPreviousOld=*/false, cpTitle.empty() ? nullptr : &cpTitle);
        _loadedFromSave = (added == 0);
        _needsSave = true;
        restored = true;
      }
    }
  }
  const uint32_t dtSaveLoad = PerfLog::nowSec() - tSave0;
  const PerfCounters dcSaveLoad = PerfLog::snapshot() - cSave0;

  PerfLog::logf("LOAD_DONE bytes=%u read=%us(rd=%u) ink=%us font=%us(%s,%uKB) media=%us(%d) hash=%us autocp=%d cps=%u save_load=%us(restored=%d,rd=%u,hist=%u) heap=%u/%uKB",
                static_cast<unsigned>(_storyBytes.size()),
                static_cast<unsigned>(dtRead), static_cast<unsigned>(dcRead.fsReadCalls),
                static_cast<unsigned>(dtInk),
                static_cast<unsigned>(dtFont),
                _font.isLoaded() ? _font.loadedName().c_str() : "native",
                static_cast<unsigned>(_font.totalMemoryBytes() / 1024),
                static_cast<unsigned>(dtMedia), _media.isLoaded() ? 1 : 0,
                static_cast<unsigned>(dtHash),
                _autoCheckpoint ? 1 : 0,
                static_cast<unsigned>(_saveStore.checkpoints().size()),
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

bool StoryPlayer::recordCheckpoint(const std::string& title,
                                   const std::deque<eenk::Paragraph>* historyOverride) {
  std::vector<uint8_t> snap;
  if (!_runner.createSnapshotBytes(snap) || snap.empty()) {
    PerfLog::logf("CHECKPOINT_FAIL title='%s'",
                  title.empty() ? "(unnamed)" : title.c_str());
    return false;
  }

  std::vector<eenk::Paragraph> histCopy;
  if (title.empty()) {
    const auto& src = historyOverride ? *historyOverride : _history;
    histCopy.assign(src.begin(), src.end());
  }

  _saveStore.setCheckpoint(title, snap.data(), snap.size(), histCopy, /*borrowSnapshot=*/false);
  PerfLog::logf("CHECKPOINT title='%s' snap=%uB hist=%u",
                title.empty() ? "(unnamed)" : title.c_str(),
                static_cast<unsigned>(snap.size()),
                static_cast<unsigned>(histCopy.size()));
  return true;
}

size_t StoryPlayer::applyTurn(bool markPreviousOld, const std::string* skipCheckpointTitle) {
  if (markPreviousOld) {
    for (auto& p : _history) p.isOld = true;
  }

  // Capture the pre-turn runner state (when _turnCount > 0, so ip offset > 0:
  // inkcpp treats ip offset 0 as nullptr/ended on reload) so a # CHAPTER: <Title>
  // knot tag firing on line 1 records the exact start of the chapter before line 1
  // is consumed, allowing full replay from the opening sentence on rewind.
  std::vector<uint8_t> preTurnSnap;
  if (_turnCount > 0 && _hasChapterTags) {
    _runner.createSnapshotBytes(preTurnSnap);
  }
  std::vector<std::string> seenNamedInTurn;

  const uint32_t t0 = PerfLog::nowSec();
  eenk::TurnResult turn;
  _runner.stepTurn(turn, [this, &turn, &preTurnSnap, &seenNamedInTurn,
                          skipCheckpointTitle](const std::string& cpTitle) {
    if (cpTitle.empty()) {
      // Mid-turn unnamed # CHECKPOINT: include lines already emitted up to this tag.
      std::deque<eenk::Paragraph> combined(_history.begin(), _history.end());
      for (const auto& p : turn.paragraphs) {
        eenk::Paragraph copy = p;
        copy.isOld = false;
        combined.push_back(std::move(copy));
      }
      recordCheckpoint(cpTitle, &combined);
      return;
    }

    // Preserve the exact pre-turn checkpoint when replaying the chapter we just rewound to.
    if (skipCheckpointTitle && *skipCheckpointTitle == cpTitle) {
      return;
    }
    // inkcpp keeps knot tags active on every line of a knot; record each named
    // chapter only once per turn so subsequent lines don't overwrite the start.
    for (const auto& seen : seenNamedInTurn) {
      if (seen == cpTitle) return;
    }
    seenNamedInTurn.push_back(cpTitle);

    if (turn.paragraphs.size() <= 1 && !preTurnSnap.empty()) {
      _saveStore.setCheckpoint(cpTitle, preTurnSnap.data(), preTurnSnap.size(), {}, false);
      PerfLog::logf("CHECKPOINT title='%s' snap=%uB hist=0 (pre-turn)",
                    cpTitle.c_str(), static_cast<unsigned>(preTurnSnap.size()));
    } else {
      recordCheckpoint(cpTitle);
    }
  });
  const uint32_t dt = PerfLog::nowSec() - t0;

  if (turn.runtimeError) {
    _errorMsg = turn.errorMessage.empty() ? std::string(i18n::tr(StrId::STORY_ERR_RUNTIME))
                                          : turn.errorMessage;
  }

  const size_t newParas = turn.paragraphs.size();
  size_t newChars = 0;
  size_t newImgs = 0;
  for (auto& p : turn.paragraphs) {
    if (p.isImage) ++newImgs;
    for (const auto& r : p.runs) newChars += r.text.size();
    p.isOld = false;
    _history.push_back(std::move(p));
    _wrappedHistory.emplace_back();
  }
  // Failsafe bound only; normal old-history trimming runs by wrapped line count in rebuildLayout().
  while (_history.size() > kHistoryAbsoluteMaxParagraphs) {
    _history.pop_front();
    if (!_wrappedHistory.empty()) _wrappedHistory.pop_front();
  }

  _choices = std::move(turn.choices);
  _storyEnded = turn.storyEnded || _choices.empty();
  _selectedChoice = 0;
  ++_turnCount;

  PerfLog::logf("STEP turn=%u dt=%us new_paras=%u new_chars=%u new_imgs=%u choices=%u hist_paras=%u hist_chars=%u",
                static_cast<unsigned>(_turnCount), static_cast<unsigned>(dt),
                static_cast<unsigned>(newParas), static_cast<unsigned>(newChars),
                static_cast<unsigned>(newImgs), static_cast<unsigned>(_choices.size()),
                static_cast<unsigned>(_history.size()),
                static_cast<unsigned>(countHistoryChars(_history)));
  return newParas;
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
    _nativePipePipeW = measureNativeWidth("||", 2, _nativeStoryFont, 0);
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
      return measureNativeWidth(word, _nativeStoryFont, 0);
    }
    int16_t& cached = _nativeCharW[c - 0x20];
    if (cached < 0) {
      char s[4] = {'|', static_cast<char>(c), '|', '\0'};
      int adv = measureNativeWidth(s, 3, _nativeStoryFont, 0) - _nativePipePipeW;
      if (adv <= 0) adv = measureNativeWidth(s + 1, 1, _nativeStoryFont, 0);
      if (adv <= 0) adv = 6;
      cached = static_cast<int16_t>(adv);
    }
    total += cached;
  }
  return total;
}

void StoryPlayer::wrapNativeText(const std::string& text, int maxWidth,
                                 std::vector<std::vector<eenk::StyledRun>>& outLines,
                                 eenk::TextStyle lineStyle) const {
  outLines.clear();
  if (text.empty() || maxWidth <= 0) return;

  const int measureFlags = nativeStyleFlags(lineStyle, _nativeStoryItalic);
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
      if (lineWords.size() == 1 || measureNativeWidth(joined, _nativeStoryFont, measureFlags) <= maxWidth) {
        outLines.push_back({eenk::StyledRun(std::move(joined), lineStyle)});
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

void StoryPlayer::wrapNativeRuns(const std::vector<eenk::StyledRun>& runs, int maxWidth,
                                 std::vector<std::vector<eenk::StyledRun>>& outLines) const {
  outLines.clear();
  if (runs.empty() || maxWidth <= 0) return;

  // Determine uniform line style matching formatRunsForNative().
  bool anyNonWs = false;
  bool allBold = true;
  bool allItalic = true;
  for (const auto& r : runs) {
    bool hasNonWs = false;
    for (char c : r.text) {
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        hasNonWs = true;
        break;
      }
    }
    if (!hasNonWs) continue;
    anyNonWs = true;
    if (r.style != eenk::TextStyle::Bold && r.style != eenk::TextStyle::BoldItalic) {
      allBold = false;
    }
    if (r.style != eenk::TextStyle::Italic && r.style != eenk::TextStyle::BoldItalic) {
      allItalic = false;
    }
  }
  eenk::TextStyle lineStyle = eenk::TextStyle::Regular;
  if (anyNonWs && allBold) {
    lineStyle = (allItalic && _nativeStoryItalic) ? eenk::TextStyle::BoldItalic : eenk::TextStyle::Bold;
  } else if (anyNonWs && allItalic && _nativeStoryItalic) {
    lineStyle = eenk::TextStyle::Italic;
  }

  // Group runs into whitespace-separated visual clusters so punctuation like "<a>north</a>,"
  // stays attached to its word while keeping distinct linkIds per segment.
  struct Seg {
    std::string text;
    uint16_t linkId = 0;
  };
  struct Cluster {
    std::vector<Seg> segs;
    std::string plain;
    bool isNewline = false;
  };

  std::vector<Cluster> clusters;
  Cluster cur;
  auto finishCluster = [&]() {
    if (!cur.segs.empty()) {
      clusters.push_back(std::move(cur));
      cur = Cluster{};
    }
  };

  for (const auto& r : runs) {
    const std::string& s = r.text;
    size_t i = 0;
    while (i < s.size()) {
      if (s[i] == '\n') {
        finishCluster();
        Cluster nl;
        nl.isNewline = true;
        clusters.push_back(std::move(nl));
        ++i;
      } else if (s[i] == ' ' || s[i] == '\t' || s[i] == '\r') {
        finishCluster();
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) ++i;
      } else {
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t' && s[j] != '\n' && s[j] != '\r') ++j;
        std::string part = s.substr(i, j - i);
        cur.plain += part;
        if (!cur.segs.empty() && cur.segs.back().linkId == r.linkId) {
          cur.segs.back().text += part;
        } else {
          cur.segs.push_back(Seg{std::move(part), r.linkId});
        }
        i = j;
      }
    }
  }
  finishCluster();

  const int measureFlags = nativeStyleFlags(lineStyle, _nativeStoryItalic);
  const int spaceW = measureNativeWord(" ");
  std::vector<Cluster> lineClusters;
  int curW = 0;

  auto joinPlain = [](const std::vector<Cluster>& cs) -> std::string {
    std::string s;
    for (size_t k = 0; k < cs.size(); ++k) {
      if (k > 0) s.push_back(' ');
      s += cs[k].plain;
    }
    return s;
  };

  auto emitLineRuns = [&](const std::vector<Cluster>& cs) {
    std::vector<eenk::StyledRun> lineRuns;
    auto pushSeg = [&](const std::string& txt, uint16_t lid) {
      if (txt.empty()) return;
      if (!lineRuns.empty() && lineRuns.back().linkId == lid) {
        lineRuns.back().text += txt;
      } else {
        lineRuns.emplace_back(txt, lineStyle, lid);
      }
    };
    for (size_t k = 0; k < cs.size(); ++k) {
      if (k > 0) {
        // Space stays inside linkId only if both adjacent segments belong to the same link.
        uint16_t prevLid = cs[k - 1].segs.empty() ? 0 : cs[k - 1].segs.back().linkId;
        uint16_t nextLid = cs[k].segs.empty() ? 0 : cs[k].segs.front().linkId;
        uint16_t spLid = (prevLid != 0 && prevLid == nextLid) ? prevLid : 0;
        pushSeg(" ", spLid);
      }
      for (const auto& seg : cs[k].segs) {
        pushSeg(seg.text, seg.linkId);
      }
    }
    if (!lineRuns.empty()) {
      outLines.push_back(std::move(lineRuns));
    }
  };

  auto flushLine = [&](std::vector<Cluster>& carry) {
    while (!lineClusters.empty()) {
      std::string joined = joinPlain(lineClusters);
      if (lineClusters.size() == 1 ||
          measureNativeWidth(joined, _nativeStoryFont, measureFlags) <= maxWidth) {
        emitLineRuns(lineClusters);
        lineClusters.clear();
        curW = 0;
        return;
      }
      carry.push_back(std::move(lineClusters.back()));
      lineClusters.pop_back();
    }
    curW = 0;
  };

  for (auto& cl : clusters) {
    if (cl.isNewline) {
      std::vector<Cluster> carry;
      flushLine(carry);
      while (!carry.empty()) {
        for (auto it = carry.rbegin(); it != carry.rend(); ++it) {
          lineClusters.push_back(std::move(*it));
        }
        carry.clear();
        flushLine(carry);
      }
      continue;
    }
    int cw = measureNativeWord(cl.plain);
    if (!lineClusters.empty() && curW + spaceW + cw > maxWidth) {
      std::vector<Cluster> carry;
      flushLine(carry);
      for (auto it = carry.rbegin(); it != carry.rend(); ++it) {
        int w2 = measureNativeWord(it->plain);
        curW = lineClusters.empty() ? w2 : (curW + spaceW + w2);
        lineClusters.push_back(std::move(*it));
      }
      if (!lineClusters.empty() && curW + spaceW + cw > maxWidth) {
        std::vector<Cluster> carry2;
        flushLine(carry2);
        for (auto it = carry2.rbegin(); it != carry2.rend(); ++it) {
          int w2 = measureNativeWord(it->plain);
          curW = lineClusters.empty() ? w2 : (curW + spaceW + w2);
          lineClusters.push_back(std::move(*it));
        }
      }
    }
    curW = lineClusters.empty() ? cw : (curW + spaceW + cw);
    lineClusters.push_back(std::move(cl));
  }

  std::vector<Cluster> carry;
  flushLine(carry);
  while (!carry.empty()) {
    for (auto it = carry.rbegin(); it != carry.rend(); ++it) {
      lineClusters.push_back(std::move(*it));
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

  // Pass 1: wrap any newly added paragraphs into `_wrappedHistory`.
  size_t newlyWrapped = 0;
  size_t totalWrappedLines = 0;
  for (size_t pi = 0; pi < _history.size(); ++pi) {
    const auto& para = _history[pi];
    if (para.isImage) {
      totalWrappedLines += 4;
      continue;
    }
    auto& cachedLines = _wrappedHistory[pi];
    if (cachedLines.empty() && !para.runs.empty()) {
      if (_font.isLoaded()) {
        _font.wrapRuns(para.runs, contentW, cachedLines);
      } else {
        bool hasLinks = false;
        for (const auto& r : para.runs) {
          if (r.linkId != 0) {
            hasLinks = true;
            break;
          }
        }
        if (hasLinks) {
          wrapNativeRuns(para.runs, contentW, cachedLines);
        } else {
          eenk::TextStyle lineStyle = eenk::TextStyle::Regular;
          const std::string formatted = formatRunsForNative(para.runs, _nativeStoryItalic, lineStyle);
          wrapNativeText(formatted, contentW, cachedLines, lineStyle);
        }
      }
      ++newlyWrapped;
    }
    totalWrappedLines += std::max<size_t>(1, cachedLines.size());
  }

  // Pass 2: trim oldest previous-turn paragraphs (`isOld == true`) down to
  // `kHistoryTargetLines` visual lines. Never evict current-turn paragraphs so
  // even very long turns always open cleanly at their first line.
  while (totalWrappedLines > kHistoryTargetLines && _history.size() > 1 && _history.front().isOld) {
    const size_t cost = _history.front().isImage
                            ? 4u
                            : std::max<size_t>(1, _wrappedHistory.front().size());
    totalWrappedLines = (totalWrappedLines > cost) ? (totalWrappedLines - cost) : 0;
    _history.pop_front();
    _wrappedHistory.pop_front();
  }

  // Pass 2.5: lazily resolve active inline <a>...</a> links for current-turn paragraphs
  // (zero heap allocations when no current-turn paragraph contains <a> links).
  _paraLinkChoices.clear();
  if (!_choices.empty() && !_storyEnded) {
    std::vector<std::string> normChoices;
    for (size_t pi = 0; pi < _history.size(); ++pi) {
      const auto& para = _history[pi];
      if (para.isOld || para.isImage) continue;
      bool hasLinks = false;
      for (const auto& r : para.runs) {
        if (r.linkId != 0) {
          hasLinks = true;
          break;
        }
      }
      if (!hasLinks) continue;
      if (_paraLinkChoices.empty()) {
        _paraLinkChoices.resize(_history.size());
      }
      if (normChoices.empty()) {
        normChoices.reserve(_choices.size());
        for (const auto& ch : _choices) {
          normChoices.push_back(eenk::normalizeMarkupForLinkMatch(ch.rawText.c_str()));
        }
      }
      eenk::resolveLinksForRuns(para.runs, normChoices, _paraLinkChoices[pi]);
    }
  }

  // Pass 3: build flat visual line list using non-owning pointers into `_wrappedHistory`.
  bool sawOld = false;
  bool insertedSep = false;

  for (size_t pi = 0; pi < _history.size(); ++pi) {
    const auto& para = _history[pi];
    if (para.isOld) {
      sawOld = true;
    } else if (sawOld && !insertedSep) {
      // Custom .epdfont stories already halftone previous turns; only draw an
      // explicit turn separator when using the native CrossPoint font.
      if (!_font.isLoaded()) {
        VisualLine sep;
        sep.isSeparator = true;
        sep.drawHeight = 16;
        sep.totalHeight = 24;
        _lines.push_back(std::move(sep));
      }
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
    const std::vector<int16_t>* linkChoicesPtr =
        (!para.isOld && pi < _paraLinkChoices.size() && !_paraLinkChoices[pi].empty())
            ? &_paraLinkChoices[pi]
            : nullptr;
    for (size_t li = 0; li < cachedLines.size(); ++li) {
      VisualLine vl;
      vl.runs = &cachedLines[li];
      vl.linkChoices = linkChoicesPtr;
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

  // Lay out choices (or story-ended menu button) below narrative
  _choiceMetrics.marginY = 12;
  _choiceMetrics.choicePadding = kChoiceGap;
  const int choiceTextW = contentW - kChoiceIndicatorW - 8;
  int choicesSum = 0;

  for (const auto& ch : _choices) {
    ChoiceLayout cl;
    if (_font.isLoaded()) {
      _font.wrapRuns(ch.runs, choiceTextW, cl.lines);
    } else {
      eenk::TextStyle lineStyle = eenk::TextStyle::Regular;
      const std::string formatted = formatRunsForNative(ch.runs, _nativeStoryItalic, lineStyle);
      wrapNativeText(formatted, choiceTextW, cl.lines, lineStyle);
    }
    if (cl.lines.empty()) {
      cl.lines.push_back({eenk::StyledRun(ch.rawText, eenk::TextStyle::Regular)});
    }
    cl.height = std::max(52, static_cast<int>(cl.lines.size()) * lh + kChoicePadY * 2);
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
  updateContentHeight(dev);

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

  // Always-black eenk top bar matching Library, ZStoryPlayer, and menu status bar.
  dsn_fill(0, 0, w, barY + barH + 1, DSN_BLACK);
  neu::drawBackArrow(kMarginX, barY, barH, DSN_WHITE);

  // Story title
  const std::string title = _meta.title[0] ? std::string(_meta.title) : std::string("eenk");
  drawTextClamped(kMarginX + 32, barY, w - kMarginX * 2 - 84, barH, title,
                  DSN_FONT_BODY, DSN_ALIGN_LEFT, DSN_TEXT_BOLD | DSN_TEXT_INVERTED);

  // Menu button (top-right: three white horizontal bars)
  neu::drawMenuIcon(w - kMarginX - 22, barY, barH, DSN_WHITE);
}

void StoryPlayer::drawChoicePill(const dsn_device_info& dev, size_t idx, int cy,
                                 bool isSelected, bool isPressed) {
  if (idx >= _choiceLayouts.size()) return;
  const int contentW = static_cast<int>(dev.width) - kMarginX * 2;
  const int lh = narrativeLineHeight();
  const ChoiceLayout& cl = _choiceLayouts[idx];

  // Clear the choice row (including the 4px side bleed of the black selection bar).
  const int barX = std::max(0, kMarginX - 4);
  const int barW = std::min(static_cast<int>(dev.width) - barX, contentW + 8);
  dsn_fill(barX, cy, barW, cl.height, DSN_WHITE);

  // Consistent neubrutalist choice style (matches eenk goldens):
  //   - Activated/pressed (whether previously selected or not) -> white box with
  //     crisp 3px black border + black ▸ + black text
  //   - Selected (idle) -> solid black bar + white ▸ + white text
  //   - Normal unselected -> clean unboxed black text indented by kChoiceIndicatorW
  const bool filledBlack = isSelected && !isPressed;
  if (filledBlack) {
    dsn_fill(barX, cy, barW, cl.height, DSN_BLACK);
  } else if (isPressed) {
    neu::drawBox(barX, cy, barW, cl.height, /*borderW=*/3, /*shadowOff=*/0);
  }

  const int textColor = filledBlack ? DSN_WHITE : DSN_BLACK;
  const int textFlags = filledBlack ? DSN_TEXT_INVERTED : 0;
  int ly = cy;
  int arrowCenterY = cy + cl.height / 2;
  if (_font.isLoaded() && !cl.lines.empty()) {
    // Center the actual cap-to-baseline ink span inside the choice row so fonts
    // with differing ascender padding (e.g. SpecialElite vs Quantico) align identically.
    const int inkTopOff = _font.capTopOffset();
    const int inkBotOff =
        static_cast<int>(cl.lines.size() - 1) * lh + _font.baselineOffset();
    const int visualSpan = std::max(1, inkBotOff - inkTopOff);
    ly = cy + (cl.height - visualSpan) / 2 - inkTopOff;
    arrowCenterY = ly + _font.capCenterOffset();
  } else {
    const int textTotalH = static_cast<int>(cl.lines.size()) * lh;
    ly = cy + std::max(kChoicePadY, (cl.height - textTotalH) / 2);
    arrowCenterY = ly + lh / 2;
  }

  if (filledBlack || isPressed) {
    neu::drawRightTriangle(kMarginX + 4, arrowCenterY, textColor);
  }

  const int textX = kMarginX + kChoiceIndicatorW;
  const int textW = contentW - kChoiceIndicatorW - 8;
  for (const auto& lineRuns : cl.lines) {
    if (_font.isLoaded()) {
      _font.drawRuns(textX, ly, textW, lineRuns, textColor);
    } else {
      std::string plain;
      int styleFlags = 0;
      for (const auto& r : lineRuns) {
        plain += r.text;
        styleFlags |= nativeStyleFlags(r.style, _nativeStoryItalic);
      }
      drawTextClamped(textX, ly, textW, lh, plain, _nativeStoryFont, DSN_ALIGN_LEFT,
                      textFlags | styleFlags);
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

void StoryPlayer::flashInlineLinkActivation(const dsn_device_info& dev, size_t idx) {
  const int vpTop = viewportTop();
  const int vpBot = viewportBottom(dev);
  const int contentW = static_cast<int>(dev.width) - kMarginX * 2;
  const int lh = narrativeLineHeight();

  bool drewAny = false;
  for (const auto& hit : _inlineLinkHits) {
    if (hit.choiceIdx != static_cast<int>(idx) || hit.drawW <= 0) continue;
    const int bgX = std::max(0, hit.drawX - 2);
    const int bgW = std::min(static_cast<int>(dev.width) - bgX, hit.drawW + 4);
    const int clipY = std::max(vpTop, hit.drawY);
    const int clipH = std::min(vpBot, hit.drawY + hit.drawH) - clipY;
    if (bgW <= 0 || clipH <= 0) continue;

    dsn_set_clip(bgX, clipY, bgW, clipH);
    dsn_fill(bgX, hit.drawY, bgW, hit.drawH, DSN_BLACK);
    if (hit.lineIndex < _lines.size() && _lines[hit.lineIndex].runs) {
      if (_font.isLoaded()) {
        _font.drawRuns(kMarginX, hit.drawY, contentW, *_lines[hit.lineIndex].runs, DSN_WHITE, false);
      } else {
        std::string plain;
        int styleFlags = 0;
        for (const auto& r : *_lines[hit.lineIndex].runs) {
          plain += r.text;
          styleFlags |= nativeStyleFlags(r.style, _nativeStoryItalic);
        }
        drawTextClamped(kMarginX, hit.drawY, contentW, lh, plain, _nativeStoryFont,
                        DSN_ALIGN_LEFT, DSN_TEXT_INVERTED | styleFlags);
      }
    }
    drewAny = true;
  }
  dsn_set_clip(0, 0, -1, -1);
  if (drewAny) {
    dsn_refresh();
  }
}

int StoryPlayer::findInlineLinkAt(int tx, int ty) const {
  if (_choices.empty() || _storyEnded || _inlineLinkHits.empty()) return -1;

  // Pass 1: exact visual bounds (±2px horizontal tolerance).
  for (const auto& hit : _inlineLinkHits) {
    if (hit.choiceIdx >= 0 && static_cast<size_t>(hit.choiceIdx) < _choices.size() &&
        tx >= hit.drawX - 2 && tx < hit.drawX + hit.drawW + 2 &&
        ty >= hit.drawY && ty < hit.drawY + hit.drawH) {
      return hit.choiceIdx;
    }
  }

  // Pass 2: padded tap rects, choosing closest link center on adjacent-line overlap.
  int bestChoice = -1;
  int bestDistSq = 0;
  for (const auto& hit : _inlineLinkHits) {
    if (hit.choiceIdx < 0 || static_cast<size_t>(hit.choiceIdx) >= _choices.size()) continue;
    if (hitContains(tx, ty, hit.x, hit.y, hit.w, hit.h)) {
      const int cx = std::max(hit.drawX, std::min(tx, hit.drawX + hit.drawW));
      const int cy = hit.drawY + hit.drawH / 2;
      const int dx = tx - cx;
      const int dy = ty - cy;
      const int distSq = dx * dx + dy * dy;
      if (bestChoice < 0 || distSq < bestDistSq) {
        bestChoice = hit.choiceIdx;
        bestDistSq = distSq;
      }
    }
  }
  return bestChoice;
}

void StoryPlayer::updateChoiceHighlight(const dsn_device_info& dev, int oldIdx, int newIdx) {
  if (oldIdx == newIdx) return;
  const int vpTop = viewportTop();
  const int vpBot = viewportBottom(dev);
  const int vpH = std::max(1, vpBot - vpTop);
  const int w = dev.width;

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
  dsn_refresh();
}

void StoryPlayer::draw(const dsn_device_info& dev) {
  const uint32_t t0 = PerfLog::nowSec();
  const PerfCounters c0 = PerfLog::snapshot();

  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int barH = bodyH + 16;
  const int vpTop = viewportTop();
  const int vpBot = viewportBottom(dev);
  const int vpH = std::max(1, vpBot - vpTop);
  const int contentW = w - kMarginX * 2;
  const int lh = narrativeLineHeight();

  const int maxScroll = maxScrollY(dev);
  _scrollY = std::max(0, std::min(_scrollY, maxScroll));

  _menuBtnRect = {w - kMarginX - 52, 0, 52 + kMarginX, 8 + barH};
  _endMenuBtnRect = {0, 0, 0, 0};
  _inlineIndicatorRect = {0, 0, 0, 0};
  _inlineLinkHits.clear();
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
        const int sepW = std::max(60, contentW - 120);
        dsn_fill(kMarginX + (contentW - sepW) / 2, sy, sepW, 2, DSN_DARK_GRAY);
      }
    } else {
      // Never slice text lines horizontally across viewport edges.
      if (lineY < vpTop || lineY + vl.drawHeight > vpBot || !vl.runs) continue;
      auto recordInlineSpan = [&](int drawX, int drawW, int choiceIdx, int underlineY,
                                  const std::string& label) {
        if (drawW <= 2) return;
        const int clampedW = std::min(kMarginX + contentW - drawX, drawW);
        if (clampedW <= 2) return;
        dsn_fill(drawX, underlineY, clampedW, 2, DSN_BLACK);

        constexpr int kPadX = 4;
        constexpr int kPadY = 6;
        InlineLinkHit hit;
        hit.drawX = drawX;
        hit.drawY = lineY;
        hit.drawW = clampedW;
        hit.drawH = lh;
        hit.x = std::max(0, drawX - kPadX);
        hit.y = std::max(vpTop, lineY - kPadY);
        hit.w = std::min(w, drawX + clampedW + kPadX) - hit.x;
        hit.h = std::min(vpBot, lineY + lh + kPadY) - hit.y;
        hit.choiceIdx = choiceIdx;
        hit.lineIndex = i;
        _inlineLinkHits.push_back(hit);

        char descBuf[96];
        int dn = std::snprintf(descBuf, sizeof(descBuf), "inline_link\n%d\n%.48s",
                               choiceIdx, label.c_str());
        if (dn > 0) {
          dsn_describe(drawX, lineY, clampedW, lh, descBuf,
                       std::min(dn, static_cast<int>(sizeof(descBuf) - 1)));
        }
      };

      if (_font.isLoaded()) {
        _font.drawRuns(kMarginX, lineY, contentW, *vl.runs, DSN_BLACK, /*halftone=*/vl.isOld);
        if (!vl.isOld && vl.linkChoices) {
          const int underlineY = std::min(lineY + lh - 2, lineY + _font.baselineOffset() + 3);
          const auto& runs = *vl.runs;
          const auto& lc = *vl.linkChoices;
          int curX = kMarginX;
          size_t ri = 0;
          while (ri < runs.size()) {
            const uint16_t lid = runs[ri].linkId;
            const int16_t choiceIdx =
                (lid > 0 && lid < lc.size()) ? lc[lid] : static_cast<int16_t>(-1);
            if (choiceIdx < 0) {
              curX += _font.measureText(runs[ri].text, runs[ri].style);
              ++ri;
              continue;
            }
            size_t spanEnd = ri + 1;
            while (spanEnd < runs.size() && runs[spanEnd].linkId == lid) {
              ++spanEnd;
            }
            std::string spanLabel;
            int spanStartX = curX;
            int drawX = -1;
            int drawEndX = curX;
            for (size_t k = ri; k < spanEnd; ++k) {
              const std::string& rt = runs[k].text;
              size_t lead = 0;
              while (lead < rt.size() && (rt[lead] == ' ' || rt[lead] == '\t')) ++lead;
              size_t trail = rt.size();
              while (trail > lead && (rt[trail - 1] == ' ' || rt[trail - 1] == '\t')) --trail;
              const int fullW = _font.measureText(rt, runs[k].style);
              if (lead < trail) {
                if (drawX < 0) {
                  drawX = curX + (lead > 0 ? _font.measureText(rt.c_str(), lead, runs[k].style) : 0);
                }
                drawEndX = curX + _font.measureText(rt.c_str(), trail, runs[k].style);
                spanLabel.append(rt, lead, trail - lead);
              }
              curX += fullW;
            }
            if (drawX >= spanStartX && drawEndX > drawX) {
              recordInlineSpan(drawX, drawEndX - drawX, choiceIdx, underlineY, spanLabel);
            }
            ri = spanEnd;
          }
        }
      } else {
        std::string plain;
        int styleFlags = 0;
        for (const auto& r : *vl.runs) {
          plain += r.text;
          styleFlags |= nativeStyleFlags(r.style, _nativeStoryItalic);
        }
        drawTextClamped(kMarginX, lineY, contentW, lh, plain, _nativeStoryFont, DSN_ALIGN_LEFT,
                        styleFlags);
        if (!vl.isOld && vl.linkChoices) {
          const int underlineY = lineY + lh - 3;
          const int pipeW = measureNativeWidth("|", 1, _nativeStoryFont, styleFlags);
          const auto& runs = *vl.runs;
          const auto& lc = *vl.linkChoices;
          std::string prefix;
          size_t ri = 0;
          while (ri < runs.size()) {
            const uint16_t lid = runs[ri].linkId;
            const int16_t choiceIdx =
                (lid > 0 && lid < lc.size()) ? lc[lid] : static_cast<int16_t>(-1);
            if (choiceIdx < 0) {
              prefix += runs[ri].text;
              ++ri;
              continue;
            }
            size_t spanEnd = ri + 1;
            std::string spanText;
            while (spanEnd < runs.size() && runs[spanEnd].linkId == lid) {
              ++spanEnd;
            }
            for (size_t k = ri; k < spanEnd; ++k) spanText += runs[k].text;

            size_t lead = 0;
            while (lead < spanText.size() && (spanText[lead] == ' ' || spanText[lead] == '\t')) ++lead;
            size_t trail = spanText.size();
            while (trail > lead && (spanText[trail - 1] == ' ' || spanText[trail - 1] == '\t')) --trail;
            prefix.append(spanText, 0, lead);
            if (lead < trail) {
              const std::string core = spanText.substr(lead, trail - lead);
              const int startX = prefix.empty()
                                     ? 0
                                     : std::max(0, measureNativeWidth(prefix + "|", _nativeStoryFont, styleFlags) - pipeW);
              prefix += core;
              const int endX = std::max(startX + 4, measureNativeWidth(prefix + "|", _nativeStoryFont, styleFlags) - pipeW);
              recordInlineSpan(kMarginX + startX, endX - startX, choiceIdx, underlineY, core);
            }
            prefix.append(spanText, trail, spanText.size() - trail);
            ri = spanEnd;
          }
        }
      }
    }
  }

  bool inlineIndicatorDrawn = false;

  if (!_choicesRevealed) {
    // Two-step choice reveal (matches native eenk InkDisplayManager::redraw):
    // Keep choices hidden until the reader pages/taps past the end of the turn,
    // showing a clean inline rule + down-chevron right below the last line.
    if (!_choices.empty() || _storyEnded) {
      const int sepY = vpTop + _totalNarrativeH + 12 - _scrollY;
      const int triY = sepY + 10;
      if (sepY >= vpTop && triY + 7 <= vpBot) {
        dsn_fill(kMarginX, sepY, contentW, 2, DSN_BLACK);
        neu::drawDownTriangle(w / 2, triY);
        inlineIndicatorDrawn = true;
        _inlineIndicatorRect = {kMarginX, std::max(vpTop, sepY - 8), contentW,
                                std::min(vpBot, triY + 24) - std::max(vpTop, sepY - 8)};
      }
    }
  } else {
    // Draw revealed choices below narrative
    int cy = vpTop + _totalNarrativeH + _choiceMetrics.marginY - _scrollY;
    if (!_choiceLayouts.empty()) {
      const int sepY = vpTop + _totalNarrativeH + 4 - _scrollY;
      const int firstH = _choiceLayouts[0].height;
      const bool firstVis = (firstH > vpH)
                                ? (cy + firstH > vpTop && cy < vpBot)
                                : (cy >= vpTop && cy + firstH <= vpBot);
      if (firstVis && sepY >= vpTop && sepY + 2 <= vpBot) {
        dsn_fill(kMarginX, sepY, contentW, 2, DSN_BLACK);
      }
    }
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
        drawTextClamped(kMarginX, endY, contentW, bodyH, i18n::tr(StrId::STORY_THE_END),
                        DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
      }
      const int endBtnH = std::max(52, bodyH + 22);
      const int btnY = endY + bodyH + 16;
      if (btnY + endBtnH > vpTop && btnY < vpBot) {
        const int barX = std::max(0, kMarginX - 4);
        const int barW = std::min(w - barX, contentW + 8);
        dsn_fill(barX, btnY, barW, endBtnH, DSN_BLACK);
        neu::drawRightTriangle(kMarginX + 4, btnY + endBtnH / 2, DSN_WHITE);
        drawTextClamped(kMarginX + kChoiceIndicatorW, btnY, contentW - kChoiceIndicatorW, endBtnH,
                        i18n::tr(StrId::STORY_MENU_TITLE), DSN_FONT_BODY, DSN_ALIGN_LEFT,
                        DSN_TEXT_BOLD | DSN_TEXT_INVERTED);
        const int hitTop = std::max(vpTop, btnY);
        const int hitBot = std::min(vpBot, btnY + endBtnH);
        if (hitBot > hitTop) {
          _endMenuBtnRect = {barX, hitTop, barW, hitBot - hitTop};
        }
      }
    }
  }

  // Lift clip and draw centered bottom chevron whenever more content (or unrevealed
  // choices) remains below and no inline chevron is already shown on screen.
  dsn_set_clip(0, 0, -1, -1);
  const bool showBottomTri =
      (_choicesRevealed && !isAllChoicesVisible(dev) && _scrollY < maxScroll) ||
      (!_choicesRevealed && (!_choices.empty() || _storyEnded) && !inlineIndicatorDrawn);
  if (showBottomTri) {
    neu::drawDownTriangle(w / 2, vpBot + 9);
  }

  const char* hints = nullptr;
  if (!_choicesRevealed || !isAnyChoiceVisible(dev)) {
    hints = i18n::tr(StrId::HINT_PLAYER_MORE);
  } else if (!_choices.empty()) {
    hints = i18n::tr(StrId::HINT_PLAYER_CHOOSE);
  } else {
    hints = i18n::tr(StrId::HINT_PLAYER_END);
  }
  dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));

  const uint32_t dtPreRefresh = PerfLog::nowSec() - t0;
  const PerfCounters dc = PerfLog::snapshot() - c0;
  dsn_refresh();
  const uint32_t dtTotal = PerfLog::nowSec() - t0;

  PerfLog::logf("DRAW dt=%us(build=%us) scroll=%d/%d rev=%d txt=%u bmp=%u(%uB) rd=%u(%uB)",
                static_cast<unsigned>(dtTotal), static_cast<unsigned>(dtPreRefresh),
                _scrollY, maxScroll, _choicesRevealed ? 1 : 0,
                static_cast<unsigned>(dc.textCalls),
                static_cast<unsigned>(dc.bitmapCalls), static_cast<unsigned>(dc.bitmapBytes),
                static_cast<unsigned>(dc.fsReadCalls), static_cast<unsigned>(dc.fsReadBytes));
  PerfLog::flush();
}

void StoryPlayer::revealChoices(const dsn_device_info& dev) {
  if (_choicesRevealed) return;
  _choicesRevealed = true;
  updateContentHeight(dev);

  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  const int maxScroll = maxScrollY(dev);
  const int choicesH = _totalContentH - _totalNarrativeH;

  // 1. All choices already fit below currently visible narrative: reveal in-place.
  if (_scrollY <= _totalNarrativeH && _scrollY + vpH >= _totalContentH) {
    return;
  }

  // 2. Tall choice list (> 1 screen): open cleanly at Choice 0 (_totalNarrativeH).
  // 3. Normal choice list: scroll down just enough (bottom-pinned) without jumping backward.
  int target = (choicesH > vpH)
                   ? _totalNarrativeH
                   : std::max(_scrollY, std::max(0, _totalContentH - vpH));
  target = std::max(0, std::min(target, maxScroll));
  if (target != _scrollY) {
    _pageHistory.push(_scrollY);
    _scrollY = target;
  }
}

void StoryPlayer::scrollToChoices(const dsn_device_info& dev) {
  if (!_choicesRevealed || _choices.empty()) return;
  _pageHistory.clear();
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  const int maxScroll = maxScrollY(dev);
  const int choicesH = _totalContentH - _totalNarrativeH;
  if (choicesH <= vpH) {
    _scrollY = std::max(0, std::min(maxScroll, _totalContentH - vpH));
  } else {
    _scrollY = std::max(0, std::min(maxScroll, _totalNarrativeH));
    scrollToSelectedChoice(dev);
  }
}

void StoryPlayer::scrollToSelectedChoice(const dsn_device_info& dev) {
  if (!_choicesRevealed || _choiceLayouts.empty()) return;
  if (_selectedChoice < 0 || static_cast<size_t>(_selectedChoice) >= _choiceLayouts.size()) return;
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  const int maxScroll = maxScrollY(dev);

  int choiceTop = _totalNarrativeH + _choiceMetrics.marginY;
  for (int i = 0; i < _selectedChoice; ++i) {
    choiceTop += _choiceLayouts[static_cast<size_t>(i)].height + kChoiceGap;
  }
  const int selH = _choiceLayouts[static_cast<size_t>(_selectedChoice)].height;
  const int choiceBot = choiceTop + selH;

  if (choiceTop < _scrollY) {
    _scrollY = (_selectedChoice == 0) ? _totalNarrativeH : choiceTop;
  } else if (choiceBot > _scrollY + vpH) {
    _scrollY = (selH > vpH) ? choiceTop : (choiceBot - vpH);
  }
  _scrollY = std::max(0, std::min(_scrollY, maxScroll));
}

void StoryPlayer::pageForward(const dsn_device_info& dev) {
  if (!_choicesRevealed && (!_choices.empty() || _storyEnded)) {
    if (isNarrativeEndReached(dev)) {
      revealChoices(dev);
      return;
    }
  } else if (isAllChoicesVisible(dev)) {
    return;
  }

  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  const int maxScroll = maxScrollY(dev);
  if (_scrollY >= maxScroll) return;

  const int nextY = eenk::computeNextPageTop(
      _scrollY, maxScroll, vpH, _choicesRevealed && !_choices.empty(),
      _lineMetrics, _lineOffsets, _choiceMetrics);
  if (nextY > _scrollY) {
    _pageHistory.push(_scrollY);
    _scrollY = nextY;
  }
}

void StoryPlayer::pageBackward(const dsn_device_info& dev) {
  if (_scrollY <= 0) return;
  int prevY = 0;
  while (_pageHistory.pop(prevY)) {
    const int maxScroll = maxScrollY(dev);
    prevY = std::max(0, std::min(prevY, maxScroll));
    if (prevY != _scrollY) {
      _scrollY = prevY;
      return;
    }
  }
  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  _scrollY = eenk::computePrevPageTop(
      _scrollY, vpH, _choicesRevealed && !_choices.empty(),
      _lineMetrics, _lineOffsets, _choiceMetrics);
}

void StoryPlayer::scrollToLatestTurn(const dsn_device_info& dev, bool showChoices) {
  _choicesRevealed = showChoices;
  updateContentHeight(dev);
  _pageHistory.clear();

  const int vpH = std::max(1, viewportBottom(dev) - viewportTop());
  const int maxScroll = maxScrollY(dev);
  if (_totalContentH <= vpH) {
    _scrollY = 0;
    return;
  }

  // Locate start of the latest turn:
  //   1. Turn separator if old history precedes the new turn
  //   2. First non-old line (offset 0 when all lines are new, e.g. turn 0 or a
  //      long turn that evicted all prior history)
  //   3. Fallback to bottom-pinned if all lines are old (e.g. resumed save)
  int turnStartY = -1;
  for (size_t i = 0; i < _lines.size(); ++i) {
    if (_lines[i].isSeparator) {
      turnStartY = _lineOffsets[i];
      break;
    }
  }
  if (turnStartY < 0) {
    for (size_t i = 0; i < _lines.size(); ++i) {
      if (!_lines[i].isOld) {
        turnStartY = _lineOffsets[i];
        break;
      }
    }
  }

  const int bottomPinned = std::max(0, _totalContentH - vpH);
  if (turnStartY < 0) {
    _scrollY = std::min(maxScroll, bottomPinned);
    return;
  }

  const int newContentH = _totalContentH - turnStartY;
  if (newContentH > vpH) {
    // Multi-page turn: open cleanly at the first line of the new turn.
    _scrollY = std::min(maxScroll, turnStartY);
  } else {
    // Short turn: keep prior halftoned history visible above while bottom-pinning cleanly.
    _scrollY = std::min(maxScroll, bottomPinned);
  }
}

void StoryPlayer::selectChoice(const dsn_device_info& dev, size_t idx, bool fromInlineLink) {
  if (idx >= _choices.size()) return;

  const uint32_t t0 = PerfLog::nowSec();
  PerfLog::logf("CHOOSE idx=%u inline=%d text='%.40s'", static_cast<unsigned>(idx),
                fromInlineLink ? 1 : 0, _choices[idx].rawText.c_str());

  // 1. Immediate visual acknowledgment before stepping Ink / laying out.
  if (fromInlineLink) {
    flashInlineLinkActivation(dev, idx);
  } else {
    flashChoiceActivation(dev, idx);
  }

  // 2. Auto-checkpoint (opt-in via @autocheckpoint / FLAG_AUTO_CHECKPOINT):
  //    snapshot BEFORE marking history old and BEFORE runner.choose() so
  //    rewinding returns to this exact decision screen with choices visible.
  if (_autoCheckpoint) {
    recordCheckpoint("");
  }

  eenk::ChooseResult res = _runner.choose(idx);
  if (!res.ok) return;

  bool markOldInStep = true;
  if (res.hasCheckpointTag) {
    for (auto& p : _history) p.isOld = true;
    markOldInStep = false;
    recordCheckpoint(res.checkpointTitle);
  }

  // 3. Advance story, lay out new paragraphs, hide choices until reader scrolls
  //    past the new prose (matching native eenk), and push frame to e-ink FIRST.
  const size_t newParas = applyTurn(/*markPreviousOld=*/markOldInStep);
  rebuildLayout(dev);
  scrollToLatestTurn(dev, /*showChoices=*/newParas == 0);
  draw(dev);

  // 4. Persist ENK3 save (main progress + any new checkpoints) silently after refresh.
  saveProgress();
  PerfLog::logf("CHOOSE_DONE dt=%us", static_cast<unsigned>(PerfLog::nowSec() - t0));
  PerfLog::flush();
}

bool StoryPlayer::restoreCheckpointByIndex(const dsn_device_info& dev, size_t cpIdx) {
  const std::string cpTitle = (cpIdx < _saveStore.checkpoints().size())
                                  ? _saveStore.checkpoints()[cpIdx].title
                                  : std::string();
  std::vector<uint8_t> snap;
  std::vector<eenk::Paragraph> hist;
  if (!_saveStore.loadCheckpointAndPrune(cpIdx, _fsOps, snap, hist) ||
      !_runner.loadSnapshot(snap.data(), snap.size())) {
    PerfLog::logf("RESTORE_CP FAIL idx=%u", static_cast<unsigned>(cpIdx));
    PerfLog::flush();
    return false;
  }

  _history.clear();
  invalidateWrapCache();
  for (auto& p : hist) {
    _history.push_back(std::move(p));
    _wrappedHistory.emplace_back();
  }
  _pageHistory.clear();
  _selectedChoice = 0;

  // Step runner if it can_continue() (e.g. named # CHAPTER: <Title> or mid-turn
  // # CHECKPOINT); for decision-point checkpoints (@autocheckpoint), stepTurn()
  // emits 0 new paragraphs and simply collects the choices.
  const size_t addedParas =
      applyTurn(/*markPreviousOld=*/false, cpTitle.empty() ? nullptr : &cpTitle);
  rebuildLayout(dev);
  scrollToLatestTurn(dev, /*showChoices=*/addedParas == 0);

  saveProgress();
  PerfLog::logf("RESTORE_CP ok=1 idx=%u added_paras=%u hist=%u choices=%u cps=%u",
                static_cast<unsigned>(cpIdx), static_cast<unsigned>(addedParas),
                static_cast<unsigned>(_history.size()),
                static_cast<unsigned>(_choices.size()),
                static_cast<unsigned>(_saveStore.checkpoints().size()));
  PerfLog::flush();
  return true;
}

bool StoryPlayer::runChapterPicker(const dsn_device_info& dev, neu::ModalBounds& bounds) {
  std::vector<std::pair<size_t, std::string>> items;
  _saveStore.namedCheckpoints(items);
  if (items.empty()) return false;

  // Match native eenk: start focused on the most recent chapter.
  int sel = static_cast<int>(items.size()) - 1;
  const int w = dev.width;
  const int availH = dev.height - static_cast<int>(dev.hint_height);
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int hdrH = bodyH + 24;
  const int baseW = std::min(w - kMarginX * 2 - neu::kModalShadow, 400);
  const int rowH = std::max(54, bodyH + 22);
  const int arrowRowH = 34;

  const int maxModalH = std::max(hdrH + rowH + neu::kModalBorder,
                                 (availH - 24 - neu::kModalShadow) & ~1);
  const int maxBodyH = std::max(rowH, maxModalH - hdrH - neu::kModalBorder);
  int rowsPerPage = std::max(1, maxBodyH / rowH);
  if (static_cast<int>(items.size()) > rowsPerPage) {
    // Reserve space for internal up/down page arrows when paginated.
    rowsPerPage = std::max(1, (maxBodyH - arrowRowH * 2) / rowH);
  }
  rowsPerPage = std::min(rowsPerPage, 7);
  const int totalPages = (static_cast<int>(items.size()) + rowsPerPage - 1) / rowsPerPage;

  neu::ModalRect modal{};
  RectHit upArrowHit{0, 0, 0, 0};
  RectHit downArrowHit{0, 0, 0, 0};
  int listStartY = 0;

  auto drawPicker = [&]() {
    const int pageIdx = sel / rowsPerPage;
    const int pageStart = pageIdx * rowsPerPage;
    const int pageEnd = std::min(static_cast<int>(items.size()), pageStart + rowsPerPage);
    const int visibleCount = pageEnd - pageStart;
    const bool hasPrev = (pageIdx > 0);
    const bool hasNext = (pageIdx + 1 < totalPages);
    const int contentH = visibleCount * rowH + (hasPrev ? arrowRowH : 0) + (hasNext ? arrowRowH : 0);

    char pg[32] = {};
    if (totalPages > 1) {
      std::snprintf(pg, sizeof(pg), "%d / %d", pageIdx + 1, totalPages);
    }

    modal = neu::drawCenteredModalFrame(dev, baseW, contentH, bounds,
                                        i18n::tr(StrId::STORY_MENU_REWIND_TO),
                                        totalPages > 1 ? pg : nullptr);

    int currY = modal.innerY;
    upArrowHit = {0, 0, 0, 0};
    downArrowHit = {0, 0, 0, 0};

    if (hasPrev) {
      upArrowHit = {modal.innerX, currY, modal.innerW, arrowRowH};
      neu::drawUpTriangle(modal.innerX + modal.innerW / 2, currY + (arrowRowH - 7) / 2);
      currY += arrowRowH;
    }

    listStartY = currY;
    for (int i = pageStart; i < pageEnd; ++i) {
      const int y = currY;
      const bool isSel = (i == sel);
      if (isSel) {
        dsn_fill(modal.innerX, y, modal.innerW, rowH, DSN_BLACK);
        neu::drawRightTriangle(modal.innerX + 12, y + rowH / 2, DSN_WHITE);
      }
      drawTextClamped(modal.innerX + 32, y, modal.innerW - 44, rowH,
                      items[static_cast<size_t>(i)].second,
                      DSN_FONT_BODY, DSN_ALIGN_LEFT,
                      isSel ? (DSN_TEXT_BOLD | DSN_TEXT_INVERTED) : 0);
      currY += rowH;
    }

    if (hasNext) {
      downArrowHit = {modal.innerX, currY, modal.innerW, arrowRowH};
      neu::drawDownTriangle(modal.innerX + modal.innerW / 2, currY + (arrowRowH - 7) / 2);
    }

    const char* hints = i18n::tr(StrId::HINT_CHAPTERS);
    dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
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
    } else if (type == DSN_EV_SWIPE_DOWN || type == DSN_EV_SWIPE_RIGHT) {
      const int pageIdx = sel / rowsPerPage;
      if (pageIdx > 0) {
        sel = (pageIdx - 1) * rowsPerPage;
        drawPicker();
      }
    } else if (type == DSN_EV_SWIPE_UP || type == DSN_EV_SWIPE_LEFT) {
      const int pageIdx = sel / rowsPerPage;
      if (pageIdx + 1 < totalPages) {
        sel = (pageIdx + 1) * rowsPerPage;
        drawPicker();
      }
    } else if (type == DSN_EV_CONFIRM || type == DSN_EV_TAP) {
      int pick = sel;
      if (type == DSN_EV_TAP) {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        if (!modal.contains(tx, ty)) return false;
        const int pageIdx = sel / rowsPerPage;
        const int pageStart = pageIdx * rowsPerPage;
        const int pageEnd = std::min(static_cast<int>(items.size()), pageStart + rowsPerPage);
        if (upArrowHit.h > 0 &&
            hitContains(tx, ty, upArrowHit.x, upArrowHit.y, upArrowHit.w, upArrowHit.h)) {
          sel = (pageIdx - 1) * rowsPerPage;
          drawPicker();
          continue;
        }
        if (downArrowHit.h > 0 &&
            hitContains(tx, ty, downArrowHit.x, downArrowHit.y, downArrowHit.w, downArrowHit.h)) {
          sel = (pageIdx + 1) * rowsPerPage;
          drawPicker();
          continue;
        }
        pick = -1;
        for (int i = pageStart; i < pageEnd; ++i) {
          const int y = listStartY + (i - pageStart) * rowH;
          if (ty >= y && ty < y + rowH) {
            pick = i;
            break;
          }
        }
        if (pick < 0) continue;
        sel = pick;
      }

      const auto& chosenItem = items[static_cast<size_t>(pick)];
      const std::string msg =
          i18n::format(i18n::tr(StrId::CONFIRM_REWIND_TO_FMT), chosenItem.second.c_str());
      if (!neu::runConfirmDialog(dev, i18n::tr(StrId::CONFIRM_REWIND_TITLE), msg,
                                 i18n::tr(StrId::BTN_REWIND), bounds)) {
        drawPicker();
        continue;
      }
      if (restoreCheckpointByIndex(dev, chosenItem.first)) {
        return true;
      }
      drawPicker();
    }
  }
}

// Returns true if the player should exit back to the Library.
bool StoryPlayer::runStoryMenu(const dsn_device_info& dev) {
  enum class MenuAction {
    Resume,
    RewindLast,
    RewindNamed,
    Settings,
    Restart,
    BackToLibrary,
  };

  std::vector<std::string> options;
  std::vector<MenuAction> actions;
  auto addOption = [&](StrId id, MenuAction act) {
    options.emplace_back(i18n::tr(id));
    actions.push_back(act);
  };

  addOption(StrId::STORY_MENU_RESUME, MenuAction::Resume);
  if (_saveStore.hasUnnamedCheckpoint()) {
    addOption(StrId::STORY_MENU_REWIND_LAST, MenuAction::RewindLast);
  }
  if (_saveStore.hasNamedCheckpoints()) {
    addOption(StrId::STORY_MENU_REWIND_TO, MenuAction::RewindNamed);
  }
  addOption(StrId::STORY_MENU_RESTART, MenuAction::Restart);
  if (_settings) {
    addOption(StrId::STORY_MENU_SETTINGS, MenuAction::Settings);
  }
  addOption(StrId::STORY_MENU_BACK_TO_LIB, MenuAction::BackToLibrary);

  int sel = 0;
  const int w = dev.width;
  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int baseW = std::min(w - kMarginX * 2 - neu::kModalShadow, 400);
  const int rowH = std::max(54, bodyH + 22);
  const int contentH = static_cast<int>(options.size()) * rowH;

  // Monotone bounds shared across Story Menu -> Rewind to... / Settings / Confirm
  // so the centered modal never shrinks back over the halftoned story screen.
  // Top status bar shows the story title and battery widget while the menu is open.
  const std::string menuHeaderTitle = _meta.title[0] ? std::string(_meta.title) : std::string("eenk");
  neu::ModalBounds bounds{};
  bounds.topBarH = 8 + (bodyH + 16) + 1;
  bounds.topBarTitle = menuHeaderTitle.c_str();
  neu::ModalRect modal{};

  auto drawMenu = [&]() {
    modal = neu::drawCenteredModalFrame(dev, baseW, contentH, bounds,
                                        i18n::tr(StrId::STORY_MENU_TITLE));

    for (size_t i = 0; i < options.size(); ++i) {
      const int y = modal.innerY + static_cast<int>(i) * rowH;
      const bool isSel = (static_cast<int>(i) == sel);
      if (isSel) {
        dsn_fill(modal.innerX, y, modal.innerW, rowH, DSN_BLACK);
        neu::drawRightTriangle(modal.innerX + 12, y + rowH / 2, DSN_WHITE);
      }
      drawTextClamped(modal.innerX + 32, y, modal.innerW - 44, rowH, options[i],
                      DSN_FONT_BODY, DSN_ALIGN_LEFT,
                      isSel ? (DSN_TEXT_BOLD | DSN_TEXT_INVERTED) : 0);
    }

    const char* hints = i18n::tr(StrId::HINT_STORY_MENU);
    dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    dsn_refresh();
  };

  drawMenu();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) {
      return false;
    }
    if (type == DSN_EV_PREV && sel > 0) {
      --sel;
      drawMenu();
    } else if (type == DSN_EV_NEXT && sel + 1 < static_cast<int>(options.size())) {
      ++sel;
      drawMenu();
    } else if (type == DSN_EV_CONFIRM || type == DSN_EV_TAP) {
      int pick = sel;
      if (type == DSN_EV_TAP) {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        if (!modal.contains(tx, ty)) {
          return false;
        }
        pick = -1;
        for (size_t i = 0; i < options.size(); ++i) {
          const int y = modal.innerY + static_cast<int>(i) * rowH;
          if (ty >= y && ty < y + rowH) {
            pick = static_cast<int>(i);
            break;
          }
        }
        if (pick < 0) continue;
        sel = pick;
      }

      switch (actions[static_cast<size_t>(pick)]) {
        case MenuAction::Resume:
          return false;

        case MenuAction::RewindLast: {
          if (neu::runConfirmDialog(
                  dev, i18n::tr(StrId::CONFIRM_REWIND_TITLE),
                  i18n::tr(StrId::CONFIRM_REWIND_LAST_MSG),
                  i18n::tr(StrId::BTN_REWIND), bounds)) {
            const int cpIdx = _saveStore.unnamedCheckpointIndex();
            if (cpIdx >= 0 && restoreCheckpointByIndex(dev, static_cast<size_t>(cpIdx))) {
              return false;
            }
          }
          drawMenu();
          break;
        }

        case MenuAction::RewindNamed:
          if (runChapterPicker(dev, bounds)) {
            return false;
          }
          drawMenu();
          break;

        case MenuAction::Settings:
          if (_settings && runSettingsModal(dev, *_settings, bounds, [&]() {
                loadStoryFont();
                invalidateWrapCache();
                rebuildLayout(dev);
                _scrollY = std::max(0, std::min(_scrollY, maxScrollY(dev)));
              })) {
            return false;  // Dismiss modal immediately so the new font is visible
          }
          drawMenu();
          break;

        case MenuAction::Restart:
          if (neu::runConfirmDialog(
                  dev, i18n::tr(StrId::CONFIRM_RESTART_TITLE),
                  i18n::tr(StrId::CONFIRM_RESTART_MSG),
                  i18n::tr(StrId::BTN_RESTART), bounds)) {
            _saveStore.clearAll(_fsOps);
            startFresh();
            rebuildLayout(dev);
            scrollToLatestTurn(dev, /*showChoices=*/false);
            return false;
          }
          drawMenu();
          break;

        case MenuAction::BackToLibrary:
          saveProgress();
          return true;
      }
    }
  }
}

bool StoryPlayer::run(const dsn_device_info& dev, const std::string& storyBinPath,
                      AppSettings& settings, bool isResume) {
  _settings = &settings;
  showLoadingScreen(dev, storyBinPath, isResume);

  if (!loadStory(storyBinPath)) {
    dsn_set_clip(0, 0, -1, -1);
    dsn_clear();
    const int bodyH = dsn_line_height(DSN_FONT_BODY);
    drawTextClamped(kMarginX, dev.height / 2 - bodyH, dev.width - kMarginX * 2, bodyH,
                    _errorMsg.empty() ? std::string(i18n::tr(StrId::STORY_ERR_OPEN)) : _errorMsg,
                    DSN_FONT_BODY, DSN_ALIGN_CENTER, DSN_TEXT_BOLD);
    dsn_refresh();
    dsn_wait_event();
    return false;
  }

  rebuildLayout(dev);
  scrollToLatestTurn(dev, /*showChoices=*/_loadedFromSave);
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
        if (_choicesRevealed && !sideways && !_choices.empty() &&
            _selectedChoice > 0 && isAnyChoiceVisible(dev)) {
          const int prevSel = _selectedChoice;
          --_selectedChoice;
          if (isSelectedChoiceVisible(dev)) {
            updateChoiceHighlight(dev, prevSel, _selectedChoice);
          } else {
            scrollToSelectedChoice(dev);
            draw(dev);
          }
        } else {
          pageBackward(dev);
          draw(dev);
        }
        break;

      case DSN_EV_NEXT:
        if (!_choicesRevealed) {
          pageForward(dev);
          draw(dev);
        } else if (sideways || _choices.empty() || !isAnyChoiceVisible(dev)) {
          pageForward(dev);
          draw(dev);
        } else if (_selectedChoice + 1 < static_cast<int>(_choices.size())) {
          const int prevSel = _selectedChoice;
          ++_selectedChoice;
          if (isSelectedChoiceVisible(dev)) {
            updateChoiceHighlight(dev, prevSel, _selectedChoice);
          } else {
            scrollToSelectedChoice(dev);
            draw(dev);
          }
        } else if (!isAllChoicesVisible(dev)) {
          pageForward(dev);
          draw(dev);
        }
        break;

      case DSN_EV_CONFIRM:
        if (!_choicesRevealed) {
          pageForward(dev);
          draw(dev);
        } else if (!_choices.empty()) {
          if (!isSelectedChoiceVisible(dev)) {
            // Jump back to choices cleanly without activating an off-screen option.
            scrollToChoices(dev);
            draw(dev);
          } else {
            selectChoice(dev, static_cast<size_t>(_selectedChoice));
          }
        } else if (!isAllChoicesVisible(dev)) {
          pageForward(dev);
          draw(dev);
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

        if (hitContains(tx, ty, _menuBtnRect.x, _menuBtnRect.y, _menuBtnRect.w, _menuBtnRect.h) ||
            (_choicesRevealed &&
             hitContains(tx, ty, _endMenuBtnRect.x, _endMenuBtnRect.y, _endMenuBtnRect.w, _endMenuBtnRect.h))) {
          if (runStoryMenu(dev)) return true;
          draw(dev);
          if (_needsSave) {
            saveProgress();
            PerfLog::flush();
            _needsSave = false;
          }
          break;
        }

        // Active underlined inline links in current-turn prose activate immediately on 1 tap,
        // even before the bottom choice list is revealed.
        if (!_choices.empty() && !_storyEnded) {
          const int inlineIdx = findInlineLinkAt(tx, ty);
          if (inlineIdx >= 0 && static_cast<size_t>(inlineIdx) < _choices.size()) {
            selectChoice(dev, static_cast<size_t>(inlineIdx), /*fromInlineLink=*/true);
            break;
          }
        }

        // Revealed choices take priority on tap.
        if (_choicesRevealed) {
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
        } else if (hitContains(tx, ty, _inlineIndicatorRect.x, _inlineIndicatorRect.y,
                               _inlineIndicatorRect.w, _inlineIndicatorRect.h)) {
          pageForward(dev);
          draw(dev);
          break;
        }

        // Tapping the bottom chevron strip always pages forward / reveals choices.
        const int vpBot = viewportBottom(dev);
        const int bottomLimit = static_cast<int>(dev.height) - static_cast<int>(dev.hint_height);
        if (ty >= vpBot && ty < bottomLimit) {
          if (!_choicesRevealed || !isAllChoicesVisible(dev)) {
            pageForward(dev);
            draw(dev);
          }
          break;
        }

        // Reading viewport tap: left third = previous page (if scrollable up),
        // right two-thirds (or anywhere when at scroll top with choices hidden) = next / reveal.
        if (ty >= viewportTop() && ty < vpBot) {
          if (tx < static_cast<int>(dev.width) / 3 && _scrollY > 0) {
            pageBackward(dev);
            draw(dev);
          } else if (!_choicesRevealed || !isAllChoicesVisible(dev)) {
            pageForward(dev);
            draw(dev);
          }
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
