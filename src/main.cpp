// Thrust test stand: ESC throttle via rotary encoder or browser, OLED display,
// battery current / voltage / power via INA226 and an external 100 A shunt,
// thrust via a 5 kg load cell and HX711.
// Serial output is CSV for later analysis (thrust per watt etc.).
//
// Safety: throttle ramps up at a limited rate, the encoder button / browser
// STOP, an overcurrent limit and a load cell overload limit stop the motor at
// once, and browser control stops when the page stops polling.

#include <Arduino.h>
#include <ESPmDNS.h>
#include <HX711.h>
#include <INA226.h>
#include <Preferences.h>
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
HX711 hx;
Preferences prefs; // calibration factor of the load cell, survives restarts
WebServer server(HTTP_PORT);

// ---------- Rotary encoder ----------
volatile int32_t encCount = 0;
volatile uint8_t encState = 0;
int32_t lastDetent = 0;

// ---------- Throttle state (owned by loop(), read by the web task) ----------
enum class StopReason : uint8_t { None, Button, Web, Overcurrent, WebLost, Overload };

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

// ---------- Automatic test: keyframes (time s, throttle %) interpolated linearly ----------
struct TestPoint {
  float t;
  float pct;
};
enum class TestEnd : uint8_t { None, Done, Aborted };
TestPoint testPts[TEST_MAX_POINTS]; // owned by loop()
size_t testCount = 0;
TestPoint testReqPts[TEST_MAX_POINTS]; // written by the web task while testStartReq is false
size_t testReqCount = 0;
std::atomic<bool> testStartReq{false};
std::atomic<bool> testRun{false};
std::atomic<float> testElapsedS{0.0f};
std::atomic<float> testDurationS{0.0f};
std::atomic<uint8_t> testEnd{0}; // TestEnd of the last test
unsigned long testStartMs = 0;

// ---------- Measurement (written by loop(), read by the web task) ----------
bool inaOk = false;
std::atomic<float> busVolts{0.0f};
std::atomic<float> amps{0.0f};
std::atomic<float> watts{0.0f};
std::atomic<float> peakAmps{0.0f};

// ---------- Load cell (written by loop(), read by the web task) ----------
// Missing: no HX711 answer. Run: normal. Tare / Cal: averaging for zero / scale.
enum class LcState : uint8_t { Missing, Run, Tare, Cal };
std::atomic<uint8_t> lcState{static_cast<uint8_t>(LcState::Missing)};
std::atomic<int32_t> lcRaw{0};    // latest raw HX711 value
std::atomic<float> thrustG{NAN};  // NAN until tared and calibrated
int32_t lcOffset = 0;             // raw value at zero load (tare)
std::atomic<float> lcScale{0.0f}; // raw counts per gram, 0 = not calibrated
bool lcTared = false;
float lcCalWeightG = 0.0f;
int64_t lcSum = 0;
uint8_t lcCount = 0;
unsigned long lcLastValueMs = 0;
std::atomic<bool> webTareReq{false};
std::atomic<float> webCalReqG{0.0f}; // > 0: calibrate with this weight

std::atomic<uint32_t> measureMs{0}; // time of the latest measurement, lets the browser skip repeats
unsigned long lastMeasureMs = 0;

// Ring buffer of recent measurements, written by loop(), read by the web task.
struct Sample {
  uint32_t seq; // 1, 2, 3, ... since boot
  uint32_t ms;
  float out, v, a;
  float g;     // NAN without thrust value
  float testT; // NAN outside an automatic test
  int16_t target;
};
Sample samples[SAMPLE_BUFFER_SIZE];
uint32_t sampleSeq = 0; // sequence number of the newest sample, 0 = none yet
portMUX_TYPE sampleMux = portMUX_INITIALIZER_UNLOCKED;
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
  case StopReason::Overload:
    return "Overload";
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
  case StopReason::Overload:
    return "LAST";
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

// Ends a running automatic test; the throttle is left to the caller.
void endTest(bool completed, const char *why) {
  if (!testRun)
    return;
  testRun = false;
  testEnd = static_cast<uint8_t>(completed ? TestEnd::Done : TestEnd::Aborted);
  Serial.printf("# TEST %s%s\n", completed ? "done" : "aborted: ", completed ? "" : why);
}

// Throttle of the test profile at time t (linear between keyframes).
float testTargetAt(float t) {
  for (size_t i = 1; i < testCount; ++i) {
    if (t <= testPts[i].t) {
      const float span = testPts[i].t - testPts[i - 1].t;
      const float f = span > 0.0f ? (t - testPts[i - 1].t) / span : 1.0f;
      return testPts[i - 1].pct + f * (testPts[i].pct - testPts[i - 1].pct);
    }
  }
  return 0.0f;
}

