/**
 * display.h — LVGL ↔ LovyanGFX glue for the CYD (ESP32-2432S028R).
 *
 * Owns the single CydDisplay instance and the two LVGL drivers:
 *   - display driver: partial double-buffered flush into the panel
 *   - pointer indev:  polled XPT2046 touch
 *
 * Call ui::init() once from setup(), then ui::tick() from loop().
 */
#pragma once

#include <Arduino.h>

#include "../boards/cyd.h"

// The one and only panel/touch driver instance (defined in display.cpp).
extern CydDisplay gfx;

namespace ui {

/** lv_init() + register flush & touch drivers. Call once from setup(). */
void init();

/** Pump lv_timer_handler() at ~5 ms cadence (millis-driven). Call from loop(). */
void tick();

/** Backlight 0..255 (PWM via LovyanGFX Light_PWM). */
void setBacklight(uint8_t level);
uint8_t getBacklight();

// --- Screens (Phase 1 set; later phases add dashboard/error screens) --------

/** Dark screen: title, sweeping arc, clock, "PROVISIONING — join WiFi 'CYD-Setup'". */
void showProvisioningScreen();

/** Same layout with a demo status line (what main.cpp shows at boot). */
void showDemoScreen();

/** Usage dashboard: segmented 5h/weekly/monthly bars, balance, sync button (phase 5). */
void showDashboard();

/** millis() of the last touch press (0 = none yet) — idle blanking input. */
uint32_t lastTouchMs();

}  // namespace ui
