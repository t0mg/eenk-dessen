# eenk-dessen

An [Ink](https://www.inklestudios.com/ink/) interactive fiction player for e-paper readers running [CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader) with the [dessen](https://github.com/Free-Ink/dessen) RV32IM sandbox runtime.

Built on [`EenkCore`](https://github.com/t0mg/eenk) and [`inkcpp`](https://github.com/t0mg/inkcpp), compiled to pure uncompressed **RV32IM** (`DVM_RVC=0` compatible).

## Requirements

- **PSRAM-equipped reader** (`"requires": ["psram"]`): Xteink X4 Pro, Xteink X4 Classic, BOOX Picco, EEGOREAD A4, etc.
  - Non-PSRAM ESP32-C3 boards (X3/X4) cap `dessen` apps at 128 KB total RAM, which cannot hold `inkcpp` (~195 KB RV32IM) plus a story buffer; use the native [eenk](https://github.com/t0mg/eenk) firmware on those devices.
- CrossPoint firmware built with `-DCROSSPOINT_DESSEN_APPS=1`.
- Compiled `.bin` Ink stories (plus optional `.epdfont` and `.media` sidecars) in `/stories/` on the SD card.

## Features

- **Full Ink runtime (`inkcpp` + `EenkCore`)** running inside the `dessen` RV32IM sandbox.
- **Custom `.epdfont` rich-text blitter** (`src/EpdFontBlitter.cpp`):
  - Loads story-specific `.epdfont` families (`regular`, `-bold`, `-italic`, `-bolditalic`) from the story folder, `/fonts/`, or `<appDir>/default.epdfont`, with automatic synthetic bold/italic fallbacks and native firmware font fallback.
  - Pre-unpacks 2-bit antialiased glyphs to row-aligned 1-bit bitmaps at load time and composites whole lines into a 2.4 KB strip buffer blitted via one `dsn_bitmap()` call per line.
- **Inline `.media` (ENKM) 1-bit illustrations** (`src/MediaRenderer.cpp`) streamed in 2 KB strips via `dsn_fs_read_at()` + `dsn_bitmap()`.
- **ENK3 save games & checkpoints** (`EenkSave` + `src/DessenFs.cpp`):
  - Stored flat in `dsn_fs_app_dir()` (`save-<slug>.sav`) — works with stock `dessen` storage calls (`fs_read_at`, `fs_write`, `fs_delete`) without needing `fs_mkdir` or `fs_rename`.
- **Touch + physical button navigation**:
  - Works on touch-only, button-only, and hybrid devices (`PREV`/`NEXT`, `SIDEWAYS` page turns, `CONFIRM`, `CONFIRM` long-press / top-right tap for Story Menu, swipes, and `dsn_back_button`).

## Building & Testing

```sh
# Clone with submodules
git clone --recurse-submodules <repo-url>
cd eenk-dessen

# Build 1 MiB desktop-runner image + verify 100% pure RV32IM + run smoke tests
make test

# Build & stage 4 MiB PSRAM plugin bundle for CrossPoint SD card (/plugins/eenk/)
make device
```

Copy `build/sd/plugins/eenk/` (`app.bin` + `manifest.json`) to `/plugins/eenk/` on your reader's SD card.

### Memory Budget

| Build Target | `APP_MEM` | Purpose |
|---|---|---|
| `make` (default) | 1 MiB (`1048576`) | Matches `dessen`'s desktop runner (`host/Session.cpp`) |
| `make device` | 4 MiB (`4194304`) | Matches CrossPoint's `BOARD_HAS_PSRAM` cap (`DessenAppActivity.h`) |

## Repository Layout

```
├── Makefile
├── manifest.json            # Plugin metadata ("requires": ["psram"])
├── deps/
│   ├── dessen/              # Free-Ink/dessen (SDK + desktop runner)
│   ├── freeink-sdk/         # Free-Ink/freeink-sdk (UI target for desktop runner)
│   ├── eenk/                # t0mg/eenk (EenkCore + Utf8)
│   └── inkcpp/              # t0mg/inkcpp (eenk-patches branch)
├── src/
│   ├── runtime/             # app.ld, crt0.S, freestanding C++/_sbrk/newlib shims
│   ├── DessenFs.cpp/.h      # EenkIo IReader/FileSystemOps over dsn_fs_*
│   ├── EpdFontBlitter.cpp/.h # .epdfont loader + 1-bit rich-text line compositor
│   ├── MediaRenderer.cpp/.h # ENKM .media strip renderer
│   ├── StoryLibrary.cpp/.h  # /stories/ scanner + library browser
│   ├── StoryPlayer.cpp/.h   # Interactive fiction player + Story Menu + Checkpoints
│   └── main.cpp             # Entry point
├── tools/
│   └── verify_isa.py        # Verifies 100% pure RV32IM instructions in ELF
└── test/
    └── run_tests.sh         # End-to-end tests + PNG snapshots in desktop runner
```
