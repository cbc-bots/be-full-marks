/*
 * AI Smart Pen Firmware (Seeed Studio XIAO ESP32S3 Sense + 0.96" IPS 160x80 ST7735)
 *
 * Arduino IDE Board Settings:
 *   Board: "XIAO_ESP32S3"
 *   PSRAM: "OPI PSRAM"
 * Required Libraries:
 *   - Adafruit GFX Library
 *   - Adafruit ST7735 and ST7789 Library
 */

#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <esp_camera.h>
#include <esp_sleep.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include "config.h"

// Seeed XIAO ESP32S3 Sense built-in camera pinout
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

// 1-bit PENB bitmap stored in PSRAM
static uint8_t* g_bitmap = nullptr;
static uint16_t g_bmpW = 0;
static uint16_t g_bmpH = 0;
static int32_t  g_scrollY = 0;
static bool     g_autoScroll = false;

static const uint8_t FONT_SIZES[3] = {12, 14, 16};
static uint8_t g_fontIdx = 1;  // default 14px

static unsigned long g_lastActivityMs = 0;
static unsigned long g_lastAutoStepMs = 0;
static bool g_camReady = false;

// Reusable RGB565 line buffer for fast SPI push
static uint16_t g_lineBuf[SCREEN_W];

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

void drawBitmapViewport() {
  if (!g_bitmap || g_bmpW != SCREEN_W || g_bmpH == 0) return;

  const int32_t maxScroll = (g_bmpH > SCREEN_H) ? (g_bmpH - SCREEN_H) : 0;
  if (g_scrollY < 0) g_scrollY = 0;
  if (g_scrollY > maxScroll) g_scrollY = maxScroll;

  const uint16_t rowBytes = (g_bmpW + 7) / 8;
  tft.startWrite();
  tft.setAddrWindow(0, 0, SCREEN_W, SCREEN_H);

  for (int y = 0; y < SCREEN_H; y++) {
    int32_t srcY = g_scrollY + y;
    if (srcY >= g_bmpH) {
      memset(g_lineBuf, 0, sizeof(g_lineBuf));
    } else {
      const uint8_t* row = g_bitmap + (srcY * rowBytes);
      for (int x = 0; x < SCREEN_W; x++) {
        bool on = (row[x >> 3] & (0x80 >> (x & 7))) != 0;
        g_lineBuf[x] = on ? ST77XX_WHITE : ST77XX_BLACK;
      }
    }
    tft.writePixels(g_lineBuf, SCREEN_W, true);
  }
  tft.endWrite();
}

bool parsePenbPayload(const uint8_t* data, size_t len) {
  if (len <= 8 || memcmp(data, "PENB", 4) != 0) return false;
  uint16_t w = data[4] | (data[5] << 8);
  uint16_t h = data[6] | (data[7] << 8);
  size_t expected = 8 + ((size_t)(w + 7) / 8) * h;
  if (w != SCREEN_W || h == 0 || len < expected) return false;

  if (g_bitmap) {
    free(g_bitmap);
    g_bitmap = nullptr;
  }
  size_t pixBytes = expected - 8;
  g_bitmap = (uint8_t*)ps_malloc(pixBytes);
  if (!g_bitmap) return false;

  memcpy(g_bitmap, data + 8, pixBytes);
  g_bmpW = w;
  g_bmpH = h;
  g_scrollY = 0;
  return true;
}

bool initCamera() {
  if (g_camReady) return true;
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
  cfg.frame_size   = FRAMESIZE_UXGA;  // 1600x1200 (~33px per A4 printed char at 12cm)
  cfg.jpeg_quality = 12;
  cfg.fb_count     = 2;
  cfg.fb_location  = CAMERA_FB_IN_PSRAM;
  cfg.grab_mode    = CAMERA_GRAB_LATEST;

  if (esp_camera_init(&cfg) != ESP_OK) return false;
  g_camReady = true;
  return true;
}

void deinitCamera() {
  if (!g_camReady) return;
  esp_camera_deinit();
  g_camReady = false;
}

bool ensureWiFi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  showStatus("Wi-Fi connecting...", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);  // Modem-sleep cuts idle power & pen heating
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) {
    delay(150);
  }
  return WiFi.status() == WL_CONNECTED;
}

