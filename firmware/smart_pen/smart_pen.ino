/*
 * AI Smart Pen V5 Firmware (Ø17.5mm Cylindrical Marker Pen + UVC Autofocus + 0.91" OLED 128x32)
 * Hardware: Cuff Capsule (SL2.1A USB Hub + ESP32-C3 SuperMini / RP2040-Zero)
 *           + 25cm cable to Pen (0.91" OLED 128x32 I2C + 2x micro-switches + UVC AF Cam)
 *
 * Key V5 Architecture:
 * - UVC autofocus camera streams directly via SL2.1A USB Hub to vivo S60 / PC (480Mbps, zero ESP32 bottleneck)
 * - This MCU ONLY handles buttons and 0.91" OLED 128x32 via 100kHz I2C
 * - Speaks lightweight SPV5 CRC32 binary frames over native USB CDC:
 *     Pen -> Host: CMD_TRIGGER_CAPTURE (2B) / CMD_RENDER (1B) / CMD_PING (0B)
 *     Host -> Pen: CMD_OLEB_OK ("OLEB" + w=128 + h + 1-bit bitmap, ~4-10KB, <10ms transfer)
 */

#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "config.h"

// SPV5 USB Binary Frame Commands
static const uint8_t FRAME_MAGIC[4]      = {'S', 'P', 'V', '5'};
static const uint8_t CMD_PING            = 0x01;
static const uint8_t CMD_RENDER          = 0x03;
static const uint8_t CMD_TRIGGER_CAPTURE = 0x04;
static const uint8_t CMD_PONG            = 0x81;
static const uint8_t CMD_OLEB_OK         = 0x84;
static const uint8_t CMD_ERR             = 0x8F;

Adafruit_SSD1306 oled(SCREEN_W, SCREEN_H, &Wire, -1);

static uint8_t* g_bitmap = nullptr;
static uint16_t g_bmpW = 0;
static uint16_t g_bmpH = 0;
static int32_t  g_scrollY = 0;
static bool     g_autoScroll = false;

static const uint8_t FONT_SIZES[2] = {12, 14};
static uint8_t g_fontIdx = DEFAULT_FONT_IDX;
static bool    g_hdMode  = false;   // false=Fast (1600px), true=High-Detail (full UVC res)
static bool    g_standby = false;

static unsigned long g_lastActivityMs = 0;
static unsigned long g_lastAutoStepMs = 0;

// Static reusable RX frame buffer + non-blocking USB response state machine
static uint8_t g_rxBuf[MAX_BITMAP_BYTES];

enum PenWaitState { WAIT_NONE = 0, WAIT_CAPTURE, WAIT_RENDER };
enum RxParseState { RX_MAGIC = 0, RX_HDR, RX_PAYLOAD, RX_DRAIN };

static PenWaitState g_waitState = WAIT_NONE;
static unsigned long g_waitDeadlineMs = 0;
static RxParseState g_rxState = RX_MAGIC;
static size_t g_rxMagicMatched = 0;
static uint8_t g_rxHdr[9];
static size_t g_rxHdrPos = 0;
static uint8_t g_rxCmd = 0;
static uint32_t g_rxPayloadLen = 0;
static uint32_t g_rxExpectedCrc = 0;
static size_t g_rxPayloadPos = 0;
static uint32_t g_rxDrainRem = 0;

// ======================== Display Helpers ========================

void setOledSleep(bool sleepOn) {
  oled.ssd1306_command(sleepOn ? SSD1306_DISPLAYOFF : SSD1306_DISPLAYON);
}

void showStatus(const char* line1, const char* line2 = nullptr) {
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);
  oled.setCursor(2, 4);
  oled.print(line1);
  if (line2) {
    oled.setCursor(2, 18);
    oled.print(line2);
  }
  oled.display();
}

// 1-line aligned scroll step on 128x32 OLED keeps 1 full line of reading context
inline int32_t currentScrollStepPx() {
  return (int32_t)(FONT_SIZES[g_fontIdx] + 2);
}

