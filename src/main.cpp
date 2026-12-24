// eenk-dessen: Ink interactive fiction player for the dessen RV32IM sandbox.

#include <cstring>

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

  eenk_dsn::StoryLibrary library;
  int lastSelection = 0;

  for (;;) {
    int chosen = library.run(dev, lastSelection);
    if (chosen < 0) return 0;

    lastSelection = chosen;
    const std::string storyPath = library.entries()[static_cast<size_t>(chosen)].binPath;

    // Scope StoryPlayer so its story buffer, fonts, and runner memory are
    // completely freed before returning to the library screen.
    {
      eenk_dsn::StoryPlayer player;
      player.run(dev, storyPath);
    }
  }
}
