#pragma once

// ======================== Wi-Fi & PC Server ========================
#define WIFI_SSID        "YOUR_WIFI_SSID"
#define WIFI_PASSWORD    "YOUR_WIFI_PASSWORD"
#define PC_SERVER_HOST   "192.168.1.100"
#define PC_SERVER_PORT   8000

// ======================== Outer GPIO Pinout (Seeed XIAO ESP32S3 Sense) ========================
// Camera uses internal Sense B2B pins (GPIO 10-18, 38-40, 47, 48).
// All D0-D10 pins below are conflict-free when microSD card is NOT inserted.
#define PIN_BTN_SHOOT    1   // D0: Button 1 (Capture / Wake, active LOW, INPUT_PULLUP)
#define PIN_BTN_SCROLL   2   // D1: Button 2 (Short=Scroll, Double=AutoScroll, Long=FontSize)

#define PIN_TFT_CS       3   // D2: 0.96" IPS ST7735 CS
#define PIN_TFT_DC       4   // D3: 0.96" IPS ST7735 DC
#define PIN_TFT_RST      5   // D4: 0.96" IPS ST7735 RST
#define PIN_TFT_BL       6   // D5: Backlight control (HIGH=ON, LOW=OFF in sleep)
#define PIN_TFT_SCLK     7   // D8: Hardware SPI SCK
#define PIN_TFT_MOSI     9   // D10: Hardware SPI MOSI

// ======================== Display & Power Tuning ========================
#define SCREEN_W         160
#define SCREEN_H         80
#define SCROLL_STEP_PX   24          // Pixels per short press of Button 2
#define IDLE_SLEEP_MS    60000UL     // Enter light-sleep after 60s idle
#define WARMUP_FRAMES    3           // Discard first 3 frames after wake for stable AEC/AWB
