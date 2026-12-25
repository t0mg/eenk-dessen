#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
RUNNER="$ROOT/deps/dessen/build/dessen"
APP="$ROOT/build/eenk.bin"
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
printf "" | DESSEN_BOARD=buttons DESSEN_MANIFEST="$ROOT/manifest.json" \
  "$RUNNER" "$APP" >/dev/null 2>&1
rc=$?
set -e
if [[ "$rc" -ne 103 ]]; then
  echo "FAIL: expected exit 103 (DSN_EXIT_NEEDS) without PSRAM, got $rc"
  exit 1
fi
echo "  PASS (exit 103)"

# Stage sample stories if available from sibling ../eenk or deps/eenk.
STORY_SRC=""
if [[ -d "$ROOT/../eenk/docs/assets-webonly/stories" ]]; then
  STORY_SRC="$ROOT/../eenk/docs/assets-webonly/stories"
elif [[ -d "$ROOT/deps/eenk/stories" ]]; then
  STORY_SRC="$ROOT/deps/eenk/stories"
fi

rm -rf "$STAGING"
mkdir -p "$STAGING/stories" "$STAGING/app/fonts"
if [[ -d "$ROOT/assets/fonts" ]]; then
  cp "$ROOT/assets/fonts"/*.epdfont "$STAGING/app/fonts/" 2>/dev/null || true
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
  # 9. Verify bundled Literata serif font (serif-small), halftoned centered Story Menu,
  #    Settings modal persistence, and non-shrinking submenu geometry.
  echo "[test 9] Bundled Literata serif + halftoned centered modals + Settings..."
  SET_STG="$STAGING/set_test"
  rm -rf "$SET_STG" && mkdir -p "$SET_STG/stories/love" "$SET_STG/app/fonts"
  cp "$STAGING/stories/love"/* "$SET_STG/stories/love/"
  cp "$ROOT/assets/fonts"/*.epdfont "$SET_STG/app/fonts/"

  # Open Love (has font='serif-small') -> long-press Confirm (C) opens halftoned STORY MENU
  # -> down to Settings (n) -> Confirm opens SETTINGS -> toggle Custom fonts Off (c)
  # -> down to Default font (n) -> toggle Serif (c) -> Back to Story Menu (b) -> Back to story (b)
  out="$(printf "cCnccncbb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_TRACE=detail DESSEN_FS_ROOT="$SET_STG" "$RUNNER" "$APP")"
  echo "$out" | grep -q "STORY MENU" || { echo "FAIL: missing centered STORY MENU title"; exit 1; }
  echo "$out" | grep -q "SETTINGS" || { echo "FAIL: missing SETTINGS modal"; exit 1; }
  echo "$out" | grep -q "Custom fonts" || { echo "FAIL: missing Custom fonts setting"; exit 1; }
  echo "$out" | grep -q "Default font" || { echo "FAIL: missing Default font setting"; exit 1; }
  # Halftone backdrop must be drawn exactly once per modal session (24 strips of <=32px below top status bar)
  ht_count="$(echo "$out" | grep -c "bitmap 0,.* 480x.* m0 c1" || true)"
  if [[ "$ht_count" -lt 20 || "$ht_count" -gt 26 ]]; then
    echo "FAIL: expected 20..26 halftone white backdrop strips (once per modal session), got $ht_count"
    exit 1
  fi
  echo "$out" | grep -q "CHRG 72%" || { echo "FAIL: missing battery widget in menu top bar"; exit 1; }
  # Verify settings persisted to settings.ini and live font switch took effect
  [[ -f "$SET_STG/app/settings.ini" ]] || { echo "FAIL: settings.ini not saved"; exit 1; }
  grep -q "custom_fonts=0" "$SET_STG/app/settings.ini" || { echo "FAIL: custom_fonts=0 not persisted"; exit 1; }
  grep -q "default_font=serif" "$SET_STG/app/settings.ini" || { echo "FAIL: default_font=serif not persisted"; exit 1; }
  grep -q "font=serif-small" "$SET_STG/app/eenk.log" || { echo "FAIL: Love did not load bundled serif-small"; exit 1; }
  grep -q "font=serif " "$SET_STG/app/eenk.log" || { echo "FAIL: toggling settings did not live-switch to serif"; exit 1; }
  echo "  PASS"
fi

echo "All eenk-dessen tests passed!"
