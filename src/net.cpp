/**
 * net.cpp — WiFi STA/SoftAP state machine.
 *
 * Non-blocking: join attempts get a 10 s deadline; on expiry we wait with
 * linear backoff (5 s, 10 s, 15 s…) then re-join. After kMaxJoinAttempts
 * failures the provisioning AP opens so a wrong password never bricks the
 * device. STA loss reconnects on the same path.
 */
#include "net.h"

#include <WiFi.h>
#include <time.h>

#include "config.h"

namespace net {

namespace {

constexpr const char* kApSsid = "CYD-Setup";
constexpr uint32_t kPollMs = 250;
constexpr uint32_t kJoinDeadlineMs = 10000;
constexpr uint32_t kRetryBaseMs = 5000;
constexpr uint8_t kMaxJoinAttempts = 6;

// SNTP after the first STA connect. Until this lands, time() reads 1970
// (and BearSSL may have nudged it to a cert's notBefore — months off),
// which inflates every resetAt-now delta into the >=7d date branch of
// cc::resetText ("Resets on <date>" instead of a live countdown).
// Offset 0/0 on purpose: every consumer (countdowns, last-sync, progress)
// is pure epoch math and the date fallback renders UTC — a local zone
// would make only that one branch inconsistent, so none is set.
void startTime() {
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    Serial.println("[net] SNTP started (UTC)");
}

Mode g_mode = Mode::Idle;
uint8_t g_joinAttempts = 0;
uint32_t g_deadlineMs = 0;    // join attempt expires at this millis()
bool g_waitingRetry = false;  // in backoff window, not actively joining
bool g_timeStarted = false;   // one-shot configTime guard
bool g_timeReported = false;  // serial proof-of-sync printed once

uint32_t g_lastPollMs = 0;

void startAP() {
    WiFi.mode(WIFI_MODE_AP);
    WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1),
                      IPAddress(255, 255, 255, 0));
    WiFi.softAP(kApSsid);  // open network: the web portal is the auth gate
    g_mode = Mode::AP_Provisioning;
    g_waitingRetry = false;
    Serial.printf("[net] AP up: %s (http://192.168.4.1)\n", kApSsid);
}

void startJoin() {
    const config::DeviceConfig cfg = config::snapshot();
    WiFi.mode(WIFI_MODE_STA);
    WiFi.setHostname("cmdcode-cyd");
    WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
    g_mode = Mode::STA_Connecting;
    g_waitingRetry = false;
    g_deadlineMs = millis() + kJoinDeadlineMs;
    Serial.printf("[net] joining '%s' (attempt %u)\n", cfg.ssid.c_str(),
                  g_joinAttempts + 1);
}

void scheduleRetry(uint32_t now) {
    if (++g_joinAttempts >= kMaxJoinAttempts) {
        Serial.println("[net] join failed repeatedly -> AP mode");
        startAP();
        return;
    }
    g_waitingRetry = true;
    g_deadlineMs = now + (kRetryBaseMs * g_joinAttempts);
    Serial.printf("[net] retry %u in %us\n", g_joinAttempts,
                  (unsigned)(kRetryBaseMs * g_joinAttempts / 1000));
}

}  // namespace

void begin() {
    WiFi.persistent(false);
    WiFi.setSleep(false);  // keep web + polling latency low
    g_joinAttempts = 0;
    if (!config::isProvisioned() || config::safeMode()) {
        if (config::safeMode()) Serial.println("[net] safe mode: AP only");
        startAP();
    } else {
        startJoin();
    }
}

void poll() {
    const uint32_t now = millis();
    if (now - g_lastPollMs < kPollMs) return;
    g_lastPollMs = now;

    switch (g_mode) {
        case Mode::STA_Connecting: {
            if (WiFi.status() == WL_CONNECTED) {
                g_mode = Mode::STA_Connected;
                g_joinAttempts = 0;
                if (!g_timeStarted) { g_timeStarted = true; startTime(); }
                Serial.printf("[net] connected: %s rssi=%d\n",
                              WiFi.localIP().toString().c_str(), WiFi.RSSI());
                break;
            }
            const wl_status_t st = WiFi.status();
            const bool hardFail =
                (st == WL_NO_SSID_AVAIL || st == WL_CONNECT_FAILED);
            if (hardFail || static_cast<int32_t>(now - g_deadlineMs) >= 0) {
                WiFi.disconnect(true);
                scheduleRetry(now);
            }
            break;
        }
        case Mode::Idle:
            // Idle doubles as the backoff-waiting state after a failed join.
            if (g_waitingRetry && static_cast<int32_t>(now - g_deadlineMs) >= 0) {
                startJoin();
            }
            break;
        case Mode::STA_Connected:
            if (WiFi.status() != WL_CONNECTED) {
                Serial.println("[net] link lost; rejoining");
                scheduleRetry(now);  // falls through to Idle/backoff or AP
                if (g_mode == Mode::AP_Provisioning) break;
                g_mode = Mode::Idle;
                break;
            }
            // One-shot proof that SNTP landed (>1.7e9 = past 2023; 1970 or a
            // cert-notBefore default fails this) — the reset countdowns are
            // only honest after this line appears.
            if (g_timeStarted && !g_timeReported) {
                const time_t t = time(nullptr);
                if (static_cast<uint32_t>(t) > 1700000000u) {
                    g_timeReported = true;
                    char iso[24];
                    struct tm tmv;
                    if (gmtime_r(&t, &tmv)) {
                        strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%SZ", &tmv);
                        Serial.printf("[net] time synced: %s\n", iso);
                    }
                }
            }
            break;
        case Mode::AP_Provisioning:
            // Web server (phase 3) handles client config over the AP.
            break;
    }
}

Mode mode() { return g_mode; }

bool isOnline() {
    return g_mode == Mode::STA_Connected && WiFi.status() == WL_CONNECTED;
}

const char* modeName() {
    switch (g_mode) {
        case Mode::Idle:            return g_waitingRetry ? "RETRY" : "IDLE";
        case Mode::STA_Connecting:  return "CONNECTING";
        case Mode::STA_Connected:   return "ONLINE";
        case Mode::AP_Provisioning: return "PROVISIONING";
    }
    return "?";
}

int8_t rssi() { return isOnline() ? static_cast<int8_t>(WiFi.RSSI()) : 0; }

String localIp() {
    return (g_mode == Mode::AP_Provisioning) ? WiFi.softAPIP().toString()
                                             : WiFi.localIP().toString();
}

String ssid() {
    if (g_mode == Mode::AP_Provisioning) return String(kApSsid);
    const String live = WiFi.SSID();
    return live.length() ? live : config::snapshot().ssid;
}

bool apMode() { return g_mode == Mode::AP_Provisioning; }

void restart() {
    WiFi.disconnect(true);
    g_waitingRetry = false;
    g_joinAttempts = 0;
    g_mode = Mode::Idle;
    begin();
}

void forceAP() {
    WiFi.disconnect(true);
    startAP();
}

}  // namespace net
