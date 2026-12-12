/*
 * AI Smart Pen V3 Firmware
 * Hardware: Seeed XIAO ESP32S3 Sense + OV5640 AF (5MP VCM, 8.5x8.5x7mm) + Narrow 0.96" IPS 160x80
 * Power: Sleeve 3.7V 1200mAh (603450) -> TP4056 -> Switch -> JST-PH 2.0 -> 25cm 24AWG -> XIAO BAT+/BAT- (+470uF)
 *
 * Key V3 Improvements:
 * - No slow viewfinder mode switching (stays in PIXFORMAT_JPEG, instant AF capture)
 * - Copies JPEG to PSRAM & puts OV5640 VCM/sensor into <5mA soft standby BEFORE HTTP upload
 * - Line-aligned paging: 3 * (font_size + 2) prevents slicing the top line in half
 * - L1 standby drops CPU to 80MHz + LCD SLPIN + Modem-Sleep; L2 cleanly stops Wi-Fi & holds GPIO pullups
 *
 * Arduino IDE Settings:
 *   Board: "XIAO_ESP32S3"   |   PSRAM: "OPI PSRAM"
 * Libraries:
 *   - Adafruit GFX Library
 *   - Adafruit ST7735 and ST7789 Library
 *   - (Optional for OV5640 VCM firmware blob) ESP32_OV5640_AF
 */

#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <HTTPClient.h>
#include <esp_camera.h>
#include <esp_sleep.h>
#include <esp_wifi.h>
#include <driver/gpio.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include "config.h"

#if ENABLE_OV5640_AF && __has_include(<ESP32_OV5640_AF.h>)
  #include <ESP32_OV5640_AF.h>
  #define HAS_OV5640_AF_LIB 1
  static OV5640 g_ov5640Af;
#else
  #define HAS_OV5640_AF_LIB 0
#endif

// Seeed XIAO ESP32S3 Sense B2B camera pinout (Pin 24 provides AF_VCC 2.8V)
#define PWDN_GPIO_NUM   -1
#define RESET_GPIO_NUM  -1
#define XCLK_GPIO_NUM   10
#define SIOD_GPIO_NUM   40
#define SIOC_GPIO_NUM   39
#define Y9_GPIO_NUM     48
#define Y8_GPIO_NUM     11
#define Y7_GPIO_NUM     12
#define Y6_GPIO_NUM     14
#define Y5_GPIO_NUM     16
#define Y4_GPIO_NUM     18
#define Y3_GPIO_NUM     17
#define Y2_GPIO_NUM     15
#define VSYNC_GPIO_NUM  38
#define HREF_GPIO_NUM   47
#define PCLK_GPIO_NUM   13

Adafruit_ST7735 tft(PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST);
WiFiMulti wifiMulti;

static uint8_t* g_bitmap = nullptr;
static uint16_t g_bmpW = 0;
static uint16_t g_bmpH = 0;
static int32_t  g_scrollY = 0;
static bool     g_autoScroll = false;

static const uint8_t FONT_SIZES[3] = {12, 14, 16};
static uint8_t g_fontIdx = DEFAULT_FONT_IDX;
static bool    g_use5MP = false;  // false=UXGA (1600x1200, fast), true=QSXGA (2592x1944, 5MP dense text)

static bool g_camInited = false;
static bool g_afLoaded = false;
static bool g_standbyL1 = false;
static unsigned long g_lastActivityMs = 0;
static unsigned long g_lastAutoStepMs = 0;

static uint16_t g_lineBuf[SCREEN_W];

inline void setBacklight(bool on) {
  digitalWrite(PIN_TFT_BL, (on == TFT_BL_ACTIVE_HIGH) ? HIGH : LOW);
}

void setDisplaySleep(bool sleepOn) {
  if (sleepOn) {
    setBacklight(false);
    tft.sendCommand(ST77XX_SLPIN);
    delay(10);
  } else {
    tft.sendCommand(ST77XX_SLPOUT);
    delay(60);
    setBacklight(true);
  }
}

