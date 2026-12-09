// Thrust test stand: ESC throttle via rotary encoder or browser, OLED display,
// battery current / voltage / power via INA226 and an external 100 A shunt.
// Serial output is CSV for later analysis (thrust per watt etc.).
//
// Safety: throttle ramps up at a limited rate, the encoder button / browser
// STOP and an overcurrent limit stop the motor at once, and browser control
// stops when the page stops polling.

#include <Arduino.h>
#include <ESPmDNS.h>
#include <INA226.h>
#include <U8g2lib.h>
#include <WebServer.h>
#include <WiFi.h>
#include <Wire.h>

#include <atomic>

#include "config.h"
#include "web_page.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#define WIFI_PASSWORD ""
#endif

namespace {

// OLED 0.91" 128x32 SSD1306 on the hardware I2C bus shared with the INA226.
U8G2_SSD1306_128X32_UNIVISION_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, PIN_SCL, PIN_SDA);
INA226 ina(INA226_ADDR, &Wire);
WebServer server(HTTP_PORT);

// ---------- Rotary encoder ----------
volatile int32_t encCount = 0;
volatile uint8_t encState = 0;
int32_t lastDetent = 0;

// ---------- Throttle state (owned by loop(), read by the web task) ----------
enum class StopReason : uint8_t { None, Button, Web, Overcurrent, WebLost };

std::atomic<int> targetPct{0};      // setpoint from encoder or browser
std::atomic<float> outPct{0.0f};    // ramped value sent to the ESC
std::atomic<uint8_t> stopReason{0}; // StopReason, None = running / idle
std::atomic<bool> webControl{false};
unsigned long lastRampMs = 0;

// ---------- Browser -> loop() mailbox (written by the web task) ----------
volatile bool stopRequest = false; // encoder button ISR
std::atomic<int> webThrottleReq{-1};
std::atomic<bool> webStopReq{false};
std::atomic<bool> webPeakResetReq{false};
std::atomic<uint32_t> lastWebPollMs{0};

// ---------- Measurement (written by loop(), read by the web task) ----------
bool inaOk = false;
std::atomic<float> busVolts{0.0f};
std::atomic<float> amps{0.0f};
std::atomic<float> watts{0.0f};
std::atomic<float> peakAmps{0.0f};

std::atomic<uint32_t> measureMs{0}; // time of the latest measurement, lets the browser skip repeats
unsigned long lastMeasureMs = 0;
unsigned long lastDisplayMs = 0;

// ---------- WiFi status for the OLED ----------
char ipText[20] = "";
std::atomic<bool> showIpReq{false};
unsigned long messageUntilMs = 0;

