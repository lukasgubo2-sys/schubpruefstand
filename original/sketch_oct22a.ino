#include <U8g2lib.h>

// ---------- Pins ----------
const int PIN_ESC    = 0;    // ESC Signal (weißes Kabel)
const int PIN_ENC_A  = 1;    // Drehgeber A (CLK)
const int PIN_ENC_B  = 2;    // Drehgeber B (DT)
const int PIN_ENC_SW = 3;    // Drehgeber Taster
const int PIN_SDA    = 6;    // OLED SDA
const int PIN_SCL    = 7;    // OLED SCL

// ---------- Einstellungen ----------
const int ESC_MIN_US   = 1000;   // 0 % Gas
const int ESC_MAX_US   = 2000;   // 100 % Gas
const int STEP_PERCENT = 1;      // Prozent pro Raste
const int ARM_TIME_MS  = 3000;   // Wartezeit mit 0 % beim Start

// OLED 0,91" (128x32, SSD1306), Software-I2C: funktioniert auf beliebigen Pins
U8G2_SSD1306_128X32_UNIVISION_F_SW_I2C u8g2(U8G2_R0, PIN_SCL, PIN_SDA, U8X8_PIN_NONE);

// ---------- Drehgeber ----------
volatile int32_t encCount = 0;
volatile uint8_t encState = 0;

void IRAM_ATTR encISR() {
  static const int8_t table[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
  encState = ((encState << 2) | (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B)) & 0x0F;
  encCount += table[encState];
}

int percent = 0;
int32_t lastDetent = 0;

// ---------- ESC ----------
void writeUs(int us) {
  // 50 Hz = 20000 us Periode, 16 Bit Auflösung
  ledcWrite(PIN_ESC, (uint32_t)us * 65535UL / 20000UL);
}

void writeEsc(int pct) {
  writeUs(map(pct, 0, 100, ESC_MIN_US, ESC_MAX_US));
}

// ---------- Anzeige ----------
void drawDisplay(const char* msg = nullptr) {
  u8g2.clearBuffer();
  if (msg) {
    u8g2.setFont(u8g2_font_8x13B_tr);
    u8g2.drawStr(0, 20, msg);
  } else {
    char buf[8];
    snprintf(buf, sizeof(buf), "%d%%", percent);
    u8g2.setFont(u8g2_font_logisoso22_tr);
    u8g2.drawStr(0, 31, buf);
    // Balken rechts
    u8g2.drawFrame(70, 8, 58, 16);
    u8g2.drawBox(72, 10, map(percent, 0, 100, 0, 54), 12);
  }
  u8g2.sendBuffer();
}

// ---------- Kalibrierung ----------
void waitButton() {
  while (digitalRead(PIN_ENC_SW) == LOW) delay(10);   // erst loslassen
  delay(50);
  while (digitalRead(PIN_ENC_SW) == HIGH) delay(10);  // auf Druck warten
  delay(50);
  while (digitalRead(PIN_ENC_SW) == LOW) delay(10);   // wieder loslassen
}

void calibrateEsc() {
  writeUs(ESC_MAX_US);           // Schritt 1: Maximalsignal
  drawDisplay("Akku an!");
  waitButton();                  // nach dem Doppelpiep Taster drücken
  writeUs(ESC_MIN_US);           // Schritt 2: Minimalsignal
  drawDisplay("Min...");
  waitButton();                  // nach dem langen Piep Taster drücken
}

// ---------- Setup ----------
void setup() {
  Serial.begin(115200);

  pinMode(PIN_ENC_A, INPUT_PULLUP);
  pinMode(PIN_ENC_B, INPUT_PULLUP);
  pinMode(PIN_ENC_SW, INPUT_PULLUP);

  u8g2.begin();

  // ESC-Signal starten
  if (!ledcAttach(PIN_ESC, 50, 16)) {
    Serial.println("LEDC Fehler");
  }

  // Taster beim Start gedrückt halten = Kalibriermodus
  if (digitalRead(PIN_ENC_SW) == LOW) {
    calibrateEsc();
  }

  // Normaler Start: immer mit 0 % beginnen
  writeEsc(0);
  drawDisplay("ESC arming...");
  delay(ARM_TIME_MS);

  attachInterrupt(digitalPinToInterrupt(PIN_ENC_A), encISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC_B), encISR, CHANGE);
  drawDisplay();
}

// ---------- Hauptschleife ----------
void loop() {
  // Drehgeber auswerten (4 Zählschritte = 1 Raste)
  noInterrupts();
  int32_t c = encCount;
  interrupts();
  int32_t detent = c / 4;
  int32_t delta = detent - lastDetent;
  lastDetent = detent;

  // Taster: sofort 0 %
  static bool lastBtn = HIGH;
  bool btn = digitalRead(PIN_ENC_SW);
  if (lastBtn == HIGH && btn == LOW) {
    percent = 0;
    delta = 0;
    delay(30);  // Entprellen
    drawDisplay();
  }
  lastBtn = btn;

  if (delta != 0) {
    percent = constrain(percent + delta * STEP_PERCENT, 0, 100);
    drawDisplay();
    Serial.printf("Gas: %d %%\n", percent);
  }

  writeEsc(percent);
}
