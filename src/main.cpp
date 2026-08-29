/**
 * main.cpp — CommandCode CYD Usage Dashboard: boot + top-level loop.
 *
 * Ownership: config is loaded first, then UI/network/web/client modules are
 * started; loop() pumps them and manages screen selection + idle blanking.
 */
#include <Arduino.h>

#include <algorithm>

#include "cc_client.h"
#include "config.h"
#include "net.h"
#include "ui/display.h"
#include "web.h"

namespace {

uint8_t g_backlight = 200;   // restored level for after idle blanking
bool g_blank = false;
bool g_wasAP = false;
bool g_uprightMarked = false;

void updateScreenAndIdle() {
    // Provisioning screen whenever the AP is up, dashboard otherwise.
    const bool isAP = net::apMode();
    if (isAP != g_wasAP) {
        g_wasAP = isAP;
        if (isAP) ui::showProvisioningScreen();
        else ui::showDashboard();
    }

    // Idle blanking: backlight off after N minutes without touch (0 = never).
    // Boot counts as activity via the millis() floor, not touch.
    const uint8_t idleMin = config::current().idleBlankMin;
    const uint32_t lastAct = std::max(ui::lastTouchMs(), (uint32_t)1);
    const bool idle =
        idleMin && (millis() - lastAct) > (uint32_t)idleMin * 60000u;
    if (idle && !g_blank) {
        g_blank = true;
        ui::setBacklight(0);
    } else if (!idle && g_blank) {
        g_blank = false;
        ui::setBacklight(g_backlight);
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    delay(200);  // let the USB serial bridge settle
    Serial.println();
    Serial.println("=== CommandCode CYD dashboard ===");

    const bool provisioned = config::bootIntoSafeMode() ? false
                                                        : config::load(config::current());
    Serial.printf("[cfg] %s token=%s\n", provisioned ? "provisioned" : "UNPROVISIONED",
                  config::tokenFingerprint().c_str());
    g_backlight = config::current().backlight;

    ui::init();
    ui::setBacklight(g_backlight);

    net::begin();
    web::begin();
    cc::begin();

    // Initial screen reflects the network phase net::begin() chose.
    g_wasAP = net::apMode();
    if (g_wasAP) ui::showProvisioningScreen();
    else ui::showDashboard();
}

void loop() {
    net::poll();
    web::poll();
    updateScreenAndIdle();
    ui::tick();
    // 60 s upright => the boot was clean; reset the crash counter.
    if (!g_uprightMarked && millis() > 60000) {
        g_uprightMarked = true;
        config::noteCleanBoot();
    }
    delay(2);
}
