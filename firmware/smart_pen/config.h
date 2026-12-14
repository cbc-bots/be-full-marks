#pragma once

#include <Arduino.h>

// ======================== V5 Cuff-Capsule MCU & USB CDC Settings ========================
// Target Board: ESP32-C3 SuperMini (or RP2040-Zero — adjust pins below)
// Arduino IDE:  Board: "ESP32C3 Dev Module" | USB CDC On Boot: "Enabled"
// Libraries:    Adafruit GFX Library, Adafruit SSD1306
#define USB_BAUD_RATE        921600UL
#define USB_PING_TIMEOUT_MS  2000UL
#define USB_RESP_TIMEOUT_MS  45000UL

// ======================== 6-Wire Control Bundle to Ø16.5mm Pen ========================
// Runs 25cm alongside the UVC camera's shielded 4-wire USB cable inside Ø3.5mm black sleeve
#define PIN_BTN_SHOOT        0     // Button 1: Short=Trigger UVC Shoot, Long(>=0.8s)=Toggle HD, Standby=Wake
#define PIN_BTN_SCROLL       1     // Button 2: Short=1-Line Aligned Scroll, Double=AutoScroll, Long=Font(14/12px)
#define ENABLE_FILL_LED      true
#define PIN_FILL_LED         2     // Optional 3mm warm-white LED (via 220ohm) to eliminate hand shadow

#define PIN_OLED_SDA         4     // 0.91" OLED 128x32 SSD1306 I2C SDA
#define PIN_OLED_SCL         5     // 0.91" OLED 128x32 SSD1306 I2C SCL
#define OLED_I2C_ADDR        0x3C
#define OLED_I2C_CLOCK_HZ    100000UL  // 100kHz is rock-solid over 25cm 30AWG sleeve wire (~50ms full refresh)

// ======================== Display & Standby Tuning ========================
#define SCREEN_W             128
#define SCREEN_H             32
#define DEFAULT_FONT_IDX     1          // 0=12px, 1=14px (default: 14px -> exact 2 lines x 16px = 32px)
#define MAX_BITMAP_BYTES     49152UL    // Up to ~3000px tall 128px-wide 1-bit OLEB bitmap (~48KB in SRAM)
#define BTN1_LONG_MS         800UL
#define STANDBY_L1_MS        60000UL    // 60s -> OLED DISPLAYOFF (instant wake on button press)
