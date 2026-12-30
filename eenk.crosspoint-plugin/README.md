# eenk

Ink and Z-machine interactive fiction player and WebUI Story Manager for CrossPoint Reader.

## Requirements

- **PSRAM-equipped reader** (Xteink X4 Pro, Xteink X4 Classic, Seeed reTerminal Sticky, BOOX Picco, EEGOREAD A4, etc.) with Dessen support enabled.
- Z-machine parser games (`.z1`–`.z5`, `.z7`, `.z8`, `.zblorb`/`.zlb`) additionally require a **touchscreen** device.
- Non-PSRAM ESP32-C3 devices (Xteink X3 / X4) cannot run `app.bin`; use the dedicated native eenk firmware instead (https://t0mg.github.io/eenk/).

## Getting Stories

1. **On your reader (Wi-Fi):** Open eenk and select **Browse Story Catalog** (or open Menu -> Story Catalog) to install free stories directly.
2. **From CrossPoint File Manager:** Start File Transfer mode, open File Manager in your browser, and use the **eenk Story Manager** panel to browse the catalog, drag-and-drop `.eenk` packages or Z-code/Z-Blorb files (`.z1`–`.z5`, `.z7`, `.z8`, `.zblorb`, `.zlb`), or download save files.
3. **Manual SD copy:** Place compiled Ink story folders (`.bin` plus optional `.media` and `.epdfont` files) or Z-code/Z-Blorb files in `/stories/<story_name>/`.

## Saves & Updates

- Story progress (`save-*.sav`) and preferences (`settings.ini`) are stored inside the plugin directory and are preserved when updating eenk.
- Download save backups from the WebUI Story Manager before uninstalling the plugin.

More stories, authoring docs, and the eenky editor: https://t0mg.github.io/eenk/
