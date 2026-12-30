#!/usr/bin/env bash
# Generate deterministic e-ink screenshots of eenk-dessen in the desktop dessen runner.
#
# Output goes to docs/screenshots/ (or --out <dir>) at 480x800 (Xteink X4 Pro / X4 Classic
# portrait resolution). Intended both to illustrate README.md and as visual golden snapshots
# to diff with `git status` / `git diff` after UI changes.
#
# Note: docs/screenshots/webui_story_manager.png is a browser capture of plugin.js inside
# CrossPoint's WebUI and is preserved untouched by this script.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
RUNNER="$ROOT/deps/dessen/build/dessen"
APP="$ROOT/build/eenk.bin"
OUT_DIR="$ROOT/docs/screenshots"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --out)
      OUT_DIR="$2"
      shift 2
      ;;
    -h|--help)
      echo "Usage: $0 [--out <dir>]"
      exit 0
      ;;
    *)
      echo "Unknown argument: $1" >&2
      exit 1
      ;;
  esac
done

if [[ ! -x "$RUNNER" ]]; then
  echo "Building dessen desktop runner..."
  make -C "$ROOT" runner
fi

if [[ ! -f "$APP" ]]; then
  echo "Building eenk.bin..."
  make -C "$ROOT" all
fi

# Locate bundled sample stories and catalog.json inside the deps/eenk submodule
# (fallback to sibling ../eenk checkout if present).
DOCS_SRC=""
if [[ -d "$ROOT/deps/eenk/docs/assets-webonly/stories" && -f "$ROOT/deps/eenk/docs/catalog.json" ]]; then
  DOCS_SRC="$ROOT/deps/eenk/docs"
elif [[ -d "$ROOT/../eenk/docs/assets-webonly/stories" && -f "$ROOT/../eenk/docs/catalog.json" ]]; then
  DOCS_SRC="$ROOT/../eenk/docs"
else
  echo "ERROR: sample stories not found in deps/eenk/docs/assets-webonly/stories" >&2
  echo "Run: git submodule update --init --recursive" >&2
  exit 1
fi
STORY_SRC="$DOCS_SRC/assets-webonly/stories"

STAGING="$(mktemp -d "${TMPDIR:-/tmp}/eenk-screenshots.XXXXXX")"
trap 'rm -rf "$STAGING"' EXIT

mkdir -p "$OUT_DIR"

# Helper to run the app in a deterministic 480x800 PSRAM hybrid-input environment.
run_snap() {
  local keys="$1"
  local fs_root="$2"
  local out_png="$3"
  local net_root="${4:-}"
  if [[ -n "$net_root" ]]; then
    printf "%s" "$keys" | DESSEN_LOCALE=en DESSEN_SEED=42 DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
      DESSEN_FS_ROOT="$fs_root" DESSEN_NET_ROOT="$net_root" \
      DESSEN_SNAPSHOT="$out_png" "$RUNNER" "$APP" >/dev/null
  else
    printf "%s" "$keys" | DESSEN_LOCALE=en DESSEN_SEED=42 DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
      DESSEN_FS_ROOT="$fs_root" \
      DESSEN_SNAPSHOT="$out_png" "$RUNNER" "$APP" >/dev/null
  fi
}

# Stage full library (5 stories + bundled Literata serif fonts).
# Alphabetical scan order in /stories/:
#   0: Let That SINK In!     (let_that_sink_in)
#   1: Love is like sinking… (love)
#   2: PSYPHON               (psyphon)
#   3: Row, Row, Row         (row_row_row)
#   4: The Intercept         (the_intercept)
FONTS_DIR="$ROOT/eenk.crosspoint-plugin/fonts"