void showStatus(const char* line1, const char* line2 = nullptr) {
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextColor(ST77XX_CYAN);
  tft.setTextSize(1);
  tft.setCursor(6, 22);
  tft.print(line1);
  if (line2) {
    tft.setTextColor(ST77XX_WHITE);
    tft.setCursor(6, 42);
    tft.print(line2);
  }
}

// V3: Line-aligned scroll step = 3 * (font_size + 2) to keep ~1 full line overlap with zero half-cut lines
inline int32_t currentScrollStepPx() {
  return (int32_t)(3 * (FONT_SIZES[g_fontIdx] + 2));
}

void drawBitmapViewport() {
  if (!g_bitmap || g_bmpW != SCREEN_W || g_bmpH == 0) return;

  const int32_t maxScroll = (g_bmpH > SCREEN_H) ? (g_bmpH - SCREEN_H) : 0;
  if (g_scrollY < 0) g_scrollY = 0;
  if (g_scrollY > maxScroll) g_scrollY = maxScroll;

  const uint16_t rowBytes = (g_bmpW + 7) / 8;
  int thumbTop = 0, thumbBot = SCREEN_H;
  if (maxScroll > 0) {
    int thumbH = max(8, (int)((SCREEN_H * SCREEN_H) / g_bmpH));
    thumbTop = (int)((g_scrollY * (SCREEN_H - thumbH)) / maxScroll);
    thumbBot = thumbTop + thumbH;
  }

  tft.startWrite();
  tft.setAddrWindow(0, 0, SCREEN_W, SCREEN_H);
  for (int y = 0; y < SCREEN_H; y++) {
    int32_t srcY = g_scrollY + y;
    if (srcY >= g_bmpH) {
      memset(g_lineBuf, 0, sizeof(g_lineBuf));
    } else {
      const uint8_t* row = g_bitmap + (srcY * rowBytes);
      for (int x = 0; x < SCREEN_W - 2; x++) {
        bool on = (row[x >> 3] & (0x80 >> (x & 7))) != 0;
        g_lineBuf[x] = on ? ST77XX_WHITE : ST77XX_BLACK;
      }
    }
    uint16_t barCol = (y >= thumbTop && y < thumbBot) ? ST77XX_GREEN : 0x2104;
    g_lineBuf[SCREEN_W - 2] = barCol;
    g_lineBuf[SCREEN_W - 1] = barCol;
    tft.writePixels(g_lineBuf, SCREEN_W, true);
  }
  tft.endWrite();
}

bool parsePenbPayload(const uint8_t* data, size_t len) {
  if (len <= 8 || memcmp(data, "PENB", 4) != 0) return false;
  uint16_t w = data[4] | (data[5] << 8);
  uint16_t h = data[6] | (data[7] << 8);
  size_t expected = 8 + ((size_t)(w + 7) / 8) * h;
  if (w != SCREEN_W || h == 0 || len < expected || expected > MAX_BITMAP_BYTES) return false;

  if (g_bitmap) { free(g_bitmap); g_bitmap = nullptr; }
  size_t pixBytes = expected - 8;
  g_bitmap = (uint8_t*)ps_malloc(pixBytes);
  if (!g_bitmap) return false;

  memcpy(g_bitmap, data + 8, pixBytes);
  g_bmpW = w;
  g_bmpH = h;
  g_scrollY = 0;
  return true;
}

