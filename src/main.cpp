// eenk-dessen: Ink interactive fiction player for the dessen RV32IM sandbox.

#include <cstring>
#include <memory>

#include "AppSettings.h"
#include "DessenFs.h"
#include "PerfLog.h"
#include "StoryLibrary.h"
#include "StoryPlayer.h"
#include "ZStoryPlayer.h"
#include "i18n/I18n.h"

#include <eenk/EenkZBlorb.h>

extern "C" {
#include "dessen.h"
}

int main(void) {
  dsn_require(DSN_NEED_PSRAM);

  dsn_device_info dev{};
  dsn_device(&dev, sizeof(dev));
  if (dev.width == 0 || dev.height == 0) {
    dev.width = static_cast<uint16_t>(dsn_screen_width());
    dev.height = static_cast<uint16_t>(dsn_screen_height());
  }

  eenk_dsn::i18n::initFromHostLocale();

  eenk_dsn::PerfLog::init();
  eenk_dsn::PerfLog::logf("DEVICE %ux%u touch=%u btns=%u psram=%u hintH=%u",
                          static_cast<unsigned>(dev.width), static_cast<unsigned>(dev.height),
                          static_cast<unsigned>(dev.has_touch),
                          static_cast<unsigned>(dev.has_buttons),
                          static_cast<unsigned>(dev.has_psram),
                          static_cast<unsigned>(dev.hint_height));

  eenk_dsn::AppSettings settings;
  settings.load();

  // If the device went to sleep (power-cut) while reading a story, active_story
  // is still present -> jump straight back into that story on relaunch instead
  // of making the user re-find it in the library. Pressing Back clears it.
  std::string resumePath = eenk_dsn::loadActiveStory();
  if (!resumePath.empty()) {
    eenk_dsn::PerfLog::logf("AUTO_RESUME path=%s", resumePath.c_str());
    if (eenk::isZStoryFilename(resumePath.c_str())) {
      auto zplayer = std::make_unique<eenk_dsn::ZStoryPlayer>();
      zplayer->run(dev, resumePath, settings, /*isResume=*/true);
    } else {
      auto player = std::make_unique<eenk_dsn::StoryPlayer>();
      player->run(dev, resumePath, settings, /*isResume=*/true);
    }
    eenk_dsn::clearActiveStory();
    eenk_dsn::PerfLog::flush();
  }

  eenk_dsn::StoryLibrary library;
  int lastSelection = 0;

  for (;;) {
    int chosen = library.run(dev, settings, lastSelection);
    if (chosen < 0) {
      eenk_dsn::PerfLog::logf("=== session exit ===");
      eenk_dsn::PerfLog::flush();
      return 0;
    }

    lastSelection = chosen;
    const std::string storyPath = library.entries()[static_cast<size_t>(chosen)].binPath;
    eenk_dsn::saveActiveStory(storyPath);

    // Heap-allocate player so it stays off the stack and releases all story,
    // font, and runner memory immediately upon returning to the library screen.
    if (eenk::isZStoryFilename(storyPath.c_str())) {
      auto zplayer = std::make_unique<eenk_dsn::ZStoryPlayer>();
      zplayer->run(dev, storyPath, settings, /*isResume=*/false);
    } else {
      auto player = std::make_unique<eenk_dsn::StoryPlayer>();
      player->run(dev, storyPath, settings, /*isResume=*/false);
    }
    eenk_dsn::clearActiveStory();
    eenk_dsn::PerfLog::flush();
  }
}
