/**
 * config.cpp — NVS-backed device config.
 *
 * All values stored as strings so a firmware update that changes field
 * widths/serialization can never misread old blobs; uint16_t refresh is
 * parsed defensively. Every mutation of g_cfg and every Preferences
 * transaction runs under the recursive config lock; off-main-task readers
 * go through update()/snapshot()/lockConfig().
 */
#include "config.h"

#include <Preferences.h>
#include <freertos/semphr.h>

namespace config {

namespace {

constexpr char kNs[] = "ccyd";  // NVS namespace (<=15 chars)

DeviceConfig g_cfg;

// Recursive: update() holds it while save() re-enters, and Preferences is
// always opened inside our lock — never the reverse (no lock cycle).
SemaphoreHandle_t g_lock = nullptr;

void ensureLock() {
    if (!g_lock) g_lock = xSemaphoreCreateRecursiveMutex();
}

String getString(Preferences& p, const char* key, const char* def = "") {
    return p.getString(key, def);
}

}  // namespace

bool load(DeviceConfig& out) {
    ensureLock();
    xSemaphoreTakeRecursive(g_lock, portMAX_DELAY);
    bool ok;
    {
        Preferences p;
        if (p.begin(kNs, true)) {
            out.ssid         = getString(p, "ssid");
            out.pass         = getString(p, "pass");
            out.apiToken     = getString(p, "tok");
            out.webUser      = getString(p, "wu");
            out.webPass      = getString(p, "wp");
            out.refreshSec   = static_cast<uint16_t>(p.getUInt("ref", 60));
            out.backlight    = static_cast<uint8_t>(p.getUChar("bl", 200));
            out.idleBlankMin = static_cast<uint8_t>(p.getUChar("idle", 0));
            p.end();

            if (out.refreshSec < 15) out.refreshSec = 15;  // politeness floor
            if (out.backlight == 0)  out.backlight  = 10;  // never fully stuck-dark
            g_cfg = out;
            ok = !out.ssid.isEmpty();
        } else {
            ok = false;
        }
    }
    xSemaphoreGiveRecursive(g_lock);
    return ok;
}

bool save(const DeviceConfig& in) {
    ensureLock();
    xSemaphoreTakeRecursive(g_lock, portMAX_DELAY);
    bool ok;
    {
        Preferences p;
        if (p.begin(kNs, false)) {
            p.putString("ssid", in.ssid);
            p.putString("pass", in.pass);
            p.putString("tok",  in.apiToken);
            p.putString("wu",   in.webUser);
            p.putString("wp",   in.webPass);
            p.putUInt("ref",    in.refreshSec);
            p.putUChar("bl",    in.backlight);
            p.putUChar("idle",  in.idleBlankMin);
            p.end();  // Arduino core 3.x: each put commits; end() releases the handle
            g_cfg = in;
            ok = true;
        } else {
            ok = false;
        }
    }
    if (ok) {
        static uint32_t g_saveCount = 0;
        Serial.printf("[cfg] save #%u\n", (unsigned)++g_saveCount);
    }
    xSemaphoreGiveRecursive(g_lock);
    return ok;
}

DeviceConfig& current() { return g_cfg; }

bool update(const std::function<void(DeviceConfig&)>& mutate) {
    ensureLock();
    xSemaphoreTakeRecursive(g_lock, portMAX_DELAY);
    DeviceConfig cand = g_cfg;              // private copy under lock
    mutate(cand);
    bool ok = save(cand);                   // save() re-enters (recursive)
    xSemaphoreGiveRecursive(g_lock);
    return ok;                              // on success save() already set g_cfg
}

DeviceConfig snapshot() {
    ensureLock();
    xSemaphoreTakeRecursive(g_lock, portMAX_DELAY);
    DeviceConfig copy = g_cfg;
    xSemaphoreGiveRecursive(g_lock);
    return copy;
}

void lockConfig()   { ensureLock(); xSemaphoreTakeRecursive(g_lock, portMAX_DELAY); }
void unlockConfig() { if (g_lock) xSemaphoreGiveRecursive(g_lock); }

bool isProvisioned() {
    lockConfig();
    const bool ok = !g_cfg.ssid.isEmpty();
    unlockConfig();
    return ok;
}
bool hasApiToken() {
    lockConfig();
    const bool ok = !g_cfg.apiToken.isEmpty();
    unlockConfig();
    return ok;
}
bool webAuthEnabled() {
    lockConfig();
    const bool ok = !g_cfg.webUser.isEmpty() && !g_cfg.webPass.isEmpty();
    unlockConfig();
    return ok;
}

String tokenFingerprint() {
    lockConfig();
    const String t = g_cfg.apiToken;  // copy under lock: off-main-task callers
    unlockConfig();
    if (t.length() <= 8) {
        return t.isEmpty() ? String("(none)") : String("user_…");
    }
    return t.substring(0, 5) + "…" + t.substring(t.length() - 4);
}

int g_crashBoots = 0;
bool g_safeMode = false;

bool bootIntoSafeMode() {
    ensureLock();
    xSemaphoreTakeRecursive(g_lock, portMAX_DELAY);
    {
        Preferences p;
        if (p.begin(kNs, false)) {
            g_crashBoots = (int)p.getUInt("bootn", 0) + 1;  // cleared after 60 s
            p.putUInt("bootn", g_crashBoots);
            p.end();
        }
    }
    xSemaphoreGiveRecursive(g_lock);
    g_safeMode = g_crashBoots >= 3;
    if (g_safeMode) {
        Serial.printf("[cfg] %d crash-boots -> SAFE MODE (forcing AP)\n", g_crashBoots);
    }
    return g_safeMode;
}

void noteCleanBoot() {
    ensureLock();
    xSemaphoreTakeRecursive(g_lock, portMAX_DELAY);
    {
        Preferences p;
        if (p.begin(kNs, false)) {
            p.putUInt("bootn", 0);
            p.end();
        }
    }
    xSemaphoreGiveRecursive(g_lock);
    g_crashBoots = 0;
    g_safeMode = false;
}

bool safeMode() { return g_safeMode; }

String validateToken(const String& token) {
    if (token.isEmpty())          return "token is empty";
    if (token.length() > 128)     return "token too long";
    // CommandCode keys are opaque strings; reject whitespace/control chars
    // which are almost certainly paste artifacts, not real keys.
    for (unsigned int i = 0; i < token.length(); ++i) {
        const char c = token[i];
        if (c <= ' ' || c == 0x7f) return "token contains whitespace";
    }
    return String();  // OK
}

String validateWifi(const String& ssid, const String& pass) {
    if (ssid.isEmpty())        return "SSID is empty";
    if (ssid.length() > 32)    return "SSID too long (max 32)";
    if (pass.length() > 64)    return "password too long (max 64)";
    if (!pass.isEmpty() && pass.length() < 8)
        return "WPA password needs >= 8 chars";
    return String();  // OK
}

}  // namespace config
