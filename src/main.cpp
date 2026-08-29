/**
 * main.cpp — CommandCode CYD Usage Dashboard: thin boot skeleton.
 *
 * Phase 1: Serial + LVGL/LovyanGFX bring-up only. Later phases plug their
 * modules in at the marked hooks below (do NOT wire them yet — the modules
 * don't exist).
 */
#include <Arduino.h>

#include "cc_client.h"
#include "config.h"
#include "net.h"
#include "ui/display.h"
#include "web.h"

void setup() {
    Serial.begin(115200);
    delay(200);  // let the USB serial bridge settle
    Serial.println();
    Serial.println("=== CommandCode CYD dashboard ===");

    const bool provisioned = config::load(config::current());
    Serial.printf("[cfg] %s token=%s\n", provisioned ? "provisioned" : "UNPROVISIONED",
                  config::tokenFingerprint().c_str());

    ui::init();
    ui::setBacklight(config::current().backlight);
    ui::showProvisioningScreen();  // dashboard screens arrive in phase 5

    net::begin();
    web::begin();
    cc::begin();

    // === Phase 5 hook: dashboard screens ===
    // ui::showDashboard();
}

void loop() {
    net::poll();
    web::poll();
    ui::tick();
    delay(2);
}
