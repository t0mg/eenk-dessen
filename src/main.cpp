// eenk-dessen: Ink interactive fiction player for the dessen RV32IM sandbox.

#include <cstring>
#include <memory>

#include "PerfLog.h"
#include "StoryLibrary.h"
#include "StoryPlayer.h"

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

  eenk_dsn::PerfLog::init();
  eenk_dsn::PerfLog::logf("DEVICE %ux%u touch=%u btns=%u psram=%u hintH=%u",
                          static_cast<unsigned>(dev.width), static_cast<unsigned>(dev.height),
                          static_cast<unsigned>(dev.has_touch),
                          static_cast<unsigned>(dev.has_buttons),
                          static_cast<unsigned>(dev.has_psram),
                          static_cast<unsigned>(dev.hint_height));

  eenk_dsn::StoryLibrary library;
  int lastSelection = 0;

  for (;;) {
    int chosen = library.run(dev, lastSelection);
    if (chosen < 0) {
      eenk_dsn::PerfLog::logf("=== session exit ===");
      eenk_dsn::PerfLog::flush();
      return 0;
    }

    lastSelection = chosen;
    const std::string storyPath = library.entries()[static_cast<size_t>(chosen)].binPath;

    // Heap-allocate StoryPlayer so it stays off the stack and releases all story,
    // font, and runner memory immediately upon returning to the library screen.
    {
      auto player = std::make_unique<eenk_dsn::StoryPlayer>();
      player->run(dev, storyPath);
    }
    eenk_dsn::PerfLog::flush();
  }
}