void drawBitmapViewport() {
  if (!g_bitmap || g_bmpW != SCREEN_W || g_bmpH == 0) return;

  const int32_t maxScroll = (g_bmpH > SCREEN_H) ? (g_bmpH - SCREEN_H) : 0;
  if (g_scrollY < 0) g_scrollY = 0;
  if (g_scrollY > maxScroll) g_scrollY = maxScroll;

  const uint16_t rowBytes = (g_bmpW + 7) / 8;
  int thumbTop = 0, thumbBot = SCREEN_H;
  if (maxScroll > 0) {
    int thumbH = max(5, (int)((SCREEN_H * SCREEN_H) / g_bmpH));
    thumbTop = (int)((g_scrollY * (SCREEN_H - thumbH)) / maxScroll);
    thumbBot = thumbTop + thumbH;
  }

  oled.clearDisplay();
  for (int y = 0; y < SCREEN_H; y++) {
    int32_t srcY = g_scrollY + y;
    if (srcY < g_bmpH) {
      const uint8_t* row = g_bitmap + (srcY * rowBytes);
      for (int x = 0; x < SCREEN_W - 2; x++) {
        if (row[x >> 3] & (0x80 >> (x & 7))) {
          oled.drawPixel(x, y, SSD1306_WHITE);
        }
      }
    }
    // Right-edge 1px scrollbar
    if (y >= thumbTop && y < thumbBot) {
      oled.drawPixel(SCREEN_W - 1, y, SSD1306_WHITE);
    }
  }
  oled.display();
}

bool parseOlebPayload(const uint8_t* data, size_t len) {
  if (len <= 8 || memcmp(data, "OLEB", 4) != 0) return false;
  uint16_t w = data[4] | (data[5] << 8);
  uint16_t h = data[6] | (data[7] << 8);
  size_t expected = 8 + ((size_t)(w + 7) / 8) * h;
  if (w != SCREEN_W || h == 0 || len < expected || expected > MAX_BITMAP_BYTES) return false;

  if (g_bitmap) { free(g_bitmap); g_bitmap = nullptr; }
  size_t pixBytes = expected - 8;
  g_bitmap = (uint8_t*)malloc(pixBytes);
  if (!g_bitmap) return false;

  memcpy(g_bitmap, data + 8, pixBytes);
  g_bmpW = w;
  g_bmpH = h;
  g_scrollY = 0;
  return true;
}

// ======================== SPV5 USB CDC Framed Transport ========================

uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
  crc = ~crc;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) {
      crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
    }
  }
  return ~crc;
}

inline void writeU32LE(uint8_t* dst, uint32_t v) {
  dst[0] = (uint8_t)(v & 0xFF);
  dst[1] = (uint8_t)((v >> 8) & 0xFF);
  dst[2] = (uint8_t)((v >> 16) & 0xFF);
  dst[3] = (uint8_t)((v >> 24) & 0xFF);
}

inline uint32_t readU32LE(const uint8_t* src) {
  return ((uint32_t)src[0]) | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
}

void usbDrainRx() {
  while (Serial.available() > 0) Serial.read();
}

bool usbWriteAll(const uint8_t* data, size_t len, unsigned long timeoutMs = USB_WRITE_TIMEOUT_MS) {
  size_t sent = 0;
  unsigned long t0 = millis();
  while (sent < len) {
    if (millis() - t0 > timeoutMs) return false;
    size_t chunk = min((size_t)128, len - sent);
    size_t n = Serial.write(data + sent, chunk);
    if (n > 0) {
      sent += n;
      t0 = millis();
    } else {
      delay(1);
    }
  }
  return true;
}

bool usbReadExact(uint8_t* dst, size_t len, unsigned long timeoutMs) {
  size_t got = 0;
  unsigned long t0 = millis();
  while (got < len) {
    int avail = Serial.available();
    if (avail > 0) {
      size_t n = Serial.readBytes(dst + got, min((size_t)avail, len - got));
      got += n;
      t0 = millis();
    } else {
      if (millis() - t0 > timeoutMs) return false;
      delay(2);
    }
  }
  return true;
}

bool usbSendFrame(uint8_t cmd, const uint8_t* payload, size_t len) {
  uint32_t crc = (len > 0) ? crc32Update(0, payload, len) : 0;
  uint8_t hdr[13];
  memcpy(hdr, FRAME_MAGIC, 4);
  hdr[4] = cmd;
  writeU32LE(hdr + 5, (uint32_t)len);
  writeU32LE(hdr + 9, crc);

  if (!usbWriteAll(hdr, sizeof(hdr))) return false;
  if (len > 0 && !usbWriteAll(payload, len)) return false;
  Serial.flush();
  return true;
}

