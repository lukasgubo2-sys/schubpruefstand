#pragma once

#include <Arduino.h>

// Must match monitor_speed in platformio.ini.
constexpr unsigned long SERIAL_BAUD = 115200;

// ---------- Pins (ESP32-C6 SuperMini) ----------
constexpr uint8_t PIN_ESC = 0;    // ESC signal (white wire)
constexpr uint8_t PIN_ENC_A = 1;  // rotary encoder A (S1)
constexpr uint8_t PIN_ENC_B = 2;  // rotary encoder B (S2)
constexpr uint8_t PIN_ENC_SW = 3; // rotary encoder push button (KEY)
constexpr uint8_t PIN_STOP = 19;  // red STOP / back button to GND
constexpr uint8_t PIN_SDA = 6;    // I2C bus: OLED (0x3C) + INA226 (0x40)
constexpr uint8_t PIN_SCL = 7;

constexpr uint8_t PIN_HX_DOUT = 20; // HX711 DT (data out of the HX711)
constexpr uint8_t PIN_HX_SCK = 14;  // HX711 SCK (clock from the ESP); 21 is only an inner pad

constexpr uint32_t I2C_CLOCK_HZ = 400000;

// ---------- ESC ----------
constexpr int ESC_MIN_US = 1000; // 0 % throttle
constexpr int ESC_MAX_US = 2000; // 100 % throttle
constexpr int STEP_PERCENT = 1;  // percent per encoder detent
constexpr unsigned long ARM_TIME_MS = 3000;

// ---------- INA226 with external shunt ----------
// Shunt 100 A / 75 mV -> 0.075 V / 100 A = 0.00075 Ohm.
// The small on-board shunt of the module has been removed.
constexpr uint8_t INA226_ADDR = 0x40;
constexpr float SHUNT_OHM = 0.00075f;
constexpr float SHUNT_MAX_A = 100.0f;

// ---------- Load cell (5 kg bar) with HX711 ----------
// The HX711 module delivers 10 values/s (RATE pin low, default) or 80/s.
constexpr float LOADCELL_CAPACITY_G = 5000.0f;
constexpr float LOADCELL_STOP_G = LOADCELL_CAPACITY_G; // stop the motor above this thrust
constexpr uint8_t LOADCELL_AVG_SAMPLES = 10;           // values averaged for tare / calibration
constexpr float LOADCELL_CAL_MIN_G = 50.0f;            // smallest accepted calibration weight
constexpr unsigned long LOADCELL_TIMEOUT_MS = 1000;    // no value for this long = HX711 missing

// ---------- Automatic test (throttle profile sent by the web page) ----------
constexpr size_t TEST_MAX_POINTS = 64;        // keyframes per profile
constexpr float TEST_MAX_DURATION_S = 600.0f; // longest accepted profile
// Below this the battery counts as unplugged: no test start, a running test is aborted.
// Otherwise plugging the battery in mid-test would start the motor while hands are at the stand.
constexpr float TEST_MIN_VOLTS = 9.0f;
constexpr uint8_t TEST_LOW_VOLT_SAMPLES = 3; // consecutive measurements below TEST_MIN_VOLTS

// ---------- Menu on the OLED ----------
constexpr float MENU_TEST_LEAD_S = 5.0f;      // countdown before a test from the menu starts the motor
constexpr int MENU_MAX_PCT_DEFAULT = 60;      // throttle limit of a test, preselected after power-up
constexpr int MENU_MAX_PCT_STEP = 5;          // percent per detent when choosing the limit
constexpr size_t STATS_AVG_SAMPLES = 5;       // 0.5 s average for the highest thrust
constexpr unsigned long BUTTON_DEBOUNCE_MS = 30;
constexpr unsigned long UI_BLOCK_AFTER_STOP_MS = 300; // ignore the menu this long after a STOP press

// ---------- Safety ----------
// Throttle may rise at most this fast; lowering is always immediate.
constexpr float RAMP_UP_PCT_PER_S = 20.0f;
// Measured battery current above this triggers an emergency stop (ESC is rated 50 A).
constexpr float OVERCURRENT_A = 40.0f;
// Empty battery: stop when the voltage stays below this for UNDERVOLT_MS while the motor runs.
// Average per cell, a single weak cell is not detected. Set for a 4S LiPo.
constexpr int BATTERY_CELLS = 4;
constexpr float UNDERVOLT_V = BATTERY_CELLS * 3.3f; // 13.2 V
constexpr unsigned long UNDERVOLT_MS = 2000;        // ignores short dips when accelerating
// When the browser controls the throttle and stops polling for this long: stop.
constexpr unsigned long WEB_TIMEOUT_MS = 1500;

// ---------- Web interface ----------
// WiFi credentials come from include/secrets.h (not in git, see secrets.h.example).
constexpr uint16_t HTTP_PORT = 80;
constexpr const char *MDNS_NAME = "schubpruefstand"; // http://schubpruefstand.local/
constexpr unsigned long IP_MESSAGE_MS = 4000;        // show the IP on the OLED this long

// Timing of measurement + serial log, and of the display.
constexpr unsigned long MEASURE_INTERVAL_MS = 100;
// Recent measurements kept for the browser, so a late poll still gets every sample.
constexpr size_t SAMPLE_BUFFER_SIZE = 64;   // 6.4 s at 10 measurements/s
constexpr size_t SAMPLES_PER_RESPONSE = 40; // the browser catches up over several polls
constexpr unsigned long DISPLAY_INTERVAL_MS = 200;
