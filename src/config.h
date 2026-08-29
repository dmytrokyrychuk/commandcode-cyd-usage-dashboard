/**
 * config.h — persistent device config (NVS via Preferences).
 *
 * Stores WiFi credentials, the CommandCode API token, refresh cadence and
 * provisioning-web Basic-Auth. Five members are heap Arduino Strings, so
 * cross-task access is guarded by a recursive mutex: any task may safely use
 * update() (atomic read-modify-write + persist), snapshot() (locked copy) or
 * lockConfig()/unlockConfig() (manual section). current() hands out the live
 * singleton for the main task and for scalar-only reads.
 */
#pragma once

#include <Arduino.h>
#include <functional>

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

/**
 * Atomic read-modify-write: copies the live config, applies mutate, persists
 * to NVS and swaps in the new copy — all under the config lock. Returns false
 * if the NVS write failed. Keep mutate short (the lock spans one NVS commit)
 * and never call back into config or block on network from inside it.
 */
bool update(const std::function<void(DeviceConfig&)>& mutate);

/** Locked copy for off-main-task readers (web handlers, ccPoll). */
DeviceConfig snapshot();

/** Recursive config lock for sections update()/snapshot() can't serve.
 *  Hold time must stay ms-scale; never call Preferences or WiFi inside. */
void lockConfig();
void unlockConfig();

/**
 * In-RAM singleton. Practical contract: the String members (ssid, pass,
 * apiToken, webUser, webPass) are only safe to touch from the main task or
 * via snapshot()/update()/lockConfig(); other tasks must not read-copy them.
 * Plain scalars (refreshSec, backlight, idleBlankMin — uint8_t/uint16_t) are
 * safe from any task through current(): word-sized reads, ≤2 ms staleness.
 */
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
