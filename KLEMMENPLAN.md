# Klemmenplan Schubprüfstand

Board: ESP32-C6 SuperMini, Versorgung über das 5-V-BEC des ESC (Schalter S1 an) oder über USB (S1 aus).
**Nie beides gleichzeitig.** Alle Module laufen mit **3,3 V**.
Die Pins stehen im Code in [include/config.h](include/config.h).

Die Pin-Reihenfolge ist je nach Modul verschieden: Maßgebend ist der Aufdruck auf dem Modul,
nicht die Reihenfolge in den Tabellen.

## Module → ESP

### X1: Drehregler (5 Pin)

| Modul | ESP |
| --- | --- |
| CLK | GPIO 1 |
| DT | GPIO 2 |
| SW | GPIO 3 |
| + | 3V3 (nicht 5V, das schadet den GPIOs) |
| GND | GND |

### X2: Display, OLED 128×32 (4 Pin)

| Modul | ESP |
| --- | --- |
| VCC | 3V3 |
| GND | GND |
| SDA | GPIO 6 |
| SCL | GPIO 7 |

### X3: INA226 (4 Pin)

| Modul | ESP |
| --- | --- |
| VCC | 3V3 |
| GND | GND |
| SDA | GPIO 6 |
| SCL | GPIO 7 |

Nicht über die Platine:

| Modul | Geht an |
| --- | --- |
| IN+ | kleine Messschraube am Shunt, Akku-Seite |
| IN− | kleine Messschraube am Shunt, ESC-Seite |
| VBS | Brücke zu IN− direkt am Modul |
| ALE | bleibt frei |

### X4: Wägezelle / HX711 (4 Pin)

| Modul | ESP |
| --- | --- |
| VCC | 3V3 |
| GND | GND |
| DT | GPIO 20 |
| SCK | GPIO 14 |

Wägezelle am HX711 (übliche Farben): Rot E+, Schwarz E−, Weiß A−, Grün A+.

### X5: ESC (3 Pin)

| ESC-Kabel | ESP |
| --- | --- |
| Signal (weiß) | GPIO 0 |
| Masse (schwarz/braun) | GND |
| Rot (5-V-Ausgang des ESC) | über Schalter S1 an 5V (nie an 3V3) |

Die ESC-Masse verbindet ESP und INA226 mit Akku-Minus und muss angeschlossen sein.

### S1: Schalter in der 5-V-Leitung

Ein-/Ausschalter (oder Steckbrücke) zwischen X5 Rot und dem 5V-Pin des ESP.

| S1 | Versorgung | Wofür |
| --- | --- | --- |
| an | Akku über das BEC, USB **abgesteckt** | normaler Betrieb |
| aus | USB | Programmieren, serieller Monitor, ESC-Kalibrierung |

S1 trennt, weil nicht gesichert ist, dass der 5V-Pin auf dem SuperMini vom USB-Anschluss entkoppelt ist.
Sonst könnte das BEC in den PC zurückspeisen.

### X6: roter STOP-Taster (2 Pin)

| Taster | ESP |
| --- | --- |
| Kontakt 1 | GPIO 19 |
| Kontakt 2 | GND |

Schließer (verbindet nur beim Drücken), Polung egal. Kein Widerstand und kein 3V3 nötig, der ESP zieht den
Pin intern auf 3,3 V.

## ESP → Module

| ESP-Pin | Geht an |
| --- | --- |
| 3V3 | X1 +, X2 VCC, X3 VCC, X4 VCC |
| GND | X1, X2, X3, X4, X5, X6 (jeweils GND) |
| GPIO 0 | X5 Signal |
| GPIO 1 | X1 CLK |
| GPIO 2 | X1 DT |
| GPIO 3 | X1 SW |
| GPIO 6 | X2 SDA und X3 SDA |
| GPIO 7 | X2 SCL und X3 SCL |
| GPIO 14 | X4 SCK |
| GPIO 19 | X6 STOP-Taster |
| GPIO 20 | X4 DT |
| 5V | X5 Rot über Schalter S1 |

## Leistungsteil (dicke Kabel, nicht über die Platine)

```
Akku+ ──[dicke Schraube] SHUNT 100 A / 75 mV [dicke Schraube]── ESC+
Akku− ───────────────────────────────────────────────────────── ESC−
```

## Prüfen vor dem ersten Einschalten

1. Ohne Module, USB und Akku: Weder zwischen 3V3 und GND noch zwischen 5V und GND darf es dauerhaft piepen.
2. S1 aus, nur USB anstecken: An X1 bis X4 müssen zwischen Plus und GND 3,3 V anliegen. USB abziehen.
3. Propeller ab, S1 aus, Akku anstecken: An X5 müssen zwischen Rot und Masse etwa 5 V anliegen. Akku abziehen.
4. Erst dann die Module aufstecken und S1 einschalten.