LIB_FS="$STAGING/lib"
mkdir -p "$LIB_FS/stories" "$LIB_FS/app/fonts"
cp "$FONTS_DIR"/*.epdfont "$LIB_FS/app/fonts/"
for s in let_that_sink_in love psyphon row_row_row the_intercept; do
  mkdir -p "$LIB_FS/stories/$s"
  cp "$STORY_SRC/$s"/*.bin "$LIB_FS/stories/$s/" 2>/dev/null || true
  cp "$STORY_SRC/$s"/*.media "$LIB_FS/stories/$s/" 2>/dev/null || true
  cp "$STORY_SRC/$s"/*.epdfont "$LIB_FS/stories/$s/" 2>/dev/null || true
done

echo "Generating screenshots in $OUT_DIR (480x800)..."

# 1. Reader — PSYPHON with custom Quantico + Quantico-italic .epdfont, halftoned
#    previous turn, and active choice selection. Also creates save-psyphon.sav so
#    subsequent Library shots show the "In progress" badge.
echo "  [1/14] reader_psyphon.png"
run_snap "nncccncc" "$LIB_FS" "$OUT_DIR/reader_psyphon.png"
rm -f "$LIB_FS/app/active_story"

# 2. Story Library — 1-bit ENKM thumbnails, neubrutalist card selection, "In progress" badge.
echo "  [2/14] library.png"
run_snap "nn" "$LIB_FS" "$OUT_DIR/library.png"

# 3. Reader — The Intercept with custom SpecialElite typewriter .epdfont, inline ENKM
#    illustration, and choices revealed (2nd choice highlighted).
echo "  [3/14] reader_intercept.png"
run_snap "nnnnccn" "$LIB_FS" "$OUT_DIR/reader_intercept.png"
rm -f "$LIB_FS/app/active_story" "$LIB_FS/app/save-the_intercept.sav"

# 4. Reader — Love is like sinking into a pinpoint black hole with bundled Literata serif font
#    (serif-small, including italic emphasis) and choices revealed.
echo "  [4/14] reader_serif.png"
run_snap "ncccn" "$LIB_FS" "$OUT_DIR/reader_serif.png"
rm -f "$LIB_FS/app/active_story" "$LIB_FS/app/save-love.sav"

# 5. Story Menu — centered neubrutalist modal over halftoned reader backdrop + battery status bar.
echo "  [5/14] story_menu.png"
run_snap "ncccC" "$LIB_FS" "$OUT_DIR/story_menu.png"
rm -f "$LIB_FS/app/active_story" "$LIB_FS/app/save-love.sav"

# 6. Settings modal — Use story font / Default font / Font size toggles over halftoned reader backdrop.
#    Story Menu items: [0: Resume Story, 1: Restart Story, 2: Settings, 3: Back to Library].
echo "  [6/14] settings.png"
run_snap "ncccCnnc" "$LIB_FS" "$OUT_DIR/settings.png"
rm -f "$LIB_FS/app/active_story" "$LIB_FS/app/save-love.sav"

# 7. About & Help modal — QR code + installation overview over halftoned Library.
echo "  [7/14] about_help.png"
run_snap "Cnnc" "$LIB_FS" "$OUT_DIR/about_help.png"

# 8. Empty Library — onboarding state with "Browse Story Catalog" CTA.
echo "  [8/14] library_empty.png"
EMPTY_FS="$STAGING/empty"
mkdir -p "$EMPTY_FS/app"
run_snap "" "$EMPTY_FS" "$OUT_DIR/library_empty.png"

# Stage offline mirror of catalog.json + cover thumbnails for deterministic catalog shots.
NET_FS="$STAGING/net"
mkdir -p "$NET_FS/t0mg.github.io/eenk"
cp "$DOCS_SRC/catalog.json" "$NET_FS/t0mg.github.io/eenk/catalog.json"
for ts in psyphon the_intercept love let_that_sink_in row_row_row panique_a_mandonez; do
  if [[ -f "$STORY_SRC/$ts/thumbnail.jpg" ]]; then
    mkdir -p "$NET_FS/t0mg.github.io/eenk/assets/stories/$ts"
    cp "$STORY_SRC/$ts/thumbnail.jpg" "$NET_FS/t0mg.github.io/eenk/assets/stories/$ts/thumbnail.jpg"
  fi
done

# Stage a library with 1 installed story (Love) so the catalog shows both "Installed" and installable cards.
CAT_FS="$STAGING/cat"
mkdir -p "$CAT_FS/stories/love" "$CAT_FS/app/fonts"
cp "$FONTS_DIR"/*.epdfont "$CAT_FS/app/fonts/"
cp "$STORY_SRC/love"/* "$CAT_FS/stories/love/"

# 9. Built-in Story Catalog list — Page 1 with 1-bit cover thumbnails and Installed badge.
echo "  [9/14] catalog_list.png"
run_snap "Cc" "$CAT_FS" "$OUT_DIR/catalog_list.png" "$NET_FS"

# 10. Built-in Story Catalog detail — The Intercept (148x148 1-bit cover, synopsis, Install CTA).
echo "  [10/14] catalog_detail.png"
run_snap "Ccnnc" "$CAT_FS" "$OUT_DIR/catalog_detail.png" "$NET_FS"

# 11. Chapter / checkpoint rewind modal (using bundled checkpoints_demo fixture).
echo "  [11/14] checkpoints_rewind.png"
CP_FS="$STAGING/cp"
mkdir -p "$CP_FS/stories/checkpoints_demo" "$CP_FS/app/fonts"
cp "$FONTS_DIR"/*.epdfont "$CP_FS/app/fonts/"
cp "$ROOT/test/fixtures/checkpoints_demo/story.bin" "$CP_FS/stories/checkpoints_demo/"
# Advance through Act I and Act II to record both named chapters, then open "Rewind to..."
printf "cccccc" | DESSEN_LOCALE=en DESSEN_SEED=42 DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
  DESSEN_FS_ROOT="$CP_FS" "$RUNNER" "$APP" >/dev/null
run_snap "Cnnc" "$CP_FS" "$OUT_DIR/checkpoints_rewind.png"

# Stage Z-machine fixture (MIT-licensed Zork I + bundled Literata serif-small font).
Z_FS="$STAGING/zmachine"
mkdir -p "$Z_FS/stories/zork1" "$Z_FS/app/fonts"
cp "$FONTS_DIR"/*.epdfont "$Z_FS/app/fonts/"
cp "$ROOT/test/fixtures/zork1.z3" "$Z_FS/stories/zork1/"
printf "custom_fonts=1\ndefault_font=serif\nfont_size=small\n" > "$Z_FS/app/settings.ini"

# 12. Z-Machine — West of House after `open mailbox` showing halftoned turn history,
#     tappable dashed-underlined prose words, Smart Strip, and the MOVE compass deck.
echo "  [12/14] zmachine_move.png"
run_snap $'ct150,510;open mailbox\nt450,510;' "$Z_FS" "$OUT_DIR/zmachine_move.png"
rm -f "$Z_FS/app/active_story" "$Z_FS/app/save-zork1.sav"

# 13. Z-Machine — reading the iconic Zork I leaflet with the ACT verbs & prepositions deck.
echo "  [13/14] zmachine_actions.png"
run_snap $'ct150,510;open mailbox\nt450,510;t150,510;take leaflet\nt450,510;t150,510;read leaflet\nt450,510;t180,590;' \
  "$Z_FS" "$OUT_DIR/zmachine_actions.png"
rm -f "$Z_FS/app/active_story" "$Z_FS/app/save-zork1.sav"

# 14. Z-Machine — Kitchen (live score 10) after `open sack`, composing `> take_` with
#     grammar-aware Smart Strip noun suggestions and the WORDS dictionary palette.
#     Split into two runs (walk to Kitchen -> Quetzal auto-save -> resume) for generous 1 MiB heap headroom.
echo "  [14/14] zmachine_words.png"
printf "custom_fonts=1\ndefault_font=sans\nfont_size=small\n" > "$Z_FS/app/settings.ini"
printf "ct150,510;n\nt450,510;t150,510;e\nt450,510;t150,510;open window\nt450,510;t150,510;in\nt450,510;b" | \
  DESSEN_LOCALE=en DESSEN_SEED=42 DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
  DESSEN_FS_ROOT="$Z_FS" "$RUNNER" "$APP" >/dev/null
printf "custom_fonts=1\ndefault_font=serif\nfont_size=small\n" > "$Z_FS/app/settings.ini"
run_snap $'ct150,510;open sack\nt450,510;t60,553;t300,590;' "$Z_FS" "$OUT_DIR/zmachine_words.png"

echo ""
echo "Generated 14 e-ink screenshots in $OUT_DIR:"
ls -lh "$OUT_DIR"/*.png
echo ""
echo "Tip: run 'git diff docs/screenshots/' or inspect the PNGs to verify visual changes."
