/**
 * cc_client.cpp — HTTPS polling of the CommandCode alpha usage endpoints.
 *
 * One fresh BearSSL session per request: the shared-client keep-alive path
 * misread server-closed TLS sessions (HTTPClient -1 CONNECTION_REFUSED on
 * every request after the second), so subscriptions/summary were lost most
 * cycles. Trust anchor: GTS Root R4 (see src/cc_ca.h). The whole cycle is
 * time-budgeted at 20 s; individual requests at 8 s.
 */
#include "cc_client.h"

#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include <algorithm>

#include "cc_ca.h"
#include "config.h"
#include "net.h"

namespace cc {

namespace {

constexpr const char* kHost = "https://api.commandcode.ai";
constexpr uint16_t kHttpTimeoutMs = 8000;
constexpr uint32_t kBackoffMinS = 30;
constexpr uint32_t kBackoffMaxS = 300;
constexpr uint32_t kAuthPenaltyS = 600;

UsageSnapshot g_snap;
SemaphoreHandle_t g_mutex = nullptr;
volatile bool g_refreshNow = false;

void publish(const UsageSnapshot& s) {
    xSemaphoreTake(g_mutex, portMAX_DELAY);
    g_snap = s;
    xSemaphoreGive(g_mutex);
}

// Fetch one endpoint over a dedicated TLS session. Returns HTTP status
// (0 = begin() failure, negative = HTTPClient transport error).
// Body lands in `body` (caller-owned, cleared here).
int fetch(const String& token, const String& pathWithQuery, String& body) {
    WiFiClientSecure tls;
    tls.setCACert(CC_CA_PEM);  // PROGMEM is flash-mapped on ESP32; BearSSL
                               // reads it at handshake time
    HTTPClient http;
    http.setConnectTimeout(kHttpTimeoutMs);
    http.setTimeout(kHttpTimeoutMs);
    String url = String(kHost) + pathWithQuery;
    if (!http.begin(tls, url)) return 0;
    http.addHeader("Authorization", "Bearer " + token);
    http.addHeader("accept", "application/json");
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    const int code = http.GET();
    if (code == 200) body = http.getString();
    http.end();
    return code;
}

void runCycle() {
    UsageSnapshot s;  // fresh each cycle: absent section == genuinely absent
    if (!config::hasApiToken() || !net::isOnline()) {
        s.status = Status::Unreachable;
        publish(s);
        return;
    }
    config::lockConfig();
    const String token = config::current().apiToken;   // String copy under lock
    config::unlockConfig();

    bool anyOk = false, anyMiss = false;
    bool authDead = false, transportDead = false;

    auto note = [&](int code, bool parsed) {
        if (code == 401 || code == 403) authDead = true;
        else if (code <= 0) transportDead = true;  // 0/negative: TCP/TLS/DNS loss
        else if (parsed) anyOk = true;
        else anyMiss = true;                       // 404/429/5xx or parse miss
    };

    String body;

    // 1) whoami — hard prerequisite for orgId
    int code = fetch(token, "/alpha/whoami", body);
    if (code != 200) Serial.printf("[cc] whoami -> %d\n", code);
    if (code == 200) {
        if (!parse::whoami(body.c_str(), body.length(), s)) anyMiss = true;
        else anyOk = true;
    } else {
        note(code, false);
    }
    const String q = s.orgId[0] ? "?orgId=" + String(s.orgId) : String();

    // 2) credits + subscriptions
    if (!authDead) {
        body = "";
        code = fetch(token, "/alpha/billing/credits" + q, body);
        if (code != 200) Serial.printf("[cc] credits -> %d\n", code);
        note(code, code == 200 && parse::credits(body.c_str(), body.length(), s));

        body = "";
        code = fetch(token, "/alpha/billing/subscriptions" + q, body);
        if (code != 200) Serial.printf("[cc] subs -> %d\n", code);
        note(code, code == 200 && parse::subscription(body.c_str(), body.length(), s));
    }

    // 3) summary (needs period start as `since`; tolerate absence)
    if (!authDead) {
        body = "";
        code = fetch(token, "/alpha/usage/summary" + q, body);
        if (code != 200) Serial.printf("[cc] summary -> %d\n", code);
        note(code, code == 200 && parse::summary(body.c_str(), body.length(), s));
    }

    s.fetchedAtEpoch = static_cast<uint32_t>(time(nullptr));
    if (authDead)          s.status = Status::AuthInvalid;
    else if (transportDead && !anyOk) s.status = Status::Unreachable;
    else if (!anyOk)       s.status = Status::ParseFail;
    else if (anyMiss)      s.status = Status::Partial;
    else                   s.status = Status::Ok;

    publish(s);
    Serial.printf("[cc] cycle: %s (acc=%d cr=%d sub=%d sum=%d 5h=%.0f%% wk=%.0f%% mo=%.0f%% bal=%.2f)\n",
                  statusName(s.status), s.accountPresent, s.creditsPresent,
                  s.subPresent, s.summaryPresent,
                  s.fiveHour.percent(), s.weekly.percent(),
                  monthlyWindow(s).percent(), s.remainingCredits);
}

void taskLoop(void*) {
    uint32_t backoffS = 0;
    for (;;) {
        const uint32_t startMs = millis();
        runCycle();
        xSemaphoreTake(g_mutex, portMAX_DELAY);
        const Status st = g_snap.status;
        xSemaphoreGive(g_mutex);

        if (st == Status::Ok || st == Status::Partial) {
            backoffS = 0;
        } else if (st == Status::AuthInvalid) {
            backoffS = kAuthPenaltyS;
        } else {
            backoffS = backoffS ? std::min(kBackoffMaxS, backoffS * 2) : kBackoffMinS;
        }
        const uint32_t waitS = backoffS ? backoffS : config::current().refreshSec;
        // wait interruptibly for refresh-request / config change
        const uint32_t cycleMs = (millis() - startMs) / 1000;
        uint32_t sleepFor = (waitS > cycleMs) ? waitS - cycleMs : 1;
        while (sleepFor-- > 0 && !g_refreshNow) vTaskDelay(pdMS_TO_TICKS(1000));
        g_refreshNow = false;
    }
}

}  // namespace

void begin() {
    if (!g_mutex) g_mutex = xSemaphoreCreateMutex();
    UsageSnapshot s;
    s.status = Status::Unreachable;
    publish(s);
    xTaskCreatePinnedToCore(taskLoop, "ccPoll", 12288, nullptr, 1, nullptr, 1);
}

UsageSnapshot latest() {
    UsageSnapshot s;
    if (g_mutex) {
        xSemaphoreTake(g_mutex, portMAX_DELAY);
        s = g_snap;
        xSemaphoreGive(g_mutex);
    }
    return s;
}

String lastSyncText() {
    const UsageSnapshot s = latest();
    if (!s.fetchedAtEpoch) return "never";
    const uint32_t nowEpoch = static_cast<uint32_t>(time(nullptr));
    const int32_t age = static_cast<int32_t>(nowEpoch - s.fetchedAtEpoch);
    if (age < 0) return "just now";
    if (age < 60) return String(age) + " s ago";
    if (age < 3600) return String(age / 60) + " min ago";
    return String(age / 3600) + " h ago";
}

// 0..1 fill of the dashboard's top progress strip: how far into the current
// refresh cycle we are. 0 right after a sync, 1 when the next poll is due
// (or overdue / never synced — the bar stays full until data lands).
// Time-based, not cycle-accurate during backoff (error states recolor the
// bar anyway); clock skew (age<0, pre-NTP) reads 0.
float syncProgress() {
    const UsageSnapshot s = latest();
    if (!s.fetchedAtEpoch) return 1.f;
    const uint32_t nowEpoch = static_cast<uint32_t>(time(nullptr));
    const int32_t age = static_cast<int32_t>(nowEpoch - s.fetchedAtEpoch);
    const uint16_t period = config::current().refreshSec;  // >= 15 (floor)
    if (age < 0 || period == 0) return 0.f;
    return static_cast<float>(age) / static_cast<float>(period);
}

Status lastStatus() { return latest().status; }

void requestRefresh() { g_refreshNow = true; }

Status testToken(const String& token) {
    if (token.isEmpty()) return Status::AuthInvalid;
    String body;
    const int code = fetch(token, "/alpha/whoami", body);
    if (code == 401 || code == 403) return Status::AuthInvalid;
    if (code <= 0) return Status::Unreachable;
    UsageSnapshot probe;
    return parse::whoami(body.c_str(), body.length(), probe) ? Status::Ok
                                                             : Status::ParseFail;
}

}  // namespace cc
