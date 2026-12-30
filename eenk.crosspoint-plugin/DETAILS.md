# eenk — Interactive Fiction Player

Play **Ink** and **Z-machine** (`.z1`–`.z5`, `.z7`, `.z8`, `.zblorb`/`.zlb`) interactive fiction stories directly on your e-reader, complete with custom story typography, 1-bit dithered illustrations, save checkpoints, and a built-in Wi-Fi Story Catalog.

## Requirements

- **PSRAM-equipped e-reader** (such as Xteink X4 Pro, Xteink X4 Classic, Seeed reTerminal Sticky, BOOX Picco, or EEGOREAD A4) running CrossPoint firmware with Dessen app support.
- **Z-machine parser stories** require a touchscreen reader (such as Xteink X4 Pro or Seeed reTerminal Sticky); Ink stories work on both touch and buttons-only PSRAM readers.
- Non-PSRAM ESP32-C3 boards (Xteink X3 / X4) are not supported by the Dessen binary; use the standalone eenk firmware from https://t0mg.github.io/eenk/ instead.

## Features

- **Full Ink runtime** powered by `EenkCore` and `inkcpp`.
- **Z-machine interpreter (v1–v5, v7–v8 & Z-Blorb)** powered by `EenkZCore`: tappable prose words, grammar-aware smart suggestions, compass/actions/words/history touch deck, automatic story-language detection (EN/FR/DE/ES/IT), Treaty of Babel Blorb metadata & cover art, and Quetzal saves with auto-undo.
- **Custom fonts & bundled Literata serif**: renders story-specific `.epdfont` families with bold/italic styling, or falls back to bundled Literata serif or the native UI font.
- **Inline illustrations & covers**: displays 1-bit dithered `.media` artwork inline, full-screen `@cover` splash art while loading, and library cover thumbnails (including Blorb frontispiece covers).
- **Saves & checkpoints**: automatic ENK3 and Quetzal saves, sleep auto-resume, `# CHAPTER` bookmarks, and `@autocheckpoint` rewind.
- **Built-in Story Catalog**: browse and install free stories (including `.eenk` ZIP packages and Z-code stories) directly on your reader over Wi-Fi, with cached 1-bit cover thumbnails.
- **WebUI Story Manager**: adds an **eenk Story Manager** panel to CrossPoint's **File Manager** (`/files`) for dragging and dropping `.eenk` packages and Z-code/Z-Blorb files, browsing the catalog, and downloading `.sav` backups.

## Controls

- **Library & Catalog**: use `PREV`/`NEXT` or tap cards to select, `SIDEWAYS` or swipe to turn pages, long-press `CONFIRM` or tap the top-right menu icon for options, and `BACK` or the top-left arrow to return.
- **Story Player**: turn pages with `NEXT`/`PREV`, `SIDEWAYS`, taps, or swipes; press `CONFIRM` or tap a choice to advance; long-press `CONFIRM` or tap the top-right menu icon for the **Story Menu** (chapters, restart, font settings).

## Notes on Saves

- Updating or reinstalling eenk keeps your saved games (`save-*.sav`) and font preferences (`settings.ini`) intact.
- Uninstalling removes the plugin directory, so download any `.sav` files you want to keep from the WebUI Story Manager first.

Project website and authoring tools: https://t0mg.github.io/eenk/