bool readHttpBody(HTTPClient& http, int contentLen, uint8_t* out, unsigned long timeoutMs = 5000) {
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
    showStatus("Wi-Fi Failed", "Check SSID/IP");
    return;
  }

  showStatus("1/3 Focusing...", "Hold steady 0.3s");
  if (!initCamera()) {
    showStatus("Camera Init Err");
    return;
  }

  // Discard first frames so auto-exposure / white-balance settles after camera wake
  for (int i = 0; i < WARMUP_FRAMES; i++) {
    camera_fb_t* drop = esp_camera_fb_get();
    if (drop) esp_camera_fb_return(drop);
    delay(60);
  }

  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) {
    deinitCamera();
    showStatus("Capture Failed");
    return;
  }

  showStatus("2/3 Uploading...", "Waiting PC LLM");
  HTTPClient http;
  String url = String("http://") + PC_SERVER_HOST + ":" + PC_SERVER_PORT +
               "/capture?font_size=" + FONT_SIZES[g_fontIdx];
  http.setTimeout(45000);
  http.begin(url);
  http.addHeader("Content-Type", "image/jpeg");

  int code = http.POST(fb->buf, fb->len);
  esp_camera_fb_return(fb);
  deinitCamera();  // Power down camera immediately to save battery & reduce heat

  if (code == HTTP_CODE_OK) {
    int contentLen = http.getSize();
    if (contentLen > 8 && contentLen < 65536) {
      uint8_t* tmp = (uint8_t*)ps_malloc(contentLen);
      if (tmp) {
        bool ok = readHttpBody(http, contentLen, tmp) && parsePenbPayload(tmp, contentLen);
        free(tmp);
        if (ok) {
          drawBitmapViewport();
        } else {
          showStatus("Decode Err");
        }
      }
    }
  } else {
    char buf[32];
    snprintf(buf, sizeof(buf), "HTTP %d", code);
    showStatus("PC Server Err", buf);
  }
  http.end();
}

void handleFontCycle() {
  g_autoScroll = false;
  g_fontIdx = (g_fontIdx + 1) % 3;
  if (!ensureWiFi()) return;

  HTTPClient http;
  String url = String("http://") + PC_SERVER_HOST + ":" + PC_SERVER_PORT +
               "/render?font_size=" + FONT_SIZES[g_fontIdx];
  http.setTimeout(5000);
  http.begin(url);
  int code = http.GET();
  if (code == HTTP_CODE_OK) {
    int contentLen = http.getSize();
    if (contentLen > 8 && contentLen < 65536) {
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

void handleScrollStep() {
  if (!g_bitmap || g_bmpH <= SCREEN_H) return;
  int32_t maxScroll = g_bmpH - SCREEN_H;
  g_scrollY = (g_scrollY >= maxScroll) ? 0 : min(maxScroll, g_scrollY + SCROLL_STEP_PX);
  drawBitmapViewport();
}

void enterLightSleep() {
  deinitCamera();
  digitalWrite(PIN_TFT_BL, LOW);
  // Wake on Button 1 (GPIO1 LOW)
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_BTN_SHOOT, 0);
  esp_light_sleep_start();
  digitalWrite(PIN_TFT_BL, HIGH);
  g_lastActivityMs = millis();
  if (g_bitmap) drawBitmapViewport();
}

void pollButton2() {
  // Button 2 gestures: Short=Scroll, Double=AutoScroll, Long(>=650ms)=Cycle Font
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
  } else if (cur == LOW && !longFired && (now - downMs >= 650)) {
    longFired = true;
    handleFontCycle();
  } else if (prev == LOW && cur == HIGH) {
    if (!longFired && (now - downMs >= 30)) {
      if (now - lastClickMs < 350) {
        g_autoScroll = !g_autoScroll;
        lastClickMs = 0;
      } else {
        handleScrollStep();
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
  digitalWrite(PIN_TFT_BL, HIGH);

  SPI.begin(PIN_TFT_SCLK, -1, PIN_TFT_MOSI, PIN_TFT_CS);
  tft.initR(INITR_MINI160x80_PLUGIN);  // Common 0.96" IPS ST7735S 160x80 init
  tft.setRotation(3);                  // Landscape orientation along pen barrel
  showStatus("AI Smart Pen", "Connecting Wi-Fi");

  if (ensureWiFi()) {
    showStatus("Ready (12cm)", "Btn1:Shoot Btn2:Scrl");
  } else {
    showStatus("Wi-Fi Offline", "Check config.h");
  }
  g_lastActivityMs = millis();
}

void loop() {
  unsigned long now = millis();

  // Button 1: Capture & Ask
  if (digitalRead(PIN_BTN_SHOOT) == LOW) {
    delay(35);  // Debounce
    if (digitalRead(PIN_BTN_SHOOT) == LOW) {
      g_lastActivityMs = now;
      while (digitalRead(PIN_BTN_SHOOT) == LOW) delay(10);
      handleCaptureAndAsk();
    }
  }

  pollButton2();

  if (g_autoScroll && g_bitmap && g_bmpH > SCREEN_H && (now - g_lastAutoStepMs >= 160)) {
    g_lastAutoStepMs = now;
    g_lastActivityMs = now;
    int32_t maxScroll = g_bmpH - SCREEN_H;
    g_scrollY = (g_scrollY >= maxScroll) ? 0 : (g_scrollY + 2);
    drawBitmapViewport();
  }

  if (now - g_lastActivityMs > IDLE_SLEEP_MS) {
    enterLightSleep();
  }
  delay(10);
}
