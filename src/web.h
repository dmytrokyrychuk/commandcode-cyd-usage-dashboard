/**
 * web.h — provisioning web UI (ESPAsyncWebServer) + captive portal.
 *
 * Runs always (port 80). Safe without auth only while unprovisioned (open AP);
 * once webAuth is configured (or a token exists) every /api/* write and
 * GET /api/state demand HTTP Basic Auth. The token itself is never served
 * back — only its fingerprint.
 */
#pragma once

#include <Arduino.h>

namespace web {

/** Create the server, register routes, start listening + captive DNS in AP. */
void begin();

/** Call from loop(): captive-DNS servicing + pending reboots. */
void poll();

/** Live hook so /api/state can show usage freshness (set by cc client later). */
void setSyncInfo(String lastSyncText);

/** True while the browser should be redirected to / regardless of path. */
bool captiveMode();

}  // namespace web
