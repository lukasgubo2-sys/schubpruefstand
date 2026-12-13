# schubpruefstand

Schubprüfstand für RC-Antriebe: Gas über einen Drehgeber oder den Browser an den ESC, Anzeige auf einem OLED 128×32,
Strom, Spannung und Leistung über einen INA226 mit externem Shunt (100 A / 75 mV = 0,75 mΩ).
Weboberfläche mit Live-Werten, Diagrammen, CSV-Aufzeichnung und automatischen Testabläufen.

> **Achtung:** Ein Propeller an einem Brushless-Motor kann schwere Verletzungen verursachen.
> Prüfstand fest montieren, Propeller abdecken, nie in die Propellerebene greifen,
> Motortests ohne Propeller machen und am Propeller nur mit abgestecktem Akku arbeiten.
> Die Sicherheitsfunktionen der Software ersetzen keinen mechanischen Schutz. Nutzung auf eigene Gefahr.

Board: `esp32c6` (ESP32-C6 SuperMini), PlatformIO, Arduino-Framework.

Getesteter Antrieb: SURPASS HOBBY C3536 1300 KV, Hobbywing Skywalker V2 50 A, 4S 2200 mAh.

## Hardware

Steckerbelegung zum Löten: [KLEMMENPLAN.md](KLEMMENPLAN.md)

| Pin | Funktion |
| --- | --- |
| GPIO0 | ESC-Signal (weißes Kabel), 50 Hz, 1000–2000 µs |
| GPIO1 / GPIO2 | Drehgeber S1 (A) / S2 (B) |
| GPIO3 | Drehgeber-Taster KEY, gegen GND |
| GPIO6 / GPIO7 | I²C SDA / SCL: OLED 0x3C, INA226 0x40 |
| GPIO19 | roter STOP-Taster, gegen GND |
| GPIO20 / GPIO14 | HX711 DT / SCK (Wägezelle 5 kg) |

HX711: VCC an 3V3, GND an GND. Wägezelle an den HX711: Rot E+, Schwarz E−, Weiß A−, Grün A+.
Das Modul liefert ab Werk 10 Werte/s (RATE an GND); das reicht, weil auch der INA226 10-mal pro Sekunde gelesen wird.

Wägezelle kalibrieren (Weboberfläche, Bereich „Wägezelle“, nur bei stehendem Motor):
ohne Last „Tara“, dann ein bekanntes Gewicht in Schubrichtung anhängen, Gewicht eintragen, „kalibrieren“.
Der Faktor wird im ESP gespeichert (NVS). Die Tara macht der ESP bei jedem Start und vor jedem automatischen Test selbst,
die Weboberfläche zusätzlich beim Start einer Aufzeichnung (nur bei stehendem Motor).
Der Nullpunkt hängt von der Einbaulage ab (Eigengewicht der Zelle), deshalb im eingebauten Zustand tarieren.
Über 5000 g Schub stoppt der Motor (Display `LAST`).

INA226 (CJMCU-226): VCC an 3V3, GND an gemeinsame Masse (Akku-Minus + ESP-GND),
IN+ an die Akku-Seite, IN− an die ESC-Seite des Shunts (Kelvin-Messschrauben), VBUS an IN−.

## Bedienung

| Bedienung | Motor steht | Motor oder Test läuft |
| --- | --- | --- |
| Drehen | im Menü blättern, unter „Manuell“ Gas geben | Gas in 1-%-Schritten; ein Test bricht ab, Motor aus |
| Drehregler drücken | auswählen, nach einem STOP quittieren | STOP |
| Roter Taster | zurück, sperrt die Browser-Steuerung | STOP |

Nach dem Einschalten steht das Menü auf dem Display: `Manuell`, `Auto-Test`, `Tara`. Gas gibt der Drehregler nur unter
`Manuell`. Dort führt bei 0 % ein Druck zurück ins Menü. Alles geht auch ohne den roten Taster.

- `Auto-Test` läuft ohne Browser: Ablauf wählen, Höchstgas einstellen (Vorgabe 60 %), „Ja, Test starten“. Nach 5 s Countdown
  mit Tara läuft der Motor an. Abläufe: Stufentest, Flugprofil und Dauerlauf wie auf der Webseite, dazu ein
  Kurztest (5 s hochfahren, 5 s Höchstgas).
- Ergebnis auf zwei Seiten (drehen): höchster Schub (Mittel über 0,5 s) mit g/W an dieser Stelle, höchster Strom, höchste
  Leistung, niedrigste Spannung, Verbrauch in mAh. Die ganze Messkurve gibt es über USB oder als Aufzeichnung im Browser.
- `Web aus` im Menü: Der Browser kann keinen Motor starten, bis der Drehregler gedrückt wird.
- Drehregler beim Einschalten gedrückt halten: ESC-Kalibrierung (Max, dann Min).
- Serieller Monitor (115200 Baud) gibt CSV aus:
  `time_ms,throttle_pct,voltage_V,current_A,power_W,peak_A,thrust_g`, Stopps als Zeile `# STOP <Grund>`,
  automatische Tests als `# TEST start …`, `# TEST done` bzw. `# TEST aborted: <Grund>`.
- Ein negativer Strom bedeutet, dass IN+ und IN− vertauscht sind.

