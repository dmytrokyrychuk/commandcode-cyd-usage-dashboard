# LVGL PC simulator — architecture & notes

Renders the CYD dashboard screen on a dev machine (no hardware). One binary:
`sim/build/ccyd_sim` — a 320x240 SDL2 window driven by the *same* LVGL widget
code the ESP32 panel runs.

## How it stays honest

```
test/fixtures/*.json ──> cc::parse::* (src/cc_parse.cpp, REAL parser)
                          └──> cc::UsageSnapshot
                                 └──> ui::setDashboardData()   (injection API,
                                      src/ui/dashboard.cpp     src/ui/dashboard.h)
                                          └──> LVGL 8.3.11 widgets
                                                 └──> flush: RGB565 -> ARGB8888
                                                      -> SDL texture + /tmp .bmp
```

- **Shared screen module.** `src/ui/dashboard.cpp` was extracted verbatim from
  `src/ui/display.cpp` (commit 53aeecb). Firmware and sim compile the same
  file; only the data wiring differs — the firmware supplies `cc::latest()`,
  `cc::syncProgress()`, `net::` values and `cc::requestRefresh` through the
  setters in `dashboard.h` (data, progress bar, net info, refresh callback);
  the sim supplies fixture snapshots. Arduino headers are banned from
  `dashboard.{h,cpp}` — that's what makes it host-compilable.
- **Real parser path.** The sim parses fixtures with `cc_parse.cpp` +
  ArduinoJson v7, i.e. the exact firmware data path. A renamed schema field
  that the fixtures still contain will render wrong in the sim *and* in the
  native unit tests — by design.
- **Pixel assertions.** `tools/sim_check.py` reads the 24-bit BMP with stdlib
  only and asserts screen/row colors plus the *segment count* of each of the
  three 24-segment bars (emerald `0x10b981` filled, dim `0x143226` unfilled):
  the ok scenario must light 10/14/8, the degraded one 24/0/0 (the >100%
  display guard clamps the bar to full). The geometry constants are mirrored
  from `src/ui/dashboard.cpp` (rows at y=20/82/144, 10×16 segments on a 12px
  pitch from x=17), so a layout drift fails loudly instead of silently
  sampling the gap. The dashboard has no entry animation, so renders are
  deterministic per scenario.
- **Progress-strip assertions.** The 5 px sync-progress bar (`kProgH`, full
  width at y=0..4) replaced the old header timer line. `sim_check.py` counts
  status-colored pixels along y=2 (ok: 144 px emerald at fake 45% progress;
  degraded: full-width amber at 100%) and asserts the strip stops exactly at
  y=4 — the old (2,2) screen-bg sample now sits under the bar.
- **Pager-aware pill assertions.** The screen is now a two-page horizontal
  scroll-snap pager (dashboard at x=0, network info at x=320; `ccyd_sim
  --page info` scrolls to page 1 before shooting). `sim_check.py` counts the
  Sync pill's navy `0x233043` in the bottom-right box and asserts it is
  *absent* on page 0 and *present* (with `--info`) on page 1 — so the
  button's move onto the info page is pinned, not just its look.

## Dependency version policy (do not drift)

| Dep | Version | Rule |
|---|---|---|
| LVGL (sim) | 8.3.11 | **Pinned to the firmware's `.pio/libdeps/cyd/lvgl` tree**, copied by `sim/prepare.sh`. Never bump the sim ahead of the firmware; LVGL 9.x is API-incompatible (different tick, display/color_depth model) and would fork the UI code. |
| ArduinoJson | v7 (same resolved copy) | Vendored from `.pio/libdeps/native/ArduinoJson` by prepare.sh. |
| SDL2 | distro (noble: 2.30.0) | Video/events/render only. |
| lv_drivers | **not used** | Deliberately dropped: its own version pinning vs LVGL minor is a drift hazard, and the ~60-line custom SDL driver in `sim_main.cpp` is simpler + doubles as the screenshot source. Fallback if the custom driver ever misbehaves: vendor `lv_drivers@release/v8.3`. |

