#pragma once

#include <Arduino.h>

// Must match monitor_speed in platformio.ini.
constexpr unsigned long SERIAL_BAUD = 115200;

// ---------- Pins (ESP32-C6 SuperMini) ----------
constexpr uint8_t PIN_ESC = 0;    // ESC signal (white wire)
constexpr uint8_t PIN_ENC_A = 1;  // rotary encoder A (CLK)
constexpr uint8_t PIN_ENC_B = 2;  // rotary encoder B (DT)
constexpr uint8_t PIN_ENC_SW = 3; // rotary encoder push button
constexpr uint8_t PIN_SDA = 6;    // I2C bus: OLED (0x3C) + INA226 (0x40)
constexpr uint8_t PIN_SCL = 7;

constexpr uint32_t I2C_CLOCK_HZ = 400000;

// ---------- ESC ----------
constexpr int ESC_MIN_US = 1000; // 0 % throttle
constexpr int ESC_MAX_US = 2000; // 100 % throttle
constexpr int STEP_PERCENT = 1;  // percent per encoder detent
constexpr unsigned long ARM_TIME_MS = 3000;
constexpr unsigned long BUTTON_DEBOUNCE_MS = 30;

// ---------- INA226 with external shunt ----------
// Shunt 100 A / 75 mV -> 0.075 V / 100 A = 0.00075 Ohm.
// The small on-board shunt of the module has been removed.
constexpr uint8_t INA226_ADDR = 0x40;
constexpr float SHUNT_OHM = 0.00075f;
constexpr float SHUNT_MAX_A = 100.0f;

// Timing of measurement + serial log, and of the display.
constexpr unsigned long MEASURE_INTERVAL_MS = 100;
constexpr unsigned long DISPLAY_INTERVAL_MS = 200;
