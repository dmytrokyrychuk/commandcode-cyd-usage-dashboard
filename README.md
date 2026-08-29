# CommandCode CYD Usage Dashboard

ESP32 "Cheap Yellow Display" (ESP32-2432S028R, 320x240 ILI9341 + XPT2046 touch)
firmware that shows live CommandCode account usage on the touchscreen, with a
built-in web UI for WiFi + API-token provisioning.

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

## Hardware notes

- 2.4 GHz WiFi only (ESP32 limitation).
- CYD rev variants differ on the touch reset/IRQ pins; this firmware uses the
  widely-verified map in `src/boards/cyd.h`.
- No PSRAM on the standard CYD — LVGL pool and JSON buffers are sized for ~300 KB heap.

## Status

Phase 1: display + touch bring-up with an animated demo gauge. See
`.hermes/plans/` for the full roadmap; `docs/api-notes.md` for the (unofficial)
CommandCode endpoint schemas captured in later phases.
