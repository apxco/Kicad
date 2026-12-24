// Relais Addierer II - 16 Bit
// Arduino Nano Every + 7x 74HC595 + SSD1306 OLED (128x32, I2C, 0x3C)
//
// Wichtige Erkenntnis aus dem Schaltbild:
//   Die Ketten sind U7 -> U8 (A), U2 -> U3 (B) und U4 -> U6 (Ergebnis E).
//   Das zuerst eingeschobene Bit kommt zuerst am seriellen Ausgang A_Ausg /
//   B_Ausg an und wird vom Relais-Rechenwerk zuerst verarbeitet.
//   Deshalb werden die Werte LSB zuerst (Bit 0 .. Bit 15) eingeschoben,
//   damit der Carry von der niedrigsten zur hoechsten Bitstelle wandert.
//   Die LED-Bezeichnung im Plan entspricht dabei in dieser Reihenfolge:
//   Bit x.8 = LSB, x.7 .. x.1, dann x.16 .. x.9 = MSB (x = A, B, E).
//
// Summ (A7) und Carry (A6) sind direkt mit SER von U4 bzw. U5 verdrahtet;
// der Arduino liest sie nur mit und gibt lediglich die Takte vor.
//
// Ablauf:
//   RUHIG   : Display aus, Ergebnisregister E geloescht; alle 5 s werden
//             A und B langsam mit neuen Zufallszahlen gefuellt (ohne zu rechnen).
//   Tastendruck: Display zeigt "Ok, rechne ich dir aus...", danach laeuft
//             die Berechnung mit den bereits geladenen Werten.
//   FRAGE   : Ergebnis wird mit "War es so ok?" angezeigt, danach wieder RUHIG.

#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// --- OLED (I2C: A4 = SDA, A5 = SCL, 4,7k Pull-ups auf der Platine) ---
#define SCREEN_WIDTH    128
#define SCREEN_HEIGHT   32
#define OLED_RESET      -1
#define SCREEN_ADDRESS  0x3C
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
bool oledOk = false;

// --- Linke Seite (Digitale Pins) ---
// D2 (Pin 5) ist unbeschaltet (NC)
#define SCLR_PIN         3   // D3 (Pin 6)   - MR (active LOW) der A/B-Register
#define EINGANG_B_PIN    4   // D4 (Pin 7)   - Eingang_B (U2.14)
#define EINGANG_A_PIN    5   // D5 (Pin 8)   - Eingang_A (U7.14)
#define RCLK_CARRY_PIN   6   // D6 (Pin 9)   - Latch Carry-Register (U5.12)
#define SRCLK_CARRY_PIN  7   // D7 (Pin 10)  - Clock Carry-Register (U5.11)
#define RCLK_PIN         8   // D8 (Pin 11)  - Latch A/B-Anzeige
#define SCLR_CARRY_PIN   9   // D9 (Pin 12)  - MR (active LOW) Carry-Register (U5.10)
#define SRCLK_PIN        10  // D10 (Pin 13) - Clock A/B-Register

// --- Rechte Seite (Analoge / Digitale Pins) ---
#define SW1_PIN          A0  // A0 (Pin 19)  - Taster gegen GND, externer Pull-up 10k
#define RCLK_E_PIN       A1  // A1 (Pin 20)  - Latch Ergebnisregister (U6/U4)
#define SCLR_E_PIN       A2  // A2 (Pin 21)  - MR (active LOW) Ergebnisregister
#define SRCLK_E_PIN      A3  // A3 (Pin 22)  - Clock Ergebnisregister
// A4 / A5 = I2C fuer das OLED
#define CARRY_PIN        A6  // A6 (Pin 25)  - Carry aus dem Rechenwerk (high-ohmig!)
#define SUMM_PIN         A7  // A7 (Pin 26)  - Summe aus dem Rechenwerk (high-ohmig!)