## LVGL 8.3 API notes that bit us / would bite next time

- 8.3 has **no** `lv_tick_set_cb()` and **no** `disp_drv.color_depth` — both
  are LVGL 9. The sim uses `lv_tick_inc(delta)` from `SDL_GetTicks()` and
  flushes RGB565 (as the panel does), converting to ARGB8888 itself.
- `sim/lv_conf.h` is **generated** from the root `lv_conf.h` by prepare.sh
  with two asserted patches: `LV_TICK_CUSTOM 0` (Arduino `millis()`),
  `LV_MEM_SIZE 256K` (host can be generous). Anchors assert, so firmware
  lv_conf edits fail loudly instead of silently desyncing.
- **LV_SPRINTF_USE_FLOAT** must be 1: `lv_label_set_text_fmt("$%.2f left")`
  silently renders `$f left` with LVGL's tiny printf when float support is
  off. The sim's screenshot caught this (fixed firmware-wide in 612407c).
- Built-in Montserrat fonts are ASCII-only: `·` (U+00B7) renders as a tofu
  box; header separators use `-`.

## Simulator quirks

- `credits_full.json`'s fiveHour `resetAt` (1786800000 = 2026-08-15) is a
  *captured* timestamp that ages out. `buildSnapshot()` re-pins both window
  countdowns relative to sim `now` instead of editing the shared fixture
  (native parser tests assert its literal values). It also overrides the
  window values (43% / 60%) and the derived MONTHLY window's inputs
  (`totalCost` 36 over allowance 36 + 75.99 = 32%, `periodEndEpoch` +3d5h)
  so the three bars show distinct, deterministic fill counts (10/14/8) for
  the checker.
- MONTHLY is not an API field: `cc::monthlyWindow()` derives it as
  usage-summary `totalCost` over the spend-invariant allowance
  (`totalCost + remainingCredits`), resetting at the subscription
  `currentPeriodEnd` (see docs/api-notes.md). The degraded scenario leaves
  it absent -> "n/a" + an all-dim bar.
- Degraded scenario (`--scenario degraded`): whoami + empty credits ->
  "n/a" values for weekly/monthly. Row 0 carries the >100% display-guard
  fixture (fiveHour 61.5/50 = 123%): the checker asserts a full red bar and
  the "100%+" clamped label instead of the raw inflated number. The balance
  label is created green and stays green even for "n/a" text (pre-existing
  cosmetic quirk in `dashboard_refresh_cb`; the checker documents it).
- `--frames N` also prints the LVGL pool report (total/used/frag): the
  firmware runs the identical widget code in a 32 KB pool, so this is the
  cheap early-warning for LV_MEM_SIZE pressure.
- In a sandbox/WSL-headless shell, run with `SDL_VIDEODRIVER=dummy`: the
  window is created hidden for `--frames` anyway, and the flush buffer —
  not the window — is the screenshot source.
- Screenshots are true 24-bit BMPs; write to `*.bmp`. (Convert with
  `magick`/GIMP if needed — the stdlib reader in sim_check.py handles them.)

## Flags

    --scenario degraded   partial-data scenario (all windows n/a)
    --page dash|info      start on dashboard (x=0) or info page (x=320)
    --frames N            exit after N composited frames (headless proof)
    --screenshot out.bmp  write the last framebuffer as BMP
    --data DIR            fixture dir (default: "data", auto-probes sim/data and
                          data/ so root-dir and sim-dir launches both work)

## Commands

    ./sim/prepare.sh && ./sim/build.sh
    ./sim/build/ccyd_sim                                   # interactive
    ./sim/build/ccyd_sim --frames 60 --screenshot /tmp/d.bmp
    python3 tools/sim_check.py /tmp/d.bmp                  # exit 0 = rendered
    python3 tools/sim_check.py /tmp/d_na.bmp --degraded
    ./sim/build/ccyd_sim --page info --frames 60 --screenshot /tmp/i.bmp
    python3 tools/sim_check.py /tmp/i.bmp --info           # Sync pill on page 1
