/**
 * web.cpp — provisioning portal on ESPAsyncWebServer v3.
 *
 * Auth model: while unprovisioned everything is open (the only reachable
 * network is the open setup AP). Once admin creds are saved, every route
 * except `/`, the captive-portal probes and `/api/state`'s public subset
 * requires HTTP Basic Auth. The stored token is never served — fingerprint
 * only. JSON bodies via AsyncCallbackJsonWebHandler (ArduinoJson v7).
 */
#include "web.h"

#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESPAsyncWebServer.h>
#include <Update.h>
#include <WiFi.h>

#include "index_html.h"
#include "cc_client.h"
#include "config.h"
#include "net.h"

namespace web {

namespace {

AsyncWebServer* g_server = nullptr;
DNSServer g_dns;
bool g_dnsUp = false;
uint32_t g_rebootAtMs = 0;
String g_syncInfo;

constexpr const char* kCaptivePaths[] = {
    "/generate_204",           // Android/Chrome
    "/hotspot-detect.html",    // iOS/CaptiveNetworkSupport
    "/library/test/success.html",
    "/connecttest.txt",        // Windows NCSI
    "/ncsi.txt",
    "/redirect",
    "/fwlink/",
};

void jsonOk(AsyncWebServerRequest* r, const char* msg = "saved") {
    JsonDocument d;
    d["ok"] = true;
    d["message"] = msg;
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
}

void jsonErr(AsyncWebServerRequest* r, int code, const char* msg) {
    JsonDocument d;
    d["ok"] = false;
    d["error"] = msg;
    String out;
    serializeJson(d, out);
    r->send(code, "application/json", out);
}

/** Returns true if the request was answered (i.e. caller must stop). */
bool gate(AsyncWebServerRequest* r) {
    if (!config::webAuthEnabled()) return false;  // bootstrap mode: open
    const config::DeviceConfig cfg = config::snapshot();
    if (r->authenticate(cfg.webUser.c_str(), cfg.webPass.c_str(),
                        "CYD setup", /*isHash=*/false)) {
        return false;
    }
    r->requestAuthentication(AsyncAuthType::AUTH_BASIC, "CYD setup");
    return true;
}

void handleIndex(AsyncWebServerRequest* r) {
    AsyncWebServerResponse* res = r->beginResponse_P(
        200, "text/html; charset=utf-8", INDEX_HTML_GZ, INDEX_HTML_GZ_LEN);
    res->addHeader("Content-Encoding", "gzip");
    res->addHeader("Cache-Control", "no-store");
    r->send(res);
}

void handleNotFound(AsyncWebServerRequest* r) {
    if (net::apMode()) {
        for (const char* p : kCaptivePaths) {
            if (r->url() == p) {
                r->redirect("http://192.168.4.1/");
                return;
            }
        }
        // Everything else on the AP also lands at the portal.
        r->redirect("http://192.168.4.1/");
        return;
    }
    r->send(404, "text/plain", "not found");
}

void sendState(AsyncWebServerRequest* r) {
    const config::DeviceConfig cfg = config::snapshot();
    JsonDocument d;
    JsonObject o = d.to<JsonObject>();
    o["mode"] = net::modeName();
    o["ip"] = net::localIp();
    o["rssi"] = net::rssi();
    o["ssid"] = cfg.ssid;
    o["token"] = config::tokenFingerprint();
    o["refresh"] = cfg.refreshSec;
    o["idle"] = cfg.idleBlankMin;
    o["auth"] = config::webAuthEnabled();
    o["provisioned"] = config::isProvisioned();
    String sync = g_syncInfo;
    if (sync.isEmpty()) sync = cc::lastSyncText();
    o["last_sync"] = sync;
    o["cc_status"] = cc::statusName(cc::lastStatus());
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
}

int g_scanState = 0;  // 0 idle, >0 scan id in flight

void handleScan(AsyncWebServerRequest* r) {
    if (gate(r)) return;
    if (g_scanState == 0) {
        g_scanState = WiFi.scanNetworks(/*async=*/true, /*show_hidden=*/true);
        if (g_scanState <= 0) {  // started failed (0 = no networks)
            const int n = g_scanState == 0 ? 0 : g_scanState;
            g_scanState = 0;
            JsonDocument d;
            d["busy"] = false;
            JsonArray nets = d["networks"].to<JsonArray>();
            for (int i = 0; i < n && i < 12; ++i) {
                JsonObject e = nets.add<JsonObject>();
                e["ssid"] = WiFi.SSID(i);
                e["rssi"] = WiFi.RSSI(i);
                e["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
            }
            WiFi.scanDelete();
            String out;
            serializeJson(d, out);
            r->send(200, "application/json", out);
        } else {
            jsonErr(r, 202, "scanning — retry in 2 s");  // UI retries
        }
        return;
    }
    // Scan in flight: is it done?
    const int16_t res = WiFi.scanComplete();
    if (res == -2) {  // not running, no result cached
        g_scanState = 0;
        return jsonErr(r, 500, "scan state lost");
    }
    if (res < 0) return jsonErr(r, 202, "scanning — retry in 2 s");
    g_scanState = 0;
    JsonDocument d;
    d["busy"] = false;
    JsonArray nets = d["networks"].to<JsonArray>();
    for (int i = 0; i < res && i < 12; ++i) {
        JsonObject e = nets.add<JsonObject>();
        e["ssid"] = WiFi.SSID(i);
        e["rssi"] = WiFi.RSSI(i);
        e["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
}

void handleWifiPost(AsyncWebServerRequest* r, JsonVariant body) {
    if (gate(r)) return;
    const String ssid = body["ssid"] | "";
    const String pass = body["pass"] | "";
    if (const String err = config::validateWifi(ssid, pass); !err.isEmpty()) {
        return jsonErr(r, 400, err.c_str());
    }
    if (!config::update([&](config::DeviceConfig& c) {
            c.ssid = ssid;
            c.pass = pass;
        }))
        return jsonErr(r, 500, "NVS write failed");
    config::noteCleanBoot();  // fresh creds: leave safe mode if we were in it
    jsonOk(r, "WiFi saved — reconnecting");
    net::restart();
}

void handleTokenPost(AsyncWebServerRequest* r, JsonVariant body) {
    if (gate(r)) return;
    const String tok = body["token"] | "";
    if (const String err = config::validateToken(tok); !err.isEmpty()) {
        return jsonErr(r, 400, err.c_str());
    }
    if (!config::update([&](config::DeviceConfig& c) {
            c.apiToken = tok;
            if (body["refresh"].is<uint32_t>()) {
                uint32_t ref = body["refresh"];
                c.refreshSec = static_cast<uint16_t>(ref < 15 ? 15 : (ref > 3600 ? 3600 : ref));
            }
        }))
        return jsonErr(r, 500, "NVS write failed");
    jsonOk(r, "token saved");
    cc::requestRefresh();
}

void handleDisplayPost(AsyncWebServerRequest* r, JsonVariant body) {
    if (gate(r)) return;
    if (!body["idle"].is<uint32_t>())
        return jsonErr(r, 400, "idle must be an integer (minutes, 0 = always on)");
    const uint32_t idle = body["idle"];
    if (idle > 255) return jsonErr(r, 400, "idle too long (max 255 min; 0 = always on)");
    // Skip the NVS write when unchanged — every save() commits all keys.
    if (idle == config::snapshot().idleBlankMin) return jsonOk(r, "unchanged");
    if (!config::update([idle](config::DeviceConfig& c) {
            c.idleBlankMin = static_cast<uint8_t>(idle);
        }))
        return jsonErr(r, 500, "NVS write failed");
    jsonOk(r, idle ? "screen will blank after timeout" : "screen always on");
}

void handleRefreshPost(AsyncWebServerRequest* r, JsonVariant body) {
    if (gate(r)) return;
    if (!body["sec"].is<uint32_t>())
        return jsonErr(r, 400, "sec must be an integer (seconds, 15-3600)");
    const uint32_t sec = body["sec"];
    if (sec < 15 || sec > 3600)
        return jsonErr(r, 400, "refresh must be 15-3600 seconds");
    // Skip the NVS write when unchanged — every save() commits all keys.
    if (sec == config::snapshot().refreshSec) return jsonOk(r, "unchanged");
    if (!config::update([sec](config::DeviceConfig& c) {
            c.refreshSec = static_cast<uint16_t>(sec);
        }))
        return jsonErr(r, 500, "NVS write failed");
    jsonOk(r, "refresh interval saved");
}

void handleTestPost(AsyncWebServerRequest* r, JsonVariant body) {
    if (gate(r)) return;
    String tok = body["token"] | "";
    if (tok.isEmpty()) tok = config::snapshot().apiToken;
    switch (cc::testToken(tok)) {
        case cc::Status::Ok:          return jsonOk(r, "token valid");
        case cc::Status::AuthInvalid: return jsonErr(r, 401, "token rejected (401)");
        case cc::Status::Unreachable: return jsonErr(r, 502, "cannot reach api.commandcode.ai");
        default:                      return jsonErr(r, 502, "unexpected response");
    }
}

void handleAuthPost(AsyncWebServerRequest* r, JsonVariant body) {
    // Guarded by `gate`: open only until creds exist (bootstrap), then the
    // portal must present Basic Auth to change them again.
    if (gate(r)) return;
    const String u = body["user"] | "";
    const String p = body["pass"] | "";
    if (u.isEmpty() || u.length() > 32) return jsonErr(r, 400, "username invalid");
    if (p.length() < 8 || p.length() > 64)
        return jsonErr(r, 400, "password must be 8-64 chars");
    if (!config::update([&](config::DeviceConfig& c) {
            c.webUser = u;
            c.webPass = p;
        }))
        return jsonErr(r, 500, "NVS write failed");
    jsonOk(r, "admin credentials set");
}

void handleReboot(AsyncWebServerRequest* r) {
    if (gate(r)) return;
    jsonOk(r, "rebooting");
    g_rebootAtMs = millis() + 800;  // let the response flush first
}

// --- OTA: streamed firmware upload to the spare OTA slot ---------------------
// Multipart body arrives through the v3 upload callback; Update writes each
// chunk, so RAM never sees the whole image.
//   curl -u user:pass -F firmware=@.pio/build/cyd/firmware.bin http://<ip>/api/ota
// The request handler (otaDone) fires after the final chunk — the response
// is sent there, using g_otaOk set while streaming.
bool g_otaOk = false;

void otaUpload(AsyncWebServerRequest* r, const String& filename, size_t index,
               uint8_t* data, size_t len, bool final) {
    if (index == 0) {
        g_otaOk = false;
        if (gate(r)) return;  // 401 sent; no chunks will be accepted
        if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
            Serial.printf("[ota] begin: %s\n", Update.errorString());
            return;
        }
        Serial.printf("[ota] receiving '%s'\n", filename.c_str());
    }
    if (!Update.isRunning()) return;
    if (Update.write(data, len) != len) {
        Serial.println("[ota] write failed");
        Update.abort();
        return;
    }
    if (final) {
        g_otaOk = Update.end(true);  // validates image + sets boot slot
        Serial.printf("[ota] %s\n", g_otaOk ? "image ok — reboot pending"
                                            : Update.errorString());
    }
}

void otaDone(AsyncWebServerRequest* r) {
    if (g_otaOk) {
        jsonOk(r, "firmware installed; rebooting");
        g_rebootAtMs = millis() + 500;
    } else {
        jsonErr(r, 500, "firmware image rejected (see serial log)");
    }
}

/** Wrap a member-style JSON handler for AsyncCallbackJsonWebHandler. */

}  // namespace

void begin() {
    g_server = new AsyncWebServer(80);

    g_server->on("/", HTTP_GET, handleIndex);
    g_server->on("/api/state", HTTP_GET, [](AsyncWebServerRequest* r) { sendState(r); });
    g_server->on("/api/scan", HTTP_GET, handleScan);
    g_server->on("/api/reboot", HTTP_POST, handleReboot);
    g_server->on(
        "/api/ota", HTTP_POST, otaDone, otaUpload);

    // A static per-handler document would race; bodies are tiny (<1 KB).
    auto* wh = new AsyncCallbackJsonWebHandler(
        "/api/wifi", [](AsyncWebServerRequest* r, JsonVariant& v) { handleWifiPost(r, v); });
    g_server->addHandler(wh);
    auto* th = new AsyncCallbackJsonWebHandler(
        "/api/token", [](AsyncWebServerRequest* r, JsonVariant& v) { handleTokenPost(r, v); });
    g_server->addHandler(th);
    auto* ah = new AsyncCallbackJsonWebHandler(
        "/api/auth", [](AsyncWebServerRequest* r, JsonVariant& v) { handleAuthPost(r, v); });
    g_server->addHandler(ah);
    auto* xh = new AsyncCallbackJsonWebHandler(
        "/api/test", [](AsyncWebServerRequest* r, JsonVariant& v) { handleTestPost(r, v); });
    g_server->addHandler(xh);
    auto* dh = new AsyncCallbackJsonWebHandler(
        "/api/display", [](AsyncWebServerRequest* r, JsonVariant& v) { handleDisplayPost(r, v); });
    g_server->addHandler(dh);
    auto* rh = new AsyncCallbackJsonWebHandler(
        "/api/refresh", [](AsyncWebServerRequest* r, JsonVariant& v) { handleRefreshPost(r, v); });
    g_server->addHandler(rh);

    g_server->onNotFound(handleNotFound);
    g_server->begin();
    Serial.println("[web] provisioning portal on :80");
}

void poll() {
    // Captive-DNS redirect lives only while the setup AP is up.
    if (net::apMode()) {
        if (!g_dnsUp) {
            g_dns.start(53, "*", WiFi.softAPIP());
            g_dnsUp = true;
        }
        g_dns.processNextRequest();
    } else if (g_dnsUp) {
        g_dns.stop();
        g_dnsUp = false;
    }
    if (g_rebootAtMs && millis() >= g_rebootAtMs) {
        g_rebootAtMs = 0;
        Serial.println("[web] reboot now");
        delay(50);
        ESP.restart();
    }
}

void setSyncInfo(String text) { g_syncInfo = text; }
bool captiveMode() { return net::apMode(); }

}  // namespace web
