# CommandCode CYD Usage Dashboard — Implementation Plan (High-Level)

> **For Hermes:** Use subagent-driven-development skill to implement this plan phase-by-phase.

**Goal:** A PlatformIO firmware for the ESP32 "Cheap Yellow Display" (CYD, ESP32-2432S028R) that shows live CommandCode account usage on the 320x240 touchscreen, and ships a built-in web UI for configuring the CommandCode API token and WiFi credentials.

**Architecture:** Single ESP32 firmware with three layers: (1) a *config/persistence* layer (NVS via `Preferences`) storing WiFi SSID/pass + API token; (2) a *provisioning web server* (async HTTP + single-page HTML stored in PROGMEM, captive-portal on first boot) for entering WiFi and token, plus Basic-Auth once on the LAN; (3) a *UI/refresh loop* that polls the CommandCode usage endpoints over HTTPS with `WiFiClientSecure` + `ArduinoJson`, caches the last good snapshot, and renders gauges on the display via LVGL.

**Tech Stack:** PlatformIO (`esp32` framework, Arduino), LVGL 8 + LovyanGFX (ILI9341 320x240, XPT2046 touch), ESPAsyncWebServer + AsyncTCP (or core `WebServer` as fallback), `HTTPClient`/`WiFiClientSecure` with pinned CA bundle, `ArduinoJson` v7, `Preferences` (NVS), LittleFS reserved for assets/fallback storage.

---

## Current context / assumptions

- Repo `/home/dmytro/personal/commandcode-cyd-usage-dashboard` is currently empty (fresh git init). Everything is built from scratch.
- Hardware assumed: standard CYD rev with ILI9341 (320x240, SPI), XPT2046 touch,背光 on GPIO21. PSRAM: **none** — budget RAM accordingly (LVGL pool ≤ 32 KB, JSON docs small, HTML in PROGMEM).
- CommandCode usage data source (unofficial, confirmed by community integrations `pi-commandcode-provider`, `pi-sub`, `commandcode-goat-usagebar`):
  - `GET https://api.commandcode.ai/alpha/whoami` — account identity/plan
  - `GET https://api.commandcode.ai/alpha/billing/credits` — credit balance + rolling (5-hour) and weekly usage windows
  - `GET https://api.commandcode.ai/alpha/billing/subscriptions` — current plan
  - `GET https://api.commandcode.ai/alpha/usage/summary` — period usage totals
  - Auth: `Authorization: Bearer <API key>` (the same `user_...` key used by the CLI/Provider API; no cookies).
  - Fallbacks if `/alpha/*` breaks: `https://api.commandcode.ai/internal/billing/credits` and `/internal/usage/summary`.
- These are **undocumented, unstable endpoints** — the design must degrade gracefully (see Risks).
- TLS to `api.commandcode.ai` is required; bundle a trust anchor for the issuing CA (letsencrypt ISRG Root X1 today — verify at build time) rather than `setInsecure()`.

## Proposed approach (key decisions)

| Decision | Choice | Why |
|---|---|---|
| Display stack | LVGL 8 + LovyanGFX | Gauges/bars/arc widgets out of the box, touch support, works on CYD pins with the community board defs |
| HTTP server | ESPAsyncWebServer | Non-blocking so the LVGL loop and polling don't stall the config UI |
| Provisioning | Built-in AP + captive portal on first boot / WiFi failure | No serial console needed by end user |
| Config storage | `Preferences` (NVS) | Simple, survives reboots; token never echoed back fully to the browser |
| API fetch | Background task (core 1) + JSON into a mutex-guarded snapshot | Keep UI responsive on core 0 |
| Rendering | 4 LVGL "screens": Dashboard, Detail, Settings-status, Error/Offline | Touch navigation |

---

## Phases