// --- Einstellungen ---
const uint8_t  ANZAHL_BITS      = 16;
const uint16_t LADE_BIT_MS      = 100;   // Takt pro eingeschobenem Bit (langsam, sichtbar)
const uint8_t  LADE_PAUSE_MS    = 50;    // Wartezeit nach dem Laden der Eingangsregister
const uint8_t  RELAY_SETTLE_MS  = 40;    // Umschaltzeit der Relais pro Rechenbit
const unsigned long DEBOUNCE_MS          = 50;
const unsigned long ZUFALL_INTERVALL_MS  = 10000UL;  // Ruhezustand: alle 5 s neue Zufallszahlen
const unsigned long OK_ANZEIGE_MS        = 1000UL;  // "Ok, rechne ich dir aus..." anzeigen
const unsigned long FRAGE_DAUER_MS       = 10000UL;  // "War es so ok?" anzeigen, dann RUHIG

// --- Hilfsfunktionen fuer 74HC595 ---
static inline void takt(uint8_t pin) {
  digitalWrite(pin, HIGH);
  delayMicroseconds(5);
  digitalWrite(pin, LOW);
}

static inline void latch(uint8_t pin) {
  digitalWrite(pin, LOW);
  delayMicroseconds(5);
  digitalWrite(pin, HIGH);
}

static inline void resetRegister(uint8_t clrPin) {
  digitalWrite(clrPin, LOW);   // MR des 74HC595 ist active LOW
  delayMicroseconds(5);
  digitalWrite(clrPin, HIGH);
}

// --- OLED-Anzeige ---
// status: was gerade passiert, schritt: 1..16 (0 = kein Fortschritt),
// summeDa: Ergebnis(teil) vorhanden, carry: -1 = noch unbekannt, sonst 0/1
void anzeige(uint16_t a, uint16_t b, const __FlashStringHelper *status,
             uint8_t schritt, bool summeDa, uint16_t summe, int8_t carry) {
  if (!oledOk) return;

  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  display.setCursor(0, 0);
  display.print(F("B=")); display.print(b);

  display.setCursor(0, 8);
  display.print(F("A=")); display.print(a);

  display.setCursor(0, 16);
  display.print(status);
  if (schritt > 0) {
    display.print(' ');
    display.print(schritt);
    display.print(F("/16"));
  }

  display.setCursor(0, 24);
  display.print(F("S="));
  if (summeDa) {
    display.print(summe);
    if (carry >= 0) {
      display.print(F(" C="));
      display.print(carry);
    }
  } else {
    display.print(F("..."));
  }

  display.display();
}

void zeigeOkMeldung() {
  if (!oledOk) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println(F("Ok,"));
  display.println(F("rechne ich dir"));
  display.println(F("aus..."));
  display.display();
}

// --- Register laden ---
// A und B sofort (ohne Verzoegerung) mit 16 Bits fuellen, LSB zuerst
void ladeRegisterSchnell(uint16_t a, uint16_t b) {
  resetRegister(SCLR_PIN);
  for (uint8_t n = 0; n < ANZAHL_BITS; n++) {
    digitalWrite(EINGANG_A_PIN, bitRead(a, n));
    digitalWrite(EINGANG_B_PIN, bitRead(b, n));
    takt(SRCLK_PIN);
  }
  digitalWrite(EINGANG_A_PIN, LOW);
  digitalWrite(EINGANG_B_PIN, LOW);
  latch(RCLK_PIN);
}

// --- Rechnen mit den bereits in A/B geladenen Werten ---
// Die Werte werden bitweise durch das Relais-Rechenwerk geschoben und
// das Ergebnis in das Ausgangsregister E uebernommen.
uint16_t rechneGeladen(uint16_t a, uint16_t b, bool *carryOut) {
  resetRegister(SCLR_CARRY_PIN);
  latch(RCLK_CARRY_PIN);         // Carry_Alt = 0 fuer das erste Bit (LSB)
  resetRegister(SCLR_E_PIN);
  latch(RCLK_E_PIN);             // altes Ergebnis in der Anzeige loeschen

  delay(LADE_PAUSE_MS);          // kurze Wartezeit, bis die Relais stabil sind

  uint16_t ergebnis = 0;

  for (uint8_t n = 0; n < ANZAHL_BITS; n++) {
    delay(RELAY_SETTLE_MS);      // A_Ausg / B_Ausg / Carry_Alt sind jetzt stabil

    bool summ  = digitalRead(SUMM_PIN);
    bool carry = digitalRead(CARRY_PIN);
    if (summ) bitSet(ergebnis, n);

    // Summ und Carry sind fest mit U4.14 bzw. U5.14 verdrahtet:
    // Ergebnisbit takten und in das Ausgangsregister uebernehmen
    takt(SRCLK_E_PIN);
    latch(RCLK_E_PIN);

    if (n == ANZAHL_BITS - 1) {
      *carryOut = carry;         // Ueberlauf nach dem MSB
      // Letztes Bit auf A_Ausg/B_Ausg und Carry_Alt stehen lassen:
      // dadurch bleibt am Ausgang Carry der Ueberlauf liegen und die
      // Carry-LED leuchtet im Endergebnis, falls ein Ueberlauf auftrat.
      break;
    }

    takt(SRCLK_CARRY_PIN);
    latch(RCLK_CARRY_PIN);       // neuer Carry_Alt fuer das naechste Bit

    // naechstes Bitpaar aus A/B an das Rechenwerk schieben
    takt(SRCLK_PIN);

    anzeige(a, b, F("Rechne"), n + 1, true, ergebnis, -1);
  }

  latch(RCLK_E_PIN);             // Endergebnis im Ausgangsregister anzeigen
  return ergebnis;
}

