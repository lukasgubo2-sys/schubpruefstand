// Thrust test stand: ESC throttle via rotary encoder, OLED display,
// battery current / voltage / power via INA226 and an external 100 A shunt.
// Serial output is CSV for later analysis (thrust per watt etc.).

#include <Arduino.h>
#include <INA226.h>
#include <U8g2lib.h>
#include <Wire.h>

#include "config.h"

namespace {

// OLED 0.91" 128x32 SSD1306 on the hardware I2C bus shared with the INA226.
U8G2_SSD1306_128X32_UNIVISION_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, PIN_SCL, PIN_SDA);
INA226 ina(INA226_ADDR, &Wire);

// ---------- Rotary encoder ----------
volatile int32_t encCount = 0;
volatile uint8_t encState = 0;

int percent = 0;
int32_t lastDetent = 0;

// ---------- Emergency stop (encoder push button) ----------
volatile bool stopRequest = false;
bool stopped = false; // shows "STOP" until the encoder is turned again

// ---------- Measurement ----------
bool inaOk = false;
float busVolts = 0.0f;
float amps = 0.0f;
float watts = 0.0f;
float peakAmps = 0.0f;

unsigned long lastMeasureMs = 0;
unsigned long lastDisplayMs = 0;

void IRAM_ATTR encISR() {
  static const int8_t table[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
  encState = ((encState << 2) | (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B)) & 0x0F;
  encCount += table[encState];
}

// Button press = emergency stop. Bouncing only sets the flag again, which is harmless.
void IRAM_ATTR stopISR() {
  stopRequest = true;
}

// ---------- ESC ----------
void writeUs(int us) {
  // 50 Hz = 20000 us period, 16 bit resolution
  ledcWrite(PIN_ESC, static_cast<uint32_t>(us) * 65535UL / 20000UL);
}

void writeEsc(int pct) {
  writeUs(map(pct, 0, 100, ESC_MIN_US, ESC_MAX_US));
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

  // Left: throttle in percent, or STOP after an emergency stop
  if (stopped)
    snprintf(buf, sizeof(buf), "STOP");
  else
    snprintf(buf, sizeof(buf), "%d%%", percent);
  u8g2.setFont(u8g2_font_logisoso22_tr);
  u8g2.drawStr(0, 31, buf);

  // Right: current, voltage, power
  u8g2.setFont(u8g2_font_6x10_tr);
  if (inaOk) {
    snprintf(buf, sizeof(buf), "%5.1f A", static_cast<double>(amps));
    u8g2.drawStr(74, 9, buf);
    snprintf(buf, sizeof(buf), "%5.2f V", static_cast<double>(busVolts));
    u8g2.drawStr(74, 20, buf);
    snprintf(buf, sizeof(buf), "%5.0f W", static_cast<double>(watts));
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
  busVolts = ina.getBusVoltage();
  amps = ina.getCurrent();
  watts = busVolts * amps;
  // Peak of the magnitude, so a swapped IN+/IN- still shows up.
  if (fabsf(amps) > peakAmps)
    peakAmps = fabsf(amps);

  // CSV: time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A
  Serial.printf("%lu,%d,%.3f,%.2f,%.1f,%.2f\n", millis(), percent, static_cast<double>(busVolts),
                static_cast<double>(amps), static_cast<double>(watts),
                static_cast<double>(peakAmps));
}

} // namespace

void setup() {
  Serial.begin(SERIAL_BAUD);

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
  writeEsc(0);
  drawMessage("ESC arming...");
  inaOk = setupIna();
  delay(ARM_TIME_MS);

  attachInterrupt(digitalPinToInterrupt(PIN_ENC_A), encISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_B), encISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_SW), stopISR, FALLING);

  Serial.println("time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A");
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

  // Emergency stop: button pressed -> 0 % at once. While the button is held,
  // rotation is ignored, so pressing the knob cannot change the throttle.
  if (stopRequest || digitalRead(PIN_ENC_SW) == LOW) {
    stopRequest = false;
    if (percent != 0 || !stopped) {
      percent = 0;
      writeEsc(0);
      stopped = true;
      Serial.println("# STOP");
      lastDisplayMs = 0; // redraw now
    }
    delta = 0;
  }

  if (delta != 0) {
    percent = constrain(percent + delta * STEP_PERCENT, 0, 100);
    stopped = false;
    lastDisplayMs = 0; // redraw now
  }

  writeEsc(percent);

  if (inaOk && now - lastMeasureMs >= MEASURE_INTERVAL_MS) {
    lastMeasureMs = now;
    measure();
  }

  if (now - lastDisplayMs >= DISPLAY_INTERVAL_MS) {
    lastDisplayMs = now;
    drawMain();
  }
}
