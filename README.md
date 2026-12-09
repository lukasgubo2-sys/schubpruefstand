# schubpruefstand

Schubprüfstand für den Cirrus: Gas über einen Drehgeber an den ESC, Anzeige auf einem OLED 128×32,
Strom, Spannung und Leistung über einen INA226 mit externem Shunt (100 A / 75 mV = 0,75 mΩ).

Board: `esp32c6` (ESP32-C6 SuperMini)

## Hardware

| Pin | Funktion |
| --- | --- |
| GPIO0 | ESC-Signal (weißes Kabel), 50 Hz, 1000–2000 µs |
| GPIO1 / GPIO2 | Drehgeber A (CLK) / B (DT) |
| GPIO3 | Drehgeber-Taster, gegen GND |
| GPIO6 / GPIO7 | I²C SDA / SCL: OLED 0x3C, INA226 0x40 |

INA226 (CJMCU-226): VCC an 3V3, GND an gemeinsame Masse (Akku-Minus + ESP-GND),
IN+ an die Akku-Seite, IN− an die ESC-Seite des Shunts (Kelvin-Messschrauben), VBUS an IN−.

## Bedienung

- Drehen: Gas in 1-%-Schritten. Taster: sofort 0 %.
- Taster beim Einschalten gedrückt halten: ESC-Kalibrierung (Max, dann Min).
- Serieller Monitor (115200 Baud) gibt CSV aus:
  `time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A`
- Ein negativer Strom bedeutet, dass IN+ und IN− vertauscht sind.

`original/sketch_oct22a.ino` ist der ursprüngliche Arduino-IDE-Sketch vor dem INA226-Umbau.

## Build

```
pio run
pio run -t upload
pio device monitor
```
