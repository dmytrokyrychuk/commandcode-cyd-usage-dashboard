/**
 * dashboard.cpp — usage dashboard screen, shared by firmware and PC sim.
 * Moved verbatim out of display.cpp; data injection via dashboard.h.
 *
 * Widget layout mirrors the official CommandCode usage dashboard: stacked
 * rows (5-HOUR / WEEKLY / MONTHLY LIMIT), each an uppercase tracked label +
 * right-aligned percent on one line, a 24-segment horizontal bar, and a
 * "Resets ..." caption. Threshold colors: emerald < 70%, amber 70-89%,
 * red >= 90%; unfilled segments are a dim emerald tint of the card bg.
 *
 * The segments are NOT 72 lv_objs: each bar is one object painted by an
 * LV_EVENT_DRAW_MAIN handler. Object count matters — LVGL lives in the
 * 32 KB LV_MEM_SIZE pool (no PSRAM on the CYD) and an lv_obj plus its local
 * styles costs ~150 B. The lit-segment state lives in the static BarRow and
 * the draw cb reads it through user_data, so a refresh only invalidates the
 * bar when fill count/color actually changed.
 *
 * Geometry (320x240, RGB565): rows 296x60 at y = 20/82/144, 1px border +
 * 4px pad. Segments are 10 px wide with 2 px gaps: 24*10 + 23*2 = 286,
 * exact — no flex rounding. sim_check.py mirrors these numbers
 * (segment x = 17 + 12k, bar top = row y + 23, height 16).
 */
#include "dashboard.h"

#include <cstdio>
#include <ctime>