// --- Taster mit Flankenerkennung und Debounce ---
bool letzteLesung = HIGH;
bool tasterStatus = HIGH;
unsigned long letzteAenderung = 0;

// --- Ruhezustand (Schlaf) / Frage ---
enum Betriebszustand { RUHIG, FRAGE };
Betriebszustand zustand = RUHIG;
unsigned long zustandSeit = 0;

uint16_t wertA = 0;
uint16_t wertB = 0;

// Langsames Fuellen der Register im Ruhezustand (nicht blockierend)
bool ladeAktiv = false;
uint8_t ladeBit = 0;
unsigned long letzterLadeTakt = 0;
unsigned long letzterZufall = 0;

// Neue Zufallszahlen erzeugen und langsames Einfuellen starten
void zufallLadenStart() {
  wertA = (uint16_t)random(0, 65536L);
  wertB = (uint16_t)random(0, 65536L);

  Serial.print(F("Ruhezustand: neue Zufallszahlen A=")); Serial.print(wertA);
  Serial.print(F(" B=")); Serial.println(wertB);

  resetRegister(SCLR_PIN);
  ladeBit = 0;
  ladeAktiv = true;
  letzterLadeTakt = millis();
}

void setup() {
  pinMode(EINGANG_A_PIN, OUTPUT);
  pinMode(EINGANG_B_PIN, OUTPUT);
  pinMode(SRCLK_PIN, OUTPUT);
  pinMode(RCLK_PIN, OUTPUT);
  pinMode(SCLR_PIN, OUTPUT);
  pinMode(SRCLK_CARRY_PIN, OUTPUT);
  pinMode(RCLK_CARRY_PIN, OUTPUT);
  pinMode(SCLR_CARRY_PIN, OUTPUT);
  pinMode(SRCLK_E_PIN, OUTPUT);
  pinMode(RCLK_E_PIN, OUTPUT);
  pinMode(SCLR_E_PIN, OUTPUT);

  pinMode(SW1_PIN, INPUT);       // externer Pull-up 10k, gedrueckt = LOW
  pinMode(CARRY_PIN, INPUT);     // hochohmig, da direkt an U5.SER
  pinMode(SUMM_PIN, INPUT);      // hochohmig, da direkt an U4.SER

  digitalWrite(EINGANG_A_PIN, LOW);
  digitalWrite(EINGANG_B_PIN, LOW);
  digitalWrite(SRCLK_PIN, LOW);
  digitalWrite(RCLK_PIN, LOW);
  digitalWrite(SRCLK_CARRY_PIN, LOW);
  digitalWrite(RCLK_CARRY_PIN, LOW);
  digitalWrite(SRCLK_E_PIN, LOW);
  digitalWrite(RCLK_E_PIN, LOW);

  resetRegister(SCLR_PIN);
  resetRegister(SCLR_CARRY_PIN);
  latch(RCLK_CARRY_PIN);
  resetRegister(SCLR_E_PIN);
  latch(RCLK_E_PIN);

  Serial.begin(115200);

  // OLED initialisieren (I2C auf A4/A5) und im Ruhezustand ausschalten
  delay(50);
  oledOk = display.begin(SSD1306_SWITCHCAPVCC, SCREEN_ADDRESS);
  if (oledOk) {
    Wire.setClock(400000);
    display.ssd1306_command(SSD1306_DISPLAYOFF);
  } else {
    Serial.println(F("SSD1306 nicht gefunden - laeuft ohne Display"));
  }

  randomSeed(micros());

  zustand = RUHIG;
  zustandSeit = millis();
  letzterZufall = zustandSeit;
  zufallLadenStart();            // erstes Zufallspaar sofort langsam einfuellen

  Serial.println(F("Relais-Addierer II im Ruhezustand - SW1 druecken"));
}

