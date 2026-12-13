// Thrust test stand: ESC throttle via rotary encoder or browser, OLED display,
// battery current / voltage / power via INA226 and an external 100 A shunt,
// thrust via a 5 kg load cell and HX711.
// Serial output is CSV for later analysis (thrust per watt etc.).
//
// Safety: throttle ramps up at a limited rate, the red STOP button, the encoder
// button, the browser STOP, an overcurrent limit, an empty battery and a load cell
// overload limit stop the motor at once, and browser control stops when the page stops polling.
//
// Menu: with the motor at standstill the encoder turns / selects menu items and
// the red button goes back. While the motor runs, both buttons mean STOP.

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
#include <iterator>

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
enum class StopReason : uint8_t { None, Button, Web, Overcurrent, WebLost, Overload, Undervoltage };

std::atomic<int> targetPct{0};      // setpoint from encoder or browser
std::atomic<float> outPct{0.0f};    // ramped value sent to the ESC
std::atomic<uint8_t> stopReason{0}; // StopReason, None = running / idle
std::atomic<bool> webControl{false};
unsigned long lastRampMs = 0;

// ---------- Browser -> loop() mailbox (written by the web task) ----------
volatile bool stopRequest = false; // button ISR (encoder button and red STOP button)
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
bool testLocal = false; // started from the menu: runs without a browser

// Summary of the current / last test for the OLED (owned by loop())
struct TestStats {
  const char *name;
  const char *endText;
  float maxG, effAtMaxG; // highest 0.5 s average of the thrust, and g/W at that moment
  float maxA, maxW, minV, mAh;
  float g[STATS_AVG_SAMPLES], w[STATS_AVG_SAMPLES];
  uint32_t n;      // samples so far
  uint32_t gValid; // consecutive samples with a thrust value
  uint32_t lastMs;
};
TestStats stats{};

// ---------- Menu on the OLED (owned by loop()) ----------
enum class Ui : uint8_t { Menu, Manual, TestList, MaxPct, Confirm, Result, Tare, Notice };
Ui ui = Ui::Menu;
int uiIndex = 0;                    // selected item / result page
int uiProfile = 0;                  // selected test profile
int uiMaxPct = MENU_MAX_PCT_DEFAULT; // throttle limit for tests started from the menu
const char *uiNotice = "";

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
  case StopReason::Undervoltage:
    return "Undervoltage";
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
  case StopReason::Undervoltage:
    return "AKKU";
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

bool motorIdle() {
  return targetPct.load() == 0 && outPct.load() == 0.0f;
}

// ---------- ESC ----------
void writeUs(int us) {
  // 50 Hz = 20000 us period, 16 bit resolution
  ledcWrite(PIN_ESC, static_cast<uint32_t>(us) * 65535UL / 20000UL);
}

void writeEsc(float pct) {
  writeUs(ESC_MIN_US + static_cast<int>(lroundf(pct * (ESC_MAX_US - ESC_MIN_US) / 100.0f)));
}

// Short German text for the result screen.
const char *endTextOf(const char *why) {
  static const char *const texts[][2] = {{"Button", "STOP"},       {"Web", "STOP Web"},
                                         {"Overcurrent", "Überstrom"}, {"WebLost", "WLAN weg"},
                                         {"Overload", "Überlast"}, {"no battery", "Akku fehlt"}, {"Undervoltage", "Akku leer"},
                                         {"encoder", "Drehregler"}, {"manual throttle", "Gas im Web"}};
  for (const auto &t : texts) {
    if (strcmp(t[0], why) == 0)
      return t[1];
  }
  return "Abbruch";
}