namespace ui {
namespace {

// Injectable data sources (sim vs firmware), see dashboard.h.
cc::UsageSnapshot g_snap;
cc::UsageSnapshot (*g_dataCb)() = nullptr;
float (*g_progCb)() = nullptr;  // 0..1 sync-progress for the top bar
void (*g_refreshCb)() = nullptr;
NetInfo (*g_netCb)() = nullptr;

// ---------------------------------------------------------------------------
// Palette (values chosen RGB565-exact; see docs/palette.html)
// ---------------------------------------------------------------------------
constexpr uint32_t kColScreen = 0x0b0e14;  // canvas
constexpr uint32_t kColCard   = 0x151a23;  // row chrome bg
constexpr uint32_t kColBorder = 0x232b38;  // row chrome border
constexpr uint32_t kColTitle  = 0x8b96a5;  // "5-HOUR LIMIT"
constexpr uint32_t kColPct    = 0xe5e7eb;  // right-aligned percent
constexpr uint32_t kColHint   = 0x6b7280;  // reset caption
constexpr uint32_t kColOk     = 0x22c55e;  // balance / healthy progress bar
constexpr uint32_t kColBtn    = 0x233043;  // sync button bg
constexpr uint32_t kColFill   = 0x10b981;  // emerald: < 70%
constexpr uint32_t kColWarm   = 0xfbbf24;  // amber: 70-89%
constexpr uint32_t kColHot    = 0xef4444;  // red: >= 90%
// emerald at 15% over kColCard, flattened to an opaque RGB565-exact tint
// (LVGL translucency over a parent is not free on this driver): 0x143226.
constexpr uint32_t kColDim    = 0x143226;

// ---------------------------------------------------------------------------
// Layout constants — sim_check.py's row math mirrors these numbers.
// ---------------------------------------------------------------------------
constexpr int kRows   = 3;
constexpr int kSegs   = 24;   // one segment = 4 percentage points
constexpr int kRowW   = 296;
constexpr int kRowH   = 60;
constexpr int kRowGap = 2;
constexpr int kRowsY  = 20;   // first row top (screen-relative)
constexpr int kRowIn  = 5;    // row border(1) + pad(4) = content inset
constexpr int kBarX   = 5;    // bar box within the row (== content left)
constexpr int kBarY   = 23;   // bar box top within the row
constexpr int kSegW   = 10;
constexpr int kSegH   = 16;
constexpr int kSegGap = 2;
constexpr int kBarW   = kSegs * kSegW + (kSegs - 1) * kSegGap;  // 286
constexpr int kProgH  = 5;    // top sync-progress strip height (exact px)

lv_obj_t *d_bar = nullptr;   // 5 px sync-progress strip, screen top
lv_obj_t *d_bal = nullptr;
lv_obj_t *i_ssid = nullptr;
lv_obj_t *i_ip = nullptr;
lv_obj_t *i_mode = nullptr;
lv_timer_t *d_refresh_timer = nullptr;

struct BarRow {
    lv_obj_t* bar = nullptr;
    lv_obj_t* pct = nullptr;     // right-aligned value label
    lv_obj_t* reset = nullptr;   // caption below the bar
    uint8_t fill = 0;            // lit segment count, read by the draw cb
    uint32_t color = kColDim;    // threshold color of the lit segments
    uint32_t pctCol = kColPct;   // percent-label color (hot when clamped)
};
BarRow d_rows[kRows];

const char* const kRowTitle[kRows] = {"5-HOUR LIMIT", "WEEKLY LIMIT",
                                      "MONTHLY LIMIT"};

const char* pctOrNA(const cc::WindowLimit& w, char* out, size_t n) {
    if (!w.present) return "n/a";
    // Display guard: a window that reads > 100% (possible when an API-provided
    // cap is stale or a derivation flags drift) never prints the raw number —
    // the bar would silently clamp to full while the label inflated. "100%+"
    // says "at or over the cap" without faking a zero or an exact figure.
    if (w.percent() > 100.f) { snprintf(out, n, "100%%+"); return out; }
    snprintf(out, n, "%.0f%%", w.percent());
    return out;
}

// "Resets in 42m" / "Resets in 3h41m" / "Resets in 6d 23h" / "Resets on Sep 2".
// ASCII only: built-in Montserrat lacks em-dash/middot glyphs (see cd07b90).
void d_resetText(const cc::WindowLimit& w, char* out, size_t n) {
    if (!w.present) { snprintf(out, n, "n/a"); return; }
    if (!w.resetAtEpoch) { out[0] = '\0'; return; }
    const int32_t left = static_cast<int32_t>(w.resetAtEpoch - (uint32_t)time(nullptr));
    if (left <= 0) { snprintf(out, n, "Resets now"); return; }
    if (left < 3600) snprintf(out, n, "Resets in %dm", (int)(left / 60));
    else if (left < 48 * 3600) snprintf(out, n, "Resets in %dh%02dm",
                                        (int)(left / 3600), (int)(left % 3600 / 60));
    else if (left < 7 * 86400) snprintf(out, n, "Resets in %dd %dh",
                                        (int)(left / 86400), (int)(left % 86400 / 3600));
    else {
        time_t t = static_cast<time_t>(w.resetAtEpoch);
        struct tm tmv;
        gmtime_r(&t, &tmv);
        char mon[4];
        strftime(mon, sizeof mon, "%b", &tmv);
        snprintf(out, n, "Resets on %s %d", mon, (int)tmv.tm_mday);
    }
}

lv_obj_t* mk_lbl(lv_obj_t* parent, const char* txt, const lv_font_t* font, uint32_t col) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    return l;
}

// One 320x240 page of the scroller. Children use page-relative coords,
// identical to the pre-swipe layout (page 0 sits at x=0).
lv_obj_t* mk_page(lv_obj_t* scr, int idx) {
    lv_obj_t* p = lv_obj_create(scr);
    lv_obj_set_size(p, 320, 240);
    lv_obj_set_pos(p, idx * 320, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_radius(p, 0, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

// Paints this bar's 24 segments. user_data points at the row's BarRow:
// static storage that outlives any screen (teardown precedes rebuild).
void bar_draw_cb(lv_event_t* e) {
    const BarRow& row = *static_cast<const BarRow*>(lv_event_get_user_data(e));
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    const lv_area_t* c = &lv_event_get_target(e)->coords;

    lv_draw_rect_dsc_t seg;
    for (int i = 0; i < kSegs; ++i) {
        lv_area_t a;
        a.x1 = c->x1 + i * (kSegW + kSegGap);
        a.x2 = a.x1 + kSegW - 1;
        a.y1 = c->y1;
        a.y2 = c->y2;
        lv_draw_rect_dsc_init(&seg);
        seg.bg_color = (i < row.fill) ? lv_color_hex(row.color)
                                      : lv_color_hex(kColDim);
        seg.bg_opa = LV_OPA_COVER;
        seg.radius = 2;
        lv_draw_rect(draw_ctx, &seg, &a);
    }
}

// The 296x60 card chrome shared by usage rows and info-page cards (one
// helper, zero extra pool cost — styles still land per-object, but the
// constants stay single-sourced).
lv_obj_t* mk_card(lv_obj_t* parent, int y) {
    lv_obj_t* r = lv_obj_create(parent);
    lv_obj_set_size(r, kRowW, kRowH);
    lv_obj_set_pos(r, (320 - kRowW) / 2, y);
    lv_obj_set_style_bg_color(r, lv_color_hex(kColCard), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(kColBorder), 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_radius(r, 8, 0);
    lv_obj_set_style_pad_all(r, 4, 0);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    return r;
}

void make_bar_row(lv_obj_t* parent, int idx) {
    BarRow& row = d_rows[idx];
    row = BarRow{};

    lv_obj_t* r = mk_card(parent, kRowsY + idx * (kRowH + kRowGap));

    // Line 1: "5-HOUR LIMIT" ......... "43%"
    lv_obj_t* title = mk_lbl(r, kRowTitle[idx], &lv_font_montserrat_14, kColTitle);
    lv_obj_set_style_text_letter_space(title, 1, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);
    row.pct = mk_lbl(r, "-", &lv_font_montserrat_14, kColPct);
    lv_obj_align(row.pct, LV_ALIGN_TOP_RIGHT, 0, 0);

    // Line 2: segment bar (one object, custom-drawn — see bar_draw_cb).
    // Align offsets are content-box-relative: content starts at row+5
    // (1px border + 4px pad, see lv_obj_move_to).
    lv_obj_t* bar = lv_obj_create(r);
    lv_obj_set_size(bar, kBarW, kSegH);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, kBarX - kRowIn, kBarY - kRowIn);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(bar, bar_draw_cb, LV_EVENT_DRAW_MAIN, &row);
    row.bar = bar;

    // Line 3: reset caption
    row.reset = mk_lbl(r, "", &lv_font_montserrat_14, kColHint);
    lv_obj_align(row.reset, LV_ALIGN_TOP_LEFT, 0, kBarY + kSegH - kRowIn);
}

// Card for the info page: shared usage-row chrome via mk_card. Returns
// the value label (line 2); caption label out-param may be null.
lv_obj_t* make_info_card(lv_obj_t* parent, const char* title, int y,
                         lv_obj_t** captionOut) {
    lv_obj_t* r = mk_card(parent, y);

    lv_obj_t* t = mk_lbl(r, title, &lv_font_montserrat_14, kColTitle);
    lv_obj_set_style_text_letter_space(t, 1, 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t* val = mk_lbl(r, "-", &lv_font_montserrat_16, kColPct);
    lv_obj_align(val, LV_ALIGN_TOP_LEFT, 0, 20);
    lv_obj_set_width(val, kRowW - 10);
    lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);  // long SSIDs must not wrap

    if (captionOut) {
        *captionOut = mk_lbl(r, "", &lv_font_montserrat_14, kColHint);
        lv_obj_align(*captionOut, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    }
    return val;
}

void renderRow(int idx, const cc::WindowLimit& w) {
    BarRow& row = d_rows[idx];
    char buf[24];

    lv_label_set_text(row.pct, pctOrNA(w, buf, sizeof buf));

    int fill = 0;
    uint32_t color = kColFill;
    uint32_t pctCol = kColPct;
    if (w.present) {
        const float p = w.percent();
        fill = (int)(p * kSegs / 100.f + 0.5f);
        if (p > 0.f && fill < 1) fill = 1;  // any usage lights one segment
        fill = fill > kSegs ? kSegs : fill;
        color = p >= 90.f ? kColHot : p >= 70.f ? kColWarm : kColFill;
        // A clamped "100%+" label gets the red hot color too, so the over-cap
        // state is legible at a glance and matches the full bar.
        if (p > 100.f) pctCol = kColHot;
    }
    if (row.pctCol != pctCol) {
        row.pctCol = pctCol;
        lv_obj_set_style_text_color(row.pct, lv_color_hex(pctCol), 0);
    }
    if (fill != row.fill || color != row.color) {  // repaint only on change
        row.fill = (uint8_t)fill;
        row.color = color;
        lv_obj_invalidate(row.bar);
    }

    d_resetText(w, buf, sizeof buf);
    lv_label_set_text(row.reset, buf);
}

// Maps the provider's 0..1 cycle fraction onto the bar: 0 = just synced
// (empty), 1 = next poll due (full). Extremes snap so LVGL's rounded
// indicator never leaves a 1-px stub at rest.
void renderProgress(float p) {
    if (!(p > 0.f)) p = 0.f;      // NaN-safe: also clamps negatives
    if (p > 1.f) p = 1.f;
    // LV_BAR_RANGE is 0..100; set_value takes the range value directly.
    lv_bar_set_value(d_bar, (int32_t)(p * 100.f + 0.5f), LV_ANIM_OFF);
}

void dashboard_refresh_cb(lv_timer_t* t) {
    (void)t;
    if (g_dataCb) g_snap = g_dataCb();  // live pull (firmware); sim uses static g_snap
    const cc::UsageSnapshot s = g_snap;

    // Top 5 px strip: time-to-next-sync progress (0..1 from the provider),
    // tinted by sync status — see buildDashboard for the widget setup.
    static const uint32_t progCol[] = {0x22c55e, 0xfbbf24, 0xef4444,
                                       0xef4444, 0xfbbf24, 0xef4444};
    lv_obj_set_style_bg_color(d_bar, lv_color_hex(progCol[(uint8_t)s.status % 6]),
                              LV_PART_INDICATOR);
    renderProgress(g_progCb ? g_progCb() : 0.f);

    renderRow(0, s.fiveHour);
    renderRow(1, s.weekly);
    renderRow(2, cc::monthlyWindow(s));

    if (s.creditsPresent) lv_label_set_text_fmt(d_bal, "$%.2f left", s.remainingCredits);
    else lv_label_set_text(d_bal, "n/a");

    if (i_ssid) {  // info widgets exist until teardown nulls them
        const NetInfo ni = g_netCb ? g_netCb() : NetInfo{"", "", ""};
        lv_label_set_text(i_ssid, ni.ssid && ni.ssid[0] ? ni.ssid : "n/a");
        lv_label_set_text(i_ip, ni.ip && ni.ip[0] ? ni.ip : "n/a");
        lv_label_set_text(i_mode, ni.mode && ni.mode[0] ? ni.mode : "");
    }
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
    i_ssid = i_ip = i_mode = nullptr;

    g_dashScreen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_dashScreen, lv_color_hex(kColScreen), 0);
    lv_obj_set_style_pad_all(g_dashScreen, 0, 0);
    lv_obj_set_style_radius(g_dashScreen, 0, 0);
    // Horizontal pager: flick snaps between the dashboard (x=0) and the
    // info page (x=320). Snap-center on two screen-wide children resolves
    // to exactly scroll_x 0 / 320. Scrollbar off — the chevrons hint it.
    lv_obj_set_scroll_dir(g_dashScreen, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(g_dashScreen, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scrollbar_mode(g_dashScreen, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t* pgDash = mk_page(g_dashScreen, 0);
    lv_obj_t* pgInfo = mk_page(g_dashScreen, 1);

    // --- page 2: network info + Sync (moved off the dashboard) -----------
    lv_obj_t* ih = mk_lbl(pgInfo, "NETWORK", &lv_font_montserrat_14, kColTitle);
    lv_obj_set_style_text_letter_space(ih, 1, 0);
    lv_obj_align(ih, LV_ALIGN_TOP_LEFT, 8, 4);

    i_ssid = make_info_card(pgInfo, "WIFI SSID", kRowsY, nullptr);
    i_ip = make_info_card(pgInfo, "IP ADDRESS", kRowsY + kRowH + kRowGap, &i_mode);

    // "Refresh Now" needs ~85px of text at montserrat_14 next to the ~14px
    // refresh icon, so the pill grew from 90 to 120 wide.
    lv_obj_t* i_btn = lv_btn_create(pgInfo);
    lv_obj_set_size(i_btn, 120, 30);
    lv_obj_align(i_btn, LV_ALIGN_BOTTOM_RIGHT, -8, -4);
    lv_obj_set_style_bg_color(i_btn, lv_color_hex(kColBtn), 0);
    lv_obj_set_style_radius(i_btn, 15, 0);
    lv_obj_t* i_bl = mk_lbl(i_btn, LV_SYMBOL_REFRESH " Refresh Now", &lv_font_montserrat_14, kColPct);
    lv_obj_center(i_bl);
    lv_obj_add_event_cb(i_btn, refresh_btn_cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* backHint = mk_lbl(pgInfo, LV_SYMBOL_LEFT " Usage", &lv_font_montserrat_14, kColHint);
    lv_obj_align(backHint, LV_ALIGN_BOTTOM_LEFT, 8, -8);

    // 5 px sync-progress strip, the first thing on the dashboard page:
    // pinned at the exact top, spanning the full 320 px width. The track is
    // transparent (only the indicator paints) so the band over y=0..4 never
    // touches the row layout below (rows start at kRowsY=20) and screen-bg
    // assertions in sim_check.py at (2,2) stay valid while the bar is empty.
    d_bar = lv_bar_create(pgDash);
    lv_obj_set_size(d_bar, 320, kProgH);
    lv_obj_align(d_bar, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_opa(d_bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(d_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(d_bar, lv_color_hex(kColOk), LV_PART_INDICATOR);
    lv_obj_set_style_radius(d_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(d_bar, 0, LV_PART_INDICATOR);
    lv_obj_set_style_pad_all(d_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(d_bar, 0, LV_PART_INDICATOR);
    lv_bar_set_range(d_bar, 0, 100);
    lv_bar_set_value(d_bar, 0, LV_ANIM_OFF);
    lv_obj_clear_flag(d_bar, LV_OBJ_FLAG_CLICKABLE);

    for (int i = 0; i < kRows; ++i) make_bar_row(pgDash, i);

    // Bottom strip: balance (left) + swipe hint (right). The Sync pill now
    // lives on the info page (pgInfo) — see the page-2 block above.
    d_bal = mk_lbl(pgDash, "n/a", &lv_font_montserrat_28, kColOk);
    lv_obj_align(d_bal, LV_ALIGN_BOTTOM_LEFT, 8, -4);

    lv_obj_t* fwdHint = mk_lbl(pgDash, "Info " LV_SYMBOL_RIGHT, &lv_font_montserrat_14, kColHint);
    lv_obj_align(fwdHint, LV_ALIGN_BOTTOM_RIGHT, -8, -8);

    d_refresh_timer = lv_timer_create(dashboard_refresh_cb, 1000, nullptr);
    dashboard_refresh_cb(nullptr);
    lv_scr_load(g_dashScreen);
}

void setDashboardData(const cc::UsageSnapshot& snap) { g_snap = snap; }
void setDashboardDataProvider(cc::UsageSnapshot (*cb)()) { g_dataCb = cb; }
void setDashboardProgressCb(float (*cb)()) { g_progCb = cb; }
void setDashboardRefreshCallback(void (*cb)()) { g_refreshCb = cb; }

void setDashboardNetInfoCb(NetInfo (*cb)()) { g_netCb = cb; }

void scrollDashboardToPage(int page) {
    if (g_dashScreen)
        lv_obj_scroll_to_x(g_dashScreen, page > 0 ? 320 : 0, LV_ANIM_OFF);
}

}  // namespace ui