void IRAM_ATTR encISR() {
  static const int8_t table[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
  encState = ((encState << 2) | (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B)) & 0x0F;
  encCount += table[encState];
}

// Button press = emergency stop. Bouncing only sets the flag again, which is harmless.
void IRAM_ATTR stopISR() {
  stopRequest = true;
}

const char *reasonName(StopReason r) {
  switch (r) {
  case StopReason::Button:
    return "Button";
  case StopReason::Web:
    return "Web";
  case StopReason::Overcurrent:
    return "Overcurrent";
  case StopReason::WebLost:
    return "WebLost";
  default:
    return "";
  }
}

// Big text on the OLED instead of the throttle while stopped.
const char *reasonShort(StopReason r) {
  switch (r) {
  case StopReason::Overcurrent:
    return "IMAX";
  case StopReason::WebLost:
    return "WLAN";
  default:
    return "STOP";
  }
}

// Why the ESP last restarted, to diagnose unexpected resets while running.
const char *resetReasonName() {
  switch (esp_reset_reason()) {
  case ESP_RST_POWERON:
    return "PowerOn";
  case ESP_RST_SW:
    return "Software";
  case ESP_RST_PANIC:
    return "Panic";
  case ESP_RST_INT_WDT:
    return "IntWatchdog";
  case ESP_RST_TASK_WDT:
    return "TaskWatchdog";
  case ESP_RST_WDT:
    return "Watchdog";
  case ESP_RST_BROWNOUT:
    return "Brownout";
  case ESP_RST_USB:
    return "USB";
  case ESP_RST_EXT:
    return "ExternalPin";
  default:
    return "Other";
  }
}

// ---------- ESC ----------
void writeUs(int us) {
  // 50 Hz = 20000 us period, 16 bit resolution
  ledcWrite(PIN_ESC, static_cast<uint32_t>(us) * 65535UL / 20000UL);
}

void writeEsc(float pct) {
  writeUs(ESC_MIN_US + static_cast<int>(lroundf(pct * (ESC_MAX_US - ESC_MIN_US) / 100.0f)));
}

// Throttle to 0 at once and remember why. Raising the throttle again clears it.
void emergencyStop(StopReason reason) {
  targetPct = 0;
  outPct = 0.0f;
  writeEsc(0.0f);
  webControl = false;
  if (static_cast<StopReason>(stopReason.load()) != reason) {
    stopReason = static_cast<uint8_t>(reason);
    Serial.printf("# STOP %s\n", reasonName(reason));
    lastDisplayMs = 0; // redraw now
  }
}

void setTarget(int pct, bool fromWeb) {
  pct = constrain(pct, 0, 100);
  if (pct > 0)
    stopReason = static_cast<uint8_t>(StopReason::None);
  targetPct = pct;
  webControl = fromWeb;
  lastDisplayMs = 0; // redraw now
}

// Rising throttle is rate-limited, falling throttle follows at once.
void updateRamp(unsigned long now) {
  const float dt = static_cast<float>(now - lastRampMs) / 1000.0f;
  lastRampMs = now;
  const float target = static_cast<float>(targetPct.load());
  const float out = outPct.load();
  outPct = (target <= out) ? target : min(target, out + RAMP_UP_PCT_PER_S * dt);
  writeEsc(outPct);
}

// ---------- Display ----------
void drawMessage(const char *msg) {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_8x13B_tr);
  u8g2.drawStr(0, 20, msg);
  u8g2.sendBuffer();
}

void drawMain() {
  char buf[16];
  u8g2.clearBuffer();

  // Left: throttle in percent, or the stop reason
  const auto reason = static_cast<StopReason>(stopReason.load());
  if (reason != StopReason::None)
    snprintf(buf, sizeof(buf), "%s", reasonShort(reason));
  else
    snprintf(buf, sizeof(buf), "%ld%%", lroundf(outPct));
  u8g2.setFont(u8g2_font_logisoso22_tr);
  u8g2.drawStr(0, 31, buf);

  // Right: current, voltage, power
  u8g2.setFont(u8g2_font_6x10_tr);
  if (inaOk) {
    snprintf(buf, sizeof(buf), "%5.1f A", static_cast<double>(amps.load()));
    u8g2.drawStr(74, 9, buf);
    snprintf(buf, sizeof(buf), "%5.2f V", static_cast<double>(busVolts.load()));
    u8g2.drawStr(74, 20, buf);
    snprintf(buf, sizeof(buf), "%5.0f W", static_cast<double>(watts.load()));
    u8g2.drawStr(74, 31, buf);
  } else {
    u8g2.drawStr(74, 9, "INA226");
    u8g2.drawStr(74, 20, "missing");
  }
  u8g2.sendBuffer();
}

// ---------- Calibration ----------
void waitButton() {
  while (digitalRead(PIN_ENC_SW) == LOW)
    delay(10); // release first
  delay(50);
  while (digitalRead(PIN_ENC_SW) == HIGH)
    delay(10); // wait for press
  delay(50);
  while (digitalRead(PIN_ENC_SW) == LOW)
    delay(10); // release again
}

void calibrateEsc() {
  writeUs(ESC_MAX_US); // step 1: max signal
  drawMessage("Akku an!");
  waitButton();        // press after the double beep
  writeUs(ESC_MIN_US); // step 2: min signal
  drawMessage("Min...");
  waitButton(); // press after the long beep
}

