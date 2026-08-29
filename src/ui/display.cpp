/**
 * display.cpp — LVGL 8.3 ↔ LovyanGFX 1.x bring-up for the CYD.
 *
 * Display: partial double-buffered flush (2 x 320*40 lines), RGB565.
 * Touch:   polled pointer indev via the shared-bus XPT2046.
 *
 * Phase 1 ships two screens (provisioning / demo) built from one template:
 * dark bg, "CommandCode Usage" title, 0..100 arc swept by lv_anim, a clock
 * label refreshed by lv_timer, a small status bar, and a 2 s heartbeat that
 * toggles a dot and prints free heap to Serial so liveness shows in logs.
 */
#include "display.h"

#include <lvgl.h>

#include <esp_heap_caps.h>
#include <time.h>

#include "../cc_client.h"
#include "../net.h"

CydDisplay gfx;

namespace ui {

namespace {

// ---------------------------------------------------------------------------
// LVGL driver plumbing
// ---------------------------------------------------------------------------
constexpr uint16_t HOR_RES = 320;
constexpr uint16_t VER_RES = 240;
constexpr uint16_t BUF_LINES = 40;               // 320x40 px strips

// Heap-allocated (DMA-capable) so the strips don't land in .bss: the ESP32
// WiFi + LVGL + async-web stack cannot fit two 25 KB static buffers in DRAM.
constexpr int32_t BUF_PX = HOR_RES * BUF_LINES;
lv_color_t *buf1 = nullptr;
lv_color_t *buf2 = nullptr;
lv_disp_draw_buf_t draw_buf;
lv_disp_drv_t disp_drv;
lv_indev_drv_t indev_drv;

uint32_t last_tick_ms = 0;

void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p) {
    const int32_t w = lv_area_get_width(area);
    const int32_t h = lv_area_get_height(area);

    gfx.startWrite();
    gfx.setAddrWindow(area->x1, area->y1, w, h);
    // pushPixels() = writePixels with the panel's byte-order handling baked in.
    gfx.pushPixels(reinterpret_cast<uint16_t *>(color_p), w * h);
    gfx.endWrite();

    lv_disp_flush_ready(drv);
}

uint32_t g_lastTouchMs = 0;

void touch_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    (void)drv;
    lgfx::touch_point_t tp;
    const uint8_t count = gfx.getTouch(&tp, 1);

    if (count > 0 && tp.id != 0xff) {
        g_lastTouchMs = millis();
        data->point.x = static_cast<lv_coord_t>(tp.x);
        data->point.y = static_cast<lv_coord_t>(tp.y);
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

// ---------------------------------------------------------------------------
// Screen template shared by provisioning/demo modes
// ---------------------------------------------------------------------------
lv_obj_t *s_screen = nullptr;
lv_obj_t *s_heart_dot = nullptr;
lv_timer_t *s_clock_timer = nullptr;
bool s_heart_on = false;

void arc_anim_cb(void *arc, int32_t v) { lv_arc_set_value(static_cast<lv_obj_t *>(arc), v); }

void clock_timer_cb(lv_timer_t *t) {
    const uint32_t s = millis() / 1000u;
    char txt[24];
    snprintf(txt, sizeof(txt), "%02u:%02u:%02u", (unsigned)(s / 3600) % 24,
             (unsigned)(s / 60) % 60, (unsigned)s % 60);
    lv_label_set_text(static_cast<lv_obj_t *>(t->user_data), txt);
}

// Heartbeat: toggle a dot on screen AND print free heap to Serial, so a dead
// UI is obvious from the serial log without the display attached.
void heart_timer_cb(lv_timer_t *t) {
    (void)t;
    s_heart_on = !s_heart_on;
    if (s_heart_dot) {
        lv_obj_set_style_text_color(s_heart_dot,
                                    s_heart_on ? lv_color_hex(0x22c55e) : lv_color_hex(0x1f2937),
                                    0);
    }
    Serial.printf("[ui] beat %s heap=%lu\n", s_heart_on ? "on " : "off",
                  (unsigned long)ESP.getFreeHeap());
}

enum class ScreenMode { Provisioning, Demo };

lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                     uint32_t color, int y_ofs) {
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(color), 0);
    lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, y_ofs);
    return lbl;
}

