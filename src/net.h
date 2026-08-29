/**
 * net.h — WiFi station with SoftAP provisioning fallback.
 *
 * State machine driven from loop() (non-blocking):
 *   unprovisioned / join-failed  -> SoftAP "CYD-Setup" (captive portal phase 3)
 *   provisioned                  -> join STA, retry w/ backoff; after N
 *                                   consecutive failures fall back to AP.
 */
#pragma once

#include <Arduino.h>

namespace net {

enum class Mode { Idle, STA_Connecting, STA_Connected, AP_Provisioning };

/** Start: join configured STA or open the provisioning AP. */
void begin();

/** Call from loop(); drives reconnect timers. */
void poll();

Mode mode();
bool isOnline();               // STA connected + got IP
const char* modeName();        // for UI/logs
int8_t rssi();                 // dBm, 0 if offline
String localIp();              // STA ip in STA mode, AP ip otherwise

/** SSID to show the user: live STA value if joined, the saved one while
 *  retrying, the provisioning AP name in AP mode; "" if unprovisioned. */
String ssid();
bool apMode();                 // provisioning AP active

/** Force re-evaluation after config edits (drops STA retries back to begin). */
void restart();

/** Fail over to AP manually (used by safe-mode / 'reset wifi' web action). */
void forceAP();

}  // namespace net