// ---------- INA226 ----------
bool setupIna() {
  if (!ina.begin()) {
    Serial.println("INA226 not found at 0x40");
    return false;
  }
  const int err = ina.setMaxCurrentShunt(SHUNT_MAX_A, SHUNT_OHM);
  if (err != INA226_ERR_NONE) {
    Serial.printf("INA226 shunt setup failed, error 0x%04X\n", err);
    return false;
  }
  // 16 samples x 1.1 ms (shunt + bus) ~ 35 ms per value: smooths ESC ripple.
  ina.setAverage(INA226_16_SAMPLES);
  return true;
}

void measure() {
  const float v = ina.getBusVoltage();
  const float a = ina.getCurrent();
  busVolts = v;
  amps = a;
  watts = v * a;
  measureMs = millis();
  // Peak of the magnitude, so a swapped IN+/IN- still shows up.
  if (fabsf(a) > peakAmps)
    peakAmps = fabsf(a);

  if (a > OVERCURRENT_A)
    emergencyStop(StopReason::Overcurrent);

  // CSV: time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A
  Serial.printf("%lu,%.1f,%.3f,%.2f,%.1f,%.2f\n", millis(), static_cast<double>(outPct.load()),
                static_cast<double>(v), static_cast<double>(a), static_cast<double>(v * a),
                static_cast<double>(peakAmps.load()));
}

// ---------- Web interface (runs in its own task) ----------
String webPage;

void handleData() {
  lastWebPollMs = millis(); // heartbeat for browser control
  char json[256];
  snprintf(json, sizeof(json),
           "{\"t\":%lu,\"mt\":%lu,\"out\":%.1f,\"target\":%d,\"v\":%.3f,\"a\":%.2f,\"w\":%.1f,"
           "\"peak\":%.2f,\"ina\":%s,\"stop\":\"%s\",\"src\":\"%s\",\"boot\":\"%s\"}",
           millis(), static_cast<unsigned long>(measureMs.load()),
           static_cast<double>(outPct.load()), targetPct.load(),
           static_cast<double>(busVolts.load()), static_cast<double>(amps.load()),
           static_cast<double>(watts.load()), static_cast<double>(peakAmps.load()),
           inaOk ? "true" : "false", reasonName(static_cast<StopReason>(stopReason.load())),
           webControl ? "web" : "knob", resetReasonName());
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}

void handleThrottle() {
  if (!server.hasArg("pct")) {
    server.send(400, "text/plain", "missing pct");
    return;
  }
  lastWebPollMs = millis();
  webThrottleReq = constrain(server.arg("pct").toInt(), 0L, 100L);
  server.send(200, "text/plain", "ok");
}

void handleStop() {
  webThrottleReq = -1; // a pending throttle request must not undo the stop
  webStopReq = true;
  server.send(200, "text/plain", "ok");
}

void handleResetPeak() {
  webPeakResetReq = true;
  server.send(200, "text/plain", "ok");
}

void webTask(void *) {
  bool started = false;
  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      if (!started) {
        started = true;
        MDNS.begin(MDNS_NAME);
        MDNS.addService("http", "tcp", HTTP_PORT);
        server.begin();
      }
      if (ipText[0] == '\0' || WiFi.localIP().toString() != ipText) {
        snprintf(ipText, sizeof(ipText), "%s", WiFi.localIP().toString().c_str());
        Serial.printf("# WiFi connected: http://%s/ or http://%s.local/\n", ipText, MDNS_NAME);
        showIpReq = true;
      }
      server.handleClient();
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

void setupWeb() {
  if (strlen(WIFI_SSID) == 0) {
    Serial.println("# No include/secrets.h: running without WiFi");
    return;
  }
  webPage = WEB_PAGE;
  webPage.replace("__RAMP__", String(RAMP_UP_PCT_PER_S, 0));
  webPage.replace("__OC__", String(OVERCURRENT_A, 0));
  webPage.replace("__TO__", String(WEB_TIMEOUT_MS / 1000.0f, 1));

  server.on("/", HTTP_GET, [] { server.send(200, "text/html; charset=utf-8", webPage); });
  server.on("/data", HTTP_GET, handleData);
  server.on("/throttle", HTTP_POST, handleThrottle);
  server.on("/stop", HTTP_POST, handleStop);
  server.on("/resetpeak", HTTP_POST, handleResetPeak);

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(MDNS_NAME);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD); // connects in the background
  xTaskCreate(webTask, "web", 8192, nullptr, 1, nullptr);
}

} // namespace