void loop() {
  bool lesung = digitalRead(SW1_PIN);

  if (lesung != letzteLesung) {
    letzteLesung = lesung;
    letzteAenderung = millis();
  }

  if ((millis() - letzteAenderung) >= DEBOUNCE_MS && lesung != tasterStatus) {
    tasterStatus = lesung;

    if (tasterStatus == LOW) {   // fallende Flanke: Taster gedrueckt
      if (zustand == RUHIG) {
        // Laufendes langsames Laden sofort verfestigen, dann Display an
        ladeAktiv = false;
        ladeRegisterSchnell(wertA, wertB);
        if (oledOk) display.ssd1306_command(SSD1306_DISPLAYON);
      } else {
        // Aus der Frage heraus neu starten: frische Zufallszahlen laden
        wertA = (uint16_t)random(0, 65536L);
        wertB = (uint16_t)random(0, 65536L);
        ladeRegisterSchnell(wertA, wertB);
      }

      // Kurze Meldung, dann Berechnung starten
      zeigeOkMeldung();
      delay(OK_ANZEIGE_MS);

      bool carryOut = false;
      uint16_t ergebnis = rechneGeladen(wertA, wertB, &carryOut);

      Serial.print(F("A="));   Serial.print(wertA);
      Serial.print(F(" B="));  Serial.print(wertB);
      Serial.print(F(" -> ")); Serial.print(ergebnis);
      Serial.print(F(" erwartet ")); Serial.print((uint32_t)wertA + wertB);
      Serial.print(F(" Carry=")); Serial.println(carryOut ? 1 : 0);

      // Ergebnis anzeigen und fragen, ob es so ok war
      anzeige(wertA, wertB, F("So, zufrieden?"), 0, true, ergebnis, carryOut ? 1 : 0);

      zustand = FRAGE;
      zustandSeit = millis();
    }
  }

  unsigned long jetzt = millis();

  if (zustand == FRAGE) {
    // Nach der Frage wieder in den Ruhezustand
    if (jetzt - zustandSeit >= FRAGE_DAUER_MS) {
      if (oledOk) display.ssd1306_command(SSD1306_DISPLAYOFF);
      resetRegister(SCLR_E_PIN);
      latch(RCLK_E_PIN);           // Ergebnisregister E loeschen (LEDs aus)
      zustand = RUHIG;
      zustandSeit = jetzt;
      letzterZufall = jetzt;
      zufallLadenStart();
    }
  } else {
    // Ruhezustand: alle 5 s neue Zufallszahlen, langsam Bit fuer Bit in A/B
    if (!ladeAktiv && (jetzt - letzterZufall >= ZUFALL_INTERVALL_MS)) {
      letzterZufall = jetzt;
      zufallLadenStart();
    }

    if (ladeAktiv && (jetzt - letzterLadeTakt >= LADE_BIT_MS)) {
      letzterLadeTakt = jetzt;

      digitalWrite(EINGANG_A_PIN, bitRead(wertA, ladeBit));
      digitalWrite(EINGANG_B_PIN, bitRead(wertB, ladeBit));
      takt(SRCLK_PIN);
      latch(RCLK_PIN);

      ladeBit++;
      if (ladeBit >= ANZAHL_BITS) {
        digitalWrite(EINGANG_A_PIN, LOW);
        digitalWrite(EINGANG_B_PIN, LOW);
        latch(RCLK_PIN);
        ladeAktiv = false;
        Serial.println(F("Zufallswerte in A/B geladen"));
      }
    }
  }
}
