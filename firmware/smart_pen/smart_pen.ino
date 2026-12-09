/*
 * AI Smart Pen V2 Firmware
 * Hardware: Seeed XIAO ESP32S3 Sense + Long-FPC Focusable OV3660 + Narrow 0.96" IPS 160x80 (ST7735S)
 * Power: External 5V Power Pod (10cm 22-24AWG silicone cable -> SS14 -> XIAO 5V + 100uF)
 *
 * Arduino IDE Settings:
 *   Board: "XIAO_ESP32S3"   |   PSRAM: "OPI PSRAM"
 * Required Libraries:
 *   - Adafruit GFX Library
 *   - Adafruit ST7735 and ST7789 Library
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

// Seeed XIAO ESP32S3 Sense built-in B2B camera pinout (no hardware PWDN pin)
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

static bool g_camInited = false;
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

// Render 1-bit PENB bitmap viewport + right-edge 2px scroll progress bar (V2)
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
    // Rightmost 2px scroll progress indicator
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

// V2: OV3660 software standby via I2C reg 0x3008 bit6 (<5mA without hardware PWDN pin)
void setCameraStandby(bool standby) {
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  if (s->id.PID == OV3660_PID) {
    s->set_reg(s, 0x3008, 0x40, standby ? 0x40 : 0x00);
    if (!standby) delay(40);
  }
}

bool initCameraMode(pixformat_t fmt, framesize_t fsize, int quality) {
  if (g_camInited) {
    esp_camera_deinit();
    g_camInited = false;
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
  cfg.pixel_format = fmt;
  cfg.frame_size   = fsize;
  cfg.jpeg_quality = quality;
  cfg.fb_count     = 2;
  cfg.fb_location  = CAMERA_FB_IN_PSRAM;
  cfg.grab_mode    = CAMERA_GRAB_LATEST;

  if (esp_camera_init(&cfg) != ESP_OK) return false;
  g_camInited = true;
  setCameraStandby(false);
  return true;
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

// V2 Live Viewfinder: stream QQVGA (160x120) center crop grayscale + crosshair while Button 1 is held
void runLiveViewfinderUntilRelease() {
  if (!initCameraMode(PIXFORMAT_GRAYSCALE, FRAMESIZE_QQVGA, 12)) {
    showStatus("Preview Err");
    while (digitalRead(PIN_BTN_SHOOT) == LOW) delay(15);
    return;
  }

  while (digitalRead(PIN_BTN_SHOOT) == LOW) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb && fb->width == 160 && fb->height >= 80) {
      int yOff = (fb->height - SCREEN_H) / 2;
      tft.startWrite();
      tft.setAddrWindow(0, 0, SCREEN_W, SCREEN_H);
      for (int y = 0; y < SCREEN_H; y++) {
        const uint8_t* row = fb->buf + (y + yOff) * 160;
        for (int x = 0; x < SCREEN_W; x++) {
          uint8_t g = row[x];
          g_lineBuf[x] = ((g & 0xF8) << 8) | ((g & 0xFC) << 3) | (g >> 3);
        }
        // Green center crosshair
        if (y == SCREEN_H / 2) {
          for (int cx = SCREEN_W / 2 - 10; cx <= SCREEN_W / 2 + 10; cx++) g_lineBuf[cx] = ST77XX_GREEN;
        } else if (y >= SCREEN_H / 2 - 8 && y <= SCREEN_H / 2 + 8) {
          g_lineBuf[SCREEN_W / 2] = ST77XX_GREEN;
        }
        tft.writePixels(g_lineBuf, SCREEN_W, true);
      }
      tft.endWrite();
      esp_camera_fb_return(fb);
    }
    delay(180);  // ~4-5fps preview
  }
}

void handleCaptureAndAsk() {
  g_autoScroll = false;
  if (!ensureWiFi()) {
    showStatus("Wi-Fi Failed", "Open Phone Hotspot");
    return;
  }

  showStatus("1/3 UXGA Capture", "Hold steady 0.3s");
  if (!initCameraMode(PIXFORMAT_JPEG, FRAMESIZE_UXGA, 12)) {
    showStatus("OV3660 Init Err");
    return;
  }

  for (int i = 0; i < WARMUP_FRAMES; i++) {
    camera_fb_t* drop = esp_camera_fb_get();
    if (drop) esp_camera_fb_return(drop);
    delay(60);
  }

  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) {
    setCameraStandby(true);
    showStatus("Capture Failed");
    return;
  }

  showStatus("2/3 Uploading...", getServerBaseUrl().c_str());
  HTTPClient http;
  String url = getServerBaseUrl() + "/capture?font_size=" + FONT_SIZES[g_fontIdx];
  http.setTimeout(45000);
  http.begin(url);
  http.addHeader("Content-Type", "image/jpeg");

  int code = http.POST(fb->buf, fb->len);
  esp_camera_fb_return(fb);
  // Immediately put OV3660 into <5mA software standby to stop heat & battery drain
  setCameraStandby(true);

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
  g_scrollY = (g_scrollY >= maxScroll) ? 0 : min(maxScroll, g_scrollY + SCROLL_STEP_PX);
  drawBitmapViewport();
}

// V2 Two-Stage Power Saving
void enterStandbyL1() {
  if (g_standbyL1) return;
  g_standbyL1 = true;
  g_autoScroll = false;
  setCameraStandby(true);
  setDisplaySleep(true);
  // Keep Wi-Fi in Modem-Sleep (~25mA total) -> 0s wake without breaking ESP-IDF Wi-Fi state
}

void wakeFromStandbyL1() {
  if (!g_standbyL1) return;
  g_standbyL1 = false;
  setDisplaySleep(false);
  if (g_bitmap) drawBitmapViewport();
  else showStatus("Ready (V2 12cm)", "Hold B1:Viewfinder");
  g_lastActivityMs = millis();
}

void enterLightSleepL2() {
  enterStandbyL1();
  if (g_camInited) { esp_camera_deinit(); g_camInited = false; }
  // V2 fix: MUST cleanly stop Wi-Fi before esp_light_sleep_start() to avoid hang/disconnect bugs
  WiFi.disconnect(true);
  esp_wifi_stop();

  gpio_wakeup_enable((gpio_num_t)PIN_BTN_SHOOT, GPIO_INTR_LOW_LEVEL);
  gpio_wakeup_enable((gpio_num_t)PIN_BTN_SCROLL, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_light_sleep_start();

  // Wait for wake button release to prevent blind misfire
  while (digitalRead(PIN_BTN_SHOOT) == LOW || digitalRead(PIN_BTN_SCROLL) == LOW) delay(15);
  esp_wifi_start();
  wakeFromStandbyL1();
}

void pollButton1() {
  if (digitalRead(PIN_BTN_SHOOT) != LOW) return;
  delay(30);
  if (digitalRead(PIN_BTN_SHOOT) != LOW) return;
  g_lastActivityMs = millis();

  // V2 anti-misfire: waking from standby requires releasing before capturing
  if (g_standbyL1) {
    wakeFromStandbyL1();
    while (digitalRead(PIN_BTN_SHOOT) == LOW) delay(10);
    return;
  }

  unsigned long downMs = millis();
  while (digitalRead(PIN_BTN_SHOOT) == LOW) {
    if (millis() - downMs >= HOLD_VIEWFINDER_MS) {
      runLiveViewfinderUntilRelease();
      break;
    }
    delay(10);
  }
  handleCaptureAndAsk();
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
      // V2: pressing Button 2 while screen is off wakes to review last answer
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

  // Put OV3660 into software standby right at boot so barrel stays cool
  if (initCameraMode(PIXFORMAT_JPEG, FRAMESIZE_UXGA, 12)) {
    setCameraStandby(true);
  }

  showStatus("AI Smart Pen V2", "Connecting Hotspot");
  if (ensureWiFi()) {
    showStatus("V2 Ready (12cm)", getServerBaseUrl().c_str());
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
