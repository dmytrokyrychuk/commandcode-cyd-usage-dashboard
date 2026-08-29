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
#include "dashboard.h"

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
    // swap=true: ESP32 sends the buffer as memory-order bytes (low byte of
    // each little-endian lv_color_t first) but ILI9341 latches the HIGH byte
    // first, so without this every non-symmetric color arrives byteswapped.
    // Photo-verified symptom of the unswapped pairing: white->green(58,190,58),
    // gray 0x232b38->bright green, navy 0x233043->red, card 0x151a23->pink.
    // (LV_COLOR_16_SWAP stays 0: the PC sim shares lv_conf.h and reads the
    //  buffer natively — swapping belongs at the hardware flush, not config.)
    gfx.pushPixels(reinterpret_cast<uint16_t *>(color_p), w * h, true);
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
    s_clock_timer = lv_timer_create(clock_timer_cb, 1000, clock);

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

    // Built-in Montserrat is intentionally limited to supported glyphs. Keep
    // provisioning text ASCII so an absent em-dash glyph cannot look like a
    // rendering artifact (or consume the placeholder box).
    const char *status = (mode == ScreenMode::Provisioning)
                             ? "PROVISIONING - join WiFi 'CYD-Setup'"
                             : "DEMO MODE - Phase 1 bring-up";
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
    // LVGL 8 enables this automatically for RGB565, but keep the intent
    // explicit: masks are thresholded when this flag is zero, which makes
    // arcs, rounded corners, and glyph edges visibly jagged.
    disp_drv.antialiasing = 1;
    disp_drv.flush_cb = flush_cb;
    lv_disp_drv_register(&disp_drv);
    Serial.printf("[ui] LVGL color_depth=%d swap16=%d antialias=%u buffer_px=%ld\\n",
                  LV_COLOR_DEPTH, LV_COLOR_16_SWAP,
                  static_cast<unsigned>(disp_drv.antialiasing),
                  static_cast<long>(BUF_PX));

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

void showDashboard() {
    // Live pull, not a one-shot copy: at boot the dashboard screen is built
    // before the first poll completes, so cc::latest() is still an empty
    // snapshot then — a static copy froze every field at "n/a" forever.
    ui::setDashboardDataProvider(cc::latest);
    ui::setDashboardAgeText([]() -> const char* {
        static char buf[40];
        // '-' not '·': U+00B7 is outside LVGL's built-in Montserrat ASCII
        // range and renders as a tofu box.
        snprintf(buf, sizeof buf, "%s - %s", net::modeName(),
                 cc::lastSyncText().c_str());
        return buf;
    });
    ui::setDashboardNetInfoCb([]() -> ui::NetInfo {
        static char ssidBuf[40], ipBuf[24];
        snprintf(ssidBuf, sizeof ssidBuf, "%s", net::ssid().c_str());
        snprintf(ipBuf, sizeof ipBuf, "%s", net::localIp().c_str());
        return {ssidBuf, ipBuf, net::modeName()};
    });
    ui::setDashboardRefreshCallback(cc::requestRefresh);
    ui::buildDashboard();
}

uint32_t lastTouchMs() { return g_lastTouchMs; }

}  // namespace ui
