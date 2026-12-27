#include "SettingsModal.h"
#include "i18n/I18n.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

namespace {

void drawTextSingle(int x, int y, int w, int h, const char* s, int font, int align, int flags) {
  if (!s || !s[0] || w <= 0 || h <= 0) return;
  const int len = std::min(199, static_cast<int>(std::strlen(s)));
  dsn_text_box(x, y, w, h, s, len, font, align, 1, flags);
}

}  // namespace

bool runSettingsModal(const dsn_device_info& dev, AppSettings& settings,
                      neu::ModalBounds& bounds,
                      const std::function<void()>& onApply) {
  const bool hasSerif = AppSettings::hasSerifFont();
  const bool hasSerifLarge = AppSettings::hasSerifLargeFont();
  const bool hasReader = AppSettings::hasReaderFont();

  enum class SettingId {
    UseStoryFont,
    DefaultFont,
    FontSize,
  };

  auto buildIds = [&]() {
    std::vector<SettingId> out;
    out.push_back(SettingId::UseStoryFont);
    if (hasSerif || hasReader) {
      out.push_back(SettingId::DefaultFont);
    }
    if (settings.effectiveDefaultFont() != DefaultFont::Reader) {
      out.push_back(SettingId::FontSize);
    }
    return out;
  };

  std::vector<SettingId> ids = buildIds();

  const int bodyH = dsn_line_height(DSN_FONT_BODY);
  const int rowH = std::max(54, bodyH + 22);
  const int baseW = std::min(static_cast<int>(dev.width) - neu::kGutter * 2 - neu::kModalShadow, 400);

  const AppSettings initial = settings;
  int sel = 0;
  neu::ModalRect modal{};

  auto drawModal = [&]() {
    ids = buildIds();
    if (sel >= static_cast<int>(ids.size())) sel = std::max(0, static_cast<int>(ids.size()) - 1);
    const int contentH = static_cast<int>(ids.size()) * rowH;
    modal = neu::drawCenteredModalFrame(dev, baseW, contentH, bounds, i18n::tr(StrId::SET_TITLE));

    const DefaultFont effFont = settings.effectiveDefaultFont();
    for (size_t i = 0; i < ids.size(); ++i) {
      const int y = modal.innerY + static_cast<int>(i) * rowH;
      const bool isSel = (static_cast<int>(i) == sel);
      if (isSel) {
        dsn_fill(modal.innerX, y, modal.innerW, rowH, DSN_BLACK);
        neu::drawRightTriangle(modal.innerX + 12, y + rowH / 2, DSN_WHITE);
      }

      const char* label = "";
      const char* value = "";
      switch (ids[i]) {
        case SettingId::UseStoryFont:
          label = i18n::tr(StrId::SET_USE_STORY_FONT);
          value = settings.customFonts ? i18n::tr(StrId::SET_YES) : i18n::tr(StrId::SET_NO);
          break;
        case SettingId::DefaultFont:
          label = i18n::tr(StrId::SET_DEFAULT_FONT);
          if (effFont == DefaultFont::Reader) {
            value = i18n::tr(StrId::SET_FONT_READER);
          } else if (effFont == DefaultFont::Serif) {
            value = i18n::tr(StrId::SET_FONT_SERIF);
          } else {
            value = i18n::tr(StrId::SET_FONT_SANS);
          }
          break;
        case SettingId::FontSize: {
          label = i18n::tr(StrId::SET_FONT_SIZE);
          FontSize effSize = settings.fontSize;
          if (effFont == DefaultFont::Serif && !hasSerifLarge && effSize == FontSize::Large) {
            effSize = FontSize::Medium;
          }
          if (effSize == FontSize::Small) {
            value = i18n::tr(StrId::SET_SIZE_SMALL);
          } else if (effSize == FontSize::Large) {
            value = i18n::tr(StrId::SET_SIZE_LARGE);
          } else {
            value = i18n::tr(StrId::SET_SIZE_MEDIUM);
          }
          break;
        }
      }

      const int flags = isSel ? (DSN_TEXT_BOLD | DSN_TEXT_INVERTED) : 0;
      const int valFlags = DSN_TEXT_BOLD | (isSel ? DSN_TEXT_INVERTED : 0);
      const int valW = 112;
      drawTextSingle(modal.innerX + 32, y, modal.innerW - 44 - valW, rowH,
                     label, DSN_FONT_BODY, DSN_ALIGN_LEFT, flags);
      drawTextSingle(modal.innerX + modal.innerW - 14 - valW, y, valW, rowH,
                     value, DSN_FONT_BODY, DSN_ALIGN_RIGHT, valFlags);
    }

    const char* hints = i18n::tr(StrId::HINT_SETTINGS);
    dsn_button_hints(hints, static_cast<int>(std::strlen(hints)));
    dsn_refresh();
  };

  auto drawApplying = [&]() {
    const int contentH = static_cast<int>(ids.size()) * rowH;
    modal = neu::drawCenteredModalFrame(dev, baseW, contentH, bounds, i18n::tr(StrId::SET_TITLE));
    const int bodyAreaH = std::max(bodyH, (modal.y + modal.h - neu::kModalBorder) - modal.innerY);
    drawTextSingle(modal.innerX + 16, modal.innerY, modal.innerW - 32, bodyAreaH,
                   i18n::tr(StrId::SET_LOADING_FONT), DSN_FONT_BODY, DSN_ALIGN_CENTER, 0);
    dsn_refresh();
  };

  auto finish = [&]() -> bool {
    const bool modified =
        settings.customFonts != initial.customFonts ||
        settings.defaultFont != initial.defaultFont ||
        settings.fontSize != initial.fontSize;
    if (!modified) return false;
    settings.save();
    if (onApply) {
      drawApplying();
      onApply();
    }
    return true;
  };

  drawModal();
  for (;;) {
    const unsigned ev = dsn_wait_event();
    const unsigned type = DSN_EV_TYPE(ev);
    if (type == DSN_EV_BACK) return finish();

    if (type == DSN_EV_PREV && sel > 0) {
      --sel;
      drawModal();
    } else if (type == DSN_EV_NEXT && sel + 1 < static_cast<int>(ids.size())) {
      ++sel;
      drawModal();
    } else if (type == DSN_EV_CONFIRM || type == DSN_EV_TAP) {
      int pick = sel;
      if (type == DSN_EV_TAP) {
        const int tx = static_cast<int>(DSN_EV_X(ev));
        const int ty = static_cast<int>(DSN_EV_Y(ev));
        if (!modal.contains(tx, ty)) {
          return finish();  // Tapping halftoned backdrop exits and applies changes
        }
        pick = -1;
        for (size_t i = 0; i < ids.size(); ++i) {
          const int y = modal.innerY + static_cast<int>(i) * rowH;
          if (ty >= y && ty < y + rowH) {
            pick = static_cast<int>(i);
            break;
          }
        }
        if (pick < 0) continue;
        sel = pick;
      }

      switch (ids[static_cast<size_t>(pick)]) {
        case SettingId::UseStoryFont:
          settings.customFonts = !settings.customFonts;
          break;
        case SettingId::DefaultFont:
          if (hasReader) {
            if (settings.defaultFont == DefaultFont::Reader) {
              settings.defaultFont = DefaultFont::Sans;
            } else if (settings.defaultFont == DefaultFont::Sans) {
              settings.defaultFont = hasSerif ? DefaultFont::Serif : DefaultFont::Reader;
            } else {
              settings.defaultFont = DefaultFont::Reader;
            }
          } else {
            // Keep non-Serif as DefaultFont::Reader so upgrading firmware to a
            // DSN_FONT_READER host automatically follows CrossPoint's reader font.
            settings.defaultFont = (settings.defaultFont == DefaultFont::Serif)
                                       ? DefaultFont::Reader
                                       : DefaultFont::Serif;
          }
          break;
        case SettingId::FontSize: {
          const bool canLarge = (settings.effectiveDefaultFont() != DefaultFont::Serif) || hasSerifLarge;
          if (settings.fontSize == FontSize::Small) {
            settings.fontSize = FontSize::Medium;
          } else if (settings.fontSize == FontSize::Medium) {
            settings.fontSize = canLarge ? FontSize::Large : FontSize::Small;
          } else {
            settings.fontSize = FontSize::Small;
          }
          break;
        }
      }
      drawModal();
    }
  }
}

}  // namespace eenk_dsn
