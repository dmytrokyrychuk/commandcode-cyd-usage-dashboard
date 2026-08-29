/**
 * dashboard.cpp — usage dashboard screen, shared by firmware and PC sim.
 * Moved verbatim out of display.cpp; data injection via dashboard.h.
 */
#include "dashboard.h"

#include <cstdio>
#include <ctime>

namespace ui {
namespace {

// Injectable data sources (sim vs firmware), see dashboard.h.
cc::UsageSnapshot g_snap;
const char* (*g_ageCb)() = nullptr;
void (*g_refreshCb)() = nullptr;

// ---------------------------------------------------------------------------
// Dashboard (phase 5)
// ---------------------------------------------------------------------------
lv_obj_t *d_screen = nullptr;
lv_obj_t *d_arc5 = nullptr, *d_arcw = nullptr;
lv_obj_t *d_val5 = nullptr, *d_valw = nullptr;
lv_obj_t *d_bal = nullptr, *d_hdr = nullptr;
lv_obj_t *d_r5 = nullptr, *d_rw = nullptr;
lv_timer_t *d_refresh_timer = nullptr;

const char* pctOrNA(const cc::WindowLimit& w, char* out, size_t n) {
    if (!w.present) return "n/a";
    snprintf(out, n, "%.0f%%", w.percent());
    return out;
}

uint32_t d_resetText(const cc::WindowLimit& w, char* out, size_t n) {
    if (!w.present || !w.resetAtEpoch) { snprintf(out, n, ""); return 0; }
    const int32_t left = static_cast<int32_t>(w.resetAtEpoch - (uint32_t)time(nullptr));
    if (left <= 0) { snprintf(out, n, "now"); return 0; }
    if (left < 3600) snprintf(out, n, "%dm", (int)(left / 60));
    else snprintf(out, n, "%dh%02dm", (int)(left / 3600), (int)(left % 3600 / 60));
    return 0;
}

lv_obj_t* make_card(lv_obj_t* parent, int x, int y, int w, int h) {
    lv_obj_t* c = lv_obj_create(parent);
    lv_obj_set_size(c, w, h);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x151a23), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(0x232b38), 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_radius(c, 10, 0);
    lv_obj_set_style_pad_all(c, 6, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

lv_obj_t* mk_lbl(lv_obj_t* parent, const char* txt, const lv_font_t* font, uint32_t col) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    return l;
}

void dashboard_refresh_cb(lv_timer_t* t) {
    (void)t;
    const cc::UsageSnapshot s = g_snap;
    char buf[24];

    // header: mode + plan + status color dot
    lv_label_set_text_fmt(d_hdr, "%s  %s",
                          s.plan[0] ? s.plan : (s.accountPresent ? s.login : "—"),
                          g_ageCb ? g_ageCb() : "");
    static const uint32_t colMap[] = {0x22c55e, 0xfbbf24, 0xef4444,
                                      0xef4444, 0xfbbf24, 0xef4444};
    lv_obj_set_style_text_color(d_hdr,
        lv_color_hex(colMap[(uint8_t)s.status % 6]), 0);

    pctOrNA(s.fiveHour, buf, sizeof buf);
    lv_label_set_text(d_val5, s.fiveHour.present ? buf : "n/a");
    lv_arc_set_value(d_arc5, s.fiveHour.present ? (int)s.fiveHour.percent() : 0);
    char r[16];
    d_resetText(s.fiveHour, r, sizeof r);
    lv_label_set_text(d_r5, s.fiveHour.present && r[0] ? r : "");

    pctOrNA(s.weekly, buf, sizeof buf);
    lv_label_set_text(d_valw, s.weekly.present ? buf : "n/a");
    lv_arc_set_value(d_arcw, s.weekly.present ? (int)s.weekly.percent() : 0);
    d_resetText(s.weekly, r, sizeof r);
    lv_label_set_text(d_rw, s.weekly.present && r[0] ? r : "");

    if (s.creditsPresent) lv_label_set_text_fmt(d_bal, "$%.2f left", s.remainingCredits);
    else lv_label_set_text(d_bal, "n/a");
}

void refresh_btn_cb(lv_event_t* e) {
    (void)e;
    if (g_refreshCb) g_refreshCb();
}

}  // namespace

// Owned by this module only — the shared dashboard must not reach into
// display.cpp's Phase-1 template state (s_screen).
static lv_obj_t* g_dashScreen = nullptr;

void buildDashboard() {
    // Rebuild-safe teardown: delete the previous timer AND the previous
    // screen (lv_scr_load would not). Without this, each AP<->online
    // transition in main.cpp leaks a 1 Hz timer + one orphan screen.
    if (d_refresh_timer) { lv_timer_del(d_refresh_timer); d_refresh_timer = nullptr; }
    if (g_dashScreen) { lv_obj_del(g_dashScreen); }
    g_dashScreen = nullptr;

    g_dashScreen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_dashScreen, lv_color_hex(0x0b0e14), 0);
    lv_obj_clear_flag(g_dashScreen, LV_OBJ_FLAG_SCROLLABLE);

