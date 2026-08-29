/**
 * dashboard.h — the usage dashboard screen, shared by firmware and PC sim.
 *
 * Depends only on LVGL + cc_schema.h (no Arduino): data arrives via
 * ui::setDashboardData() instead of cc::latest(), the header suffix via an
 * age-text callback instead of net::modeName(), and the Sync button fires a
 * registered callback. Firmware wiring: ui::showDashboard() (display.cpp);
 * simulator wiring: sim/sim_main.cpp.
 *
 * Screen ownership: buildDashboard() replaces the active screen; LVGL's
 * lv_scr_load() deletes the previously loaded screen automatically, so no
 * manual teardown is needed when switching back to other screens.
 */
#pragma once

#include <lvgl.h>

#include "../cc_schema.h"

namespace ui {

/** Feed the snapshot the refresh timer renders (cheap copy, snapshot is POD). */
void setDashboardData(const cc::UsageSnapshot& snap);

/** Provider for the header suffix string (e.g. "ONLINE · 42 s ago").
 *  Firmware returns a stable static buffer per call; may be null. */
void setDashboardAgeText(const char* (*cb)());

/** Sync-button click hook. Firmware: cc::requestRefresh. Sim: scenario step. */
void setDashboardRefreshCallback(void (*cb)());

/** Build + load the dashboard screen. */
void buildDashboard();

}  // namespace ui
