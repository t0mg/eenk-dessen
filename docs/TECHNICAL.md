# Technical & Developer Guide

This document covers the architecture, hardware requirements, build system, testing, CI/release automation, and repository layout of `eenk-dessen`.

---

## Hardware & Runtime Requirements

- **PSRAM-equipped reader** (`"requires": ["psram"]`): Xteink X4 Pro, Xteink X4 Classic, Seeed reTerminal Sticky, BOOX Picco, EEGOREAD A4, etc.
  - Non-PSRAM ESP32-C3 boards (Xteink X3 / X4) cap `dessen` apps at 128 KB total RAM, which cannot hold `inkcpp` (~350 KB RV32IM binary) plus a story heap. Use the dedicated [eenk firmware](https://github.com/t0mg/eenk) on those devices.
- **`dessen`-enabled CrossPoint firmware** (`Settings → Connectivity → Plugins`): standard CrossPoint stable releases do not include `dessen` yet — build from CrossPoint's [`develop` branch](https://github.com/crosspoint-reader/crosspoint-reader/tree/develop) (or use a `dessen`-enabled build).
- Compiled to **100% pure uncompressed RV32IM** (`DVM_RVC=0` compatible, no RVC/RV32F/RV32A/CSR/FENCE.I), verified automatically on every build by [`tools/verify_isa.py`](../tools/verify_isa.py).

---

## Design & Integration Guidelines

`eenk-dessen` is intentionally built to abide by both upstream ecosystem standards so it feels native on the reader and integrates cleanly into CrossPoint's community distribution:

- **[`dessen` App Design Guidelines](https://github.com/Free-Ink/dessen/blob/main/docs/writing-apps.md#screen-standards)** (and [`drawing-icons.md`](https://github.com/Free-Ink/dessen/blob/main/docs/drawing-icons.md)):
  - Preserves a visible way out on every screen (back arrow / `dsn_back_button`), consistent top-bar navigation, and full parity across button-only, touch-only, and hybrid devices.
  - Adapts `eenk`'s neubrutalist high-contrast monochrome visual identity to `dessen`'s e-ink screen standards, refresh constraints, firmware lifecycle events (sleep/wake auto-resume, `DSN_ERR_CANCELLED` handling), and board capability gating (`"requires": ["psram"]`).
- **[CrossPoint Community Plugin Hub Guidelines](https://github.com/crosspoint-reader/crosspoint-plugin-hub/blob/main/PLUGIN_HUB_CONTRACT.md)** (and [`BUILD_AND_PUBLISH_EXTENSIONS.md`](https://github.com/crosspoint-reader/crosspoint-plugin-hub/blob/main/docs/BUILD_AND_PUBLISH_EXTENSIONS.md)):
  - Follows the standalone direct-child `eenk.crosspoint-plugin/` payload contract (`name`, `MAJOR.MINOR.PATCH` `version`, explicit FAT-safe `files` allowlist, `compatibility` metadata, installable `README.md`, and on-device `DETAILS.md`), enforced in CI by [`tools/check_hub_contract.py`](../tools/check_hub_contract.py).
  - Remains installation-path agnostic (`dsn_fs_app_dir()` on-device; `api.dir` / `api.pluginFile()` in `plugin.js`), styles its `/files` WebUI panel with CrossPoint's native theme tokens, uses only documented firmware/WebUI APIs, and preserves user saves and preferences across in-place plugin updates.

---

## Architecture & Implementation Details

### Ink Runtime (`EenkCore` + `inkcpp`)

- Runs [`EenkCore`](https://github.com/t0mg/eenk) and [`inkcpp`](https://github.com/t0mg/inkcpp) (`-DINKCPP_NO_STD -DINKCPP_NO_RTTI -DINKCPP_NO_EXCEPTIONS`) inside the `dessen` RV32IM sandbox using a freestanding C++ runtime (`src/runtime/crt0.S`, `app.ld`, `syscalls.cpp`).
- Two-step choice reveal ensures long turns always open at line 1 and wait for the reader to page to the end of the narrative before revealing choices.

### Z-Machine Runtime (`EenkZCore` + `src/ZStoryPlayer.cpp`)

- Runs [`EenkZCore`](https://github.com/t0mg/eenk) (`EenkZMachine`, `EenkZBlorb`, `EenkZQuetzal`, `EenkZLexicon`, `EenkZSession`) for Z-machine v1–v5, v7–v8, and Z-Blorb (`.zblorb`/`.zlb`) parser stories on touch-capable PSRAM devices (buttons-only boards show a clean touch-required modal).
- Features an e-ink touch control deck (`MOVE` 3×3 compass, `ACT`, `WORDS`, `HIST`), tappable dictionary words in narrative prose, grammar-aware Smart Strip pills, automatic story-language detection (EN/FR/DE/ES/IT), streaming Blorb `IFmd` metadata + cached 1-bit `Fspc` covers, and per-turn Quetzal 1.4 saves with auto-undo.

### Custom `.epdfont` & CrossPoint `.cpfont` Rich-Text Blitter (`src/EpdFontBlitter.cpp`)

- Resolves per-story `.epdfont` families (`regular`, `-bold`, `-italic`, `-bolditalic`) from the story directory, `/fonts/`, or `<appDir>/fonts/`.
- Automatically reads CrossPoint's `/.crosspoint/settings.json` (`sdFontFamilyName` + `fontSize`, including legacy migration) and streams the matching multi-style CrossPoint **`.cpfont` v4** file directly from `/.fonts/<family>/` or `/fonts/<family>/` via `dsn_fs_read_at()` (preloading intervals + printable ASCII in batched reads and faulting non-ASCII glyphs on demand so even multi-MB fonts stay under ~50 KB RAM).
- Ships bundled **Literata** serif families (`serif`, `serif-small` in regular, bold, and italic) alongside CrossPoint's native UI font (`Small` / `Medium` / `Large`) and forward-compatible `DSN_FONT_READER` + `DSN_TEXT_ITALIC` support, with synthetic bold/italic fallbacks.
- Unpacks 1-bit and 2-bit antialiased glyphs into row-aligned 1-bit bitmaps and composites whole lines into a compact strip buffer blitted via a single `dsn_bitmap()` call per line.
- Dims previous turns using a 1-bit halftone mask without horizontal separator clutter on `.epdfont` and `.cpfont` fonts.

### `.media` (ENKM) Strip Renderer (`src/MediaRenderer.cpp`)

- Streams 1-bit dithered story illustrations inline in 2 KB strips via `dsn_fs_read_at()` + `dsn_bitmap()`.
- Renders full-screen `@cover` splash screens during story load/resume and 1-bit `@thumbnail` covers in the Story Library.

### Saves, Checkpoints & Sleep Auto-Resume (`src/DessenFs.cpp`, `src/StoryPlayer.cpp`)

- Persists ENK3 saves (`save-<slug>.sav`), `settings.ini`, and `active_story` flat inside `dsn_fs_app_dir()`, requiring only stock `dessen` storage syscalls (`fs_read_at`, `fs_write`, `fs_delete`).
- Leaving the app via sleep keeps `active_story` intact so waking resumes directly into the story with its `@cover` splash; exiting via Back clears `active_story` and returns to the Library.
- Supports `# CHAPTER` bookmarks and `@autocheckpoint` pre-choice snapshots (`Rewind to last checkpoint` / `Rewind to...`), pruning downstream checkpoints chronologically on rewind.

### On-Device Built-in Story Catalog (`src/StoryCatalog.cpp`, `src/CatalogJson.cpp`, `src/EenkUnpacker.cpp`)

- Connects to Wi-Fi via `dsn_wifi_connect()` and fetches `catalog.json` via `dsn_net_request()`.
- Progressively fetches JPEG cover thumbnails, converts them to 1-bit via `dsn_image_convert()`, and persists them in a 24-slot LRU cache (`dsn_cache_get` / `dsn_cache_put`).
- Installs both loose-file catalog entries (`.bin`, `.media`, `.epdfont`) and `.eenk` ZIP archives (`STORE` + `DEFLATE` via `freeink-sdk`'s `miniz_impl.c`), using a 3-tier SD placement fallback (`/stories/<slug>/` → `/stories/<slug>.bin` → `<appDir>/<slug>.bin`) with collision-free save paths.

### Localization (`src/i18n/`, `plugin.js`)

- Queries CrossPoint's active language at startup via `dsn_locale()` (`"en"`, `"fr"`, with English fallback for unsupported locales or untranslated keys) using `constexpr`-validated string tables in `src/i18n/` (`StringIds.h`, `I18nTables.h`, `lang_en.cpp`, `lang_fr.cpp`), mirroring `eenk`'s runtime i18n architecture and reusing `utf8ToUpperInPlace()` from `deps/eenk/lib/Utf8`.
- `plugin.js` automatically follows the browser/document locale (`document.documentElement.lang` / `navigator.language`, EN + FR).

### CrossPoint WebUI Story Manager (`eenk.crosspoint-plugin/plugin.js`)

- Mounts inside CrossPoint's File Manager (`/files`) via `"mount": "files"`.
- Unpacks `.eenk` ZIP packages (`STORE` + `DEFLATE`) in the browser, validates the 128-byte `StoryMetadata` header, and uploads files to `/stories/<slug>/`.
- Merges installed SD stories with the online catalog into unified **Installed / Catalog / All** views, greedily scans `.bin` headers and `.media` covers (cached in `localStorage`), downloads `.sav` backups via `api.pluginFile()`, and supports recursive folder removal.

---

## Controls Reference

| Context | Buttons | Touch |
|---|---|---|
| **Library / Catalog** | `PREV`/`NEXT` move selection · `SIDEWAYS` page turn · `CONFIRM` open · long-press `CONFIRM` open Menu · `BACK` exit | Tap card to open · tap `←` to go back · tap `≡` for Menu · vertical/horizontal swipe to page |
| **Story Player** | `NEXT`/`PREV` or `SIDEWAYS` scroll pages or move between choices · `CONFIRM` reveal choices / select choice · long-press `CONFIRM` Story Menu · `BACK` save & return to Library | Tap right/left or swipe to turn pages · tap choice to select · tap `≡` for Story Menu · tap `←` to return to Library |
| **Modals** | `PREV`/`NEXT` move selection · `CONFIRM` activate/toggle · `BACK` close | Tap row to activate/toggle · tap `←` or outside modal to close |

---

## Building, Testing & Screenshots

### Prerequisites

- RISC-V bare-metal GCC (`riscv32-esp-elf-g++` 14.x from PlatformIO — auto-detected by `Makefile` — or `riscv32-unknown-elf-g++` via `RISCV_PREFIX=...` / `TOOLCHAIN_BIN=...`).
- Host C++17 compiler, `make`, `python3`, `libssl-dev`, and `zlib1g-dev` (for the desktop `dessen` runner and ISA/contract verifiers).
- Optional: `node` (for `test/test_plugin.js` WebUI tests).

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
| `make` (default) | 1 MiB (`1048576`) | ~466 KB (pure RV32IM, `-msave-restore`) | Matches `dessen`'s desktop runner (`host/Session.cpp`) |
| `make device` | 4 MiB (`4194304`) | ~466 KB + 332 KB bundled fonts + 106 KB `plugin.js` | Matches CrossPoint's `BOARD_HAS_PSRAM` cap (`DessenAppActivity.h`) |

### Golden Screenshots

`make screenshots` runs [`tools/gen_screenshots.sh`](../tools/gen_screenshots.sh) against the desktop `dessen` runner (`480x800`, using offline sample stories and `catalog.json` from `deps/eenk/docs/` plus bundled fixtures in `test/fixtures/`) and regenerates all 14 e-ink PNGs in [`docs/screenshots/`](screenshots/) while preserving `webui_story_manager.png`.

After UI changes, run `make screenshots` and check `git diff docs/screenshots/` to verify visual changes.

---

## CI, Releases & CrossPoint Plugin Hub

- **[`.github/workflows/ci.yml`](../.github/workflows/ci.yml):** Runs on every push to `main` and PR using pinned Espressif `riscv32-esp-elf-14.2.0_20251107` (cached). Runs `make test`, `make device`, and `gen_screenshots.sh`, and uploads `eenk-plugin-sd` and `eenk-screenshots` artifacts.
- **[`.github/workflows/release.yml`](../.github/workflows/release.yml):** Triggered via `workflow_dispatch` (bumps `manifest.json`, rebuilds `eenk.crosspoint-plugin/app.bin`, runs `make device test`, commits & tags `v<version>`, packages `eenk-<version>.zip` + `.sha256`, and creates the GitHub Release) or via a `vMAJOR.MINOR.PATCH` tag push (verifies manifest/tag sync and committed payload before publishing).
- **[`tools/check_hub_contract.py`](../tools/check_hub_contract.py):** Validates `eenk.crosspoint-plugin/` locally and in CI against the [CrossPoint Plugin Hub contract](https://github.com/crosspoint-reader/crosspoint-plugin-hub/blob/main/PLUGIN_HUB_CONTRACT.md).

---

## Repository Layout

```text
├── .github/
│   └── workflows/              # CI build/test & automated GitHub Release workflows
├── LICENSE                     # MIT License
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
│   ├── TECHNICAL.md            # This technical & developer guide
│   └── screenshots/            # Generated e-ink golden screenshots + WebUI capture
├── src/
│   ├── i18n/                   # Runtime EN/FR UI string tables (dsn_locale(), constexpr checks)
│   ├── runtime/                # app.ld, crt0.S, freestanding C++/_sbrk/newlib shims
│   ├── AppSettings.cpp/.h      # Persistent settings.ini (Use story font, Default font, Font size)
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