// Throttle to 0 at once and remember why. Raising the throttle again clears it.
void emergencyStop(StopReason reason) {
  targetPct = 0;
  outPct = 0.0f;
  writeEsc(0.0f);
  webControl = false;
  endTest(false, reasonName(reason));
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
  else if (testRun && outPct < 0.5f)
    snprintf(buf, sizeof(buf), "AUTO"); // automatic test about to start the motor
  else
    snprintf(buf, sizeof(buf), "%ld%%", lroundf(outPct));
  u8g2.setFont(u8g2_font_logisoso22_tr);
  u8g2.drawStr(0, 31, buf);

  // Right: current, voltage, thrust (power while the load cell is not ready)
  u8g2.setFont(u8g2_font_6x10_tr);
  if (inaOk) {
    snprintf(buf, sizeof(buf), "%5.1f A", static_cast<double>(amps.load()));
    u8g2.drawStr(74, 9, buf);
    snprintf(buf, sizeof(buf), "%5.2f V", static_cast<double>(busVolts.load()));
    u8g2.drawStr(74, 20, buf);
    const float g = thrustG.load();
    if (isnan(g))
      snprintf(buf, sizeof(buf), "%5.0f W", static_cast<double>(watts.load()));
    else
      snprintf(buf, sizeof(buf), "%5.0f g", static_cast<double>(g));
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
  const uint32_t ms = millis();
  measureMs = ms;
  Sample s{0,
           ms,
           outPct.load(),
           v,
           a,
           thrustG.load(),
           testRun ? testElapsedS.load() : NAN,
           static_cast<int16_t>(targetPct.load())};
  portENTER_CRITICAL(&sampleMux);
  s.seq = ++sampleSeq;
  samples[s.seq % SAMPLE_BUFFER_SIZE] = s;
  portEXIT_CRITICAL(&sampleMux);
  // Peak of the magnitude, so a swapped IN+/IN- still shows up.
  if (fabsf(a) > peakAmps)
    peakAmps = fabsf(a);

  if (a > OVERCURRENT_A)
    emergencyStop(StopReason::Overcurrent);

  // Battery unplugged during an automatic test: end it instead of waiting for the battery.
  static uint8_t lowVoltCount = 0;
  lowVoltCount = (testRun && v < TEST_MIN_VOLTS) ? lowVoltCount + 1 : 0;
  if (lowVoltCount >= TEST_LOW_VOLT_SAMPLES) {
    lowVoltCount = 0;
    endTest(false, "no battery");
    targetPct = 0;
    webControl = false;
  }

  // CSV: time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A,thrust_g (empty without load cell)
  char thrust[16] = "";
  const float g = thrustG.load();
  if (!isnan(g))
    snprintf(thrust, sizeof(thrust), "%.1f", static_cast<double>(g));
  Serial.printf("%lu,%.1f,%.3f,%.2f,%.1f,%.2f,%s\n", millis(), static_cast<double>(outPct.load()),
                static_cast<double>(v), static_cast<double>(a), static_cast<double>(v * a),
                static_cast<double>(peakAmps.load()), thrust);
}

// ---------- Load cell ----------
std::atomic<const char *> lcNote{
    ""}; // result of the last tare / calibration, shown on the web page

bool motorIdle() {
  return targetPct.load() == 0 && outPct.load() == 0.0f;
}

void startLcAverage(LcState mode) {
  lcSum = 0;
  lcCount = 0;
  lcState = static_cast<uint8_t>(mode);
}

void setupLoadCell() {
  // fastProcessor: 1 us clock pulses, the ESP32 would otherwise be too fast for the HX711.
  hx.begin(PIN_HX_DOUT, PIN_HX_SCK, true, false);
  prefs.begin("schub", false);
  lcScale = prefs.getFloat("lcScale", 0.0f);
  lcLastValueMs = millis();
  Serial.printf("# Load cell scale: %.3f counts/g%s\n", static_cast<double>(lcScale.load()),
                lcScale.load() == 0.0f ? " (not calibrated)" : "");
}

// Finish a tare or calibration once enough values are averaged.
void finishLcAverage(LcState mode) {
  const int32_t avg = static_cast<int32_t>(lcSum / lcCount);
  if (mode == LcState::Tare) {
    lcOffset = avg;
    lcTared = true;
    lcNote = "Tara fertig";
    Serial.printf("# Load cell tare: offset %ld\n", static_cast<long>(avg));
  } else {
    const float scale = static_cast<float>(avg - lcOffset) / lcCalWeightG;
    // A 5 kg cell gives several hundred counts per gram; almost no change means no weight.
    if (fabsf(scale) < 1.0f) {
      lcNote = "Kalibrierung fehlgeschlagen: kaum Ausschlag, Gewicht aufgelegt?";
      Serial.printf("# Load cell calibration failed, scale %.3f\n", static_cast<double>(scale));
    } else {
      lcScale = scale;
      prefs.putFloat("lcScale", scale);
      lcNote = "Kalibriert und gespeichert";
      Serial.printf("# Load cell calibrated: %.3f counts/g with %.0f g\n",
                    static_cast<double>(scale), static_cast<double>(lcCalWeightG));
    }
  }
  lcState = static_cast<uint8_t>(LcState::Run);
}

// Reads the HX711 only when it has a value ready, so the loop never waits for it.
void serviceLoadCell(unsigned long now) {
  const auto state = static_cast<LcState>(lcState.load());

  // Browser requests (only accepted with the motor at standstill)
  if (webTareReq.exchange(false) && motorIdle() && state == LcState::Run)
    startLcAverage(LcState::Tare);
  const float calG = webCalReqG.exchange(0.0f);
  if (calG > 0.0f && motorIdle() && lcTared && state == LcState::Run) {
    lcCalWeightG = calG;
    startLcAverage(LcState::Cal);
  }

  if (!hx.is_ready()) {
    if (state != LcState::Missing && now - lcLastValueMs > LOADCELL_TIMEOUT_MS) {
      lcState = static_cast<uint8_t>(LcState::Missing);
      thrustG = NAN;
      Serial.println("# HX711 missing");
    }
    return;
  }
  const int32_t raw = static_cast<int32_t>(hx.read());
  lcLastValueMs = now;
  lcRaw = raw;

  if (state == LcState::Missing) {
    Serial.println("# HX711 found");
    // Zero automatically, but only when nothing is pushing on the cell.
    if (motorIdle())
      startLcAverage(LcState::Tare);
    else
      lcState = static_cast<uint8_t>(LcState::Run);
  }

  const auto mode = static_cast<LcState>(lcState.load());
  if (mode == LcState::Tare || mode == LcState::Cal) {
    lcSum += raw;
    if (++lcCount >= LOADCELL_AVG_SAMPLES)
      finishLcAverage(mode);
  }

  const float scale = lcScale.load();
  const float g = (lcTared && scale != 0.0f) ? static_cast<float>(raw - lcOffset) / scale : NAN;
  thrustG = g;

  if (!isnan(g) && g > LOADCELL_STOP_G && !motorIdle())
    emergencyStop(StopReason::Overload);
}

// ---------- Web interface (runs in its own task) ----------
String webPage;
// Changes with every build of this file (the page is part of it), so an open page notices new firmware.
const char BUILD_ID[] = __DATE__ " " __TIME__;

void handleData() {
  lastWebPollMs = millis(); // heartbeat for browser control
  static const char *const lcNames[] = {"missing", "ok", "tare", "cal"};
  char thrust[16] = "null";
  const float g = thrustG.load();
  if (!isnan(g))
    snprintf(thrust, sizeof(thrust), "%.1f", static_cast<double>(g));
  static const char *const testEndNames[] = {"", "done", "aborted"};

  // Buffered samples newer than ?since=, oldest first. since > newest means the ESP rebooted.
  static Sample batch[SAMPLES_PER_RESPONSE];
  // Pages from before the buffer poll without ?since= and get no samples.
  const bool wantSamples = server.hasArg("since");
  uint32_t since = wantSamples ? strtoul(server.arg("since").c_str(), nullptr, 10) : 0;
  size_t count = 0;
  uint32_t newest = 0, lost = 0;
  portENTER_CRITICAL(&sampleMux);
  newest = sampleSeq;
  if (since > newest)
    since = 0;
  uint32_t first = since + 1;
  if (newest >= SAMPLE_BUFFER_SIZE && first < newest - SAMPLE_BUFFER_SIZE + 1) {
    const uint32_t oldest = newest - SAMPLE_BUFFER_SIZE + 1;
    lost = since > 0 && wantSamples ? oldest - first : 0; // already overwritten
    first = oldest;
  }
  for (uint32_t q = first; wantSamples && q <= newest && count < SAMPLES_PER_RESPONSE; q++)
    batch[count++] = samples[q % SAMPLE_BUFFER_SIZE];
  portEXIT_CRITICAL(&sampleMux);

  static char json[4096]; // only used by the web task
  int len = snprintf(
      json, sizeof(json),
      "{\"t\":%lu,\"mt\":%lu,\"out\":%.1f,\"target\":%d,\"v\":%.3f,\"a\":%.2f,\"w\":%.1f,"
      "\"peak\":%.2f,\"ina\":%s,\"stop\":\"%s\",\"src\":\"%s\",\"boot\":\"%s\","
      "\"g\":%s,\"lc\":\"%s\",\"lcCal\":%s,\"lcRaw\":%ld,\"lcNote\":\"%s\","
      "\"lcScale\":%.3f,\"lcOffset\":%ld,"
      "\"test\":%s,\"testT\":%.2f,\"testDur\":%.1f,\"testEnd\":\"%s\","
      "\"build\":\"%s\",\"seq\":%lu,\"lost\":%lu,\"s\":[",
      millis(), static_cast<unsigned long>(measureMs.load()), static_cast<double>(outPct.load()),
      targetPct.load(), static_cast<double>(busVolts.load()), static_cast<double>(amps.load()),
      static_cast<double>(watts.load()), static_cast<double>(peakAmps.load()),
      inaOk ? "true" : "false", reasonName(static_cast<StopReason>(stopReason.load())),
      webControl ? "web" : "knob", resetReasonName(), thrust, lcNames[lcState.load() & 3],
      lcScale.load() != 0.0f ? "true" : "false", static_cast<long>(lcRaw.load()), lcNote.load(),
      static_cast<double>(lcScale.load()), static_cast<long>(lcOffset), testRun ? "true" : "false",
      static_cast<double>(testElapsedS.load()), static_cast<double>(testDurationS.load()),
      testEndNames[testEnd.load() % 3], BUILD_ID, static_cast<unsigned long>(newest),
      static_cast<unsigned long>(lost));
  // Each sample: [seq, ms, out, target, v, a, g, testT], null for missing values
  for (size_t i = 0; i < count && len > 0 && len < static_cast<int>(sizeof(json)) - 100; i++) {
    const Sample &s = batch[i];
    char g[16] = "null", tt[16] = "null";
    if (!isnan(s.g))
      snprintf(g, sizeof(g), "%.1f", static_cast<double>(s.g));
    if (!isnan(s.testT))
      snprintf(tt, sizeof(tt), "%.2f", static_cast<double>(s.testT));
    len += snprintf(json + len, sizeof(json) - len, "%s[%lu,%lu,%.1f,%d,%.3f,%.2f,%s,%s]",
                    i ? "," : "", static_cast<unsigned long>(s.seq),
                    static_cast<unsigned long>(s.ms), static_cast<double>(s.out), s.target,
                    static_cast<double>(s.v), static_cast<double>(s.a), g, tt);
  }
  if (len > 0 && len < static_cast<int>(sizeof(json)) - 3)
    snprintf(json + len, sizeof(json) - len, "]}");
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

// Tare and calibration only with the motor at standstill: thrust would falsify them.
bool loadCellBusy() {
  if (!motorIdle()) {
    server.send(409, "text/plain; charset=utf-8", "Nur bei stehendem Motor");
    return true;
  }
  if (static_cast<LcState>(lcState.load()) != LcState::Run) {
    server.send(409, "text/plain; charset=utf-8", "Wägezelle nicht bereit");
    return true;
  }
  return false;
}

void handleTare() {
  if (loadCellBusy())
    return;
  webTareReq = true;
  server.send(200, "text/plain; charset=utf-8", "Tara läuft (1 s) …");
}

// POST /test/start, p = "t:pct,t:pct,..." (seconds, percent). Starts at t = 0,
// times strictly increasing, ends at 0 %. Executed by loop() with all safety stops active.
void handleTestStart() {
  auto reject = [](int code, const char *msg) {
    server.send(code, "text/plain; charset=utf-8", msg);
  };
  if (testRun || testStartReq) {
    reject(409, "Ein Test läuft bereits");
    return;
  }
  if (!motorIdle()) {
    reject(409, "Test nur bei stehendem Motor starten");
    return;
  }
  if (static_cast<StopReason>(stopReason.load()) == StopReason::Button) {
    reject(409, "Nach dem Not-Aus am Taster erst am Drehgeber freigeben");
    return;
  }
  if (!inaOk || busVolts.load() < TEST_MIN_VOLTS) {
    reject(409, "Kein Akku erkannt: Akku anstecken, dann neu starten");
    return;
  }
  const String arg = server.arg("p");
  const char *s = arg.c_str();
  size_t n = 0;
  while (*s != '\0') {
    char *end = nullptr;
    const float t = strtof(s, &end);
    if (end == s || *end != ':' || n >= TEST_MAX_POINTS) {
      reject(400, "Ablauf ungültig");
      return;
    }
    s = end + 1;
    const float pct = strtof(s, &end);
    if (end == s || pct < 0.0f || pct > 100.0f || t > TEST_MAX_DURATION_S ||
        (n == 0 ? t != 0.0f : t <= testReqPts[n - 1].t)) {
      reject(400, "Ablauf ungültig");
      return;
    }
    testReqPts[n++] = {t, pct};
    s = end;
    if (*s == ',')
      ++s;
    else if (*s != '\0') {
      reject(400, "Ablauf ungültig");
      return;
    }
  }
  if (n < 2 || testReqPts[n - 1].pct != 0.0f) {
    reject(400, "Ablauf muss bei 0 % enden");
    return;
  }
  testReqCount = n;
  testStartReq = true;
  lastWebPollMs = millis();
  server.send(200, "text/plain; charset=utf-8", "Test startet");
}

void handleCalibrate() {
  if (loadCellBusy())
    return;
  const float g = server.arg("g").toFloat();
  if (g < LOADCELL_CAL_MIN_G || g > LOADCELL_CAPACITY_G) {
    server.send(400, "text/plain; charset=utf-8", "Gewicht außerhalb des Bereichs");
    return;
  }
  if (!lcTared) {
    server.send(409, "text/plain; charset=utf-8", "Erst Tara ohne Last");
    return;
  }
  webCalReqG = g;
  server.send(200, "text/plain; charset=utf-8", "Kalibrierung läuft (1 s) …");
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
  webPage.replace("__CAP__", String(LOADCELL_CAPACITY_G, 0));
  webPage.replace("__BUILD__", BUILD_ID);

  server.on("/", HTTP_GET, [] {
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "text/html; charset=utf-8", webPage);
  });
  server.on("/data", HTTP_GET, handleData);
  server.on("/throttle", HTTP_POST, handleThrottle);
  server.on("/stop", HTTP_POST, handleStop);
  server.on("/resetpeak", HTTP_POST, handleResetPeak);
  server.on("/tare", HTTP_POST, handleTare);
  server.on("/calibrate", HTTP_POST, handleCalibrate);
  server.on("/test/start", HTTP_POST, handleTestStart);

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
  setupLoadCell();
  setupWeb();
  delay(ARM_TIME_MS);

  attachInterrupt(digitalPinToInterrupt(PIN_ENC_A), encISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_B), encISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_SW), stopISR, FALLING);

  Serial.printf("# Reset reason: %s\n", resetReasonName());
  Serial.println("time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A,thrust_g");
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
  if (req >= 0 && !(req > 0 && static_cast<StopReason>(stopReason.load()) == StopReason::Button)) {
    endTest(false, "manual throttle"); // moving the slider takes over from a running test
    setTarget(req, true);
  }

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

  // Start a requested test (checked again here: the state may have changed since the request)
  if (testStartReq.load()) {
    memcpy(testPts, testReqPts, sizeof(TestPoint) * testReqCount);
    testCount = testReqCount;
    testStartReq = false;
    if (motorIdle() && static_cast<StopReason>(stopReason.load()) != StopReason::Button) {
      testStartMs = now;
      testElapsedS = 0.0f;
      testDurationS = testPts[testCount - 1].t;
      testEnd = static_cast<uint8_t>(TestEnd::None);
      stopReason = static_cast<uint8_t>(StopReason::None);
      webControl = true;
      testRun = true;
      // Zero the load cell right before the run (profiles start with a few seconds at 0 %).
      if (static_cast<LcState>(lcState.load()) == LcState::Run)
        startLcAverage(LcState::Tare);
      Serial.printf("# TEST start, %u points, %.0f s\n", static_cast<unsigned>(testCount),
                    static_cast<double>(testDurationS.load()));
    }
  }

  // Run the test profile; stops above have already ended it if needed.
  if (testRun) {
    const float t = static_cast<float>(now - testStartMs) / 1000.0f;
    testElapsedS = t;
    if (t >= testDurationS) {
      targetPct = 0;
      webControl = false;
      endTest(true, "");
    } else {
      targetPct = static_cast<int>(lroundf(testTargetAt(t)));
      webControl = true;
    }
  }

  // Local control has priority: turning the encoder ends a running test.
  if (delta != 0) {
    endTest(false, "encoder");
    setTarget(targetPct + delta * STEP_PERCENT, false);
  }

  updateRamp(now);

  serviceLoadCell(now);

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