### Phase 1 — PlatformIO project skeleton & display bring-up
- Create `platformio.ini`: env `cyd` on `esp32dev` board, 4 MB flash (`esp32-2432s028r` variant if you prefer the `luatos/esp32` board def), `lvgl@~8.3`, `lovyanlgfx`, `ArduinoJson@^7`, `ESP32 AsyncTCP`, `ESPAsyncWebServer`.
- Create `src/main.cpp` with LVGL halo loop (`lv_timer_handler()` every ~5 ms via `lv_task_handler` on a 2 ms tick) and a `src/boards/cyd.h` pin mapping (SPI 15/2/18, CS 15, DC 4, RST -1, BL 21, touch CS 33, IRQ 36, MOSI 13, MISO 12, CLK 14).
- **Validate:** "Hello dashboard" demo screen with an arc gauge visible on the CYD; touch hit-testing works.

### Phase 2 — Config store + WiFi client logic
- `src/config.h/.cpp`: struct `DeviceConfig { ssid, pass, api_token, refresh_interval_s, basic_auth_user/pass }` persisted via `Preferences`; helpers `loadConfig/saveConfig/isProvisioned()`.
- Boot logic in `main.cpp`: if provisioned → `WiFi.begin()`, retry ~15 s; if fails or unprovisioned → SoftAP `CYD-Setup` (open), start web server, launch captive portal (DNS redirect on `/`), show "Configure me at 192.168.4.1" on screen.
- Auto-reconnect + fallback to AP mode after N failed attempts; `WiFi.setHostname("cmdcode-cyd")`.
- **Validate:** joining a 2.4 GHz network from a saved config; AP mode appears when creds are wrong.

### Phase 3 — Provisioning web UI (token + WiFi)
- `web/index.html.gz` embedded via `PROGMEM`/LittleFS: single-page form with
  - WiFi section: SSID (with scan dropdown via `GET /api/scan`), password, "Test & Save".
  - CommandCode section: API token (write-only field — UI shows only `user_…1a2b` masked fingerprint from `POST /api/config` response), refresh interval, "Test token" button.
  - Device section: Basic-Auth credentials, reboot button.
- Endpoints (async server, `src/web.h/.cpp`):
  - `GET /` (portal page), `GET /generate_204` + `/hotspot-detect.html` → redirect (captive portal)
  - `GET /api/state` → JSON `{provisioned, wifi_rssi, token_fingerprint, last_sync, has_update}` (never the token itself)
  - `POST /api/wifi` / `POST /api/token` / `POST /api/settings` → validate (token must match `^user_[A-Za-z0-9]+$`-ish; reject empty SSID), save, optional live test against `/alpha/whoami`, return ok/error
  - `POST /api/test` → proxy-check of token validity without saving
- Gate all `/api/*` writes + `GET /api/state` with HTTP Basic Auth as soon as a token exists (open only while unprovisioned, on the setup AP).
- **Validate:** from a phone, complete the flow: join `CYD-Setup` → captive portal opens → enter home WiFi + a real token → device reconnects and screen updates.

