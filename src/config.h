/**
 * config.h — persistent device config (NVS via Preferences).
 *
 * Stores WiFi credentials, the CommandCode API token, refresh cadence and
 * provisioning-web Basic-Auth. Single writer (main task); reads at boot.
 */
#pragma once

#include <Arduino.h>

namespace config {

struct DeviceConfig {
    String ssid;              // home WiFi SSID (empty => unprovisioned)
    String pass;              // WiFi password
    String apiToken;          // CommandCode API key ("user_...")
    uint16_t refreshSec = 60; // usage poll interval (min 15 enforced)
    String webUser;           // Basic-Auth for provisioning web UI
    String webPass;           // Basic-Auth password (empty => no auth yet)
    uint8_t backlight = 200;  // 0..255
    uint8_t idleBlankMin = 0;  // blank backlight after N min idle; 0 = never (default: always on)
};

/** Load from NVS. Returns true if a WiFi SSID has been saved. */
bool load(DeviceConfig& out);

/** Persist to NVS. Returns false on flash write failure. */
bool save(const DeviceConfig& in);

/** In-RAM singleton (loadConfig at boot, save after edits). */
DeviceConfig& current();

bool isProvisioned();          // ssid non-empty

/**
 * Crash guard: call once at boot BEFORE loading config. Increments a NVS
 * counter that noteCleanBoot() clears after 60 s upright. Three consecutive
 * early exits => safe mode (force provisioning AP so bad config is fixable).
 */
bool bootIntoSafeMode();
void noteCleanBoot();
bool safeMode();               // true after bootIntoSafeMode detected crash loop
bool hasApiToken();            // token non-empty
bool webAuthEnabled();         // user+pass set

/** "user_…a1b2" — safe for logs/UI. Never returns the full token. */
String tokenFingerprint();

/** Validate candidate values; returns empty string on OK, else reason. */
String validateToken(const String& token);
String validateWifi(const String& ssid, const String& pass);

}  // namespace config