// V3: Release OV5640 VCM coil (0x3022=0x08) and put OV5640/OV3660 into <5mA soft standby (0x3008 bit6)
void setCameraStandby(bool standby) {
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  if (standby) {
#if ENABLE_OV5640_AF
    if (s->id.PID == OV5640_PID) {
      s->set_reg(s, 0x3022, 0xFF, 0x08);  // Release VCM voice-coil motor so it stops drawing ~100mA
    }
#endif
    if (s->id.PID == OV5640_PID || s->id.PID == OV3660_PID) {
      s->set_reg(s, 0x3008, 0x40, 0x40);  // Software standby (<5mA)
    }
  } else {
    if (s->id.PID == OV5640_PID || s->id.PID == OV3660_PID) {
      s->set_reg(s, 0x3008, 0x40, 0x00);  // Active mode
      delay(40);
    }
  }
}

bool initCameraJpeg() {
  if (g_camInited) {
    setCameraStandby(false);
    return true;
  }
  camera_config_t cfg = {};
  cfg.ledc_channel = LEDC_CHANNEL_0;
  cfg.ledc_timer   = LEDC_TIMER_0;
  cfg.pin_d0       = Y2_GPIO_NUM;
  cfg.pin_d1       = Y3_GPIO_NUM;
  cfg.pin_d2       = Y4_GPIO_NUM;
  cfg.pin_d3       = Y5_GPIO_NUM;
  cfg.pin_d4       = Y6_GPIO_NUM;
  cfg.pin_d5       = Y7_GPIO_NUM;
  cfg.pin_d6       = Y8_GPIO_NUM;
  cfg.pin_d7       = Y9_GPIO_NUM;
  cfg.pin_xclk     = XCLK_GPIO_NUM;
  cfg.pin_pclk     = PCLK_GPIO_NUM;
  cfg.pin_vsync    = VSYNC_GPIO_NUM;
  cfg.pin_href     = HREF_GPIO_NUM;
  cfg.pin_sccb_sda = SIOD_GPIO_NUM;
  cfg.pin_sccb_scl = SIOC_GPIO_NUM;
  cfg.pin_pwdn     = PWDN_GPIO_NUM;
  cfg.pin_reset    = RESET_GPIO_NUM;
  cfg.xclk_freq_hz = 20000000;
  cfg.pixel_format = PIXFORMAT_JPEG;
  cfg.frame_size   = FRAMESIZE_QSXGA;  // Allocate PSRAM buffers big enough for 5MP toggle
  cfg.jpeg_quality = 12;
  cfg.fb_count     = 2;
  cfg.fb_location  = CAMERA_FB_IN_PSRAM;
  cfg.grab_mode    = CAMERA_GRAB_LATEST;

  if (esp_camera_init(&cfg) != ESP_OK) return false;
  g_camInited = true;

  sensor_t* s = esp_camera_sensor_get();
  if (s) {
    s->set_framesize(s, g_use5MP ? FRAMESIZE_QSXGA : FRAMESIZE_UXGA);
#if ENABLE_OV5640_AF && HAS_OV5640_AF_LIB
    if (s->id.PID == OV5640_PID && !g_afLoaded) {
      g_ov5640Af.start(s);
      if (g_ov5640Af.focusInit() == 0) g_afLoaded = true;
    }
#endif
  }
  return true;
}

void triggerSingleAutofocus() {
#if ENABLE_OV5640_AF
  sensor_t* s = esp_camera_sensor_get();
  if (!s || s->id.PID != OV5640_PID) return;
#if HAS_OV5640_AF_LIB
  if (g_afLoaded) {
    g_ov5640Af.autoFocusMode();
    unsigned long t0 = millis();
    while (millis() - t0 < AF_TIMEOUT_MS) {
      if (g_ov5640Af.getFWStatus() == FW_STATUS_S_FOCUSED) break;
      delay(30);
    }
    return;
  }
#endif
  // Fallback register trigger (requires OV5640 AF MCU firmware already resident)
  s->set_reg(s, 0x3022, 0xFF, 0x03);  // Single Auto-Focus command
  unsigned long t0 = millis();
  while (millis() - t0 < AF_TIMEOUT_MS) {
    if (s->get_reg(s, 0x3029, 0xFF) == 0x10) break;  // Focused
    delay(30);
  }
#endif
}