// Ends a running automatic test; the throttle is left to the caller.
void endTest(bool completed, const char *why) {
  if (!testRun)
    return;
  testRun = false;
  testEnd = static_cast<uint8_t>(completed ? TestEnd::Done : TestEnd::Aborted);
  stats.endText = completed ? "fertig" : endTextOf(why);
  ui = Ui::Result;
  uiIndex = 0;
  lastDisplayMs = 0; // redraw now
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
  // Show the reason instead of the menu (a test shows it on its result screen).
  if (!testRun && (targetPct > 0 || outPct > 0.0f))
    ui = Ui::Manual;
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

// Time at 0 % before a test starts the motor.
float testLeadS() {
  return testCount > 1 && testPts[1].pct == 0.0f ? testPts[1].t : 0.0f;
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
  else if (testRun && testElapsedS < testLeadS())
    snprintf(buf, sizeof(buf), "in %d", static_cast<int>(ceilf(testLeadS() - testElapsedS))); // countdown
  else
    snprintf(buf, sizeof(buf), "%ld%%", lroundf(outPct));
  u8g2.setFont(u8g2_font_logisoso22_tr);
  u8g2.drawStr(0, 31, buf);

  // Above it: remaining time of a running test
  if (testRun) {
    snprintf(buf, sizeof(buf), "Rest %ds",
             static_cast<int>(ceilf(max(0.0f, testDurationS - testElapsedS))));
    u8g2.setFont(u8g2_font_5x7_tr);
    u8g2.drawStr(0, 7, buf);
  }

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

void updateStats(uint32_t ms, float v, float a) {
  const float g = thrustG.load();
  const float w = v * a;
  stats.maxA = max(stats.maxA, a);
  stats.maxW = max(stats.maxW, w);
  if (stats.n == 0 || v < stats.minV)
    stats.minV = v;
  if (stats.n > 0)
    stats.mAh += a * static_cast<float>(ms - stats.lastMs) / 3600.0f;
  stats.lastMs = ms;

  const size_t i = stats.n++ % STATS_AVG_SAMPLES;
  stats.g[i] = g;
  stats.w[i] = w;
  stats.gValid = isnan(g) ? 0 : stats.gValid + 1;
  // Not before the motor runs: the tare during the countdown would shift the zero point.
  if (stats.gValid < STATS_AVG_SAMPLES || outPct <= 0.0f)
    return;
  float gSum = 0.0f, wSum = 0.0f;
  for (size_t k = 0; k < STATS_AVG_SAMPLES; ++k) {
    gSum += stats.g[k];
    wSum += stats.w[k];
  }
  const float gAvg = gSum / STATS_AVG_SAMPLES;
  if (isnan(stats.maxG) || gAvg > stats.maxG) {
    stats.maxG = gAvg;
    stats.effAtMaxG = wSum > 0.0f ? gSum / wSum : NAN;
  }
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

  if (testRun)
    updateStats(ms, v, a);

  if (a > OVERCURRENT_A)
    emergencyStop(StopReason::Overcurrent);

  // Empty battery while the motor runs
  static uint32_t undervoltSinceMs = 0;
  if (motorIdle() || v >= UNDERVOLT_V)
    undervoltSinceMs = ms;
  else if (ms - undervoltSinceMs >= UNDERVOLT_MS)
    emergencyStop(StopReason::Undervoltage);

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

// ---------- Automatic tests ----------
// Starts the profile in testPts / testCount. Caller has checked that the motor may start.
void beginTest(unsigned long now, const char *name, bool local) {
  testStartMs = now;
  testElapsedS = 0.0f;
  testDurationS = testPts[testCount - 1].t;
  testEnd = static_cast<uint8_t>(TestEnd::None);
  stopReason = static_cast<uint8_t>(StopReason::None);
  testLocal = local;
  webControl = !local;
  stats = TestStats{};
  stats.name = name;
  stats.maxG = stats.effAtMaxG = NAN;
  testRun = true;
  lastDisplayMs = 0; // redraw now
  // Zero the load cell right before the run (profiles start with a few seconds at 0 %).
  if (static_cast<LcState>(lcState.load()) == LcState::Run)
    startLcAverage(LcState::Tare);
  Serial.printf("# TEST start, %s, %u points, %.0f s\n", name, static_cast<unsigned>(testCount),
                static_cast<double>(testDurationS.load()));
}

// Built-in profiles, same shapes as in include/web_page.h. Time in s after the countdown,
// throttle as a fraction of the chosen maximum.
const TestPoint PROFILE_FLIGHT[] = {
    {2, .2f},   {7, .2f},   {10, 1.0f}, {17, 1.0f}, {18, .8f},  {32, .8f}, {34, .55f},
    {57, .55f}, {59, .85f}, {64, .85f}, {66, .55f}, {82, .55f}, {85, .25f}, {95, .25f},
    {97, .35f}, {101, .35f}, {103, .12f}, {105, 0},  {107, 0}};
const TestPoint PROFILE_ENDURANCE[] = {{5, .75f}, {95, .75f}, {97, 0}, {99, 0}};
const TestPoint PROFILE_SHORT[] = {{5, 1.0f}, {10, 1.0f}, {11, 0}, {13, 0}};
const char *const PROFILE_NAMES[] = {"Stufentest", "Flugprofil", "Dauerlauf", "Kurztest"};
constexpr int PROFILE_COUNT = 4;

void buildProfile(int profile, int maxPct) {
  const float m = static_cast<float>(maxPct);
  testCount = 0;
  testPts[testCount++] = {0.0f, 0.0f};
  testPts[testCount++] = {MENU_TEST_LEAD_S, 0.0f};
  if (profile == 0) { // 10 steps: 1 s ramp, 4 s hold
    float t = MENU_TEST_LEAD_S;
    for (int k = 1; k <= 10; ++k) {
      const float pct = m * static_cast<float>(k) / 10.0f;
      testPts[testCount++] = {t + 1.0f, pct};
      testPts[testCount++] = {t + 5.0f, pct};
      t += 5.0f;
    }
    testPts[testCount++] = {t + 2.0f, 0.0f};
    testPts[testCount++] = {t + 4.0f, 0.0f};
    return;
  }
  const TestPoint *pts = PROFILE_SHORT;
  size_t n = std::size(PROFILE_SHORT);
  if (profile == 1) {
    pts = PROFILE_FLIGHT;
    n = std::size(PROFILE_FLIGHT);
  } else if (profile == 2) {
    pts = PROFILE_ENDURANCE;
    n = std::size(PROFILE_ENDURANCE);
  }
  for (size_t i = 0; i < n; ++i)
    testPts[testCount++] = {MENU_TEST_LEAD_S + pts[i].t, pts[i].pct * m};
}

// ---------- Menu ----------
const char *const MENU_ITEMS[] = {"Manuell", "Auto-Test", "Tara"};
constexpr int MENU_COUNT = 3;

void showUi(Ui next, int index = 0) {
  ui = next;
  uiIndex = index;
  lastDisplayMs = 0; // redraw now
}

void showNotice(const char *text) {
  uiNotice = text;
  showUi(Ui::Notice);
}

void startMenuTest(unsigned long now) {
  if (!inaOk) {
    showNotice("INA226 fehlt");
  } else if (busVolts.load() < TEST_MIN_VOLTS) {
    showNotice("Kein Akku erkannt");
  } else if (busVolts.load() < UNDERVOLT_V) {
    showNotice("Akku leer, laden!");
  } else {
    buildProfile(uiProfile, uiMaxPct);
    beginTest(now, PROFILE_NAMES[uiProfile], true);
  }
}

// Encoder turned, motor at standstill.
void uiTurn(int32_t delta) {
  switch (ui) {
  case Ui::Menu:
    uiIndex = constrain(uiIndex + delta, 0, MENU_COUNT - 1);
    break;
  case Ui::Manual:
    setTarget(delta * STEP_PERCENT, false);
    break;
  case Ui::TestList: // last item: back
    uiIndex = constrain(uiIndex + delta, 0, PROFILE_COUNT);
    break;
  case Ui::MaxPct:
    uiMaxPct = constrain(uiMaxPct + delta * MENU_MAX_PCT_STEP, MENU_MAX_PCT_STEP, 100);
    break;
  case Ui::Confirm: // 0 = no, 1 = start
  case Ui::Result:  // two pages
    uiIndex = constrain(uiIndex + delta, 0, 1);
    break;
  default:
    break;
  }
  lastDisplayMs = 0; // redraw now
}

// Encoder button released, motor at standstill.
void uiSelect(unsigned long now) {
  // Pressing the encoder also releases the lock for the browser after a STOP.
  const bool wasStopped = stopReason.exchange(0) != 0;
  switch (ui) {
  case Ui::Menu:
    if (uiIndex == 0) {
      showUi(Ui::Manual);
    } else if (uiIndex == 1) {
      showUi(Ui::TestList);
    } else {
      webTareReq = true; // same path as the web page
      showUi(Ui::Tare);
    }
    break;
  case Ui::Manual:
    if (!wasStopped) // the first press after a stop only acknowledges it
      showUi(Ui::Menu, 0);
    break;
  case Ui::TestList:
    if (uiIndex == PROFILE_COUNT) {
      showUi(Ui::Menu, 1);
    } else {
      uiProfile = uiIndex;
      showUi(Ui::MaxPct);
    }
    break;
  case Ui::MaxPct:
    showUi(Ui::Confirm); // "no" is preselected
    break;
  case Ui::Confirm:
    if (uiIndex == 1)
      startMenuTest(now);
    else
      showUi(Ui::TestList, uiProfile);
    break;
  case Ui::Tare:
    showUi(Ui::Menu, 2);
    break;
  case Ui::Result:
  case Ui::Notice:
    showUi(Ui::Menu, 1);
    break;
  }
  lastDisplayMs = 0; // redraw now
}

// Red button released, motor at standstill.
void uiBack() {
  switch (ui) {
  case Ui::MaxPct:
    showUi(Ui::TestList, uiProfile);
    break;
  case Ui::Confirm:
    showUi(Ui::MaxPct);
    break;
  case Ui::Manual:
  case Ui::Menu:
    showUi(Ui::Menu, 0);
    break;
  case Ui::Tare:
    showUi(Ui::Menu, 2);
    break;
  default:
    showUi(Ui::Menu, 1);
    break;
  }
}

// One of three text rows, optionally highlighted.
void drawRow(int row, const char *text, bool selected = false, int width = 128) {
  const int y = row * 11;
  if (selected) {
    u8g2.drawBox(0, y, width, 10);
    u8g2.setDrawColor(0);
  }
  u8g2.drawUTF8(2, y + 8, text);
  u8g2.setDrawColor(1);
}

void drawResult() {
  char buf[32];
  char g[8] = "--", eff[8] = "--";
  if (uiIndex == 0) {
    if (!isnan(stats.maxG))
      snprintf(g, sizeof(g), "%.0f", static_cast<double>(stats.maxG));
    if (!isnan(stats.effAtMaxG))
      snprintf(eff, sizeof(eff), "%.2f", static_cast<double>(stats.effAtMaxG));
    snprintf(buf, sizeof(buf), "%s %s", stats.name, stats.endText);
    drawRow(0, buf);
    snprintf(buf, sizeof(buf), "%5s g   %5.1f A", g, static_cast<double>(stats.maxA));
    drawRow(1, buf);
    snprintf(buf, sizeof(buf), "%5.0f W   %5s g/W", static_cast<double>(stats.maxW), eff);
    drawRow(2, buf);
  } else {
    snprintf(buf, sizeof(buf), "Min. %.2f V", static_cast<double>(stats.minV));
    drawRow(0, buf);
    snprintf(buf, sizeof(buf), "Verbrauch %.0f mAh", static_cast<double>(stats.mAh));
    drawRow(1, buf);
    drawRow(2, "Drücken: Menü");
  }
}

void drawTare() {
  char buf[32];
  const auto state = static_cast<LcState>(lcState.load());
  const float g = thrustG.load();
  if (state == LcState::Missing)
    snprintf(buf, sizeof(buf), "HX711 fehlt");
  else if (state != LcState::Run)
    snprintf(buf, sizeof(buf), "läuft ...");
  else if (isnan(g))
    snprintf(buf, sizeof(buf), "nicht kalibriert");
  else
    snprintf(buf, sizeof(buf), "Schub %.0f g", static_cast<double>(g));
  drawRow(0, "Tara");
  drawRow(1, buf);
  drawRow(2, "Drücken: Menü");
}

void drawUi() {
  // A running motor always shows the live values, whoever started it.
  if (testRun || !motorIdle() || ui == Ui::Manual) {
    drawMain();
    return;
  }
  char buf[32];
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tf);
  switch (ui) {
  case Ui::Menu:
    for (int i = 0; i < MENU_COUNT; ++i)
      drawRow(i, MENU_ITEMS[i], i == uiIndex, 64);
    if (inaOk) {
      snprintf(buf, sizeof(buf), "%5.1f V", static_cast<double>(busVolts.load()));
      u8g2.drawStr(80, 8, buf);
    }
    if (static_cast<StopReason>(stopReason.load()) == StopReason::Button)
      u8g2.drawStr(80, 19, "Web aus");
    break;
  case Ui::TestList: {
    const int top = constrain(uiIndex - 1, 0, PROFILE_COUNT + 1 - 3);
    for (int i = 0; i < 3; ++i) {
      const int item = top + i;
      drawRow(i, item == PROFILE_COUNT ? "Zurück" : PROFILE_NAMES[item], item == uiIndex);
    }
    break;
  }
  case Ui::MaxPct:
    drawRow(0, PROFILE_NAMES[uiProfile]);
    snprintf(buf, sizeof(buf), "Max. Gas: %d %%", uiMaxPct);
    drawRow(1, buf, true);
    drawRow(2, "Drücken: weiter");
    break;
  case Ui::Confirm:
    drawRow(0, "Propeller frei?");
    drawRow(1, "Nein", uiIndex == 0);
    drawRow(2, "Ja, Test starten", uiIndex == 1);
    break;
  case Ui::Result:
    drawResult();
    break;
  case Ui::Tare:
    drawTare();
    break;
  case Ui::Notice:
    drawRow(0, uiNotice);
    drawRow(2, "Drücken: Menü");
    break;
  default:
    break;
  }
  u8g2.sendBuffer();
}

// Debounced button, reports the release. Acting on the release keeps the press
// that starts a test from stopping it again.
struct Button {
  uint8_t pin;
  bool down = false;
  bool raw = false;
  unsigned long changeMs = 0;

  bool released(unsigned long now) {
    const bool r = digitalRead(pin) == LOW;
    if (r != raw) {
      raw = r;
      changeMs = now;
    }
    if (raw == down || now - changeMs < BUTTON_DEBOUNCE_MS)
      return false;
    down = raw;
    return !down;
  }
};
Button encButton{PIN_ENC_SW};
Button stopButton{PIN_STOP};
bool uiBlocked = false; // after a STOP until both buttons are released for a moment
unsigned long buttonsHeldMs = 0;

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
    reject(409, "Nach dem Not-Aus am Taster erst am Drehregler freigeben (drücken)");
    return;
  }
  if (!inaOk || busVolts.load() < TEST_MIN_VOLTS) {
    reject(409, "Kein Akku erkannt: Akku anstecken, dann neu starten");
    return;
  }
  if (busVolts.load() < UNDERVOLT_V) {
    reject(409, "Akku leer: erst laden");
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
  webPage.replace("__UV__", String(UNDERVOLT_V, 1));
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
  pinMode(PIN_STOP, INPUT_PULLUP);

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
  attachInterrupt(digitalPinToInterrupt(PIN_STOP), stopISR, FALLING);

  Serial.printf("# Reset reason: %s\n", resetReasonName());
  Serial.println("time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A,thrust_g");
  lastRampMs = millis();
  drawUi();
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
  // a button, the encoder button has to be pressed before the browser may start again.
  const int req = webThrottleReq.exchange(-1);
  if (req >= 0 && !(req > 0 && static_cast<StopReason>(stopReason.load()) == StopReason::Button)) {
    endTest(false, "manual throttle"); // moving the slider takes over from a running test
    setTarget(req, true);
  }

  if (webPeakResetReq.exchange(false))
    peakAmps = 0.0f;

  // Stops are handled after any throttle request, so a stop always wins.
  // Running motor or test (also its countdown): both buttons mean STOP.
  // At standstill the red button locks the browser out and goes back in the menu,
  // the encoder button selects.
  const bool stopHeld = digitalRead(PIN_STOP) == LOW;
  const bool anyHeld = stopHeld || digitalRead(PIN_ENC_SW) == LOW;
  const bool isr = stopRequest;
  stopRequest = false;
  if ((testRun || !motorIdle()) && (isr || anyHeld)) {
    emergencyStop(StopReason::Button);
    uiBlocked = true;
    buttonsHeldMs = now;
  } else if (stopHeld) {
    emergencyStop(StopReason::Button);
  }
  if (anyHeld) {
    buttonsHeldMs = now;
    delta = 0; // while a button is held, rotation is ignored
  }
  const bool encReleased = encButton.released(now);
  const bool stopReleased = stopButton.released(now);
  if (uiBlocked) { // the STOP press itself must not operate the menu
    delta = 0;
    if (now - buttonsHeldMs >= UI_BLOCK_AFTER_STOP_MS)
      uiBlocked = false;
  } else if (!testRun && motorIdle()) {
    if (encReleased || stopReleased)
      messageUntilMs = now;
    if (stopReleased)
      uiBack();
    else if (encReleased)
      uiSelect(now);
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
    const bool startOk = !testRun && motorIdle() &&
                         static_cast<StopReason>(stopReason.load()) != StopReason::Button;
    if (startOk) { // never overwrite the profile of a running test
      memcpy(testPts, testReqPts, sizeof(TestPoint) * testReqCount);
      testCount = testReqCount;
    }
    testStartReq = false;
    if (startOk)
      beginTest(now, "Web-Test", false);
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
      webControl = !testLocal; // a test from the menu does not need the browser
    }
  }

  if (delta != 0) {
    if (testRun) {
      // Turning the encoder aborts a test and stops the motor.
      endTest(false, "encoder");
      targetPct = 0;
      webControl = false;
      uiBlocked = true; // further detents of the same movement do nothing
      buttonsHeldMs = now;
    } else if (!motorIdle()) {
      // Local control has priority over the browser.
      ui = Ui::Manual;
      setTarget(targetPct + delta * STEP_PERCENT, false);
    } else {
      messageUntilMs = now;
      uiTurn(delta);
    }
  }

  updateRamp(now);

  serviceLoadCell(now);

  if (inaOk && now - lastMeasureMs >= MEASURE_INTERVAL_MS) {
    lastMeasureMs = now;
    measure();
  }

  // Not while the motor runs: the live values matter more.
  if (!testRun && motorIdle() && showIpReq.exchange(false)) {
    drawMessage(ipText);
    messageUntilMs = now + IP_MESSAGE_MS;
  }

  if (static_cast<int32_t>(now - messageUntilMs) >= 0 &&
      now - lastDisplayMs >= DISPLAY_INTERVAL_MS) {
    lastDisplayMs = now;
    drawUi();
  }
}