void setup() {
  Serial.begin(SERIAL_BAUD);
#if ARDUINO_USB_CDC_ON_BOOT
  // Without a PC reading the USB port, every print would block up to 100 ms
  // and delay the emergency stop. Drop output instead.
  Serial.setTxTimeoutMs(0);
#endif

  pinMode(PIN_ENC_A, INPUT_PULLUP);
  pinMode(PIN_ENC_B, INPUT_PULLUP);
  pinMode(PIN_ENC_SW, INPUT_PULLUP);

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(I2C_CLOCK_HZ);
  u8g2.setBusClock(I2C_CLOCK_HZ);
  u8g2.begin();

  // Start ESC signal
  if (!ledcAttach(PIN_ESC, 50, 16)) {
    Serial.println("LEDC error");
  }

  // Hold the button at power-up = ESC calibration mode
  if (digitalRead(PIN_ENC_SW) == LOW) {
    calibrateEsc();
  }

  // Normal start: always begin at 0 %
  writeEsc(0.0f);
  drawMessage("ESC arming...");
  inaOk = setupIna();
  setupWeb();
  delay(ARM_TIME_MS);

  attachInterrupt(digitalPinToInterrupt(PIN_ENC_A), encISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_B), encISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_SW), stopISR, FALLING);

  Serial.printf("# Reset reason: %s\n", resetReasonName());
  Serial.println("time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A");
  lastRampMs = millis();
  drawMain();
}

void loop() {
  const unsigned long now = millis();

  // Encoder (4 counts = 1 detent)
  noInterrupts();
  const int32_t c = encCount;
  interrupts();
  const int32_t detent = c / 4;
  int32_t delta = detent - lastDetent;
  lastDetent = detent;

  // Browser throttle request. Local control has priority: after a stop with
  // the encoder button, only the encoder can start the motor again.
  const int req = webThrottleReq.exchange(-1);
  if (req >= 0 && !(req > 0 && static_cast<StopReason>(stopReason.load()) == StopReason::Button))
    setTarget(req, true);

  if (webPeakResetReq.exchange(false))
    peakAmps = 0.0f;

  // Stops are handled after any throttle request, so a stop always wins.
  // While the button is held, rotation is ignored.
  if (stopRequest || digitalRead(PIN_ENC_SW) == LOW) {
    stopRequest = false;
    emergencyStop(StopReason::Button);
    delta = 0;
  }
  if (webStopReq.exchange(false))
    emergencyStop(StopReason::Web);

  // Browser in control but the page stopped polling (tab closed, WiFi lost)
  const int32_t webAge = static_cast<int32_t>(millis() - lastWebPollMs.load());
  if (webControl && (targetPct > 0 || outPct > 0.0f) &&
      webAge > static_cast<int32_t>(WEB_TIMEOUT_MS))
    emergencyStop(StopReason::WebLost);

  if (delta != 0)
    setTarget(targetPct + delta * STEP_PERCENT, false);

  updateRamp(now);

  if (inaOk && now - lastMeasureMs >= MEASURE_INTERVAL_MS) {
    lastMeasureMs = now;
    measure();
  }

  if (showIpReq.exchange(false)) {
    drawMessage(ipText);
    messageUntilMs = now + IP_MESSAGE_MS;
  }

  if (static_cast<int32_t>(now - messageUntilMs) >= 0 &&
      now - lastDisplayMs >= DISPLAY_INTERVAL_MS) {
    lastDisplayMs = now;
    drawMain();
  }
}