String getServerBaseUrl() {
  String host = USE_GATEWAY_IP ? WiFi.gatewayIP().toString() : String(FALLBACK_SERVER_HOST);
  if (host.length() == 0 || host == "0.0.0.0") host = FALLBACK_SERVER_HOST;
  return String("http://") + host + ":" + SERVER_PORT;
}

bool ensureWiFi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  showStatus("Wi-Fi connecting...", "2.4GHz Hotspot");
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);
  esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
  unsigned long t0 = millis();
  while (wifiMulti.run() != WL_CONNECTED && millis() - t0 < 12000) {
    delay(150);
  }
  if (WiFi.status() == WL_CONNECTED) {
    WiFi.setTxPower(WIFI_TX_POWER_LVL);
    return true;
  }
  return false;
}

bool readHttpBody(HTTPClient& http, int contentLen, uint8_t* out, unsigned long timeoutMs = 8000) {
  WiFiClient* stream = http.getStreamPtr();
  size_t got = 0;
  unsigned long t0 = millis();
  while (got < (size_t)contentLen && millis() - t0 < timeoutMs) {
    int avail = stream->available();
    if (avail > 0) {
      got += stream->readBytes(out + got, min((size_t)avail, (size_t)contentLen - got));
    } else {
      delay(5);
    }
  }
  return got == (size_t)contentLen;
}

void handleCaptureAndAsk() {
  g_autoScroll = false;
  if (!ensureWiFi()) {
    showStatus("Wi-Fi Failed", "Open Phone Hotspot");
    return;
  }

  showStatus(g_use5MP ? "1/3 AF 5MP..." : "1/3 AF UXGA...", "Hold steady 0.6s");
  if (!initCameraJpeg()) {
    showStatus("Camera Init Err");
    return;
  }

  sensor_t* s = esp_camera_sensor_get();
  if (s) s->set_framesize(s, g_use5MP ? FRAMESIZE_QSXGA : FRAMESIZE_UXGA);

  triggerSingleAutofocus();

  for (int i = 0; i < WARMUP_FRAMES; i++) {
    camera_fb_t* drop = esp_camera_fb_get();
    if (drop) esp_camera_fb_return(drop);
    delay(50);
  }

  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb || fb->len == 0) {
    setCameraStandby(true);
    showStatus("Capture Failed");
    return;
  }

  // V3 thermal fix: copy JPEG to PSRAM and IMMEDIATELY release VCM + soft-standby camera BEFORE HTTP wait!
  size_t jpgLen = fb->len;
  uint8_t* jpgBuf = (uint8_t*)ps_malloc(jpgLen);
  if (jpgBuf) memcpy(jpgBuf, fb->buf, jpgLen);
  esp_camera_fb_return(fb);
  setCameraStandby(true);

  if (!jpgBuf) {
    showStatus("PSRAM Alloc Err");
    return;
  }

  showStatus("2/3 Waiting AI...", getServerBaseUrl().c_str());
  HTTPClient http;
  String url = getServerBaseUrl() + "/capture?font_size=" + FONT_SIZES[g_fontIdx];
  http.setTimeout(45000);
  http.begin(url);
  http.addHeader("Content-Type", "image/jpeg");

  int code = http.POST(jpgBuf, jpgLen);
  free(jpgBuf);

  if (code == HTTP_CODE_OK) {
    int contentLen = http.getSize();
    if (contentLen > 8 && (size_t)contentLen <= MAX_BITMAP_BYTES) {
      uint8_t* tmp = (uint8_t*)ps_malloc(contentLen);
      if (tmp) {
        bool ok = readHttpBody(http, contentLen, tmp) && parsePenbPayload(tmp, contentLen);
        free(tmp);
        if (ok) drawBitmapViewport();
        else showStatus("PENB Decode Err");
      }
    } else {
      showStatus("Bitmap Too Big");
    }
  } else {
    char buf[32];
    snprintf(buf, sizeof(buf), "HTTP %d", code);
    showStatus("Phone/API Err", buf);
  }
  http.end();
}

