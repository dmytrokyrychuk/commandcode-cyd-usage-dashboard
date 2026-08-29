/**
 * sim_main.cpp — PC simulator for the firmware dashboard (src/ui/dashboard.cpp).
 *
 * Owns a minimal SDL2 LVGL driver (window + full-screen flush + mouse indev)
 * instead of lv_drivers: fewer pins, no version-pinned second vendor tree,
 * and the flush framebuffer doubles as the screenshot source.
 *
 * LVGL API note: this is 8.3.11 (parity with firmware) — no lv_tick_set_cb
 * and no disp_drv.color_depth (both are LVGL 9). We drive lv_tick_inc() from
 * the main loop and convert RGB565 flushes to ARGB8888 ourselves.
 *
 * Data path is the REAL firmware parser: cc::parse::* over the test fixtures,
 * so upstream schema drift or fixture renames break the sim loudly.
 *
 * Usage: ccyd_sim [--scenario degraded] [--frames N] [--screenshot out.bmp]
 *                 [--data ./data]
 */
#include <SDL.h>
#include <lvgl.h>

#include <sys/stat.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include "cc_schema.h"
#include "ui/dashboard.h"

namespace {

constexpr int32_t HOR = 320, VER = 240;

// ---- SDL plumbing ------------------------------------------------------------
SDL_Window*   g_win = nullptr;
SDL_Renderer* g_ren = nullptr;
SDL_Texture*  g_tex = nullptr;
uint32_t      g_fb[HOR * VER];  // ARGB8888 screenshot source of truth

void flush_cb(lv_disp_drv_t* drv, const lv_area_t* a, lv_color_t* px) {
    // LV_COLOR_DEPTH 16 -> LVGL hands us RGB565 pixels (same as the panel).
    const uint16_t* src = reinterpret_cast<const uint16_t*>(px);
    for (int32_t y = a->y1; y <= a->y2; ++y) {
        for (int32_t x = a->x1; x <= a->x2; ++x) {
            const uint16_t c = *src++;
            const uint32_t r = ((c >> 11) & 0x1F) * 255 / 31;
            const uint32_t g = ((c >> 5) & 0x3F) * 255 / 63;
            const uint32_t b = (c & 0x1F) * 255 / 31;
            g_fb[y * HOR + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    lv_disp_flush_ready(drv);
}

void mouse_cb(lv_indev_drv_t*, lv_indev_data_t* d) {
    int x = 0, y = 0;
    const uint32_t b = SDL_GetMouseState(&x, &y);
    const bool inside = x >= 0 && x < HOR && y >= 0 && y < VER;
    d->point.x = inside ? x : 0;
    d->point.y = inside ? y : 0;
    d->state = (inside && (b & SDL_BUTTON_LMASK)) ? LV_INDEV_STATE_PRESSED
                                                  : LV_INDEV_STATE_RELEASED;
}

// ---- BMP screenshot (24-bit, top-down, hand-rolled: no stb, no SDL_image) ---
bool writeBmp(const char* path) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    const int32_t stride = (HOR * 3 + 3) / 4 * 4;
    const uint32_t pixSize = static_cast<uint32_t>(stride) * VER;
    const uint32_t fileSize = 54 + pixSize, off = 54, hsize = 40;
    const int32_t w = HOR, h = -VER;  // negative height = top-down rows
    const uint16_t planes = 1, bpp = 24;
    unsigned char hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    std::memcpy(hdr + 2, &fileSize, 4);
    std::memcpy(hdr + 10, &off, 4);
    std::memcpy(hdr + 14, &hsize, 4);   // BITMAPINFOHEADER starts at file offset 14
    std::memcpy(hdr + 18, &w, 4);
    std::memcpy(hdr + 22, &h, 4);
    std::memcpy(hdr + 26, &planes, 2);
    std::memcpy(hdr + 28, &bpp, 2);
    std::memcpy(hdr + 34, &pixSize, 4);
    std::fwrite(hdr, 1, 54, f);
    unsigned char row[3 * 320] = {0};
    for (int32_t y = 0; y < VER; ++y) {  // top-down via negative height
        for (int32_t x = 0; x < HOR; ++x) {
            const uint32_t c = g_fb[y * HOR + x];
            row[x * 3 + 0] = c & 0xFF;          // B
            row[x * 3 + 1] = (c >> 8) & 0xFF;   // G
            row[x * 3 + 2] = (c >> 16) & 0xFF;  // R
        }
        std::fwrite(row, 1, stride, f);
    }
    std::fclose(f);
    return true;
}

// ---- fixture -> snapshot (real firmware parser) ------------------------------
std::string slurp(const std::string& p) {
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) {
        std::fprintf(stderr, "[sim] missing %s\n", p.c_str());
        return {};
    }
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f))) s.append(buf, n);
    std::fclose(f);
    return s;
}