## Sicherheit

Werte in `include/config.h`.

- Rampe: Das Gas steigt höchstens 20 %/s, egal wie schnell gedreht wird. Runter geht es sofort.
- Unterspannung: Liegt der Akku bei laufendem Motor 2 s lang unter 13,2 V (4S, im Schnitt 3,3 V pro Zelle), stoppt der
  Motor, Display `AKKU`. Unter 13,2 V startet auch kein automatischer Test. Eine einzelne schwache Zelle erkennt das nicht,
  dafür einen LiPo-Checker am Balancer-Stecker nutzen. Für andere Zellenzahlen `BATTERY_CELLS` anpassen.
- Überstrom: Über 40 A stoppt der Motor, Display `IMAX`.
- Browser-Steuerung: Fragt die Seite 1,5 s lang nicht mehr nach (Tab zu, WLAN weg), stoppt der Motor, Display `WLAN`.

## Weboberfläche

1. `include/secrets.h.example` nach `include/secrets.h` kopieren und WLAN-Name und Passwort eintragen
   (die Datei ist in `.gitignore`). Ohne `secrets.h` läuft der Prüfstand ohne WLAN.
2. Nach dem Verbinden zeigt das OLED kurz die IP-Adresse, der serielle Monitor ebenfalls.
3. Im Browser `http://<IP>/` oder `http://schubpruefstand.local/` öffnen.

Die Seite zeigt Gas, Schub, Strom, Spannung und Leistung live und als Verlauf der letzten 60 s
(untereinander mit gemeinsamer Zeitachse), dazu eine umschaltbare Kennlinie.
Gas per Schieberegler, STOP per Knopf, Leertaste oder Esc.
Drehgeber und Browser steuern gleichberechtigt, die letzte Eingabe zählt. Nach einem STOP am Prüfstand
muss der Drehregler gedrückt werden, bevor der Browser wieder starten kann.

Aufzeichnung: „Aufzeichnung starten“ leert die Diagramme und setzt die Stromspitze zurück, „beenden“ hält an,
danach „CSV herunterladen“ (Semikolon, Dezimalkomma, für Excel). Die Daten liegen nur im Browser, bis sie
heruntergeladen sind. Spalten: `Zeit_s;Testzeit_s;Gas_Ist_%;Gas_Soll_%;Spannung_V;Strom_A;Leistung_W;Schub_g;Effizienz_g_W;Steuerung;Stopp;Ereignis`
(`Testzeit_s` nur während eines automatischen Tests).
Der ESP misst 10-mal pro Sekunde und hält die letzten 6,4 s in einem Puffer (`/data?since=<seq>`). Die Seite holt
bei jeder Abfrage alle neuen Messungen ab, so fehlen auch bei langsamem WLAN keine Punkte. `Zeit_s` ist die
Messzeit des ESP. Reißt die Verbindung länger ab, steht in `Ereignis` „Lücke: N Messpunkte fehlen“.
`Steuerung` ist `Drehgeber`, `Browser` oder `Automatik`.
Nach dem Aufspielen neuer Firmware meldet eine noch offene Seite oben „bitte Seite neu laden“.
Die Kennlinie lässt sich umschalten: Schub über Gas, Schub über Leistung, Effizienz (g/W) über Schub, Strom über Gas.

### Automatischer Test

Profil und Höchstgas wählen, optional den Propeller eintragen, „Test starten“, Sicherheitsabfrage bestätigen.
Der Ablauf (Stützpunkte Zeit/Gas) läuft auf dem ESP: 3 s Countdown mit Tara, dann fährt der Motor das Profil
ab, Rampenbegrenzung und alle Stopps gelten weiter. Die Aufzeichnung startet und endet automatisch, am Ende wird
die CSV heruntergeladen und das Ergebnis angezeigt: Verlauf des ganzen Tests, Mittelwerte je Abschnitt,
Höchstwerte, Verbrauch in mAh/Wh.

- **Stufentest**: 10 Stufen bis zum Höchstgas, je 4 s halten, ausgewertet die letzten 2 s. Abgeschlossene
  Stufentests landen im Propellervergleich (im Browser gespeichert).
- **Flugprofil**: Rollen, Start, Steigflug, Reiseflug, Manöver, Sinkflug, Landeanflug (110 s), mit
  Flugzeit-Schätzung für 2200 mAh bei 80 % Nutzung.
- **Dauerlauf**: 90 s bei 75 % des Höchstgases, vergleicht Anfang, Mitte und Ende.

Abbruch durch STOP, Leertaste, Esc, Taster, Drehen am Drehgeber, Gas im Browser oder jede Schutzabschaltung.
Ohne Akku (unter 9 V) startet kein Test, und wird der Akku während eines Tests abgesteckt, bricht der Test ab.
Sonst würde der Motor beim Wiedereinstecken mitten im Ablauf anlaufen.
Die Seite muss offen bleiben (Verbindungsüberwachung). Dateiname: `schub_<Propeller>_<Profil>_<Datum>.csv`,
bei Abbruch mit `_abgebrochen`.

`original/sketch_oct22a.ino` ist der ursprüngliche Arduino-IDE-Sketch vor dem INA226-Umbau.

## Build

```
pio run
pio run -t upload
pio device monitor
```
