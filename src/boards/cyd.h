/**
 * CYD board definition — ESP32-2432S028R "Cheap Yellow Display".
 *
 * Sunton 2.8" board: ILI9341 320x240 TFT over HSPI + XPT2046 resistive
 * touch on its own soft-SPI lines. RST is hard-wired to EN (chip reset)
 * so pin_rst = -1.
 *
 * Pin map follows LovyanGFX's own verified auto-detect entry for
 * board_Sunton_ESP32_2432S028 (v1.2.x, ILI9341 variant):
 *   TFT   (HSPI/SPI2): SCLK 14 | MOSI 13 | MISO 12 | CS 15 | DC 2 | BL 21 (PWM ch7)
 *   Touch (XPT2046, bit-bang software SPI): CLK 25 | MOSI 32 | MISO 39 | CS 33
 *   Touch INT 36 is left unused (input-only GPIO, open-drain IRQ without a
 *   pull-up — upstream polls instead, as we do below).
 *
 * API note: this file targets LovyanGFX >= 1.2, where bus/SPI configuration
 * lives in a separate lgfx::Bus_SPI object (NOT in the panel config struct).
 * On a rev 2.1-style clone with touch wired in parallel to the TFT bus, keep
 * the touch pins as-is: the bit-bang driver tolerates sharing when the bus is
 * idle between LVGL flushes.
 */
#pragma once

#define LGFX_USE_V1 1
#include <LovyanGFX.hpp>

// --- TFT (ILI9341 on HSPI) ---------------------------------------------------
static constexpr int8_t CYD_PIN_TFT_SCLK = 14;
static constexpr int8_t CYD_PIN_TFT_MOSI = 13;
static constexpr int8_t CYD_PIN_TFT_MISO = 12;
static constexpr int8_t CYD_PIN_TFT_CS   = 15;
static constexpr int8_t CYD_PIN_TFT_DC   = 2;
static constexpr int8_t CYD_PIN_TFT_RST  = -1;  // tied to EN on the CYD
static constexpr int8_t CYD_PIN_TFT_BL   = 21;  // PWM backlight
static constexpr uint8_t CYD_BL_PWM_CHANNEL = 7;

// --- Touch (XPT2046, dedicated soft-SPI lines) --------------------------------
static constexpr int8_t CYD_PIN_TOUCH_CS   = 33;
static constexpr int8_t CYD_PIN_TOUCH_CLK  = 25;
static constexpr int8_t CYD_PIN_TOUCH_MOSI = 32;
static constexpr int8_t CYD_PIN_TOUCH_MISO = 39;

// --- Panel geometry ------------------------------------------------------------
static constexpr uint16_t CYD_H_RES = 320;
static constexpr uint16_t CYD_V_RES = 240;

class CydDisplay : public lgfx::LGFX_Device {
    lgfx::Bus_SPI       bus_;
    lgfx::Panel_ILI9341 panel_;
    lgfx::Light_PWM     light_;
    lgfx::Touch_XPT2046 touch_;

public:
    CydDisplay() {
        // SPI bus: HSPI (SPI2_HOST) @ 40 MHz writes, DMA auto.
        {
            auto cfg = bus_.config();
            cfg.spi_host    = SPI2_HOST;
            cfg.spi_mode    = 0;
            cfg.freq_write  = 40000000;
            cfg.freq_read   = 16000000;
            cfg.spi_3wire   = false;
            cfg.use_lock    = true;
            cfg.dma_channel = SPI_DMA_CH_AUTO;
            cfg.pin_sclk = CYD_PIN_TFT_SCLK;
            cfg.pin_mosi = CYD_PIN_TFT_MOSI;
            cfg.pin_miso = CYD_PIN_TFT_MISO;
            cfg.pin_dc   = CYD_PIN_TFT_DC;
            bus_.config(cfg);
            panel_.bus(&bus_);
        }

        // Panel: CS + geometry. If a rev-clone renders upside-down, set
        // cfg.offset_rotation = 2 here instead of touching setRotation().
        {
            auto cfg = panel_.config();
            cfg.pin_cs  = CYD_PIN_TFT_CS;
            cfg.pin_rst = CYD_PIN_TFT_RST;
            cfg.pin_busy = -1;
            cfg.offset_rotation = 0;
            cfg.bus_shared = false;
            panel_.config(cfg);
        }

        // Backlight: LEDC PWM on GPIO21 (channel 7; ch0 belongs to analogWrite
        // defaults, and 7 is what LovyanGFX's Sunton auto-detect uses).
        {
            auto cfg = light_.config();
            cfg.pin_bl       = CYD_PIN_TFT_BL;
            cfg.invert       = false;
            cfg.freq         = 1200;
            cfg.pwm_channel  = CYD_BL_PWM_CHANNEL;
            cfg.offset       = 0;   // 0 brightness = fully off
            light_.config(cfg);
            panel_.light(&light_);
        }

        // Touch: XPT2046 on its own bit-bang SPI (spi_host = -1), polled.
        // Calibration spans copied from LovyanGFX's Sunton detector; re-run
        // touchCalibrate() per unit if edges drift.
        {
            auto cfg = touch_.config();
            cfg.freq      = 1000000;
            cfg.spi_host  = -1;
            cfg.pin_sclk  = CYD_PIN_TOUCH_CLK;
            cfg.pin_mosi  = CYD_PIN_TOUCH_MOSI;
            cfg.pin_miso  = CYD_PIN_TOUCH_MISO;
            cfg.pin_cs    = CYD_PIN_TOUCH_CS;
            cfg.pin_int   = -1;              // poll; GPIO36 IRQ needs external pull-up
            cfg.bus_shared = false;
            cfg.x_min = 300;
            cfg.x_max = 3900;
            cfg.y_min = 3700;                // swapped axes: panel is mounted
            cfg.y_max = 200;                 // landscape with Y reversed
            cfg.offset_rotation = 0;
            touch_.config(cfg);
            panel_.touch(&touch_);
        }

        setPanel(&panel_);
    }

    void init() {
        lgfx::LGFX_Device::init();
        setRotation(1);        // 240x320 native -> 320x240 landscape
        setBrightness(200);    // ~80 % default; PWM Light_PWM handles dimming
    }
};
