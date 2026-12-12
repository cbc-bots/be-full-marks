#pragma once

#include <WiFi.h>

// ======================== Wi-Fi & Auto Gateway (V3 Android Hotspot, No VPN) ========================
struct WifiCred {
  const char* ssid;
  const char* pass;
};

static const WifiCred WIFI_LIST[] = {
  {"YOUR_PHONE_HOTSPOT_24G", "YOUR_HOTSPOT_PASS"},
  {"BACKUP_WIFI_SSID",       "BACKUP_WIFI_PASS"},
};
static const size_t WIFI_COUNT = sizeof(WIFI_LIST) / sizeof(WIFI_LIST[0]);

// Auto-resolve Android hotspot host via WiFi.gatewayIP() (handles random Android subnets)
#define USE_GATEWAY_IP       true
#define FALLBACK_SERVER_HOST "192.168.1.100"
#define SERVER_PORT          8000
#define WIFI_TX_POWER_LVL    WIFI_POWER_11dBm

// ======================== Camera & OV5640 Autofocus Settings ========================
// Set to 1 when using OV5640 AF (VCM) module; set to 0 during Phase 1 testing with fixed-focus sensor.
// Note: OV5640 VCM requires loading the standard ESP32_OV5640_AF firmware blob once on init
// (install library "ESP32_OV5640_AF" or include its init call before 0x3022 single-shot AF).
#define ENABLE_OV5640_AF     1
#define AF_TIMEOUT_MS        800UL
#define WARMUP_FRAMES        2

// ======================== Outer GPIO Pinout (Seeed XIAO ESP32S3 Sense) ========================
// OV5640 AF uses Sense B2B pins (GPIO 10-18, 38-40, 47, 48; Pin 24 supplies AF_VCC 2.8V).
// Do NOT insert a microSD card so all D0-D10 outer pins remain conflict-free.
#define PIN_BTN_SHOOT        1   // D0: Short=AF Shoot, Long(>=0.8s)=Toggle UXGA/5MP, Standby=WakeOnly
#define PIN_BTN_SCROLL       2   // D1: Short=Line-Aligned Page, Double=AutoScroll, Long=FontCycle

#define PIN_TFT_CS           3   // D2: Narrow Finished 0.96" IPS ST7735S CS (PCB <=14mm)
#define PIN_TFT_DC           4   // D3: DC
#define PIN_TFT_RST          5   // D4: RST
#define PIN_TFT_BL           6   // D5: Backlight (check polarity on your narrow module)
#define TFT_BL_ACTIVE_HIGH   true
#define PIN_TFT_SCLK         7   // D8: Hardware SPI SCK
#define PIN_TFT_MOSI         9   // D10: Hardware SPI MOSI

// ======================== Display & Two-Stage Power Tuning ========================
#define SCREEN_W             160
#define SCREEN_H             80
#define DEFAULT_FONT_IDX     2          // Default 16px pixel font (0=12px, 1=14px, 2=16px)
#define MAX_BITMAP_BYTES     262144UL   // Supports up to 4000px tall multi-question PENB bitmap
#define BTN1_LONG_MS         800UL      // Long-press Button 1 >=0.8s to toggle UXGA <-> 5MP QSXGA
#define STANDBY_L1_MS        60000UL    // 60s -> L1 standby (80MHz + LCD SLPIN + Cam <5mA + Modem-Sleep)
#define SLEEP_L2_MS          360000UL   // 6min -> L2 light-sleep (stops Wi-Fi cleanly + holds pullups)
#define BOOT_LCD_SELFTEST    false      // Set true on first flash to verify ST7735S colors/orientation