    d_hdr = mk_lbl(g_dashScreen, "…", &lv_font_montserrat_14, 0x9ca3af);
    lv_obj_align(d_hdr, LV_ALIGN_TOP_LEFT, 8, 6);

    // Left card: 5-hour window
    lv_obj_t* c1 = make_card(g_dashScreen, 6, 28, 150, 150);
    lv_obj_t* t1 = mk_lbl(c1, "5-HOUR", &lv_font_montserrat_14, 0x8b96a5);
    lv_obj_align(t1, LV_ALIGN_TOP_MID, 0, 0);
    d_arc5 = lv_arc_create(c1);
    lv_arc_set_range(d_arc5, 0, 100);
    lv_obj_set_size(d_arc5, 110, 110);
    lv_obj_align(d_arc5, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_arc_color(d_arc5, lv_color_hex(0x232b38), LV_PART_MAIN);
    lv_obj_set_style_arc_color(d_arc5, lv_color_hex(0x38bdf8), LV_PART_INDICATOR);
    lv_obj_clear_flag(d_arc5, LV_OBJ_FLAG_CLICKABLE);
    d_val5 = mk_lbl(c1, "—", &lv_font_montserrat_28, 0xe5e7eb);
    lv_obj_align(d_val5, LV_ALIGN_CENTER, 0, 12);
    d_r5 = mk_lbl(c1, "", &lv_font_montserrat_14, 0x6b7280);
    lv_obj_align(d_r5, LV_ALIGN_CENTER, 0, 36);

    // Right card: weekly window
    lv_obj_t* c2 = make_card(g_dashScreen, 164, 28, 150, 150);
    lv_obj_t* t2 = mk_lbl(c2, "WEEKLY", &lv_font_montserrat_14, 0x8b96a5);
    lv_obj_align(t2, LV_ALIGN_TOP_MID, 0, 0);
    d_arcw = lv_arc_create(c2);
    lv_arc_set_range(d_arcw, 0, 100);
    lv_obj_set_size(d_arcw, 110, 110);
    lv_obj_align(d_arcw, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_arc_color(d_arcw, lv_color_hex(0x232b38), LV_PART_MAIN);
    lv_obj_set_style_arc_color(d_arcw, lv_color_hex(0xa78bfa), LV_PART_INDICATOR);
    lv_obj_clear_flag(d_arcw, LV_OBJ_FLAG_CLICKABLE);
    d_valw = mk_lbl(c2, "—", &lv_font_montserrat_28, 0xe5e7eb);
    lv_obj_align(d_valw, LV_ALIGN_CENTER, 0, 12);
    d_rw = mk_lbl(c2, "", &lv_font_montserrat_14, 0x6b7280);
    lv_obj_align(d_rw, LV_ALIGN_CENTER, 0, 36);

    // Bottom: balance + refresh
    d_bal = mk_lbl(g_dashScreen, "n/a", &lv_font_montserrat_28, 0x22c55e);
    lv_obj_align(d_bal, LV_ALIGN_BOTTOM_LEFT, 8, -8);

    lv_obj_t* btn = lv_btn_create(g_dashScreen);
    lv_obj_set_size(btn, 90, 34);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_RIGHT, -8, -6);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x233043), 0);
    lv_obj_t* bl = mk_lbl(btn, LV_SYMBOL_REFRESH " Sync", &lv_font_montserrat_14, 0xe5e7eb);
    lv_obj_center(bl);
    lv_obj_add_event_cb(btn, refresh_btn_cb, LV_EVENT_CLICKED, nullptr);

    d_refresh_timer = lv_timer_create(dashboard_refresh_cb, 1000, nullptr);
    dashboard_refresh_cb(nullptr);
    lv_scr_load(g_dashScreen);
}

void setDashboardData(const cc::UsageSnapshot& snap) { g_snap = snap; }
void setDashboardAgeText(const char* (*cb)()) { g_ageCb = cb; }
void setDashboardRefreshCallback(void (*cb)()) { g_refreshCb = cb; }

}  // namespace ui