void build_screen(ScreenMode mode) {
    // Tear down the previous screen and its timers first.
    if (s_clock_timer) {
        lv_timer_del(s_clock_timer);
        s_clock_timer = nullptr;
    }
    if (s_screen) {
        lv_obj_del(s_screen);
    }
    s_screen = nullptr;
    s_heart_dot = nullptr;

    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x0b0e14), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(s_screen, 0, 0);

    // Title
    make_label(s_screen, "CommandCode Usage", &lv_font_montserrat_28, 0xe5e7eb, 10);

    // Arc 0..100 with an endless sweeping animation
    lv_obj_t *arc = lv_arc_create(s_screen);
    lv_arc_set_range(arc, 0, 100);
    lv_arc_set_value(arc, 0);
    lv_obj_set_size(arc, 130, 130);
    lv_obj_align(arc, LV_ALIGN_LEFT_MID, 20, 12);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x1f2937), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x38bdf8), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(arc, lv_color_hex(0x38bdf8), LV_PART_KNOB);
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, arc);
    lv_anim_set_exec_cb(&a, arc_anim_cb);
    lv_anim_set_values(&a, 0, 100);
    lv_anim_set_time(&a, 2500);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_playback_time(&a, 2500);
    lv_anim_start(&a);

    // Clock label (epoch-relative millis until Phase 3 syncs the RTC)
    lv_obj_t *clock = make_label(s_screen, "00:00:00", &lv_font_montserrat_28, 0x9ca3af, 78);
    lv_obj_align(clock, LV_ALIGN_RIGHT_MID, -20, 8);
    lv_timer_create(clock_timer_cb, 1000, clock);

    // Demo readout on the right half
    if (mode == ScreenMode::Demo) {
        make_label(s_screen, "demo sweep", &lv_font_montserrat_14, 0x6b7280, 120);
        lv_obj_t *v = make_label(s_screen, "-- %", &lv_font_montserrat_28, 0x38bdf8, 138);
        lv_obj_align(v, LV_ALIGN_RIGHT_MID, -20, 48);
    }

    // Small status bar along the bottom edge
    lv_obj_t *bar = lv_obj_create(s_screen);
    lv_obj_set_size(bar, HOR_RES, 22);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x111827), 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    const char *status = (mode == ScreenMode::Provisioning)
                             ? "PROVISIONING — join WiFi 'CYD-Setup'"
                             : "DEMO MODE — Phase 1 bring-up";
    lv_obj_t *status_lbl = lv_label_create(bar);
    lv_label_set_text(status_lbl, status);
    lv_obj_set_style_text_font(status_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(status_lbl, lv_color_hex(0xfbbf24), 0);
    lv_obj_align(status_lbl, LV_ALIGN_LEFT_MID, 6, 0);

    // Heartbeat dot at the right end of the status bar
    s_heart_dot = lv_label_create(bar);
    lv_label_set_text(s_heart_dot, LV_SYMBOL_LOOP);
    lv_obj_set_style_text_color(s_heart_dot, lv_color_hex(0x22c55e), 0);
    lv_obj_align(s_heart_dot, LV_ALIGN_RIGHT_MID, -6, 0);

    lv_scr_load(s_screen);
}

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
    const cc::UsageSnapshot s = cc::latest();
    char buf[24];

    // header: mode + plan + status color dot
    lv_label_set_text_fmt(d_hdr, "%s  %s", net::modeName(),
                          s.plan[0] ? s.plan : (s.accountPresent ? s.login : "—"));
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
    cc::requestRefresh();
}

void build_dashboard() {
    if (s_screen) { lv_obj_del(s_screen); }
    s_screen = nullptr;

    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x0b0e14), 0);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    d_hdr = mk_lbl(s_screen, "…", &lv_font_montserrat_14, 0x9ca3af);
    lv_obj_align(d_hdr, LV_ALIGN_TOP_LEFT, 8, 6);

    // Left card: 5-hour window
    lv_obj_t* c1 = make_card(s_screen, 6, 28, 150, 150);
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
    lv_obj_t* c2 = make_card(s_screen, 164, 28, 150, 150);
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
    d_bal = mk_lbl(s_screen, "n/a", &lv_font_montserrat_28, 0x22c55e);
    lv_obj_align(d_bal, LV_ALIGN_BOTTOM_LEFT, 8, -8);

    lv_obj_t* btn = lv_btn_create(s_screen);
    lv_obj_set_size(btn, 90, 34);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_RIGHT, -8, -6);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x233043), 0);
    lv_obj_t* bl = mk_lbl(btn, LV_SYMBOL_REFRESH " Sync", &lv_font_montserrat_14, 0xe5e7eb);
    lv_obj_center(bl);
    lv_obj_add_event_cb(btn, refresh_btn_cb, LV_EVENT_CLICKED, nullptr);

    d_refresh_timer = lv_timer_create(dashboard_refresh_cb, 1000, nullptr);
    dashboard_refresh_cb(nullptr);
    lv_scr_load(s_screen);
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void init() {
    gfx.init();  // LovyanGFX panel + rotation 1 (320x240) + touch + backlight

    lv_init();

    buf1 = static_cast<lv_color_t *>(heap_caps_malloc(BUF_PX * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    buf2 = static_cast<lv_color_t *>(heap_caps_malloc(BUF_PX * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (!buf1 || !buf2) {
        Serial.println("[ui] FATAL: no DMA draw buffer");
        return;
    }
    lv_disp_draw_buf_init(&draw_buf, buf1, buf2, BUF_PX);

    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = HOR_RES;
    disp_drv.ver_res = VER_RES;
    disp_drv.draw_buf = &draw_buf;
    disp_drv.full_refresh = 0;  // partial rendering with the two strips
    disp_drv.flush_cb = flush_cb;
    lv_disp_drv_register(&disp_drv);

    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = touch_read_cb;
    lv_indev_drv_register(&indev_drv);

    // One-shot heartbeat for UI liveness in serial logs.
    lv_timer_create(heart_timer_cb, 2000, nullptr);

    Serial.println("[ui] LVGL 8.3 + LovyanGFX bring-up initialized");
}

void tick() {
    const uint32_t now = millis();
    if (now - last_tick_ms >= 5) {  // ~5 ms cadence, millis-driven
        last_tick_ms = now;
        lv_timer_handler();
    }
}

void setBacklight(uint8_t level) { gfx.setBrightness(level); }

uint8_t getBacklight() { return gfx.getBrightness(); }

void showProvisioningScreen() { build_screen(ScreenMode::Provisioning); }

void showDemoScreen() { build_screen(ScreenMode::Demo); }

void showDashboard() { build_dashboard(); }

uint32_t lastTouchMs() { return g_lastTouchMs; }

}  // namespace ui