std::string g_dataDir = "data";
bool        g_dataExplicit = false;
bool        g_degraded = false;
float       g_prog = 0.f;  // fake sync-cycle progress for the top 5px bar

// README/docs run the binary from the repo root (./sim/build/ccyd_sim), where
// the CWD-relative default "data" doesn't exist -> silent blank render. When
// --data wasn't given, probe the two sane locations instead of trusting CWD.
std::string resolveDataDir(const std::string& want) {
    const auto hasFixtures = [](const std::string& d) {
        struct stat st;
        return ::stat((d + "/credits_full.json").c_str(), &st) == 0;
    };
    if (hasFixtures(want)) return want;
    for (const char* alt : {"sim/data", "data"})
        if (hasFixtures(alt)) {
            std::fprintf(stderr, "[sim] data dir '%s' not found, using '%s'\n",
                         want.c_str(), alt);
            return alt;
        }
    std::fprintf(stderr, "[sim] no fixtures found (run sim/prepare.sh?)\n");
    return want;
}

float progCb() { return g_prog; }

// Fake network status for the info page (firmware supplies net:: values).
ui::NetInfo fakeNet() { return {"SIM-Lab-5G", "192.168.1.42", "Station"}; }

cc::UsageSnapshot buildSnapshot(bool degraded) {
    cc::UsageSnapshot s{};
    const auto feed = [&](const char* name,
                          bool (*fn)(const char*, size_t, cc::UsageSnapshot&)) {
        const std::string body = slurp(g_dataDir + "/" + name);
        if (!body.empty()) fn(body.c_str(), body.size(), s);
    };
    if (degraded) {
        // Only the account is known; credits/sub windows absent -> "n/a".
        feed("whoami_full.json", cc::parse::whoami);
        feed("credits_empty.json", cc::parse::credits);
        // Plus the >100% display-guard case: a window whose cap is smaller
        // than its used (stale/overshoot cap — the state that printed a raw
        // "268%" before the fix) must render "100%+" in hot red with a
        // full-clamped bar, never the inflated number.
        s.fiveHour.used = 61.5f;
        s.fiveHour.cap = 50.0f;   // -> 123% -> clamped label + full red bar
        s.fiveHour.resetAtEpoch = static_cast<uint32_t>(std::time(nullptr)) + 42 * 60;
        s.fiveHour.present = true;
        s.status = cc::Status::Partial;
        g_prog = 1.0f;  // overdue -> bar full, amber (Partial)
    } else {
        feed("whoami_full.json", cc::parse::whoami);
        feed("credits_full.json", cc::parse::credits);
        feed("sub_full.json", cc::parse::subscription);
        feed("summary_alt_tokens.json", cc::parse::summary);
        s.status = cc::Status::Ok;
        s.fetchedAtEpoch = static_cast<uint32_t>(std::time(nullptr));
        // credits_full.json's fiveHour.resetAt (1786800000 = 2026-08-15) is in
        // the PAST -> countdown would read "now". Re-pin windows relative to
        // sim "now" so both countdown chips render meaningfully. (Fixture
        // stays untouched: the native parser tests assert its exact values.)
        s.fiveHour.present = true;
        s.fiveHour.used = 21.5f;
        s.fiveHour.cap = 50.0f;  // -> 43% -> 10/24 segments
        s.fiveHour.resetAtEpoch = s.fetchedAtEpoch + 42 * 60;
        s.weekly.present = true;
        s.weekly.resetAtEpoch = s.fetchedAtEpoch + 3 * 86400 + 41 * 60;  // 3d 0h
        // MONTHLY is derived (cc::monthlyWindow): totalCost / (totalCost +
        // remainingCredits). Fixtures give 4.21 / 80.20 = 5.2%; re-pin the
        // spend to mid-scale so all three bars differ, and give the derived
        // window a future period end (sub_full.json's 2026-09-01 ages out).
        s.summaryPresent = true;
        s.totalCost = 36.0f;      // 36 / (36 + 75.99) = 32% -> 8/24 segments
        s.totalCount = 1234;
        s.periodEndEpoch = s.fetchedAtEpoch + 3 * 86400 + 5 * 3600;  // 3d 5h
        g_prog = 0.45f;  // mid-cycle -> 45/100 of the top strip, green (Ok)
    }
    return s;
}

