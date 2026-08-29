#!/usr/bin/env bash
# sim/prepare.sh — generate sim/{vendor/lvgl, vendor/arduinojson, lv_conf.h, data/}
# Idempotent; re-run after firmware lv_conf.h or fixture changes. Use --force
# to re-vendor from scratch.
set -euo pipefail
SIM_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(dirname "$SIM_DIR")"
VENDOR="$SIM_DIR/vendor"
mkdir -p "$VENDOR"

# 1) LVGL core: byte-identical to what the firmware compiles (version parity
#    is a hard requirement — see .hermes/plans/2026-08-29_181456 plan,
#    "Dependency version decisions").
SRC="$REPO/.pio/libdeps/cyd/lvgl"
[ -d "$SRC" ] || { echo "ERROR: $SRC missing — run 'pio run -e cyd' first"; exit 1; }
if [ ! -d "$VENDOR/lvgl" ] || [ "${1:-}" = "--force" ]; then
    rm -rf "$VENDOR/lvgl"
    cp -a "$SRC" "$VENDOR/lvgl"
    grep -q 'LVGL_VERSION_MINOR 3' "$VENDOR/lvgl/lvgl.h" \
        && grep -q 'LVGL_VERSION_PATCH 11' "$VENDOR/lvgl/lvgl.h" \
        || { echo "ERROR: vendored lvgl is not 8.3.11"; exit 1; }
fi

# 2) ArduinoJson: cc_parse.cpp needs it host-side. Prefer the already-resolved
#    native-env copy; fall back to the cyd one (same v7 line).
AJ_SRC="$REPO/.pio/libdeps/native/ArduinoJson"
[ -d "$AJ_SRC" ] || AJ_SRC="$REPO/.pio/libdeps/cyd/ArduinoJson"
[ -d "$AJ_SRC" ] || { echo "ERROR: ArduinoJson not fetched — run 'pio test -e native'"; exit 1; }
if [ ! -d "$VENDOR/arduinojson" ] || [ "${1:-}" = "--force" ]; then
    rm -rf "$VENDOR/arduinojson" && cp -a "$AJ_SRC" "$VENDOR/arduinojson"
    grep -q 'ARDUINOJSON_VERSION_MAJOR 7' "$VENDOR/arduinojson/src/ArduinoJson/version.hpp" \
        || { echo "ERROR: ArduinoJson v7 expected"; exit 1; }
fi

# 3) sim lv_conf.h = firmware config + 2 host patches (tick source, heap pool).
#    Keep LV_COLOR_DEPTH 16 and all fonts/features identical to the firmware so
#    the sim renders exactly what the panel shows.
cp -f "$REPO/lv_conf.h" "$SIM_DIR/lv_conf.h"
python3 - "$SIM_DIR/lv_conf.h" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
patches = [
    # Arduino.h/millis() don't exist host-side; sim_main drives lv_tick_inc().
    ('#define LV_TICK_CUSTOM 1',
     '#define LV_TICK_CUSTOM 0  /* sim: lv_tick_inc() from SDL_GetTicks in sim_main.cpp */'),
    # 32 KB is the no-PSRAM ESP32 budget; the sim can be generous.
    ('#define LV_MEM_SIZE (32U * 1024U)          /*[bytes] - sized for no-PSRAM ESP32*/',
     '#define LV_MEM_SIZE (256U * 1024U)         /* sim-only; firmware keeps 32 KB */'),
]
for old, new in patches:
    assert old in s, f"anchor missing: {old!r} — firmware lv_conf.h changed; update prepare.sh"
    s = s.replace(old, new)
open(p, "w").write(s)
PY

# 4) fixtures -> sim/data (small copies; sim runs from sim/ or with --data)
mkdir -p "$SIM_DIR/data"
cp -f "$REPO"/test/fixtures/whoami_full.json "$REPO"/test/fixtures/credits_full.json \
      "$REPO"/test/fixtures/sub_full.json "$REPO"/test/fixtures/summary_alt_tokens.json \
      "$REPO"/test/fixtures/credits_empty.json "$REPO"/test/fixtures/sub_no_plan.json \
      "$SIM_DIR/data/"
echo "prepare: OK"
