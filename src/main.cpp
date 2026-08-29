/**
 * main.cpp — CommandCode CYD Usage Dashboard: thin boot skeleton.
 *
 * Phase 1: Serial + LVGL/LovyanGFX bring-up only. Later phases plug their
 * modules in at the marked hooks below (do NOT wire them yet — the modules
 * don't exist).
 */
#include <Arduino.h>

#include "ui/display.h"

void setup() {
    Serial.begin(115200);
    delay(200);  // let the USB serial bridge settle
    Serial.println();
    Serial.println("=== CommandCode CYD dashboard — Phase 1 ===");

    ui::init();
    ui::showDemoScreen();

    // === Phase 2 hook: config ===
    // config::load();          // NVS/prefs: WiFi creds, API endpoint, brightness

    // === Phase 3 hook: networking ===
    // net::connect();          // WiFi station + fallback softAP 'CYD-Setup'
    // web::start();            // ESPAsyncWebServer provisioning portal

    // === Phase 5 hook: CommandCode client ===
    // cc::startClientTask();   // fetch usage, drive the arc + gauges
}

void loop() {
    ui::tick();
    delay(2);
}