bool usbReadFrame(uint8_t& outCmd, uint8_t* outBuf, size_t maxBuf, size_t& outLen, unsigned long timeoutMs) {
  unsigned long deadline = millis() + timeoutMs;
  size_t matched = 0;

  while ((long)(deadline - millis()) > 0) {
    if (Serial.available() > 0) {
      int b = Serial.read();
      if (b < 0) continue;
      if ((uint8_t)b == FRAME_MAGIC[matched]) {
        matched++;
        if (matched == 4) break;
      } else {
        matched = ((uint8_t)b == FRAME_MAGIC[0]) ? 1 : 0;
      }
    } else {
      delay(2);
    }
  }
  if (matched != 4) return false;

  uint8_t hdr[9];
  if (!usbReadExact(hdr, sizeof(hdr), 3000)) return false;
  outCmd = hdr[0];
  uint32_t payloadLen = readU32LE(hdr + 1);
  uint32_t expectedCrc = readU32LE(hdr + 5);

  if (payloadLen > maxBuf) {
    uint8_t sink[64];
    uint32_t rem = payloadLen;
    while (rem > 0) {
      size_t chunk = min((uint32_t)sizeof(sink), rem);
      if (!usbReadExact(sink, chunk, 3000)) break;
      rem -= chunk;
    }
    return false;
  }

  if (payloadLen > 0 && !usbReadExact(outBuf, payloadLen, 10000)) return false;
  uint32_t actualCrc = (payloadLen > 0) ? crc32Update(0, outBuf, payloadLen) : 0;
  if (actualCrc != expectedCrc) return false;

  outLen = payloadLen;
  return true;
}

bool pingHost(char* infoBuf, size_t infoMax) {
  usbDrainRx();
  if (!usbSendFrame(CMD_PING, nullptr, 0)) return false;
  uint8_t cmd = 0;
  size_t len = 0;
  uint8_t resp[64];
  if (!usbReadFrame(cmd, resp, sizeof(resp) - 1, len, USB_PING_TIMEOUT_MS)) return false;
  if (cmd != CMD_PONG) return false;
  resp[len] = '\0';
  if (infoBuf && infoMax > 0) {
    strncpy(infoBuf, (const char*)resp, infoMax - 1);
    infoBuf[infoMax - 1] = '\0';
  }
  return true;
}

// ======================== Non-Blocking Response State Machine & Core Actions ========================

void resetRxParser() {
  g_rxState = RX_MAGIC;
  g_rxMagicMatched = 0;
  g_rxHdrPos = 0;
  g_rxPayloadPos = 0;
  g_rxDrainRem = 0;
}

void startWaitResponse(PenWaitState mode, unsigned long timeoutMs) {
  g_waitState = mode;
  g_waitDeadlineMs = millis() + timeoutMs;
  resetRxParser();
}

void cancelWaitResponse(bool redrawOld) {
  g_waitState = WAIT_NONE;
  resetRxParser();
  usbDrainRx();
  if (redrawOld) {
    if (g_bitmap) drawBitmapViewport();
    else showStatus("Cancelled", "Ready");
  }
}

void onUsbFrameReceived(uint8_t respCmd, size_t respLen) {
  PenWaitState prevMode = g_waitState;
  g_waitState = WAIT_NONE;
  g_lastActivityMs = millis();

  if (respCmd == CMD_OLEB_OK) {
    if (g_standby) {
      g_standby = false;
      setOledSleep(false);
    }
    if (parseOlebPayload(g_rxBuf, respLen)) {
      drawBitmapViewport();
    } else if (prevMode == WAIT_CAPTURE || prevMode == WAIT_NONE) {
      showStatus("OLEB Decode Err");
    }
  } else if (respCmd == CMD_ERR && (prevMode == WAIT_CAPTURE || prevMode == WAIT_NONE)) {
    if (g_standby) {
      g_standby = false;
      setOledSleep(false);
    }
    size_t n = min(respLen, (size_t)20);
    g_rxBuf[n] = '\0';
    showStatus("Phone/API Err", (const char*)g_rxBuf);
  } else if (prevMode == WAIT_CAPTURE) {
    showStatus("Bad USB Frame");
  }
}

