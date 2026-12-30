#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
RUNNER="$ROOT/deps/dessen/build/dessen"
APP="$ROOT/build/eenk.bin"
PLUGIN_DIR="$ROOT/eenk.crosspoint-plugin"
STAGING="$ROOT/test/staging"

if [[ ! -x "$RUNNER" ]]; then
  echo "Building dessen desktop runner..."
  make -C "$ROOT" runner
fi

if [[ ! -f "$APP" ]]; then
  echo "Building eenk.bin..."
  make -C "$ROOT" all
fi

# 1. Verify non-PSRAM boards cleanly exit with DSN_EXIT_NEEDS (103).
echo "[test 1] Non-PSRAM board rejection (expect exit 103)..."
set +e
printf "" | DESSEN_BOARD=buttons DESSEN_MANIFEST="$PLUGIN_DIR/manifest.json" \
  "$RUNNER" "$APP" >/dev/null 2>&1
rc=$?
set -e
if [[ "$rc" -ne 103 ]]; then
  echo "FAIL: expected exit 103 (DSN_EXIT_NEEDS) without PSRAM, got $rc"
  exit 1
fi
echo "  PASS (exit 103)"

# Stage sample stories from bundled deps/eenk submodule (fallback to sibling ../eenk).
DOCS_SRC=""
if [[ -d "$ROOT/deps/eenk/docs/assets-webonly/stories" && -f "$ROOT/deps/eenk/docs/catalog.json" ]]; then
  DOCS_SRC="$ROOT/deps/eenk/docs"
elif [[ -d "$ROOT/../eenk/docs/assets-webonly/stories" && -f "$ROOT/../eenk/docs/catalog.json" ]]; then
  DOCS_SRC="$ROOT/../eenk/docs"
fi
STORY_SRC="${DOCS_SRC:+$DOCS_SRC/assets-webonly/stories}"

