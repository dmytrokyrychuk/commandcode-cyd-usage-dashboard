/**
 * dashboard.h — the usage dashboard screen, shared by firmware and PC sim.
 *
 * The module owns a two-page screen: page 0 is the usage dashboard, page 1 a
 * swipeable network-info page carrying the SSID/IP cards and the Sync button
 * (moved off the dashboard). The single LVGL screen is a horizontal
 * scroll-snap pager; the swipe gesture is native LVGL flick.
 *
 * Depends only on LVGL + cc_schema.h (no Arduino): data arrives via
 * ui::setDashboardData() instead of cc::latest(), the top 5 px sync-progress
 * bar via setDashboardProgressCb() instead of the refresh-cycle math, the
 * info-page fields via setDashboardNetInfoCb(), and the Sync button fires a
 * registered callback. Firmware wiring: ui::showDashboard() (display.cpp);
 * simulator wiring: sim/sim_main.cpp.
 *
 * Screen ownership: LVGL 8.3's lv_scr_load() does NOT delete the previous
 * screen (only lv_scr_load_anim with auto_del does), so this module tracks
 * and deletes its own screen (g_dashScreen) on rebuild; callers that load a
 * different screen leave ours parked until we're rebuilt. The 1 s refresh
 * timer is likewise deleted on rebuild — lv_timers are global objects that
 * outlive screen deletion, and showDashboard() is re-called on every
 * AP<->online transition by main.cpp.
 */
#pragma once

#include <lvgl.h>

#include "../cc_schema.h"

namespace ui {

/** Feed the snapshot the refresh timer renders (cheap copy, snapshot is POD).
 *  Static data: only used when no provider is set (sim). The firmware must
 *  use setDashboardDataProvider() instead — a one-shot copy at screen-build
 *  time freezes the dashboard at whatever cc::latest() held then ("n/a" after
 *  a boot that predates the first successful poll). */
void setDashboardData(const cc::UsageSnapshot& snap);

/** Live data source polled by the 1 s refresh timer (firmware: cc::latest,
 *  which mutex-copies the snapshot). Wins over setDashboardData when set. */
void setDashboardDataProvider(cc::UsageSnapshot (*cb)());

/** Provider for the 5 px sync-progress bar pinned to the top of the
 *  dashboard page. Returns the fraction (0..1) of the refresh cycle elapsed:
 *  0 just after a sync, 1 when the next poll is due/overdue; values outside
 *  are clamped. May be null (bar stays empty). */
void setDashboardProgressCb(float (*cb)());

/** Network status shown on the info page. Providers return pointers to
 *  stable storage (static buffers in display.cpp / sim_main.cpp), so the
 *  dashboard copies them into labels at once. Any field may be "" -> "n/a". */
struct NetInfo {
    const char* ssid;   // connected (or AP) network name
    const char* ip;     // station or SoftAP address
    const char* mode;   // caption under the IP: "Station" / "AP - provisioning"
};

/** Info-page net-status provider (firmware: net::, sim: fake). May be null. */
void setDashboardNetInfoCb(NetInfo (*cb)());

/** Scroll the pager to page 0 (dashboard) or 1 (info), no animation.
 *  The swipe gesture does this itself via LVGL scroll-snap; this hook
 *  exists so sim screenshots can pin a page deterministically. */
void scrollDashboardToPage(int page);

/** Sync-button click hook. Firmware: cc::requestRefresh. Sim: scenario step. */
void setDashboardRefreshCallback(void (*cb)());

/** Build + load the dashboard screen. */
void buildDashboard();

}  // namespace ui