bool pollUsbResponse() {
  bool hadData = false;
  size_t budget = 4096;
  while (Serial.available() > 0 && budget-- > 0) {
    int raw = Serial.read();
    if (raw < 0) break;
    hadData = true;
    uint8_t b = (uint8_t)raw;

    switch (g_rxState) {
      case RX_MAGIC:
        if (b == FRAME_MAGIC[g_rxMagicMatched]) {
          g_rxMagicMatched++;
          if (g_rxMagicMatched == 4) {
            g_rxState = RX_HDR;
            g_rxHdrPos = 0;
            g_rxMagicMatched = 0;
          }
        } else {
          g_rxMagicMatched = (b == FRAME_MAGIC[0]) ? 1 : 0;
        }
        break;

      case RX_HDR:
        g_rxHdr[g_rxHdrPos++] = b;
        if (g_rxHdrPos == 9) {
          g_rxCmd = g_rxHdr[0];
          g_rxPayloadLen = readU32LE(g_rxHdr + 1);
          g_rxExpectedCrc = readU32LE(g_rxHdr + 5);
          if (g_rxPayloadLen > MAX_BITMAP_BYTES) {
            g_rxDrainRem = g_rxPayloadLen;
            g_rxState = RX_DRAIN;
          } else if (g_rxPayloadLen == 0) {
            if (g_rxExpectedCrc == 0) {
              onUsbFrameReceived(g_rxCmd, 0);
              resetRxParser();
              return hadData;
            }
            resetRxParser();
          } else {
            g_rxPayloadPos = 0;
            g_rxState = RX_PAYLOAD;
          }
        }
        break;

      case RX_PAYLOAD:
        g_rxBuf[g_rxPayloadPos++] = b;
        if (g_rxPayloadPos == g_rxPayloadLen) {
          uint32_t actualCrc = crc32Update(0, g_rxBuf, g_rxPayloadLen);
          if (actualCrc == g_rxExpectedCrc) {
            onUsbFrameReceived(g_rxCmd, g_rxPayloadLen);
            resetRxParser();
            return hadData;
          }
          resetRxParser();
        }
        break;

      case RX_DRAIN:
        if (g_rxDrainRem > 0) g_rxDrainRem--;
        if (g_rxDrainRem == 0) resetRxParser();
        break;
    }
  }

  if (g_waitState != WAIT_NONE && (long)(millis() - g_waitDeadlineMs) >= 0) {
    PenWaitState timedOutMode = g_waitState;
    g_waitState = WAIT_NONE;
    resetRxParser();
    if (timedOutMode == WAIT_CAPTURE) {
      showStatus("Phone No Reply", "Open UVC Bridge");
    }
  }
  return hadData;
}

void handleTriggerCapture() {
  g_autoScroll = false;
  showStatus(g_hdMode ? "UVC HD Shoot..." : "UVC AF Shoot...", "B1:Cancel");

  usbDrainRx();
  uint8_t meta[2] = { FONT_SIZES[g_fontIdx], (uint8_t)(g_hdMode ? 1 : 0) };
  if (!usbSendFrame(CMD_TRIGGER_CAPTURE, meta, sizeof(meta))) {
    showStatus("USB Send Err", "Check OTG Cable");
    return;
  }
  startWaitResponse(WAIT_CAPTURE, USB_RESP_TIMEOUT_MS);
}

void handleFontCycle() {
  g_autoScroll = false;
  g_fontIdx = (g_fontIdx + 1) % 2;

  usbDrainRx();
  uint8_t fs = FONT_SIZES[g_fontIdx];
  if (!usbSendFrame(CMD_RENDER, &fs, 1)) {
    showStatus("Font:", (fs == 14) ? "14px (Offline)" : "12px (Offline)");
    return;
  }
  startWaitResponse(WAIT_RENDER, 6000UL);
}

void handleScrollLine() {
  if (!g_bitmap || g_bmpH <= SCREEN_H) return;
  int32_t maxScroll = g_bmpH - SCREEN_H;
  g_scrollY = (g_scrollY >= maxScroll) ? 0 : min(maxScroll, g_scrollY + currentScrollStepPx());
  drawBitmapViewport();
}

