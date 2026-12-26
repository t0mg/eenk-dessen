# eenk-dessen

An [Ink](https://www.inklestudios.com/ink/) interactive fiction player and story manager plugin for e-paper readers running [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) with the [dessen](https://github.com/Free-Ink/dessen) RV32IM sandbox runtime.

Built on [`EenkCore`](https://github.com/t0mg/eenk) and [`inkcpp`](https://github.com/t0mg/inkcpp), compiled to pure uncompressed **RV32IM** (`DVM_RVC=0` compatible), and paired with a CrossPoint WebUI extension (`plugin.js`) for managing `.eenk` story packages and saves from any browser.

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/library.png" alt="Story Library" width="240" /><br /><sub><b>Story Library</b></sub></td>
    <td align="center"><img src="docs/screenshots/reader_intercept.png" alt="The Intercept with SpecialElite custom font and inline 1-bit illustration" width="240" /><br /><sub><b>Custom Fonts &amp; Inline Art</b></sub></td>
    <td align="center"><img src="docs/screenshots/reader_psyphon.png" alt="PSYPHON with Quantico custom font, italics, and halftoned turn history" width="240" /><br /><sub><b>Rich Text &amp; Halftoned History</b></sub></td>
  </tr>
</table>

---

## Requirements

- **PSRAM-equipped reader** (`"requires": ["psram"]`): Xteink X4 Pro, Xteink X4 Classic, Seeed reTerminal Sticky, BOOX Picco, EEGOREAD A4, etc.
  - Non-PSRAM ESP32-C3 devices (Xteink X3 / X4) cap `dessen` apps at 128 KB RAM, which cannot hold `inkcpp` (~344 KB RV32IM binary) plus a story heap; use the dedicated [eenk firmware](https://github.com/t0mg/eenk) on those boards.
- **CrossPoint firmware** with `dessen` plugin support enabled (`Settings → Connectivity → Plugins`).

---

## Features

### Interactive Fiction Reader

- **Full Ink runtime (`inkcpp` + `EenkCore`)** running inside the `dessen` RV32IM sandbox.
- **Custom `.epdfont` rich-text blitter** (`src/EpdFontBlitter.cpp`):
  - Loads story-specific `.epdfont` families (`regular`, `-bold`, `-italic`, `-bolditalic`) from the story folder, `/fonts/`, or `<appDir>/fonts/`.
  - Ships with bundled **Literata** serif fonts (`serif`, `serif-small` in regular, bold, and italic) alongside CrossPoint's native UI font, with automatic synthetic bold/italic fallbacks.
  - Pre-unpacks 2-bit antialiased glyphs into row-aligned 1-bit bitmaps at load time and composites whole lines into a compact strip buffer blitted via a single `dsn_bitmap()` call per line.
- **Inline `.media` (ENKM) illustrations & `@cover` splash** (`src/MediaRenderer.cpp`):
  - Streams 1-bit dithered story illustrations inline in 2 KB strips via `dsn_fs_read_at()` + `dsn_bitmap()`.
  - Displays full-screen `@cover` artwork while loading or resuming stories, and 1-bit `@thumbnail` covers in the Story Library.
- **Halftoned turn history & two-step choice reveal**:
  - Previous turns are dimmed with a 1-bit halftone mask (with no horizontal rule clutter on custom fonts), keeping the active turn visually distinct.
  - Long turns always open at line 1 and wait for you to scroll to the end before revealing choices.
- **Hybrid touch & physical button input**:
  - Works on touch-only, button-only, and hybrid devices (buttons, taps, swipes, and `dsn_back_button`).

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/reader_serif.png" alt="Love is like sinking into a pinpoint black hole in bundled Literata serif" width="240" /><br /><sub><b>Bundled Literata Serif &amp; Choices</b></sub></td>
    <td align="center"><img src="docs/screenshots/story_menu.png" alt="Centered neubrutalist Story Menu over halftoned reader backdrop with battery status bar" width="240" /><br /><sub><b>Story Menu &amp; Battery Status Bar</b></sub></td>
  </tr>
</table>

### Saves, Checkpoints & Settings

- **ENK3 auto-saves & sleep auto-resume** (`EenkSave` + `src/DessenFs.cpp`):
  - Progress is saved automatically in `dsn_fs_app_dir()` (`save-<slug>.sav`), requiring only stock `dessen` storage syscalls (`fs_read_at`, `fs_write`, `fs_delete`).
  - Exiting via sleep records `active_story` so waking up resumes straight back into your story; pressing Back returns cleanly to the Library.
- **Chapters & `@autocheckpoint` rewind**:
  - Supports `# CHAPTER` bookmarks and automatic pre-choice checkpoints (`Rewind to last checkpoint` and `Rewind to...` chapter picker), pruning downstream checkpoints on rewind.
- **Halftoned modals, Font Settings & Help** (`src/SettingsModal.cpp`, `src/HelpModal.cpp`):
  - Toggle **Use story font** (`Yes` / `No`) and **Default font** (`Sans` / `Serif`) live from the Story Menu or Library Menu.
  - Built-in **About & Help** screen with a scannable QR code linking to [t0mg.github.io/eenk](https://t0mg.github.io/eenk/).

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/checkpoints_rewind.png" alt="Chapter and checkpoint rewind picker" width="240" /><br /><sub><b>Chapter &amp; Checkpoint Rewind</b></sub></td>
    <td align="center"><img src="docs/screenshots/settings.png" alt="Font settings modal" width="240" /><br /><sub><b>Font Settings</b></sub></td>
    <td align="center"><img src="docs/screenshots/about_help.png" alt="About and Help modal with QR code" width="240" /><br /><sub><b>About &amp; Help (QR)</b></sub></td>
  </tr>
</table>

### Built-in Story Catalog (On-Device Wi-Fi)

- Browse and install free interactive fiction straight on your reader over Wi-Fi (`src/StoryCatalog.cpp`, `src/CatalogJson.cpp`, `src/EenkUnpacker.cpp`) — no computer required.
- Launch from the **Library Menu** (`≡ → Story Catalog`), or directly via the **`Browse Story Catalog`** call-to-action on an empty library.
- Fetches cover thumbnails progressively, converts them to 1-bit via `dsn_image_convert()`, and persists them in a 24-slot LRU cache (`dsn_cache_get`/`dsn_cache_put`) so repeat visits are instant.
- Installs both multi-file catalog stories (`.bin`, `.media`, `.epdfont`) and compressed `.eenk` ZIP packages (`STORE` + `DEFLATE` via `miniz`), with automatic 3-tier SD placement (`/stories/<slug>/` → `/stories/<slug>.bin` → `<appDir>/<slug>.bin`) and collision-free save paths.

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/library_empty.png" alt="Empty Story Library with Browse Story Catalog CTA" width="240" /><br /><sub><b>Empty-Library Onboarding</b></sub></td>
    <td align="center"><img src="docs/screenshots/catalog_list.png" alt="On-device Story Catalog with 1-bit cover thumbnails and Installed badge" width="240" /><br /><sub><b>Story Catalog (1-bit Covers)</b></sub></td>
    <td align="center"><img src="docs/screenshots/catalog_detail.png" alt="Story Details screen with cover, description, and Install Story button" width="240" /><br /><sub><b>Story Details &amp; Install</b></sub></td>
  </tr>
</table>

### CrossPoint WebUI Story Manager (`plugin.js`)

When your reader's Wi-Fi File Transfer server is running, `eenk` mounts a **Story Manager** panel directly inside CrossPoint's **File Manager** (`/files`) web interface (`"mount": "files"`):

- **Drag-and-drop `.eenk` uploader**: unpacks `.eenk` ZIP packages (STORE & DEFLATE) in the browser, validates the 128-byte `StoryMetadata` header, and uploads files cleanly into `/stories/<story>/`. Also supports uploading raw `.bin` + sidecar files.
- **Unified Installed / Catalog / All list**: merges installed SD stories with the online catalog, greedily scans `.bin` headers and `.media` covers (cached in `localStorage`), and renders decoded thumbnails.
- **One-click actions**: expand any entry to read its full description, install/reinstall from the catalog, download `.sav` save backups (`api.pluginFile`), or recursively remove installed story folders.

<p align="center">
  <img src="docs/screenshots/webui_story_manager.png" alt="eenk Story Manager mounted inside CrossPoint Reader's File Manager WebUI" width="420" />
</p>

---

## Installation

### 1. Copy the plugin to your SD card

Copy the contents of [`eenk.crosspoint-plugin/`](eenk.crosspoint-plugin/) (or run `make device` to rebuild `app.bin` and stage `build/sd/plugins/eenk/`) into `/plugins/eenk/` on your reader's MicroSD card:

```text
/plugins/eenk/
├── manifest.json
├── app.bin
├── plugin.js
├── README.md
├── DETAILS.md
└── fonts/
    ├── serif.epdfont
    ├── serif-bold.epdfont
    ├── serif-italic.epdfont
    ├── serif-small.epdfont
    ├── serif-small-bold.epdfont
    └── serif-small-italic.epdfont
```

### 2. Enable and launch in CrossPoint

1. On your reader, enable plugins under **Settings → Connectivity → Plugins**.
2. Open **Home → Plugins → eenk**.

### 3. Add stories

- **On the reader:** Open **Browse Story Catalog** (from an empty library or via **Menu → Story Catalog**) to download stories over Wi-Fi.
- **From a browser:** Start CrossPoint's File Transfer mode, open **File Manager**, and use the **eenk Story Manager** card to install from the catalog or drag-and-drop `.eenk` packages.
- **Manually on SD:** Copy compiled story folders (`.bin` plus optional `.media` and `.epdfont` sidecars) into `/stories/<story_name>/`.
- **Write or convert stories:** Use [eenky](https://github.com/t0mg/eenky) to author Ink stories or convert gamebooks into `.eenk` packages.

---

## Controls

| Context | Buttons | Touch |
|---|---|---|
| **Library / Catalog** | `PREV`/`NEXT` move selection · `SIDEWAYS` page turn · `CONFIRM` open · long-press `CONFIRM` open Menu · `BACK` exit | Tap card to open · tap `←` to go back · tap `≡` for Menu · vertical/horizontal swipe to page |
| **Story Player** | `NEXT`/`PREV` or `SIDEWAYS` scroll pages or move between choices · `CONFIRM` reveal choices / select choice · long-press `CONFIRM` Story Menu · `BACK` save & return to Library | Tap right/left or swipe to turn pages · tap choice to select · tap `≡` for Story Menu · tap `←` to return to Library |
| **Modals** | `PREV`/`NEXT` move selection · `CONFIRM` activate/toggle · `BACK` close | Tap row to activate/toggle · tap `←` or outside modal to close |

---

## Building, Testing & Screenshots

### Prerequisites

- RISC-V bare-metal GCC (`riscv32-esp-elf-g++` from PlatformIO — auto-detected by `Makefile` — or `riscv32-unknown-elf-g++` via `RISCV_PREFIX=...`).
- Host C++17 compiler + `make` + `python3` (for the desktop `dessen` runner and ISA verifier).
- Optional: `node` (for `test/test_plugin.js` WebUI unit tests).

### Commands

```sh
# Clone with all submodules (dessen, freeink-sdk, eenk, inkcpp)
git clone --recurse-submodules https://github.com/t0mg/eenk-dessen.git
cd eenk-dessen

# Build 1 MiB desktop-runner binary, verify 100% pure RV32IM, check Plugin Hub contract, and run all 11 tests
make test

# Build 4 MiB PSRAM app.bin into eenk.crosspoint-plugin/ & stage build/sd/plugins/eenk/
make device

# Validate eenk.crosspoint-plugin/ against the CrossPoint Plugin Hub publishing contract
make check-hub

# Regenerate all deterministic 480x800 e-ink screenshots in docs/screenshots/
make screenshots

# Inspect ELF section sizes and binary footprint
make size
```

### Memory Budget & Footprint

| Build Target | `APP_MEM` | Binary Size | Purpose |
|---|---|---|---|
| `make` (default) | 1 MiB (`1048576`) | ~344 KB (pure RV32IM) | Matches `dessen`'s desktop runner (`host/Session.cpp`) |
| `make device` | 4 MiB (`4194304`) | ~344 KB + 332 KB bundled fonts + 83 KB `plugin.js` | Matches CrossPoint's `BOARD_HAS_PSRAM` cap (`DessenAppActivity.h`) |

### Golden Screenshots

`make screenshots` runs [`tools/gen_screenshots.sh`](tools/gen_screenshots.sh) against the desktop `dessen` runner (`480x800`, offline sample stories and catalog fixture from `deps/eenk/docs/`) and regenerates all 11 e-ink PNGs in [`docs/screenshots/`](docs/screenshots/) (leaving `webui_story_manager.png` untouched).

After UI changes, run `make screenshots` and inspect `git diff docs/screenshots/` to verify visual regressions — the same workflow used for golden screenshots in the primary `eenk` repository.

---

## Repository Layout

```text
├── .github/
│   └── workflows/              # CI build/test & automated GitHub Release workflows
├── Makefile
├── eenk.crosspoint-plugin/     # CrossPoint Plugin Hub installable payload
│   ├── manifest.json           # Plugin metadata (name="eenk", mount="files", requires=["psram"])
│   ├── app.bin                 # Built 4 MiB PSRAM pure RV32IM binary (`make device`)
│   ├── plugin.js               # CrossPoint /files WebUI Story Manager extension
│   ├── README.md               # Concise installable plugin README
│   ├── DETAILS.md              # On-device Plugin Hub Details page
│   └── fonts/                  # Bundled Literata serif & serif-small .epdfont families
├── deps/
│   ├── dessen/                 # Free-Ink/dessen (RV32IM SDK + desktop runner)
│   ├── freeink-sdk/            # Free-Ink/freeink-sdk (miniz + desktop runner support)
│   ├── eenk/                   # t0mg/eenk (EenkCore, Utf8, sample stories & catalog fixture)
│   └── inkcpp/                 # t0mg/inkcpp (eenk-patches branch)
├── docs/
│   └── screenshots/            # Generated e-ink golden screenshots + WebUI capture
├── src/
│   ├── runtime/                # app.ld, crt0.S, freestanding C++/_sbrk/newlib shims
│   ├── AppSettings.cpp/.h      # Persistent settings.ini (Use story font, Default font)
│   ├── CatalogJson.cpp/.h      # Freestanding RFC 8259 catalog.json parser + HTML cleaner
│   ├── DessenFs.cpp/.h         # EenkIo IReader / FileSystemOps over dsn_fs_*
│   ├── EenkQr.h                # Pre-generated 29x29 QR code bitmap (https://t0mg.github.io/eenk/)
│   ├── EenkUnpacker.cpp/.h     # In-memory .eenk ZIP (STORE + DEFLATE) unpacker via miniz
│   ├── EpdFontBlitter.cpp/.h   # .epdfont loader + 1-bit rich-text line compositor
│   ├── HelpModal.cpp/.h        # About & Help halftoned modal with QR code
│   ├── MediaRenderer.cpp/.h    # ENKM .media 1-bit strip renderer (@cover, @thumbnail, inline)
│   ├── NeuUi.h                 # Neubrutalist UI primitives (cards, modals, halftone backdrop, battery)
│   ├── PerfLog.cpp/.h          # Optional timing/diagnostic log writer
│   ├── SettingsModal.cpp/.h    # Font settings modal
│   ├── StoryCatalog.cpp/.h     # On-device Wi-Fi Story Catalog + cached 1-bit covers + installer
│   ├── StoryLibrary.cpp/.h     # /stories/ + appDir scanner, Library browser & empty-state CTA
│   ├── StoryPlayer.cpp/.h      # Ink story player, Story Menu & Chapter/Checkpoint rewind
│   └── main.cpp                # Entry point & sleep auto-resume coordinator
├── tools/
│   ├── check_hub_contract.py   # Validates eenk.crosspoint-plugin/ against Plugin Hub rules
│   ├── export_builtin_fonts.py # Converts TTF fonts into bundled eenk.crosspoint-plugin/fonts/
│   ├── gen_qr.py               # Regenerates src/EenkQr.h from a URL
│   ├── gen_screenshots.sh      # Generates deterministic 480x800 screenshots in docs/screenshots/
│   └── verify_isa.py           # Asserts 100% pure 32-bit RV32IM instructions in ELF
└── test/
    ├── fixtures/               # Synthetic Ink stories for checkpoint & long-turn tests
    ├── run_tests.sh            # End-to-end RV32IM test suite in desktop runner
    └── test_plugin.js          # Node.js test suite for plugin.js (.eenk unpack, HTTP contract)
```

---

## Related Projects

- **[eenk](https://github.com/t0mg/eenk)** — Native ESP32 firmware and desktop simulator for Xteink e-readers.
- **[eenky](https://github.com/t0mg/eenky)** — Desktop Ink IDE, story converter, and `.eenk` packager.
- **[inkcpp](https://github.com/t0mg/inkcpp)** — C++ Ink runtime (`eenk-patches` branch).
- **[dessen](https://github.com/Free-Ink/dessen)** — Sandboxed RV32IM application runtime for e-paper devices.
- **[CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader)** — Open-source e-reader firmware hosting `dessen` plugins.