### Phase 4 — CommandCode API client
- `src/cc_client.h/.cpp`: `WiFiClientSecure` + `BearSSL::TrustStore` seeded from a bundled CA PEM (`data/ca_isrg_root_x1.pem` in PROGMEM); pinned hostname `api.commandcode.ai`.
- Typed fetchers: `fetchCredits()`, `fetchWhoami()`, `fetchSummary()` → parse with `ArduinoJson` (`JsonDocument`, ≤ 8 KB) into `UsageSnapshot { balance_cents, window5h_pct, window5h_resets, weekly_pct, weekly_resets, plan, api_key_name, fetched_at, ok_fields_mask }`.
- Field extraction must be **defensive**: per-endpoint, per-field — a missing/renamed key marks that section "n/a", never renders 0 (mirrors the pi integration's explicit-unavailable rule).
- Exponential backoff (30 s → 5 min cap) on 401/429/5xx; 401 shows "Token invalid — reconfigure" badge on screen and in `/api/state`.
- Run in a `vTaskDelayUntil` background task on core 1; publish snapshot under a mutex; keep last-good snapshot on flash for cold-start display.
- **Validate:** `curl`-equivalent on desktop first (document exact endpoint shapes in `docs/api-notes.md` captured from a real token); then on-device: snapshot fields match the CLI `/usage` output.

### Phase 5 — Dashboard UI
- `src/ui/dashboard.h/.cpp` (LVGL):
  - Header: plan name, WiFi RSSI icon, API status dot (green/amber/red), last-sync age.
  - Two big arcs/bars: 5-hour rolling window % used + countdown to reset; weekly window % + reset.
  - Balance card: credits remaining ($, formatted), spend-this-month line.
  - Footer: touch targets — force-refresh button (throttled), settings shortcut (status page with fingerprint + IP).
- States: `BOOT → PROVISIONING (AP mode) → WAITING_FOR_DATA → LIVE → DEGRADED (partial fields) → ERROR(401) → OFFLINE (cached + age shown)`.
- Sleep/blank screen after configurable idle (backlight off via GPIO21) with wake-on-touch — CYD backlight life.
- **Validate:** all states reachable by toggling WiFi/token via web UI; countdown timers tick; refresh ≤ 1 heap drop trend flat over 1 h soak (`ESP.getFreeHeap()` logging).

### Phase 6 — Hardening & delivery
- OTA: `POST /api/ota` accepting `firmware.bin` (update `ArduinoOTA` or async upload + `Update.begin`), shown as "reboot to apply".
- Watchdog (`esp_task_wdt` on both loops), safe-mode: 3 crash-reboots in 60 s → force AP mode so a bad config can always be fixed.
- README with wiring note, flashing command (`pio run -t upload` + `pio device monitor`), and the setup flow; LICENSE.
- Optional GitHub Actions CI: `pio run` build matrix (env cyd) + upload artifacts.
- **Validate:** full cold-boot happy path with a fresh device; captive-portal flow on iOS + Android; 24 h soak no leaks/wdg resets.

---

## Files likely to create

```
platformio.ini
data/ca_isrg_root_x1.pem
web/index.html            (built/embedded, gzipped)
docs/api-notes.md         (captured endpoint schemas)
src/main.cpp              (boot flow, tasks, states)
src/boards/cyd.h          (pinmap + LVGL/LovyanGFX glue)
src/config.{h,cpp}        (Preferences-backed config)
src/web.{h,cpp}           (async server, routes, captive portal, basic auth)
src/cc_client.{h,cpp}     (HTTPS client, defensive JSON → UsageSnapshot)
src/ui/dashboard.{h,cpp}  (LVGL screens, state machine)
src/ota.{h,cpp}           (Phase 6)
```

## Tests / validation summary

1. **Desktop-first API probing:** record real responses for the four endpoints into `docs/api-notes.md`; write `tests/parse_snapshot.cpp`-style host tests (Arduino `unity` or a small native PlatformIO env) feeding saved JSON fixtures into the parser — catches renames without reflashing.
2. **On-device checklist** per phase as noted in each "Validate" line.
3. **24 h soak** with heap logging + forced outage (router off) to prove offline/cache/backoff path.

## Risks, tradeoffs, open questions

- **Unofficial endpoints (biggest risk):** `/alpha/*` and `/internal/*` are not documented by CommandCode; schemas can change without notice. Mitigation: defensive parsing + per-section "n/a", native-env fixture tests, fallback endpoint list in config.
- **RAM on no-PSRAM CYD:** LVGL + async web + TLS handshake peak is tight (~50 KB free heap target during handshake). Mitigations: gzipped single-page HTML served from PROGMEM, small JSON doc pool, one TLS connection at a time, `HTTPClient` reuse. Consider `cyd-psram` env variant for ES32 boards with PSRAM.
- **2.4 GHz WiFi only** on ESP32 — mention in README; corporate/5 GHz-only networks won't work.
- **Token security:** API token is the same key that spends real credits. Stored unencrypted in NVS (typical for ESP32), write-only in UI, masked fingerprint, Basic Auth on config endpoints, HTTPS-only egress. Explicit non-goal: per-user accounts. Open question: default Basic-Auth creds (recommend forcing the user to set them at provisioning time).
- **Captive portal quirks:** iOS/Android popups can suppress the form; keep a manual "go to http://192.168.4.1" hint on both screen and AP name suffix.
- **Rate limits / etiquette:** default refresh 60 s is polite; enforce min 15 s floor server- and client-side.
- **Open question:** display language / branding (plain "Usage" vs. CommandCode marks) and whether to also chart per-request history from `/usage/summary` (nice-to-have; adds payload size).