void handleFontCycle() {
  g_autoScroll = false;
  g_fontIdx = (g_fontIdx + 1) % 3;
  if (!ensureWiFi()) return;

  HTTPClient http;
  String url = getServerBaseUrl() + "/render?font_size=" + FONT_SIZES[g_fontIdx];
  http.setTimeout(6000);
  http.begin(url);
  int code = http.GET();
  if (code == HTTP_CODE_OK) {
    int contentLen = http.getSize();
    if (contentLen > 8 && (size_t)contentLen <= MAX_BITMAP_BYTES) {
      uint8_t* tmp = (uint8_t*)ps_malloc(contentLen);
      if (tmp) {
        if (readHttpBody(http, contentLen, tmp) && parsePenbPayload(tmp, contentLen)) {
          drawBitmapViewport();
        }
        free(tmp);
      }
    }
  }
  http.end();
}

void handleScrollPage() {
  if (!g_bitmap || g_bmpH <= SCREEN_H) return;
  int32_t maxScroll = g_bmpH - SCREEN_H;
  g_scrollY = (g_scrollY >= maxScroll) ? 0 : min(maxScroll, g_scrollY + currentScrollStepPx());
  drawBitmapViewport();
}

// V3 Two-Stage Power Saving: L1 drops CPU to 80MHz + LCD SLPIN + Camera <5mA + Modem-Sleep
void enterStandbyL1() {
  if (g_standbyL1) return;
  g_standbyL1 = true;
  g_autoScroll = false;
  setCameraStandby(true);
  setDisplaySleep(true);
  setCpuFrequencyMhz(80);
}

void wakeFromStandbyL1() {
  if (!g_standbyL1) return;
  setCpuFrequencyMhz(240);
  g_standbyL1 = false;
  setDisplaySleep(false);
  if (g_bitmap) drawBitmapViewport();
  else showStatus("V3 Ready (AF)", g_use5MP ? "Mode: 5MP QSXGA" : "Mode: UXGA");
  g_lastActivityMs = millis();
}

