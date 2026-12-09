#pragma once

#include <WiFi.h>

// ======================== Wi-Fi & Auto Gateway (V2 Android Hotspot) ========================
// Pre-configure 1-2 2.4GHz networks (e.g. primary Android hotspot + backup Wi-Fi).
struct WifiCred {
  const char* ssid;
  const char* pass;
};

static const WifiCred WIFI_LIST[] = {
  {"YOUR_PHONE_HOTSPOT_24G", "YOUR_HOTSPOT_PASS"},
  {"BACKUP_WIFI_SSID",       "BACKUP_WIFI_PASS"},
};
static const size_t WIFI_COUNT = sizeof(WIFI_LIST) / sizeof(WIFI_LIST[0]);

// V2 default: auto-resolve phone hotspot host via WiFi.gatewayIP() (handles Android random subnets).
// Set USE_GATEWAY_IP to false only if connecting to a separate PC on a router LAN.
#define USE_GATEWAY_IP       true
#define FALLBACK_SERVER_HOST "192.168.1.100"
#define SERVER_PORT          8000

// Lower TX power for close-range phone hotspot to cut peak current & barrel heating
#define WIFI_TX_POWER_LVL    WIFI_POWER_11dBm

// ======================== Outer GPIO Pinout (Seeed XIAO ESP32S3 Sense) ========================
// OV3660 uses Sense B2B pins (GPIO 10-18, 38-40, 47, 48). Do NOT insert microSD card.
#define PIN_BTN_SHOOT        1   // D0: Button 1 (Hold>=300ms=Viewfinder, Release=Shoot; Short=QuickShoot)
#define PIN_BTN_SCROLL       2   // D1: Button 2 (Short=64px Page, Double=AutoScroll, Long=FontCycle)

#define PIN_TFT_CS           3   // D2: Narrow 0.96" IPS ST7735S CS
#define PIN_TFT_DC           4   // D3: DC
#define PIN_TFT_RST          5   // D4: RST
#define PIN_TFT_BL           6   // D5: Backlight (check polarity on your narrow module: HIGH or LOW = ON)
#define TFT_BL_ACTIVE_HIGH   true
#define PIN_TFT_SCLK         7   // D8: Hardware SPI SCK
#define PIN_TFT_MOSI         9   // D10: Hardware SPI MOSI

// ======================== Display, Capture & Two-Stage Power Tuning ========================
#define SCREEN_W             160
#define SCREEN_H             80
#define SCROLL_STEP_PX       64         // V2 full-page flip (keeps ~1 line overlap)
#define DEFAULT_FONT_IDX     2          // Default 16px pixel font (0=12px, 1=14px, 2=16px)
#define MAX_BITMAP_BYTES     262144UL   // Supports up to 4000px tall multi-question PENB bitmap
#define WARMUP_FRAMES        2          // Discard 2 frames after exiting OV3660 soft standby
#define HOLD_VIEWFINDER_MS   300UL      // Hold Button 1 >=300ms to enter live QQVGA viewfinder
#define STANDBY_L1_MS        60000UL    // 60s -> Level-1 standby (LCD SLPIN + OV3660 <5mA + Modem-Sleep)
#define SLEEP_L2_MS          360000UL   // 6min -> Level-2 light-sleep (cleanly stops Wi-Fi first)
#define BOOT_LCD_SELFTEST    false      // Set true on first flash to calibrate ST7735S colors/offsets
