# eenk for CrossPoint

**Play free interactive fiction stories on your e-reader.**

**eenk** brings [Ink](https://www.inklestudios.com/ink/) and **Z-machine** (`.z1`–`.z5`, `.z7`, `.z8`, `.zblorb`/`.zlb`) interactive fiction to e-paper readers running [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader). This project is a [dessen](https://github.com/Free-Ink/dessen) app port of the [standalone eenk firmware](https://github.com/t0mg/eenk).

> [!IMPORTANT]
> **Requirements**
> - **Dessen-enabled CrossPoint firmware:** Standard CrossPoint releases do not yet ship the experimental [dessen](https://github.com/Free-Ink/dessen) app runtime. Until it reaches a stable release, you need a firmware build from CrossPoint's [`develop` branch](https://github.com/crosspoint-reader/crosspoint-reader/tree/develop) (or another `dessen`-enabled CrossPoint build).
> - **PSRAM-equipped reader** (ESP32-S3 with PSRAM, 4 MiB app budget):
>   - **Supported:** Xteink X4 Pro, Xteink X4 Classic, Seeed Studio reTerminal Sticky, BOOX Picco, EEGOREAD A4, and other PSRAM-equipped CrossPoint devices.
>   - **Not supported as a plugin:** Non-PSRAM ESP32-C3 readers (**Xteink X3** and **Xteink X4**) — use the standalone [eenk firmware](https://github.com/t0mg/eenk) on those devices instead.

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/library.png" alt="Story Library" width="240" /><br /><sub><b>Story Library</b></sub></td>
    <td align="center"><img src="docs/screenshots/reader_intercept.png" alt="The Intercept with custom typewriter font and inline illustration" width="240" /><br /><sub><b>Custom Fonts &amp; Illustrations</b></sub></td>
    <td align="center"><img src="docs/screenshots/reader_psyphon.png" alt="PSYPHON with custom font, italics, and halftoned turn history" width="240" /><br /><sub><b>Rich Text &amp; Choices</b></sub></td>
  </tr>
</table>

---

## What is eenk?

[eenk](https://t0mg.github.io/eenk/) ([GitHub](https://github.com/t0mg/eenk)) is a free, open-source interactive fiction player built for e-ink screens. Instead of flashing a dedicated firmware, this **CrossPoint plugin** runs right alongside your ebooks — open it from **Home → Plugins**, play a few turns, and return to your library anytime.

## What you can do

- **Free & open source** — play interactive fiction tailored for e-ink, with story-specific typography, a built-in Literata serif option, 1-bit illustrations, and cover art.
- **Built-in Story Catalog** — browse and install free stories directly on your reader over Wi-Fi, with cover previews and no computer required.
- **CrossPoint File Manager integration** — manage your story collection from any browser in CrossPoint's **File Manager**: browse the catalog, drag-and-drop `.eenk` story packages, or download save backups.
- **Auto-save, sleep resume & chapters** — your place is saved automatically (even through sleep), and supported stories let you rewind to earlier chapters or checkpoints to explore different branches.
- **Buttons & touch** — works seamlessly on touch-only, button-only, and hybrid readers.

---

## Screenshots

### Reading, Menus & Checkpoints

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/reader_serif.png" alt="Bundled Literata serif reading view with choices" width="240" /><br /><sub><b>Literata Serif &amp; Choices</b></sub></td>
    <td align="center"><img src="docs/screenshots/story_menu.png" alt="Story Menu overlay with battery status bar" width="240" /><br /><sub><b>Story Menu</b></sub></td>
    <td align="center"><img src="docs/screenshots/checkpoints_rewind.png" alt="Chapter and checkpoint rewind picker" width="240" /><br /><sub><b>Chapter &amp; Checkpoint Rewind</b></sub></td>
  </tr>
</table>

### Z-Machine Parser Interactive Fiction

On touchscreen PSRAM readers, **eenk** plays classic Z-machine parser games (`.z1`–`.z5`, `.z7`, `.z8`, `.zblorb`/`.zlb`) with tappable underlined prose words, a grammar-aware Smart Strip, and a four-tab e-ink control deck (`MOVE`, `ACT`, `WORDS`, `HIST`).

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/zmachine_move.png" alt="Zork I at West of House with halftoned turn history, tappable underlined prose words, Smart Strip, and MOVE compass deck" width="240" /><br /><sub><b>Compass Deck &amp; Tappable Prose</b></sub></td>
    <td align="center"><img src="docs/screenshots/zmachine_actions.png" alt="Zork I reading the leaflet with the ACT verbs and prepositions deck" width="240" /><br /><sub><b>Verbs &amp; Prepositions Deck</b></sub></td>
    <td align="center"><img src="docs/screenshots/zmachine_words.png" alt="Zork I in the Kitchen composing a command with live score, grammar-aware Smart Strip suggestions, and the WORDS dictionary palette" width="240" /><br /><sub><b>Smart Strip &amp; Contextual Words</b></sub></td>
  </tr>
</table>

### Built-in Wi-Fi Story Catalog

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/library_empty.png" alt="Empty library with Browse Story Catalog button" width="240" /><br /><sub><b>Start from the Catalog</b></sub></td>
    <td align="center"><img src="docs/screenshots/catalog_list.png" alt="On-device Story Catalog with cover thumbnails" width="240" /><br /><sub><b>Browse Free Stories</b></sub></td>
    <td align="center"><img src="docs/screenshots/catalog_detail.png" alt="Story Details page with Install Story button" width="240" /><br /><sub><b>One-Tap Wi-Fi Install</b></sub></td>
  </tr>
</table>

### Settings & On-Device Help

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/settings.png" alt="Font settings modal" width="240" /><br /><sub><b>Font Settings</b></sub></td>
    <td align="center"><img src="docs/screenshots/about_help.png" alt="About and Help screen with QR code" width="240" /><br /><sub><b>On-Device Help &amp; QR</b></sub></td>
  </tr>
</table>

### CrossPoint WebUI Story Manager

When File Transfer mode is enabled on your reader, **eenk** adds a **Story Manager** card directly to CrossPoint's **File Manager** page — drag-and-drop `.eenk` packages, browse and install catalog stories, or download your `.sav` files.

<p align="center">
  <img src="docs/screenshots/webui_story_manager.png" alt="eenk Story Manager inside CrossPoint Reader File Manager" width="420" />
</p>

---

## Quick Start

1. **Install the plugin:** Copy the contents of [`eenk.crosspoint-plugin/`](eenk.crosspoint-plugin/) (or extract a release archive) to `/plugins/eenk/` on your reader's MicroSD card.
2. **Enable & launch:** On your reader, enable **Settings → Connectivity → Plugins**, then open **Home → Plugins → eenk**.
3. **Add stories:** Tap **Browse Story Catalog** to download free stories over Wi-Fi, or open CrossPoint's **File Manager** in your browser to upload `.eenk` packages.

---

## Write Your Own Stories

Want to create your own interactive fiction or convert classic gamebooks for your e-reader?

- **[eenk](https://t0mg.github.io/eenk/)** ([GitHub](https://github.com/t0mg/eenk)) — Browse the full story catalog, authoring guides, and standalone e-reader firmware.
- **[eenky](https://github.com/t0mg/eenky)** — The free companion desktop IDE for writing Ink stories, previewing them on an e-ink simulator, converting gamebooks, and exporting `.eenk` packages ready for your reader.

---

## Technical Details & Development

For hardware/PSRAM details, renderer architecture, building from source, running tests, golden screenshots, and repository layout, see **[docs/TECHNICAL.md](docs/TECHNICAL.md)**.

---

## Credits

- **[eenk](https://github.com/t0mg/eenk)** — provides `EenkCore` and `EenkZCore` (shared Ink and Z-machine story engines).
- **[inkle](https://www.inklestudios.com/ink/)** — creators of the Ink narrative scripting language (and *PSYPHON* & *The Intercept*, featured in the screenshots alongside *Love is like sinking into a pinpoint black hole* by Anthony W. Eichenlaub, *Let That SINK In!* by Holly Maley, and *Row, Row, Row* by John Hedge).
- **Infocom / *Zork I*** — featured in the Z-machine screenshots (MIT-licensed release; see [`test/fixtures/zork1.LICENSE.txt`](test/fixtures/zork1.LICENSE.txt)). *Zork* and *Infocom* are registered trademarks of Activision Publishing, Inc. / Microsoft.
- **[inkcpp](https://github.com/jbenda/inkcpp/)** — C++ runtime for compiled Ink stories.
- **[Free-Ink / dessen](https://github.com/Free-Ink/dessen)** & **[freeink-sdk](https://github.com/Free-Ink/freeink-sdk)** — sandboxed RV32IM runtime and e-ink SDK powering native CrossPoint apps.
- **[CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader)** & **[CrossPoint Plugin Hub](https://github.com/crosspoint-reader/crosspoint-plugin-hub)** — open-source e-reader firmware, WebUI, and community plugin ecosystem.
- **[Literata](https://github.com/googlefonts/literata)** (TypeTogether, SIL OFL) — bundled serif typeface.
- **[miniz](https://github.com/richgel999/miniz)** — DEFLATE decompression used to unpack `.eenk` story packages on-device.

## License

Released under the [MIT License](LICENSE). Third-party submodules, fonts, and libraries remain under their respective licenses.