void loadScenario() {
    ui::setDashboardData(buildSnapshot(g_degraded));
    ui::setDashboardProgressCb(progCb);
    ui::buildDashboard();
}

void syncClicked() {
    std::fprintf(stderr, "[sim] Sync -> scenario %s\n",
                 g_degraded ? "ok" : "degraded");
}

}  // namespace

int main(int argc, char** argv) {
    const char* shot = nullptr;
    const char* page = "dash";
    int frames = 0, seen = 0;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--scenario") && i + 1 < argc) {
            g_degraded = !std::strcmp(argv[++i], "degraded");
        } else if (!std::strcmp(argv[i], "--screenshot") && i + 1 < argc) {
            shot = argv[++i];
        } else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) {
            frames = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--data") && i + 1 < argc) {
            g_dataDir = argv[++i];
            g_dataExplicit = true;
        } else if (!std::strcmp(argv[i], "--page") && i + 1 < argc) {
            page = argv[++i];
        } else {
            std::fprintf(stderr, "unknown/unfinished arg: %s\n", argv[i]);
            return 2;
        }
    }
    if (!g_dataExplicit) g_dataDir = resolveDataDir(g_dataDir);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    g_win = SDL_CreateWindow("CommandCode CYD — dashboard sim",
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             HOR, VER, frames ? SDL_WINDOW_HIDDEN : 0);
    g_ren = g_win ? SDL_CreateRenderer(g_win, -1, 0) : nullptr;
    g_tex = g_ren ? SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, HOR, VER)
                  : nullptr;
    if (!g_tex) {
        std::fprintf(stderr, "SDL window/renderer failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    lv_init();

    static lv_disp_draw_buf_t drawBuf;
    static lv_color_t buf[HOR * VER];  // screen-sized partial buf (RGB565)
    lv_disp_draw_buf_init(&drawBuf, buf, nullptr, HOR * VER);

    static lv_disp_drv_t dispDrv;
    lv_disp_drv_init(&dispDrv);
    dispDrv.hor_res = HOR;
    dispDrv.ver_res = VER;
    dispDrv.draw_buf = &drawBuf;
    dispDrv.flush_cb = flush_cb;
    lv_disp_drv_register(&dispDrv);

    static lv_indev_drv_t indevDrv;
    lv_indev_drv_init(&indevDrv);
    indevDrv.type = LV_INDEV_TYPE_POINTER;
    indevDrv.read_cb = mouse_cb;
    lv_indev_drv_register(&indevDrv);

    ui::setDashboardRefreshCallback(syncClicked);
    ui::setDashboardNetInfoCb(fakeNet);
    loadScenario();
    if (!std::strcmp(page, "info")) ui::scrollDashboardToPage(1);

    uint32_t last = SDL_GetTicks();
    bool quit = false;
    while (!quit) {
        lv_timer_handler();
        SDL_UpdateTexture(g_tex, nullptr, g_fb, HOR * 4);
        SDL_RenderClear(g_ren);
        SDL_RenderCopy(g_ren, g_tex, nullptr, nullptr);
        SDL_RenderPresent(g_ren);
        SDL_Event ev;
        while (SDL_PollEvent(&ev))
            if (ev.type == SDL_QUIT ||
                (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE))
                quit = true;
        if (frames && ++seen >= frames) quit = true;
        SDL_Delay(5);
        const uint32_t now = SDL_GetTicks();
        if (now != last) {
            lv_tick_inc(now - last);  // LVGL 8.3 tick feed (no lv_tick_set_cb)
            last = now;
        }
    }

    // The firmware builds its 32 KB LVGL pool from the same widget code, so
    // report pool consumption here: the sim's own pool is 256 KB, but
    // used/max_used bytes transfer 1:1 (lv_conf.h aside from LV_MEM_SIZE).
    if (frames) {
        lv_mem_monitor_t m;
        lv_mem_monitor(&m);
        std::printf("[sim] lvgl pool: total=%lu used=%lu (%u%%) frag=%u%% peak_payload=%lu\n",
                    (unsigned long)m.total_size,
                    (unsigned long)(m.total_size - m.free_size),
                    (unsigned)m.used_pct,
                    (unsigned)m.frag_pct,
                    (unsigned long)m.max_used);
    }

    if (shot) {
        if (!writeBmp(shot)) {
            std::fprintf(stderr, "[sim] screenshot write failed: %s\n", shot);
            SDL_Quit();
            return 1;
        }
        std::printf("[sim] wrote %s\n", shot);
    }
    SDL_Quit();
    return 0;
}
