/*
 * mega_test.ino — тестовая прошивка блока «Мозги» (коммутатор 6×24) v0.3
 * ---------------------------------------------------------------
 * Назначение: первичная проверка железа
 *   1. LCD 1602 I2C (0x27, D20/D21)      — вывод "TEST"
 *   2. Входы диапазонов A8–A13 (PC817)   — состояние линий, активная = LOW
 *   3. Ethernet W5500 (ICSP, CS=D10)     — статус инициализации
 *   4. Реле 1–24 на D22–D45 (акт. LOW)   — последовательное прокликивание
 *   5. Банк A0–A7 (плата №2, кан. 9–16)  — последовательное прокликивание
 *
 * Плата:     Arduino Mega 2560 + W5500 Ethernet Shield
 * Библиотеки: LiquidCrystal_I2C, Ethernet (v2, поддерживает W5500), SPI, Wire
 *
 * Для «Мозги Б»: сменить IP на 192.168.0.11 и последний байт MAC.
 */

#include <Wire.h>
#include <SPI.h>
#include <Ethernet.h>
#include <LiquidCrystal_I2C.h>

// ------------------------- ПИНЫ -------------------------

// Входы диапазонов от контроллера 6×2 через PC817 (активный уровень LOW)
// ПОДТВЕРЖДЕНО: A8–A13
const uint8_t  BAND_PINS[6]  = {A8, A9, A10, A11, A12, A13};
const char*    BAND_NAMES[6] = {"160m", "80m", "40m", "20m", "15m", "10m"};
const uint8_t  BAND_COUNT    = 6;

// Реле: 2 платы × 16 каналов, используем 24 канала (активный уровень LOW)
//   Реле 1–16  → плата №1: D22–D37 (160м/80м/40м/20м × ABCD)
//   Реле 17–24 → плата №2 каналы 1–8: D38–D45 (15м/10м × ABCD)
//   D50–D53 заняты SPI шилда — не используются
const uint8_t  RELAY_PIN_START = 22;   // Реле 1 = D22
const uint8_t  RELAY_COUNT     = 24;   // Реле 24 = D45

// Банк внешних пинов: плата №2, каналы 9–16 → A0–A7 (активный LOW)
const uint8_t  BANK_PIN_START  = A0;   // Банк 1 = A0
const uint8_t  BANK_COUNT      = 8;    // Банк 8 = A7

// LCD 1602 I2C
const uint8_t  LCD_ADDR = 0x27;        // если экран молчит — попробовать 0x3F

// Ethernet W5500 (SPI через ICSP: цепи D50–D53; CS = D10; SD-CS = D4 не трогаем)
const uint8_t  ETH_CS_PIN = 10;
byte           MAC[] = {0xDE, 0xAD, 0xBE, 0xEF, 0xFE, 0xED};  // Б: ...0xEE
IPAddress      IP(192, 168, 0, 10);                           // Б: .11

// ------------------------- ГЛОБАЛЬНОЕ -------------------------

LiquidCrystal_I2C lcd(LCD_ADDR, 16, 2);

bool netChipOk = false;
bool netLinkOk = false;

// ------------------------- УТИЛИТЫ -------------------------

// Печать строки на LCD с паддингом до 16 символов
void lcdLine(uint8_t row, const char* text) {
  lcd.setCursor(0, row);
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16s", text);
  lcd.print(buf);
}

// Число активных входных линий (LOW = активна), lastActive — индекс последней
uint8_t activeLines(int& lastActive) {
  uint8_t count = 0;
  lastActive = -1;
  for (uint8_t i = 0; i < BAND_COUNT; i++) {
    if (digitalRead(BAND_PINS[i]) == LOW) {
      count++;
      lastActive = i;
    }
  }
  return count;
}

// ------------------------- ТЕСТ РЕЛЕ -------------------------

void clickPin(uint8_t pin, const char* name) {
  char msg[17];
  snprintf(msg, sizeof(msg), "%s -> ON", name);
  lcdLine(1, msg);
  Serial.println(msg);

  digitalWrite(pin, LOW);          // реле ВКЛ (активный LOW)
  delay(350);

  snprintf(msg, sizeof(msg), "%s -> OK", name);
  lcdLine(1, msg);
  Serial.println(msg);

  digitalWrite(pin, HIGH);         // реле ВЫКЛ
  delay(150);
}