void enterLightSleepL2() {
  enterStandbyL1();
  if (g_camInited) { esp_camera_deinit(); g_camInited = false; g_afLoaded = false; }
  WiFi.disconnect(true);
  esp_wifi_stop();

  // Hold internal pull-ups during sleep so buttons never float and false-wake
  gpio_pullup_en((gpio_num_t)PIN_BTN_SHOOT);
  gpio_pullup_en((gpio_num_t)PIN_BTN_SCROLL);
  gpio_hold_en((gpio_num_t)PIN_BTN_SHOOT);
  gpio_hold_en((gpio_num_t)PIN_BTN_SCROLL);

  gpio_wakeup_enable((gpio_num_t)PIN_BTN_SHOOT, GPIO_INTR_LOW_LEVEL);
  gpio_wakeup_enable((gpio_num_t)PIN_BTN_SCROLL, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_light_sleep_start();

  gpio_hold_dis((gpio_num_t)PIN_BTN_SHOOT);
  gpio_hold_dis((gpio_num_t)PIN_BTN_SCROLL);
  while (digitalRead(PIN_BTN_SHOOT) == LOW || digitalRead(PIN_BTN_SCROLL) == LOW) delay(15);
  esp_wifi_start();
  wakeFromStandbyL1();
}

void pollButton1() {
  if (digitalRead(PIN_BTN_SHOOT) != LOW) return;
  delay(30);
  if (digitalRead(PIN_BTN_SHOOT) != LOW) return;
  g_lastActivityMs = millis();

  if (g_standbyL1) {
    wakeFromStandbyL1();
    while (digitalRead(PIN_BTN_SHOOT) == LOW) delay(10);
    return;
  }

  unsigned long downMs = millis();
  bool toggledRes = false;
  while (digitalRead(PIN_BTN_SHOOT) == LOW) {
    if (!toggledRes && (millis() - downMs >= BTN1_LONG_MS)) {
      toggledRes = true;
      g_use5MP = !g_use5MP;
      showStatus("Resolution Set:", g_use5MP ? "5MP QSXGA (Multi-Q)" : "UXGA 1600x1200 (Fast)");
    }
    delay(10);
  }
  if (!toggledRes) handleCaptureAndAsk();
  g_lastActivityMs = millis();
}

void pollButton2() {
  static bool prev = HIGH;
  static unsigned long downMs = 0;
  static bool longFired = false;
  static unsigned long lastClickMs = 0;

  bool cur = digitalRead(PIN_BTN_SCROLL);
  unsigned long now = millis();

  if (prev == HIGH && cur == LOW) {
    downMs = now;
    longFired = false;
    g_lastActivityMs = now;
    if (g_standbyL1) {
      wakeFromStandbyL1();
      while (digitalRead(PIN_BTN_SCROLL) == LOW) delay(10);
      prev = HIGH;
      return;
    }
  } else if (cur == LOW && !longFired && (now - downMs >= 650)) {
    longFired = true;
    handleFontCycle();
  } else if (prev == LOW && cur == HIGH) {
    if (!longFired && (now - downMs >= 30)) {
      if (now - lastClickMs < 350) {
        g_autoScroll = !g_autoScroll;
        lastClickMs = 0;
      } else {
        handleScrollPage();
        lastClickMs = now;
      }
    }
  }
  prev = cur;
}

void setup() {
  Serial.begin(115200);
  setCpuFrequencyMhz(240);
  pinMode(PIN_BTN_SHOOT, INPUT_PULLUP);
  pinMode(PIN_BTN_SCROLL, INPUT_PULLUP);
  pinMode(PIN_TFT_BL, OUTPUT);
  setBacklight(true);

  SPI.begin(PIN_TFT_SCLK, -1, PIN_TFT_MOSI, PIN_TFT_CS);
  tft.initR(INITR_MINI160x80_PLUGIN);
  tft.setRotation(3);

#if BOOT_LCD_SELFTEST
  tft.fillScreen(ST77XX_RED);   delay(300);
  tft.fillScreen(ST77XX_GREEN); delay(300);
  tft.fillScreen(ST77XX_BLUE);  delay(300);
  tft.drawRect(0, 0, SCREEN_W, SCREEN_H, ST77XX_WHITE); delay(500);
#endif

  for (size_t i = 0; i < WIFI_COUNT; i++) {
    wifiMulti.addAP(WIFI_LIST[i].ssid, WIFI_LIST[i].pass);
  }

  if (initCameraJpeg()) setCameraStandby(true);

  showStatus("AI Smart Pen V3", "Connecting Hotspot");
  if (ensureWiFi()) {
    showStatus("V3 Ready (AF)", getServerBaseUrl().c_str());
  } else {
    showStatus("Hotspot Offline", "Check config.h");
  }
  g_lastActivityMs = millis();
}

void loop() {
  unsigned long now = millis();
  pollButton1();
  pollButton2();

  if (!g_standbyL1 && g_autoScroll && g_bitmap && g_bmpH > SCREEN_H && (now - g_lastAutoStepMs >= 160)) {
    g_lastAutoStepMs = now;
    g_lastActivityMs = now;
    int32_t maxScroll = g_bmpH - SCREEN_H;
    g_scrollY = (g_scrollY >= maxScroll) ? 0 : (g_scrollY + 2);
    drawBitmapViewport();
  }

  unsigned long idle = now - g_lastActivityMs;
  if (idle > SLEEP_L2_MS) {
    enterLightSleepL2();
  } else if (idle > STANDBY_L1_MS && !g_standbyL1) {
    enterStandbyL1();
  }
  delay(10);
}