rm -rf "$STAGING"
mkdir -p "$STAGING/stories" "$STAGING/app/fonts"
if [[ -d "$PLUGIN_DIR/fonts" ]]; then
  cp "$PLUGIN_DIR/fonts"/*.epdfont "$STAGING/app/fonts/" 2>/dev/null || true
fi
if [[ -n "$STORY_SRC" ]]; then
  for s in psyphon the_intercept love let_that_sink_in row_row_row; do
    if [[ -d "$STORY_SRC/$s" ]]; then
      mkdir -p "$STAGING/stories/$s"
      cp "$STORY_SRC/$s"/*.bin "$STAGING/stories/$s/" 2>/dev/null || true
      cp "$STORY_SRC/$s"/*.media "$STAGING/stories/$s/" 2>/dev/null || true
      cp "$STORY_SRC/$s"/*.epdfont "$STAGING/stories/$s/" 2>/dev/null || true
    fi
  done
fi

# 2. Library scan + exit
echo "[test 2] Library scan and clean exit..."
out="$(printf "b" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
  DESSEN_FS_ROOT="$STAGING" DESSEN_SNAPSHOT="$ROOT/build/test_library.png" \
  "$RUNNER" "$APP")"
echo "$out" | grep -q "eenk" || { echo "FAIL: missing Library header"; exit 1; }
echo "  PASS"

if [[ -f "$STAGING/stories/psyphon/core.bin" ]]; then
  # 3. Play PSYPHON with custom Quantico + Quantico-italic .epdfont, reveal choices, make a choice, save
  echo "[test 3] Play PSYPHON (custom .epdfont + rich text + two-step reveal + ENK3 save)..."
  out="$(printf "nncccbb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$STAGING" DESSEN_SNAPSHOT="$ROOT/build/test_psyphon_after_back.png" \
    "$RUNNER" "$APP")"
  [[ -f "$STAGING/app/save-psyphon.sav" ]] || { echo "FAIL: save-psyphon.sav not created"; exit 1; }
  echo "$out" | grep -q "In progress" || { echo "FAIL: Library did not reflect saved progress"; exit 1; }
  echo "  PASS (save-psyphon.sav created & Library shows 'In progress')"

  # 4. Reload PSYPHON from save and simulate sleep (EOF without Back -> active_story stays)
  echo "[test 4] Resume PSYPHON from saved ENK3 state (simulate sleep)..."
  printf "nnc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$STAGING" DESSEN_SNAPSHOT="$ROOT/build/test_psyphon_resumed.png" \
    "$RUNNER" "$APP" >/dev/null
  [[ -f "$STAGING/app/active_story" ]] || { echo "FAIL: active_story not written"; exit 1; }
  echo "  PASS"

  # 5. Relaunch after simulated sleep -> should auto-resume PSYPHON directly (with @cover splash), then Back clears active_story
  echo "[test 5] Auto-resume PSYPHON after wake (no library navigation needed)..."
  out="$(printf "bb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$STAGING" "$RUNNER" "$APP")"
  echo "$out" | grep -q "bitmap 0,0 480x800 src 480x800" || { echo "FAIL: did not draw @cover during resume"; exit 1; }
  echo "$out" | grep -q "Resuming\.\.\." || { echo "FAIL: did not show Resuming badge on cover"; exit 1; }
  [[ ! -f "$STAGING/app/active_story" ]] || { echo "FAIL: active_story not cleared on Back"; exit 1; }
  echo "  PASS"
fi

if [[ -f "$STAGING/stories/the_intercept/story.bin" ]]; then
  # 6. Play The Intercept with SpecialElite.epdfont + ENKM .media illustration + Story Menu
  echo "[test 6] Play The Intercept (SpecialElite.epdfont + ENKM .media illustration)..."
  printf "nnnncb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$STAGING" DESSEN_SNAPSHOT="$ROOT/build/test_intercept.png" \
    "$RUNNER" "$APP" >/dev/null
  [[ -f "$STAGING/app/save-the_intercept.sav" ]] || { echo "FAIL: save-the_intercept.sav not created"; exit 1; }
  echo "  PASS"
fi

if [[ -f "$ROOT/test/fixtures/checkpoints_demo/story.bin" ]]; then
  # 7. Verify @autocheckpoint (FLAG_AUTO_CHECKPOINT), named # CHAPTER rewind, and pruning
  echo "[test 7] Checkpoints & chapters (@autocheckpoint + # CHAPTER rewind + pruning)..."
  CP_STG="$STAGING/cp_test"
  rm -rf "$CP_STG" && mkdir -p "$CP_STG/stories/checkpoints_demo"
  cp "$ROOT/test/fixtures/checkpoints_demo/story.bin" "$CP_STG/stories/checkpoints_demo/"

  # Enter story (c) -> reveal Act I choices (c) -> Enter Act II (c) -> reveal Act II choices (c)
  # -> Take deadly trap (c) -> reveal story end (c)
  out="$(printf "cccccc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=466x788 \
    DESSEN_FS_ROOT="$CP_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "Loading story\.\.\." || { echo "FAIL: expected fallback Loading modal without @cover"; exit 1; }
  echo "$out" | grep -q -- "-- The End --" || { echo "FAIL: expected story ending"; exit 1; }
  echo "$out" | grep -q "Story Menu" || { echo "FAIL: expected Story Menu pill at story end"; exit 1; }

  # Relaunch (auto-resume death screen, choices/end already revealed) -> Confirm (Story Menu)
  # -> Rewind to last checkpoint (@autocheckpoint) -> choices immediately visible
  out="$(printf "cncnc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=466x788 \
    DESSEN_FS_ROOT="$CP_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "Rewind to last checkpoint" || { echo "FAIL: missing @autocheckpoint menu option"; exit 1; }
  echo "$out" | grep -q "Take the safe exit" || { echo "FAIL: @autocheckpoint did not restore Act II choices"; exit 1; }

  # Open Story Menu (C) -> Rewind to... (nn c) -> Act II (preselected, c Confirm, n c Rewind)
  # Replays Act II from line 1 with choices initially hidden until reveal!
  out="$(printf "Cnnccnc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=466x788 \
    DESSEN_FS_ROOT="$CP_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "Act II - The Vault" || { echo "FAIL: Act II missing from chapter picker"; exit 1; }
  echo "$out" | grep -q "Inside the silent vault" || { echo "FAIL: Act II chapter rewind did not replay line 1"; exit 1; }

  # Unnamed checkpoint after Act II was pruned, so Rewind to... is now menu item #1:
  # Open Story Menu (C) -> Rewind to... (n c) -> p (Act I) -> c (Confirm) -> n c (Rewind) -> c (reveal choices)
  out="$(printf "Cncpcncc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=466x788 \
    DESSEN_FS_ROOT="$CP_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "Enter Act II" || { echo "FAIL: Act I chapter rewind did not restore Act I choices"; exit 1; }

  # Verify Act II was pruned from Rewind to...
  out="$(printf "Cnc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=466x788 \
    DESSEN_FS_ROOT="$CP_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "Act I - The Gate" || { echo "FAIL: Act I missing after rewind"; exit 1; }
  if echo "$out" | grep -q "Act II - The Vault"; then
    echo "FAIL: Act II was not pruned after rewinding to Act I"
    exit 1
  fi
  echo "  PASS"
fi

if [[ -f "$ROOT/test/fixtures/long_turn_demo/story.bin" ]]; then
  # 8. Verify a 269-line turn (> kHistoryTargetLines) opens at line 1 with choices hidden,
  #    and only reveals choices after scrolling to the very end of the narrative.
  echo "[test 8] Long turn opens at line 1 with two-step choice reveal..."
  LT_STG="$STAGING/lt_test"
  rm -rf "$LT_STG" && mkdir -p "$LT_STG/stories/long_turn_demo"
  cp "$ROOT/test/fixtures/long_turn_demo/story.bin" "$LT_STG/stories/long_turn_demo/"

  # Open story (c) -> reveal menu choices (c) -> select "Informations sur le jeu" (c)
  out="$(printf "ccc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=466x788 \
    DESSEN_FS_ROOT="$LT_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "SECTION 1 OPENING" || { echo "FAIL: long turn did not open at line 1"; exit 1; }
  if echo "$out" | grep -q "Start Adventure"; then
    echo "FAIL: choices were prematurely visible on page 1 of a long turn"
    exit 1
  fi

  # Page all the way through the 269 lines (~16 screens + 1 reveal press) from line 1:
  # Reset active_story? No, re-run in a single fresh session with 22 'n' presses to reach choices.
  rm -rf "$LT_STG/app"
  out="$(printf "ccc%s" "$(printf 'n%.0s' {1..22})" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=466x788 \
    DESSEN_FS_ROOT="$LT_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "FINAL LINE" || { echo "FAIL: did not reach final narrative line"; exit 1; }
  echo "$out" | grep -q "Start Adventure" || { echo "FAIL: choices did not reveal after reaching end of long turn"; exit 1; }
  echo "  PASS"
fi

if [[ -f "$STAGING/stories/love/story.bin" ]]; then
  # 9. Verify bundled Literata serif font (serif-small), halftoned centered modals,
  #    Library Menu -> About & Help (QR code + URL) + Settings, and Story Menu ->
  #    Settings ("Loading font..." + auto-dismiss + live font switch).
  echo "[test 9] Bundled Literata serif + halftoned modals + Help QR + Settings..."
  SET_STG="$STAGING/set_test"
  rm -rf "$SET_STG" && mkdir -p "$SET_STG/stories/love" "$SET_STG/app/fonts"
  cp "$STAGING/stories/love"/* "$SET_STG/stories/love/"
  cp "$PLUGIN_DIR/fonts"/*.epdfont "$SET_STG/app/fonts/"

  # 9a. Library Menu (C) -> [0: Story Catalog, 1: Settings, 2: About & Help]
  #     -> About & Help (nnc) -> Back (b) -> Settings (pc) ->
  #     toggle Default font to Serif (nc) -> Back (b) -> Back to Library (b) -> Exit (b)
  lib_out="$(printf "Cnncbpcncbbb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_TRACE=detail DESSEN_FS_ROOT="$SET_STG" "$RUNNER" "$APP")"
  echo "$lib_out" | grep -q "ABOUT & HELP" || { echo "FAIL: missing About & Help modal"; exit 1; }
  echo "$lib_out" | grep -q "Story Catalog" || { echo "FAIL: missing Story Catalog mention in Menu/Help"; exit 1; }
  echo "$lib_out" | grep -q "File Manager" || { echo "FAIL: missing File Manager mention in Help"; exit 1; }
  echo "$lib_out" | grep -q "https://t0mg.github.io/eenk/" || { echo "FAIL: missing eenk URL in Help"; exit 1; }
  echo "$lib_out" | grep -q "src 29x29" || { echo "FAIL: missing 29x29 QR code bitmap in Help"; exit 1; }
  echo "$lib_out" | grep -q "Use story font" || { echo "FAIL: missing 'Use story font' setting"; exit 1; }
  echo "$lib_out" | grep -q "Font size" || { echo "FAIL: missing 'Font size' setting"; exit 1; }
  echo "$lib_out" | grep -q "CHRG 72%" || { echo "FAIL: missing battery widget in Library Menu top bar"; exit 1; }

  # Verify Library main screen does NOT show battery widget on its top bar
  lib_plain="$(printf "b" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$SET_STG" "$RUNNER" "$APP")"
  if echo "$lib_plain" | grep -q "CHRG 72%"; then
    echo "FAIL: battery widget should not appear on main Library top bar"
    exit 1
  fi

  # 9b. Open Love (font='serif-small', default_font=serif) -> long-press Confirm (C) opens STORY MENU
  #     -> Restart Story (n) -> Settings (n) -> Confirm (c) -> toggle Use story font No (c),
  #     then rotate Default font Serif -> Sans -> Serif (n c c) without being kicked out ->
  #     Back (b) exits Settings, shows "Loading font...", persists, live-switches to 'serif',
  #     and dismisses the Story Menu!
  rm -f "$SET_STG/app/eenk.log"
  out="$(printf "cCnnccnccb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_TRACE=detail DESSEN_FS_ROOT="$SET_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "STORY MENU" || { echo "FAIL: missing centered STORY MENU title"; exit 1; }
  echo "$out" | grep -q "SETTINGS" || { echo "FAIL: missing SETTINGS modal"; exit 1; }
  echo "$out" | grep -q "Sans" || { echo "FAIL: could not rotate Default font inside Settings without leaving modal"; exit 1; }
  echo "$out" | grep -q "Loading font\.\.\." || { echo "FAIL: missing 'Loading font...' message on exiting Settings"; exit 1; }
  echo "$out" | grep -q "CHRG 72%" || { echo "FAIL: missing battery widget in Story Menu top bar"; exit 1; }
  # Halftone backdrop must be drawn exactly once per modal session (24 strips of <=32px below top status bar)
  ht_count="$(echo "$out" | grep -c "bitmap 0,.* 480x.* m0 c1" || true)"
  if [[ "$ht_count" -lt 20 || "$ht_count" -gt 26 ]]; then
    echo "FAIL: expected 20..26 halftone white backdrop strips (once per modal session), got $ht_count"
    exit 1
  fi
  [[ -f "$SET_STG/app/settings.ini" ]] || { echo "FAIL: settings.ini not saved"; exit 1; }
  grep -q "custom_fonts=0" "$SET_STG/app/settings.ini" || { echo "FAIL: custom_fonts=0 not persisted"; exit 1; }
  grep -q "default_font=serif" "$SET_STG/app/settings.ini" || { echo "FAIL: default_font=serif not persisted"; exit 1; }
  grep -q "font=serif-small" "$SET_STG/app/eenk.log" || { echo "FAIL: Love did not load bundled serif-small"; exit 1; }
  grep -q "font=serif " "$SET_STG/app/eenk.log" || { echo "FAIL: exiting settings did not live-switch to serif"; exit 1; }

  # 9b2. Toggling an option and rotating back to its initial value before exiting
  #      Settings must NOT trigger a font reload ("Loading font...").
  rm -f "$SET_STG/app/eenk.log" "$SET_STG/app/active_story"
  noop_out="$(printf "cCnncccb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_TRACE=detail DESSEN_FS_ROOT="$SET_STG" "$RUNNER" "$APP")"
  if echo "$noop_out" | grep -q "Loading font\.\.\."; then
    echo "FAIL: no-op toggle round-trip in Settings should not trigger font reload"
    exit 1
  fi

  # 9c. Font size setting:
  #     - With custom_fonts=0, default_font=serif, toggling Font size (Medium -> Small)
  #       and exiting Settings persists font_size=small and live-loads bundled serif-small!
  #     - With custom_fonts=0, default_font=sans, font_size=large renders narrative
  #       using DSN_FONT_TITLE (f2), and font_size=small renders using DSN_FONT_SMALL (f0).
  printf "custom_fonts=0\ndefault_font=serif\nfont_size=medium\n" > "$SET_STG/app/settings.ini"
  rm -f "$SET_STG/app/eenk.log" "$SET_STG/app/active_story"
  # Open Love -> Story Menu (C) -> Settings (nn c) -> Font size row (nn) -> toggle Medium->Small (c) -> Back (b)
  printf "cCnncnncb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$SET_STG" "$RUNNER" "$APP" >/dev/null
  grep -q "font_size=small" "$SET_STG/app/settings.ini" || { echo "FAIL: font_size=small not persisted for Serif"; exit 1; }
  grep -q "font=serif-small" "$SET_STG/app/eenk.log" || { echo "FAIL: Serif Small did not load serif-small"; exit 1; }

  # Native Sans Large (f2 = DSN_FONT_TITLE) and Small (f0 = DSN_FONT_SMALL)
  printf "custom_fonts=0\ndefault_font=sans\nfont_size=large\n" > "$SET_STG/app/settings.ini"
  rm -f "$SET_STG/app/active_story"
  sans_lg="$(printf "cb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_TRACE=detail DESSEN_FS_ROOT="$SET_STG" "$RUNNER" "$APP")"
  echo "$sans_lg" | grep -q " f2 left c4 m1 | " || { echo "FAIL: Sans Large did not render with DSN_FONT_TITLE (f2)"; exit 1; }

  printf "custom_fonts=0\ndefault_font=sans\nfont_size=small\n" > "$SET_STG/app/settings.ini"
  rm -f "$SET_STG/app/active_story"
  sans_sm="$(printf "cb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_TRACE=detail DESSEN_FS_ROOT="$SET_STG" "$RUNNER" "$APP")"
  echo "$sans_sm" | grep -q " f0 left c4 m1 | " || { echo "FAIL: Sans Small did not render with DSN_FONT_SMALL (f0)"; exit 1; }
  echo "  PASS"
fi

if [[ -n "$DOCS_SRC" && -f "$DOCS_SRC/catalog.json" && -f "$STAGING/stories/the_intercept/story.bin" ]]; then
  # 10. Built-in Story Catalog:
  #     10a: Empty Library CTA (brand-new SD with no /stories/) -> Wi-Fi -> Catalog ->
  #          install loose-file story (The Intercept) -> falls back to appDir -> appears in Library.
  #     10b: Library Menu -> Story Catalog -> install .eenk DEFLATE ZIP (Panique a Mandonez) ->
  #          unpacks into /stories/ -> catalog_tmp.eenk removed -> appears in Library.
  echo "[test 10] Built-in Story Catalog (empty CTA, Menu entry, loose files + .eenk ZIP)..."
  NET_STG="$STAGING/net_fixtures"
  rm -rf "$NET_STG"
  mkdir -p "$NET_STG/t0mg.github.io/eenk/assets/stories/the_intercept" \
           "$NET_STG/blog.smwhr.net/share/mandonez"
  cp "$DOCS_SRC/catalog.json" "$NET_STG/t0mg.github.io/eenk/catalog.json"
  cp "$STAGING/stories/the_intercept"/* "$NET_STG/t0mg.github.io/eenk/assets/stories/the_intercept/"
  for ts in psyphon the_intercept love let_that_sink_in row_row_row panique_a_mandonez; do
    if [[ -f "$STORY_SRC/$ts/thumbnail.jpg" ]]; then
      mkdir -p "$NET_STG/t0mg.github.io/eenk/assets/stories/$ts"
      cp "$STORY_SRC/$ts/thumbnail.jpg" "$NET_STG/t0mg.github.io/eenk/assets/stories/$ts/thumbnail.jpg"
    fi
  done

  # Build a real DEFLATE .eenk package fixture containing valid eenk .bin + .media
  python3 - "$STAGING/stories/the_intercept/story.bin" \
            "$STAGING/stories/the_intercept/story.media" \
            "$NET_STG/blog.smwhr.net/share/mandonez/PaniqueAMandonez.eenk" <<'PY'
import sys, zipfile
bin_path, media_path, out_zip = sys.argv[1], sys.argv[2], sys.argv[3]
data = bytearray(open(bin_path, "rb").read())
# Patch StoryMetadata title (bytes 8..71) to "Panique à Mandonez" so folderName == panique_mandonez
title = "Panique \u00e0 Mandonez".encode("utf-8")
data[8:72] = title + b"\x00" * (64 - len(title))
with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    zf.writestr("PaniqueAMandonez.bin", bytes(data))
    zf.write(media_path, "PaniqueAMandonez.media")
    zf.writestr("__MACOSX/._PaniqueAMandonez.bin", b"junk")
PY

  # 10a. Brand-new empty SD (no /stories/ dir): snapshot empty CTA, then launch Catalog via Confirm (c),
  #      select The Intercept (nn -> c), install (c -> OK c -> Back b -> Back b), exit Library (b).
  CAT_EMPTY="$STAGING/cat_empty"
  rm -rf "$CAT_EMPTY" && mkdir -p "$CAT_EMPTY/app"
  empty_snap_out="$(printf "b" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$CAT_EMPTY" DESSEN_SNAPSHOT="$ROOT/build/test_empty_library.png" \
    "$RUNNER" "$APP")"
  echo "$empty_snap_out" | grep -q "No stories yet" || { echo "FAIL: missing empty library heading"; exit 1; }
  echo "$empty_snap_out" | grep -q "Browse Story Catalog" || { echo "FAIL: missing empty library Catalog CTA"; exit 1; }

  # Snapshot catalog list screen (also downloads & caches 1-bit BMP thumbnails for page 1)
  printf "c" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$CAT_EMPTY" DESSEN_NET_ROOT="$NET_STG" \
    DESSEN_SNAPSHOT="$ROOT/build/test_catalog_list.png" "$RUNNER" "$APP" >/dev/null
  [[ -f "$CAT_EMPTY/app/cache-catimg.index" ]] || { echo "FAIL: catalog thumbnail LRU cache index not created"; exit 1; }
  [[ ! -f "$CAT_EMPTY/app/cat_thumb.jpg" ]] || { echo "FAIL: temporary cat_thumb.jpg was not deleted"; exit 1; }

  # Install The Intercept from empty CTA -> falls back to appDir/the_intercept.{bin,media} + SpecialElite.epdfont
  cat_out="$(printf "cnnc""ccbbb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$CAT_EMPTY" DESSEN_NET_ROOT="$NET_STG" "$RUNNER" "$APP")"
  echo "$cat_out" | grep -q "Story Catalog" || { echo "FAIL: Catalog screen did not open"; exit 1; }
  echo "$cat_out" | grep -q "The Intercept" || { echo "FAIL: The Intercept missing in Catalog/Library"; exit 1; }
  echo "$cat_out" | grep -q "Ready to play in your Library" || { echo "FAIL: missing Installed confirmation"; exit 1; }
  [[ -f "$CAT_EMPTY/app/the_intercept.bin" ]] || { echo "FAIL: Tier 3 the_intercept.bin not written"; exit 1; }
  [[ -f "$CAT_EMPTY/app/the_intercept.media" ]] || { echo "FAIL: Tier 3 the_intercept.media not written"; exit 1; }
  [[ -f "$CAT_EMPTY/app/SpecialElite.epdfont" ]] || { echo "FAIL: Tier 3 SpecialElite.epdfont not written"; exit 1; }

  # Verify the Tier 3 installed story is discovered and playable from Library!
  play_out="$(printf "cb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$CAT_EMPTY" "$RUNNER" "$APP")"
  echo "$play_out" | grep -q "The Intercept" || { echo "FAIL: Tier 3 story not visible in Library"; exit 1; }
  [[ -f "$CAT_EMPTY/app/save-the_intercept.sav" ]] || { echo "FAIL: Tier 3 story did not save to save-the_intercept.sav"; exit 1; }

  # 10b. Library Menu -> Story Catalog -> install .eenk ZIP (Panique a Mandonez) into existing /stories/
  CAT_MENU="$STAGING/cat_menu"
  rm -rf "$CAT_MENU" && mkdir -p "$CAT_MENU/stories/love" "$CAT_MENU/app"
  cp "$STAGING/stories/love"/* "$CAT_MENU/stories/love/"

  # Snapshot Story Detail screen for Panique a Mandonez (Menu C -> Catalog c -> 6x n -> Details c)
  printf "Ccnnnnnnc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$CAT_MENU" DESSEN_NET_ROOT="$NET_STG" \
    DESSEN_SNAPSHOT="$ROOT/build/test_catalog_detail.png" "$RUNNER" "$APP" >/dev/null

  # Install Panique a Mandonez .eenk ZIP (Menu C -> Catalog c -> 6x n -> Details c -> Install c -> OK c -> Back b -> Back b -> Exit b)
  eenk_out="$(printf "Ccnnnnnncccbbb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$CAT_MENU" DESSEN_NET_ROOT="$NET_STG" "$RUNNER" "$APP")"
  echo "$eenk_out" | grep -q "Ready to play in your Library" || { echo "FAIL: .eenk install did not succeed"; exit 1; }
  [[ -f "$CAT_MENU/stories/panique_mandonez.bin" ]] || { echo "FAIL: Tier 2 panique_mandonez.bin not unpacked"; exit 1; }
  [[ -f "$CAT_MENU/stories/panique_mandonez.media" ]] || { echo "FAIL: Tier 2 panique_mandonez.media not unpacked"; exit 1; }
  [[ ! -f "$CAT_MENU/app/catalog_tmp.eenk" ]] || { echo "FAIL: catalog_tmp.eenk was not cleaned up"; exit 1; }
  echo "  PASS"
fi

if command -v node >/dev/null 2>&1 && [[ -f "$ROOT/test/test_plugin.js" ]]; then
  echo "[test 11] WebUI plugin.js (.eenk unpack, catalog, CrossPoint HTTP contract, i18n)..."
  node "$ROOT/test/test_plugin.js"
fi

# 12. Runtime i18n via dsn_locale() (DESSEN_LOCALE=fr) + printf format-specifier parity
echo "[test 12] Runtime i18n (DESSEN_LOCALE=fr, UTF-8 uppercase, printf parity)..."
python3 - "$ROOT/src/i18n" <<'PY'
import re, sys
from pathlib import Path

i18n_dir = Path(sys.argv[1])
keys = re.findall(r"X\(([A-Z0-9_]+)\)", (i18n_dir / "StringIds.h").read_text(encoding="utf-8"))
assert keys, "No keys parsed from StringIds.h"

def parse_table(path: Path) -> dict[str, str]:
    text = path.read_text(encoding="utf-8")
    # Expand EENK_FR_NBSP literal macro so adjacent C string literals concatenate cleanly.
    text = text.replace("EENK_FR_NBSP", '"\\u00A0"')
    out: dict[str, str] = {}
    for m in re.finditer(r"\{StrId::([A-Z0-9_]+),\s*((?:\"(?:[^\"\\]|\\.)*\"\s*)+)\}", text):
        parts = re.findall(r"\"((?:[^\"\\]|\\.)*)\"", m.group(2))
        out[m.group(1)] = "".join(parts)
    return out

def fmt_specs(s: str) -> list[str]:
    return [m.group(0) for m in re.finditer(r"%(?:%|[-+0 #]*\d*(?:\.\d+)?[hlL]*[diuoxXfFeEgGaAcspn])", s) if m.group(0) != "%%"]

en = parse_table(i18n_dir / "lang_en.cpp")
fr = parse_table(i18n_dir / "lang_fr.cpp")
assert set(en.keys()) == set(keys), f"lang_en mismatch: {set(keys) ^ set(en.keys())}"
assert set(fr.keys()) == set(keys), f"lang_fr missing keys: {set(keys) - set(fr.keys())}"
for k in keys:
    if fmt_specs(en[k]) != fmt_specs(fr[k]):
        raise SystemExit(f"printf spec mismatch for {k}: en={fmt_specs(en[k])} fr={fmt_specs(fr[k])}")
print(f"  table parity OK ({len(keys)} keys in EN & FR)")
PY

FR_EMPTY="$STAGING/fr_empty"
rm -rf "$FR_EMPTY" && mkdir -p "$FR_EMPTY/app"
fr_empty_out="$(printf "b" | DESSEN_LOCALE=fr-FR DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
  DESSEN_FS_ROOT="$FR_EMPTY" "$RUNNER" "$APP")"
echo "$fr_empty_out" | grep -q "Aucune histoire" || { echo "FAIL: missing French empty heading"; exit 1; }
echo "$fr_empty_out" | grep -q "Parcourir le catalogue" || { echo "FAIL: missing French Catalog CTA"; exit 1; }

if [[ -f "$STAGING/stories/love/story.bin" ]]; then
  FR_LIB="$STAGING/fr_lib"
  rm -rf "$FR_LIB" && mkdir -p "$FR_LIB/stories/love" "$FR_LIB/app/fonts"
  cp "$STAGING/stories/love"/* "$FR_LIB/stories/love/"
  cp "$PLUGIN_DIR/fonts"/*.epdfont "$FR_LIB/app/fonts/"

  # Library Menu -> About & Help -> Back -> Settings -> Back -> Back -> Open Love -> Story Menu
  fr_ui_out="$(printf "CnncbpcbbccC" | DESSEN_LOCALE=fr DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$FR_LIB" "$RUNNER" "$APP")"
  echo "$fr_ui_out" | grep -q "Catalogue d'histoires" || { echo "FAIL: missing French Catalog menu item"; exit 1; }
  echo "$fr_ui_out" | grep -q "À PROPOS & AIDE" || { echo "FAIL: UTF-8 uppercase failed for À PROPOS & AIDE"; exit 1; }
  echo "$fr_ui_out" | grep -q "PARAMÈTRES" || { echo "FAIL: UTF-8 uppercase failed for PARAMÈTRES"; exit 1; }
  echo "$fr_ui_out" | grep -q "Police de l'histoire" || { echo "FAIL: missing French Use story font label"; exit 1; }
  echo "$fr_ui_out" | grep -q "Taille du texte" || { echo "FAIL: missing French Font size label"; exit 1; }
  echo "$fr_ui_out" | grep -q "CHG 72%" || { echo "FAIL: missing French battery label"; exit 1; }
  echo "$fr_ui_out" | grep -q "Reprendre l'histoire" || { echo "FAIL: missing French Story Menu Resume"; exit 1; }
  echo "$fr_ui_out" | grep -q "Retour à la bibliothèque" || { echo "FAIL: missing French Back to Library"; exit 1; }
fi
echo "  PASS"

if [[ -f "$STAGING/stories/love/story.bin" && -f "$PLUGIN_DIR/fonts/serif.epdfont" ]]; then
  # 13. CrossPoint /.crosspoint/settings.json + .cpfont v4 streaming loader:
  #     Convert bundled serif{,-bold,-italic}.epdfont into a real multi-style
  #     2-bit .cpfont v4 (with 12.4 fp4 advanceX + kern/ligature tables to test
  #     all section offsets), place at /.fonts/Bookerly/Bookerly_12.cpfont, and
  #     verify auto-detection, Settings ("Reader"), live font switch, non-ASCII
  #     streaming glyph faults, legacy fontSize migration, and /fonts fallback.
  echo "[test 13] CrossPoint settings.json + streaming .cpfont v4 blitter..."
  CP_STG="$STAGING/cpfont_test"
  rm -rf "$CP_STG"
  mkdir -p "$CP_STG/stories/love" "$CP_STG/app/fonts" "$CP_STG/.crosspoint" "$CP_STG/.fonts/Bookerly"
  cp "$STAGING/stories/love"/* "$CP_STG/stories/love/"
  cp "$PLUGIN_DIR/fonts"/*.epdfont "$CP_STG/app/fonts/"

  python3 - "$PLUGIN_DIR/fonts/serif.epdfont" \
            "$PLUGIN_DIR/fonts/serif-bold.epdfont" \
            "$PLUGIN_DIR/fonts/serif-italic.epdfont" \
            "$CP_STG/.fonts/Bookerly/Bookerly_12.cpfont" <<'PY'
import struct, sys

def read_epdfont(path):
    raw = open(path, "rb").read()
    magic, ver, flags = struct.unpack_from("<IHH", raw, 0)
    assert magic == 0x46445045 and ver == 1
    is2bit = (flags & 1) != 0
    adv_y, _, asc, desc, iv_cnt, gl_cnt, bm_sz = struct.unpack_from("<BBhhIII", raw, 16)
    off = 34
    intervals = [struct.unpack_from("<III", raw, off + i * 12) for i in range(iv_cnt)]
    off += iv_cnt * 12
    glyphs = [struct.unpack_from("<BBBBhhHI", raw, off + i * 14) for i in range(gl_cnt)]
    off += gl_cnt * 14
    bm = raw[off : off + bm_sz]
    return adv_y, asc, desc, is2bit, intervals, glyphs, bm

def pack_style_as_2bit(path):
    adv_y, asc, desc, is2bit, intervals, glyphs, bm = read_epdfont(path)
    iv_data = bytearray()
    for a, b, o in intervals:
        iv_data += struct.pack("<III", a, b, o)
    # Re-encode 1-bit bitmaps into 2-bit (level 3 = black, 0 = white) so we exercise
    # CrossPoint's real 2-bit .cpfont path + 12.4 fp4 advanceX + kern/ligature offsets.
    gl_data = bytearray()
    bm_out = bytearray()
    for (w, h, adv_x, _pad, left, top, dlen, doff) in glyphs:
        adv_fp4 = adv_x << 4
        if w == 0 or h == 0 or dlen == 0:
            gl_data += struct.pack("<BBHhhH2xI", w, h, adv_fp4, left, top, 0, len(bm_out))
            continue
        npix = w * h
        out_len = (npix + 3) // 4
        packed = bytearray(out_len)
        for p in range(npix):
            if is2bit:
                lv = (bm[doff + (p >> 2)] >> ((3 - (p & 3)) * 2)) & 3
            else:
                bit = (bm[doff + (p >> 3)] >> (7 - (p & 7))) & 1
                lv = 3 if bit else 0
            if lv:
                packed[p >> 2] |= lv << ((3 - (p & 3)) * 2)
        gl_data += struct.pack("<BBHhhH2xI", w, h, adv_fp4, left, top, out_len, len(bm_out))
        bm_out += packed
    # Include non-empty kern & ligature tables to verify exact section-offset skipping.
    kern_l = struct.pack("<HBHB", ord("A"), 1, ord("V"), 2)
    kern_r = struct.pack("<HBHB", ord("A"), 1, ord("V"), 2)
    kern_m = struct.pack("<4b", 0, -4, -4, 0)
    ligs = struct.pack("<II", (ord("f") << 16) | ord("i"), 0xFB01)
    sections = iv_data + gl_data + kern_l + kern_r + kern_m + ligs + bm_out
    return {
        "iv_cnt": len(intervals), "gl_cnt": len(glyphs),
        "adv_y": min(255, adv_y), "asc": asc, "desc": desc,
        "kl": 2, "kr": 2, "klc": 2, "krc": 2, "lig": 1,
        "sections": sections,
    }

styles = [
    (0, pack_style_as_2bit(sys.argv[1])),
    (1, pack_style_as_2bit(sys.argv[2])),
    (2, pack_style_as_2bit(sys.argv[3])),
]
hdr_sz, toc_sz = 32, 32
cur = hdr_sz + len(styles) * toc_sz
header = struct.pack("<8sHHB19s", b"CPFONT\x00\x00", 4, 1, len(styles), bytes(19))
toc = bytearray()
body = bytearray()
for sid, s in styles:
    toc += struct.pack("<B3xIIBhhHHBBBI4x", sid, s["iv_cnt"], s["gl_cnt"],
                       s["adv_y"], s["asc"], s["desc"],
                       s["kl"], s["kr"], s["klc"], s["krc"], s["lig"], cur)
    cur += len(s["sections"])
    body += s["sections"]
with open(sys.argv[4], "wb") as f:
    f.write(header + toc + body)
PY

  printf '{"fontFamily":1,"fontSize":12,"sdFontFamilyName":"Bookerly"}\n' > "$CP_STG/.crosspoint/settings.json"
  # 13a. Library Menu -> Settings shows "Reader" and hides "Font size" while Reader is selected;
  #      toggling Default font once switches to "Sans" and reveals "Font size".
  cp_set_out="$(printf "Cncncbb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$CP_STG" "$RUNNER" "$APP")"
  echo "$cp_set_out" | grep -q "Reader" || { echo "FAIL: Settings did not show Default font = Reader"; exit 1; }
  echo "$cp_set_out" | grep -q "Font size" || { echo "FAIL: Switching from Reader to Sans did not reveal Font size"; exit 1; }

  # 13b. With custom_fonts=0 & default_font=reader, Love loads Bookerly_12.cpfont
  #      and renders narrative + non-ASCII punctuation via bitmap blitter.
  printf "custom_fonts=0\ndefault_font=reader\nfont_size=medium\n" > "$CP_STG/app/settings.ini"
  rm -f "$CP_STG/app/eenk.log" "$CP_STG/app/active_story"
  cp_play_out="$(printf "ccc" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_TRACE=detail DESSEN_FS_ROOT="$CP_STG" \
    DESSEN_SNAPSHOT="$ROOT/build/test_cpfont_reader.png" "$RUNNER" "$APP")"
  grep -q "font=Bookerly_12.cpfont" "$CP_STG/app/eenk.log" || { echo "FAIL: Bookerly_12.cpfont was not loaded"; exit 1; }
  bm_lines="$(echo "$cp_play_out" | grep -c "bitmap 16," || true)"
  if [[ "$bm_lines" -lt 8 ]]; then
    echo "FAIL: expected >= 8 blitted .cpfont text lines, got $bm_lines"
    exit 1
  fi

  # 13c. Exercise on-demand non-ASCII streaming glyph fault path (accented Latin-1
  #      & typographic punctuation in The Intercept) with Bookerly_12.cpfont.
  if [[ -f "$STAGING/stories/the_intercept/story.bin" ]]; then
    mkdir -p "$CP_STG/stories/the_intercept"
    cp "$STAGING/stories/the_intercept/story.bin" "$CP_STG/stories/the_intercept/"
    rm -f "$CP_STG/app/eenk.log" "$CP_STG/app/active_story"
    # Library order: 0=Love, 1=The Intercept -> open The Intercept (nc) and advance (cc)
    printf "ncccb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
      DESSEN_FS_ROOT="$CP_STG" "$RUNNER" "$APP" >/dev/null
    grep -q "font=Bookerly_12.cpfont" "$CP_STG/app/eenk.log" || { echo "FAIL: The Intercept did not load Bookerly_12.cpfont"; exit 1; }
  fi

  # 13d. Nearest-size + visible /fonts/ root fallback + legacy fontSize slot (2 -> 16pt, snaps to 12pt)
  mkdir -p "$CP_STG/fonts/Bookerly"
  mv "$CP_STG/.fonts/Bookerly/Bookerly_12.cpfont" "$CP_STG/fonts/Bookerly/Bookerly-SD_12.cpfont"
  rm -rf "$CP_STG/.fonts" "$CP_STG/app/eenk.log" "$CP_STG/app/active_story"
  printf '{"fontFamily":1,"fontSize":2,"sdFontFamilyName":"Bookerly"}\n' > "$CP_STG/.crosspoint/settings.json"
  printf "cb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$CP_STG" "$RUNNER" "$APP" >/dev/null
  grep -q "font=Bookerly-SD_12.cpfont" "$CP_STG/app/eenk.log" || { echo "FAIL: /fonts/ non-canonical nearest-size .cpfont fallback failed"; exit 1; }
  echo "  PASS"
fi

# 14. Z-machine story-language auto-detection & French UTF-8/ZSCII support (synthetic french_demo.z5)
if [[ -f "$ROOT/test/fixtures/french_demo/french_demo.z5" ]]; then
  echo "[test 14] Z-machine French i18n (french_demo.z5 auto-detect, custom Unicode table, elisions, palettes)..."
  ZFR_STG="$STAGING/z_fr"
  rm -rf "$ZFR_STG" && mkdir -p "$ZFR_STG/eenk" "$ZFR_STG/app/fonts"
  cp "$ROOT/test/fixtures/french_demo/french_demo.z5" "$ZFR_STG/eenk/"
  cp "$PLUGIN_DIR/fonts"/*.epdfont "$ZFR_STG/app/fonts/"
  printf "custom_fonts=1\ndefault_font=serif\nfont_size=small\n" > "$ZFR_STG/app/settings.ini"

  # Run with EN UI locale to prove palette language follows the story dictionary (lang=fr),
  # submit an accented French command via KB ("examiner boîte" -> inserts into cmd bar -> tap [↵] at 448,515)
  # and open ACT tab!
  zfr_out="$(printf "ct150,515;examiner boîte\nt448,515;t180,598;b" | DESSEN_LOCALE=en DESSEN_PSRAM=1 \
    DESSEN_BOARD=both DESSEN_SCREEN=480x800 DESSEN_SEED=42 \
    DESSEN_FS_ROOT="$ZFR_STG" "$RUNNER" "$APP")"
  grep -q "lang=fr" <<< "$zfr_out" || { echo "FAIL: french_demo.z5 did not auto-detect lang=fr"; exit 1; }
  grep -q "role=smart val=prendre" <<< "$zfr_out" || { echo "FAIL: missing French Smart Strip verb prendre"; exit 1; }
  grep -q "role=move val=regarder" <<< "$zfr_out" || { echo "FAIL: missing French MOVE look command regarder"; exit 1; }
  grep -q "role=verb val=examiner" <<< "$zfr_out" || { echo "FAIL: missing French ACT verb examiner"; exit 1; }
  grep -q "prose_word.*| atelier" <<< "$zfr_out" || { echo "FAIL: French elision 'L'atelier' was not recognized as interactive prose word"; exit 1; }
  grep -q "ordinateur" <<< "$zfr_out" || { echo "FAIL: accented command 'examiner boîte' did not parse via custom Unicode table in VM"; exit 1; }
  [[ -f "$ZFR_STG/app/save-french_demo.sav" ]] || { echo "FAIL: per-turn Quetzal save-french_demo.sav was not persisted"; exit 1; }
  echo "  PASS"
fi

# 15. Buttons-only PSRAM board (X4 Classic) cleanly guards Z-machine stories
if [[ -f "$ROOT/test/fixtures/zork1.z3" ]]; then
  echo "[test 15] Z-machine touch-required guard on buttons-only board (X4 Classic)..."
  ZBTN_STG="$STAGING/z_btn"
  rm -rf "$ZBTN_STG" && mkdir -p "$ZBTN_STG/stories/zork1"
  cp "$ROOT/test/fixtures/zork1.z3" "$ZBTN_STG/stories/zork1/"
  # Select zork1 (c) -> Touch Required modal appears -> dismiss (c) -> exit Library (b)
  zbtn_out="$(printf "ccb" | DESSEN_LOCALE=en DESSEN_PSRAM=1 DESSEN_BOARD=buttons \
    DESSEN_SCREEN=480x800 DESSEN_FS_ROOT="$ZBTN_STG" "$RUNNER" "$APP")"
  grep -q "TOUCH REQUIRED" <<< "$zbtn_out" || { echo "FAIL: missing TOUCH REQUIRED modal on buttons-only board"; exit 1; }
  grep -q "touchscreen" <<< "$zbtn_out" || { echo "FAIL: missing touch explanation in modal"; exit 1; }
  echo "  PASS"
fi

# 16. Z-Blorb streaming IFmd metadata in Library + Z-code Catalog install (zcode_files)
if [[ -f "$ROOT/test/fixtures/zork1.z3" ]]; then
  echo "[test 16] Z-Blorb IFmd Library metadata & Z-code Catalog (zcode_files) install..."
  ZCAT_STG="$STAGING/z_cat"
  ZNET_STG="$STAGING/z_net"
  rm -rf "$ZCAT_STG" "$ZNET_STG"
  mkdir -p "$ZCAT_STG/stories" "$ZNET_STG/t0mg.github.io/eenk/assets/zcode"

  # Build a compact valid Z-Blorb wrapping zork1.z3 with IFmd title + author
  python3 - "$ROOT/test/fixtures/zork1.z3" "$ZNET_STG/t0mg.github.io/eenk/assets/zcode/zork1.zblorb" <<'PY'
import struct, sys
zcod = open(sys.argv[1], "rb").read()
xml = (b'<?xml version="1.0"?><ifindex><story>'
       b'<bibliographic><title>Zork I: Underground</title><author>Infocom</author></bibliographic>'
       b'</story></ifindex>')
def chunk(cid, data):
    pad = b"\x00" if (len(data) & 1) else b""
    return cid + struct.pack(">I", len(data)) + data + pad
c_zcod = chunk(b"ZCOD", zcod)
c_ifmd = chunk(b"IFmd", xml)
body = b"IFRS" + c_zcod + c_ifmd
open(sys.argv[2], "wb").write(b"FORM" + struct.pack(">I", len(body)) + body)
PY

  cat > "$ZNET_STG/t0mg.github.io/eenk/catalog.json" <<'JSON'
{
  "zork1": {
    "title": "Zork I: Underground",
    "author": "Infocom",
    "description": "The Great Underground Empire.",
    "zcode_files": ["../assets/zcode/zork1.zblorb"],
    "action": { "label": "Requires eenk v0.2+", "href": "https://ifdb.org/" }
  }
}
JSON

  # Empty library -> Confirm opens Catalog -> Confirm opens detail -> Confirm installs Z-Blorb -> OK (c) -> Back (b) -> Back to Library (b) -> Exit (b)
  zcat_out="$(printf "ccccbbb" | DESSEN_LOCALE=en DESSEN_PSRAM=1 DESSEN_BOARD=both \
    DESSEN_SCREEN=480x800 DESSEN_FS_ROOT="$ZCAT_STG" DESSEN_NET_ROOT="$ZNET_STG" \
    "$RUNNER" "$APP")"
  grep -q "Install (Z-Code)" <<< "$zcat_out" || { echo "FAIL: missing Z-Code card label in catalog"; exit 1; }
  grep -q "Free download (Z-Machine)" <<< "$zcat_out" || { echo "FAIL: missing Z-Code detail status in catalog"; exit 1; }
  grep -q "Zork I: Underground" <<< "$zcat_out" || { echo "FAIL: Z-Blorb IFmd title missing in Library after install"; exit 1; }
  grep -q "Infocom" <<< "$zcat_out" || { echo "FAIL: Z-Blorb IFmd author missing in Library after install"; exit 1; }
  echo "  PASS"
fi

# 17. Inline <a>...</a> choice links (underlines + 1-tap activation before reveal, both .epdfont and native font)
if [[ -f "$ROOT/test/fixtures/inline_links_demo/story.bin" ]]; then
  echo "[test 17] Inline choice links (<a>...</a> underline + 1-tap before reveal, serif & native)..."
  IL_STG="$STAGING/inline_links"
  rm -rf "$IL_STG" && mkdir -p "$IL_STG/stories/inline_links_demo" "$IL_STG/app/fonts"
  cp "$ROOT/test/fixtures/inline_links_demo/story.bin" "$IL_STG/stories/inline_links_demo/"
  cp "$PLUGIN_DIR/fonts"/*.epdfont "$IL_STG/app/fonts/" 2>/dev/null || true

  # 17a. Serif (.epdfont) mode: open story (c), find the 2px solid underline for "north" (first link),
  # verify 3+ underlines drawn (north + wrapped cloak link + bold examine link; NOT inactive "locked cellar"),
  # then tap directly on "north" WITHOUT revealing choices and verify we jumped straight to "The bar is pitch dark."
  il_serif_out="$(printf "c\n" | DESSEN_LOCALE=en DESSEN_PSRAM=1 DESSEN_BOARD=both \
    DESSEN_SCREEN=480x800 DESSEN_FS_ROOT="$IL_STG" "$RUNNER" "$APP")"
  # Extract first underline fill (width < 400 to exclude full-width 448px choice separator rule)
  north_tap="$(python3 - "$il_serif_out" <<'PY'
import re, sys
fills = re.findall(r'fill (\d+),(\d+) (\d+)x2 c4', sys.argv[1])
links = [(int(x), int(y), int(w)) for x, y, w in fills if int(w) < 400]
assert len(links) >= 4, f"Expected >=4 active underline spans (north + wrapped cloak + examine), got {links}"
x, y, w = links[0]
print(f"{x + w // 2},{y - 10}")
PY
)"
  rm -rf "$IL_STG/app/save-"* "$IL_STG/app/active_story"
  il_tap_out="$(printf "c\nt%s\nb\n" "$north_tap" | DESSEN_LOCALE=en DESSEN_PSRAM=1 DESSEN_BOARD=both \
    DESSEN_SCREEN=480x800 DESSEN_FS_ROOT="$IL_STG" "$RUNNER" "$APP")"
  # After tapping "north", we are in the bar (only 1 active underline: "return to foyer"; old foyer links suppressed)
  python3 - "$il_tap_out" <<'PY'
import re, sys
frames = sys.argv[1].split("\nrefresh\n")
bar_frames = [f for f in frames if "Inline Links Demo" in f and len([1 for _,_,w in re.findall(r'fill (\d+),(\d+) (\d+)x2 c4', f) if int(w) < 400]) == 1]
assert bar_frames, "Expected post-tap Bar frame with exactly 1 active inline link (old-turn links suppressed)"
PY

  # 17b. Native CrossPoint font mode (custom_fonts=0): verify inline link underlines & 1-tap activation work too.
  rm -rf "$IL_STG/app/save-"* "$IL_STG/app/active_story"
  printf "custom_fonts=0\ndefault_font=sans\n" > "$IL_STG/app/settings.ini"
  il_nat_out="$(printf "c\n" | DESSEN_LOCALE=en DESSEN_PSRAM=1 DESSEN_BOARD=both \
    DESSEN_SCREEN=480x800 DESSEN_FS_ROOT="$IL_STG" "$RUNNER" "$APP")"
  nat_tap="$(python3 - "$il_nat_out" <<'PY'
import re, sys
fills = re.findall(r'fill (\d+),(\d+) (\d+)x2 c4', sys.argv[1])
links = [(int(x), int(y), int(w)) for x, y, w in fills if int(w) < 400]
assert len(links) >= 4, f"Expected >=4 native active underline spans, got {links}"
x, y, w = links[0]
print(f"{x + w // 2},{y - 8}")
PY
)"
  rm -rf "$IL_STG/app/save-"* "$IL_STG/app/active_story"
  il_nat_tap="$(printf "c\nt%s\nb\n" "$nat_tap" | DESSEN_LOCALE=en DESSEN_PSRAM=1 DESSEN_BOARD=both \
    DESSEN_SCREEN=480x800 DESSEN_FS_ROOT="$IL_STG" "$RUNNER" "$APP")"
  grep -q "The bar is pitch dark" <<< "$il_nat_tap" || { echo "FAIL: native 1-tap on inline link 'north' did not advance to bar"; exit 1; }
  echo "  PASS (serif + native underlines, 1-tap before reveal, old-turn suppression)"
fi

echo "All eenk-dessen tests passed!"