void relayTest() {
  char name[10];
  lcdLine(0, "RELE TEST 1-24");
  for (uint8_t i = 0; i < RELAY_COUNT; i++) {
    snprintf(name, sizeof(name), "RELE %02u", i + 1);
    clickPin(RELAY_PIN_START + i, name);
  }
  lcdLine(0, "BANK TEST 1-8");
  for (uint8_t i = 0; i < BANK_COUNT; i++) {
    snprintf(name, sizeof(name), "BANK %u", i + 1);
    clickPin(BANK_PIN_START + i, name);
  }
  lcdLine(0, "RELE+BANK TEST");
  lcdLine(1, "ALL 32 DONE");
  Serial.println(F("relay+bank test done"));
  delay(1500);
}

// ------------------------- SETUP -------------------------

void setup() {
  // Реле и банк: сначала HIGH (выключено), потом OUTPUT — без щелчка при старте
  for (uint8_t i = 0; i < RELAY_COUNT; i++) {
    digitalWrite(RELAY_PIN_START + i, HIGH);
    pinMode(RELAY_PIN_START + i, OUTPUT);
  }
  for (uint8_t i = 0; i < BANK_COUNT; i++) {
    digitalWrite(BANK_PIN_START + i, HIGH);
    pinMode(BANK_PIN_START + i, OUTPUT);
  }

  // Входы диапазонов
  for (uint8_t i = 0; i < BAND_COUNT; i++) {
    pinMode(BAND_PINS[i], INPUT_PULLUP);
  }

  Serial.begin(115200);
  Serial.println(F("mega_test start"));

  // --- LCD ---
  lcd.begin();
  lcd.backlight();
  lcdLine(0, "TEST");
  lcdLine(1, "mega 6x24 v0.3");
  delay(1200);

  // --- Ethernet W5500 ---
  Ethernet.init(ETH_CS_PIN);
  Ethernet.begin(MAC, IP);
  delay(500);                              // дать чипу подняться

  netChipOk = (Ethernet.hardwareStatus() == EthernetW5500);
  netLinkOk = (Ethernet.linkStatus() == LinkON);

  if (netChipOk && netLinkOk) {
    lcdLine(0, "NET: OK");
    char ipbuf[17];
    snprintf(ipbuf, sizeof(ipbuf), "%u.%u.%u.%u", IP[0], IP[1], IP[2], IP[3]);
    lcdLine(1, ipbuf);
    Serial.print(F("net ok, ip "));
    Serial.println(Ethernet.localIP());
  } else {
    lcdLine(0, "NET: FAIL");
    lcdLine(1, netChipOk ? "NO LINK" : "NO W5500");
    Serial.println(F("net fail"));
  }
  delay(1500);

  // --- Тест реле ---
  relayTest();
}

// ------------------------- LOOP: монитор входов -------------------------

void loop() {
  // Битовая карта входов: '.' = неактивна (HIGH), '*' = активна (LOW)
  char bits[7];
  for (uint8_t i = 0; i < BAND_COUNT; i++) {
    bits[i] = (digitalRead(BAND_PINS[i]) == LOW) ? '*' : '.';
  }
  bits[6] = '\0';

  char l0[17];
  snprintf(l0, sizeof(l0), "TEST  IN:%s", bits);
  lcdLine(0, l0);

  int last;
  uint8_t n = activeLines(last);

  char l1[17];
  const char* netStr = (netChipOk && netLinkOk) ? "NET OK" : "NETFAIL";
  if (n == 1) {
    snprintf(l1, sizeof(l1), "BAND:%s %s", BAND_NAMES[last], netStr);
  } else if (n == 0) {
    snprintf(l1, sizeof(l1), "BAND:--- %s", netStr);
  } else {
    snprintf(l1, sizeof(l1), "BAND:ERR x%u", n);   // >1 активной — ошибка
  }
  lcdLine(1, l1);

  delay(200);
}