void enterStandby() {
  if (g_standby) return;
  g_standby = true;
  g_autoScroll = false;
  setOledSleep(true);
}

void wakeFromStandby() {
  if (!g_standby) return;
  g_standby = false;
  setOledSleep(false);
  if (g_bitmap) drawBitmapViewport();
  else showStatus("V5 Pen Ready", g_hdMode ? "UVC Mode: HD" : "UVC Mode: Fast");
  g_lastActivityMs = millis();
}

// ======================== Button Polling ========================

void pollButton1() {
  static bool prev = HIGH;
  static unsigned long downMs = 0;
  static bool handled = false;

  bool cur = digitalRead(PIN_BTN_SHOOT);
  unsigned long now = millis();

  if (prev == HIGH && cur == LOW) {
    downMs = now;
    handled = false;
    g_lastActivityMs = now;
    if (g_standby) {
      wakeFromStandby();
      handled = true;
    } else if (g_waitState != WAIT_NONE) {
      cancelWaitResponse(true);
      handled = true;
    }
  } else if (cur == LOW && !handled && (now - downMs >= BTN1_LONG_MS)) {
    handled = true;
    g_hdMode = !g_hdMode;
    g_lastActivityMs = now;
    showStatus("UVC Res Set:", g_hdMode ? "HD Full Sensor" : "Fast Standard");
  } else if (prev == LOW && cur == HIGH) {
    if (!handled && (now - downMs >= 30)) {
      handleTriggerCapture();
    }
    g_lastActivityMs = now;
  }
  prev = cur;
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
    if (g_standby) {
      wakeFromStandby();
      longFired = true;
    }
  } else if (cur == LOW && !longFired && (now - downMs >= BTN2_LONG_MS)) {
    longFired = true;
    if (g_waitState == WAIT_NONE) handleFontCycle();
  } else if (prev == LOW && cur == HIGH) {
    if (!longFired && (now - downMs >= 30)) {
      if (now - lastClickMs < BTN2_DBLCLICK_MS) {
        g_autoScroll = !g_autoScroll;
        lastClickMs = 0;
      } else {
        handleScrollLine();
        lastClickMs = now;
      }
    }
  }
  prev = cur;
}

// ======================== Entry Point ========================

void setup() {
  Serial.begin(USB_BAUD_RATE);
  pinMode(PIN_BTN_SHOOT, INPUT_PULLUP);
  pinMode(PIN_BTN_SCROLL, INPUT_PULLUP);

#ifdef ARDUINO_ARCH_RP2040
  Wire.setSDA(PIN_OLED_SDA);
  Wire.setSCL(PIN_OLED_SCL);
  Wire.begin();
#else
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
#endif
  Wire.setClock(OLED_I2C_CLOCK_HZ);
  if (!oled.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR)) {
    delay(50);
    oled.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR);
  }
  oled.setRotation(0);

  showStatus("AI Smart Pen V5", "Connecting USB...");
  char hostInfo[32] = {0};
  if (pingHost(hostInfo, sizeof(hostInfo))) {
    showStatus("V5 USB Ready", hostInfo);
  } else {
    showStatus("V5 USB Waiting", "Open OTG Bridge");
  }
  g_lastActivityMs = millis();
}

void loop() {
  unsigned long now = millis();
  bool rxHadData = pollUsbResponse();
  pollButton1();
  pollButton2();

  if (g_waitState != WAIT_NONE) {
    g_lastActivityMs = now;
  }

  if (!g_standby && g_autoScroll && g_bitmap && g_bmpH > SCREEN_H && (now - g_lastAutoStepMs >= 130)) {
    g_lastAutoStepMs = now;
    int32_t maxScroll = g_bmpH - SCREEN_H;
    g_scrollY = (g_scrollY >= maxScroll) ? 0 : (g_scrollY + 1);
    drawBitmapViewport();
  }

  if (!g_standby && (now - g_lastActivityMs > STANDBY_L1_MS)) {
    enterStandby();
  }
  if (!rxHadData && g_rxState == RX_MAGIC) {
    delay(10);
  }
}
