# CommandCode CYD Usage Dashboard

ESP32 "Cheap Yellow Display" (ESP32-2432S028R, 320x240 ILI9341 + XPT2046 touch)
firmware that shows live CommandCode account usage on the touchscreen, with a
built-in web UI for WiFi + API-token provisioning.

![CYD on my desk](./docs/desk.png)

![CYD close up](./docs/cyd.png)

## Build

```sh
pio run -e cyd
```

PlatformIO Core 6.x with the `espressif32` platform. The first build downloads
the toolchain and libraries.

## Flash

```sh
pio run -e cyd -t upload
pio device monitor
```

## PC simulator (no hardware)

```sh
sudo apt-get install -y cmake libsdl2-dev        # once
pio run -e cyd                                   # once (populates .pio/libdeps)
./sim/prepare.sh && ./sim/build.sh
./sim/build/ccyd_sim                             # 320x240 SDL window (WSLg / X11)
./sim/build/ccyd_sim --scenario degraded
./sim/build/ccyd_sim --frames 60 --screenshot /tmp/d.bmp
python3 tools/sim_check.py /tmp/d.bmp            # pixel assertions; exit 0 = rendered
```

The sim renders `src/ui/dashboard.cpp` — the same code the panel runs — with
`test/fixtures` JSON parsed by the real `cc_parse.cpp` path, so schema drift
breaks it loudly. LVGL is version-pinned to the firmware's 8.3.11 tree;
`sim/prepare.sh` vendors it and generates `sim/lv_conf.h` from the firmware
config. See `docs/simulator.md`.

## Hardware notes

- 2.4 GHz WiFi only (ESP32 limitation).
- CYD rev variants differ on the touch reset/IRQ pins; this firmware uses the
  widely-verified map in `src/boards/cyd.h`.
- No PSRAM on the standard CYD — LVGL pool and JSON buffers are sized for ~300 KB heap.

## Status

Finished personal firmware — all phases are running on the desk panel pictured
above: live CommandCode usage polling (4 endpoints + fallbacks, defensive
parser), two-page swipeable dashboard, WiFi/token provisioning web UI with
captive portal, OTA updates, and SNTP-synced reset countdowns. The CommandCode
endpoints are unofficial; if they change, the fixtures in `test/fixtures/` and
`docs/api-notes.md` are where drift shows up first.
