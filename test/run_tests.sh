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
mkdir -p "$STAGING/stories"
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
  # 3. Play PSYPHON with custom Quantico + Quantico-italic .epdfont, make a choice, save
  echo "[test 3] Play PSYPHON (custom .epdfont + rich text + ENK3 save)..."
  out="$(printf "nnccbb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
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

  # 5. Relaunch after simulated sleep -> should auto-resume PSYPHON directly, then Back clears active_story
  echo "[test 5] Auto-resume PSYPHON after wake (no library navigation needed)..."
  out="$(printf "bb" | DESSEN_PSRAM=1 DESSEN_BOARD=both DESSEN_SCREEN=480x800 \
    DESSEN_FS_ROOT="$STAGING" "$RUNNER" "$APP")"
  echo "$out" | grep -q "Resuming story" || { echo "FAIL: did not show Resuming splash"; exit 1; }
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

echo "All eenk-dessen tests passed!"
