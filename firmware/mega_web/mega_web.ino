  /*
  * mega_web.ino — «Мозги» коммутатора 6×24: веб-управление реле
  * Версия: 4.4 (29.12.2026)
  * ---------------------------------------------------------------
  * УНИВЕРСАЛЬНАЯ прошивка: один бинарник для обоих устройств (А и Б).
  * Различие — только настройки в EEPROM (страница /settings).
  *
  * Функции:
  *   1. Веб-сервер :80 — адаптивная страница (телефон/монитор): шапка
  *      с IP+версией+текущим диапазоном, строка «2 место» (band+port пира),
  *      6 цветных квадратов-диапазонов, один ряд из 4 портов на активном
  *      диапазоне, лейблы портов (EEPROM)
  *   2. Диапазон: ТОЛЬКО входы A8–A13 (PC817, акт. LOW) — у нас нет
  *      аппаратных средств смены диапазона, его задаёт контроллер 6×2.
  *      Веб-выбор диапазона (webBand) ЗАКОММЕНТИРОВАН. Порт выбирается
  *      вебом на активном диапазоне; включается его lastPort.
  *   3. Межстанционная блокировка: опрос peer GET /api/band каждые ~1 с
  *      + фазовый сдвиг по IP (анти-deadlock readBody при синхронном
  *      старте с одного БП); оффлайн — каждые 3 с, таймауты короче;
  *      занятый диапазон на странице — красный, выбор запрещён (409).
  *   4. API: /api/band, /api/state — антифлуд по IP (429).
  *   5. /settings — смена нашего IP (EEPROM+reboot), IP пира (сразу),
  *      тест связи с пиром, Reboot (jmp 0), живой JSON наш + КЭШ пира
  *      (один запрос /dstate — без исходящего коннекта, сокеты W5100).
  *   6. LCD 1602: строка1 "BAND: xxM", строка2 "PORT n" или лейбл.
  *   7. Сеть: только статика — IP из EEPROM → fallback 192.168.0.10.
  *      MAC генерируется при 1-м старте и хранится в EEPROM.
  *   8. Потеря пира/сети: у W5100 нет PHY-линка → детект: пир отвечал,
  *      а потом молчит >20с → LCD PEER LOST. Само лечится при возврате.
  *      (Входящий HTTP не считается: своя же страница бы глушила детект.)
  *   9. /relaytest — тест 24 реле: кнопки ON/OFF + прогон; штатная логика
  *      отключена (testMode) на 5 мин / до ЗАВЕРШИТЬ / ухода со страницы.
  *
  * Плата:     Arduino Mega 2560 + W5100 Ethernet Shield (обе платы: hs=1)
  *            SnSR-операции в w5100.h общие для всего семейства W5x00.
  * Библиотеки: LiquidCrystal_I2C, Ethernet (v2), SPI, Wire, EEPROM
  */

  #include <Wire.h>
  #include <SPI.h>
  #include <Ethernet.h>
  #include <utility/w5100.h>    // W5100Class::socketStatus / SnSR::execCmdSn — санитар сокетов
  #include <LiquidCrystal_I2C.h>
  #include <EEPROM.h>

  const char FW_VERSION[] = "4.4";

  // ------------------------- ПИНЫ (pins.txt) -------------------------

  // Входы диапазонов от контроллера 6×2 через PC817 (активный LOW)
  const uint8_t  BAND_PINS[6]  = {A8, A9, A10, A11, A12, A13};
  const char*    BAND_NAMES[6] = {"160M", "80M", "40M", "20M", "15M", "10M"};
  const uint8_t  BAND_COUNT    = 6;
  const uint8_t  PORT_COUNT    = 4;
  // Порядок колонок на странице: 10,15,20,40,80,160
  const uint8_t  BAND_UI_ORDER[6] = {5, 4, 3, 2, 1, 0};

  // Реле D22–D45 (активный LOW): пин = 22 + band*4 + port
  inline uint8_t relayPin(uint8_t band, uint8_t port) {
    return 22 + band * PORT_COUNT + port;
  }
  const uint8_t  RELAY_FIRST = 22;       // D22 = 160м порт A
  const uint8_t  RELAY_LAST  = 45;       // D45 = 10м порт D
  // Банк внешних пинов A0–A7 (плата №2 кан. 9–16) — резерв, держим выкл.
  const uint8_t  BANK_PIN_START = A0;
  const uint8_t  BANK_COUNT     = 8;

  const uint8_t  LCD_ADDR   = 0x27;
  const uint8_t  ETH_CS_PIN = 10;

  // ------------------------- СЕТЬ -------------------------

  IPAddress FALLBACK_IP(192, 168, 0, 10);    // если EEPROM-IP пуст
  IPAddress FALLBACK_PEER(192, 168, 0, 11);  // пир по умолчанию

  // Опрос пира: было 200мс → 10 conn/с на пару — четыре сокета W5100
  // заживались зомби быстрее, чем janitor успевал хоронить. 1с — запас ×5.
  const uint32_t     PEER_POLL_MS     = 1000;  // опрос пира, когда он на связи
  const uint32_t     PEER_POLL_OFF_MS = 3000;  // опрос, когда пир недоступен
  const uint16_t     PEER_TIMEOUT_MS  = 400;   // таймаут соединения/ответа пира
  const int8_t       PEER_OFFLINE     = -2;
  const uint32_t     NET_LOST_MS      = 20000; // ни пира, ни клиентов → сеть?
  const uint32_t     TEST_MODE_MS     = 300000;// авто-выход из теста реле, 5 мин

  // Антифлуд: мин. интервал между запросами с одного IP
  const uint16_t RL_PAGE_MS = 40;
  const uint16_t RL_API_MS  = 80;
  const uint16_t RL_SET_MS  = 150;
  const uint16_t RL_TEST_MS = 400;

  // ------------------------- EEPROM -------------------------
  // 0-1 magic 0xC6,0x24 | 2 ver | 3 webBand | 4-9 lastPort[6] |
  // 10-13 наш IP | 14-17 IP пира | 18-23 MAC | 24..407 labels[6][4][16]

  const uint8_t  EE_MAGIC0   = 0xC6;
  const uint8_t  EE_MAGIC1   = 0x24;
  const uint8_t  EE_VER      = 2;
  const uint16_t EE_WEBBAND  = 3;
  const uint16_t EE_LASTPORT = 4;
  const uint16_t EE_IP       = 10;
  const uint16_t EE_PEER     = 14;
  const uint16_t EE_MAC      = 18;
  const uint16_t EE_LABELS   = 24;
  const uint8_t  LABEL_LEN   = 16;   // 15 символов + '\0'

  // ------------------------- СОСТОЯНИЕ -------------------------

  LiquidCrystal_I2C lcd(LCD_ADDR, 16, 2);
  EthernetServer    server(80);

  int8_t    hwBand  = -1;          // диапазон со входов A8–A13
  int8_t    webBand = -1;          // зарезервировано (веб-выбор диапазона отключён)
  int8_t    curBand = -1;          // эффективный диапазон (hw ? hw : web)
  int8_t    curPort = -1;          // эффективный порт
  int8_t    appliedBand = -2;      // что реально включено в реле
  int8_t    appliedPort = -1;
  int8_t    peerBand = PEER_OFFLINE;
  int8_t    peerPort = -1;           // выбранный порт у пира (для строки «2 место»)
  uint8_t   lastPort[BAND_COUNT];
  char      labels[BAND_COUNT][PORT_COUNT][LABEL_LEN];
  IPAddress myIP, peerIP;
  byte      mac[6];
  bool      peerLost = false;      // пир отвечал и пропал — W5100 без PHY
  uint8_t   stateVer = 0;          // версия состояния для авто-refresh страницы
  bool      lcdDirty = true;
  // Тест реле: ручной режим — штатная логика не трогает реле, авто-выход
  bool          testMode      = false;
  unsigned long testModeUntil = 0;
  // LCD sysinfo-оверлей: окно 2.5с раз в 30с (первый — через 15с)
  unsigned long nextDbg       = 15000;
  unsigned long dbgUntil      = 0;

  // Антидребезг входов диапазонов
  int8_t        hwCandidate = -1;
  unsigned long hwSince     = 0;
  const uint16_t HW_STABLE_MS = 30;

  // Антифлуд: окно действует на (IP × класс). Иначе штатные цепочки ловили
  // 429: /set → редирект → /, /relaytest → /tmode, прогон v=0 → v=1 реле.
  // Класс передаём числом (uint8_t), НЕ enum/struct в сигнатуре —
  // автопрототипы IDE встают выше объявления типа.
  enum { RL_C_PAGE, RL_C_API, RL_C_SET, RL_C_TST, RL_C_N };
  struct RlSlot { uint32_t ip; uint32_t ms; };
  RlSlot rlAll[RL_C_N][3];

  // ------------------------- УТИЛИТЫ -------------------------

  void lcdLine(uint8_t row, const char* text) {
    lcd.setCursor(0, row);
    char buf[17];
    snprintf(buf, sizeof(buf), "%-16s", text);
    lcd.print(buf);
  }

  // ------------------------- EEPROM -------------------------

  void genMac() {
    // Locally-administered MAC (02:...), сид — шум АЦП на свободных пинах
    randomSeed((uint32_t)analogRead(A15) << 16 ^
              ((uint32_t)micros() & 0xFFFF) ^ analogRead(A14));
    mac[0] = 0x02; mac[1] = 0xDE; mac[2] = 0xAD;
    mac[3] = random(256); mac[4] = random(256); mac[5] = random(256);
  }

  void cfgSaveAll() {
    EEPROM.update(0, EE_MAGIC0);
    EEPROM.update(1, EE_MAGIC1);
    EEPROM.update(2, EE_VER);
    EEPROM.update(EE_WEBBAND, (uint8_t)webBand);
    for (uint8_t i = 0; i < BAND_COUNT; i++)
      EEPROM.update(EE_LASTPORT + i, lastPort[i]);
    for (uint8_t i = 0; i < 4; i++) {
      EEPROM.update(EE_IP + i, myIP[i]);
      EEPROM.update(EE_PEER + i, peerIP[i]);
    }
    for (uint8_t i = 0; i < 6; i++) EEPROM.update(EE_MAC + i, mac[i]);
    for (uint8_t b = 0; b < BAND_COUNT; b++)
      for (uint8_t p = 0; p < PORT_COUNT; p++)
        for (uint8_t i = 0; i < LABEL_LEN; i++)
          EEPROM.update(EE_LABELS + (b * PORT_COUNT + p) * LABEL_LEN + i,
                        labels[b][p][i]);
  }

  void cfgDefaults() {
    webBand = -1;
    for (uint8_t i = 0; i < BAND_COUNT; i++) lastPort[i] = 0;
    myIP   = IPAddress(0, 0, 0, 0);      // 0.0.0.0 → fallback 192.168.0.10
    peerIP = FALLBACK_PEER;
    genMac();
    memset(labels, 0, sizeof(labels));
  }

  void cfgLoad() {
    if (EEPROM.read(0) != EE_MAGIC0 || EEPROM.read(1) != EE_MAGIC1 ||
        EEPROM.read(2) != EE_VER) {
      cfgDefaults();
      cfgSaveAll();
      return;
    }
    webBand = (int8_t)EEPROM.read(EE_WEBBAND);
    if (webBand < -1 || webBand >= BAND_COUNT) webBand = -1;
    for (uint8_t i = 0; i < BAND_COUNT; i++) {
      lastPort[i] = EEPROM.read(EE_LASTPORT + i);
      if (lastPort[i] >= PORT_COUNT) lastPort[i] = 0;
    }
    for (uint8_t i = 0; i < 4; i++) {
      myIP[i]   = EEPROM.read(EE_IP + i);
      peerIP[i] = EEPROM.read(EE_PEER + i);
    }
    for (uint8_t i = 0; i < 6; i++) mac[i] = EEPROM.read(EE_MAC + i);
    for (uint8_t b = 0; b < BAND_COUNT; b++)
      for (uint8_t p = 0; p < PORT_COUNT; p++) {
        for (uint8_t i = 0; i < LABEL_LEN; i++)
          labels[b][p][i] = EEPROM.read(EE_LABELS + (b * PORT_COUNT + p) * LABEL_LEN + i);
        labels[b][p][LABEL_LEN - 1] = 0;
      }
  }

  void saveLabel(uint8_t b, uint8_t p) {
    for (uint8_t i = 0; i < LABEL_LEN; i++)
      EEPROM.update(EE_LABELS + (b * PORT_COUNT + p) * LABEL_LEN + i, labels[b][p][i]);
  }

  void saveNet() {
    for (uint8_t i = 0; i < 4; i++) {
      EEPROM.update(EE_IP + i, myIP[i]);
      EEPROM.update(EE_PEER + i, peerIP[i]);
    }
  }

  // ------------------------- РЕЛЕ / ДИАПАЗОН -------------------------

  void allRelaysOff() {
    for (uint8_t p = RELAY_FIRST; p <= RELAY_LAST; p++) digitalWrite(p, HIGH);
  }

  // Диапазон задаётся ТОЛЬКО аппаратно (A8–A13). Веб-выбор отключён:
  // int8_t effBand() { return (hwBand >= 0) ? hwBand : webBand; }
  int8_t effBand() { return hwBand; }

  // Конфликт: аппаратная команда ведёт на диапазон, занятый пиром.
  // Аппаратно ничего не делаем — ждём реакции оператора (веб-баннер +
  // "BAND ERROR" на LCD, кнопки портов заблокированы).
  bool bandConflict() { return (hwBand >= 0 && hwBand == peerBand); }

  // Применяет (band, port) к реле, если изменилось
  void syncRelays() {
    if (testMode) return;                    // тест реле — штатная логика молчит
    int8_t nb = effBand();
    int8_t np = (nb >= 0) ? (int8_t)lastPort[nb] : -1;
    curBand = nb; curPort = np;                  // отображаемое состояние (UI/LCD)

    int8_t rb = nb, rp = np;
    if (bandConflict()) { rb = -1; rp = -1; }    // КАТЕГОРИЧЕСКИ: диапазон занят
                                              // пиром — наши реле НЕ коммутируем
    if (rb == appliedBand && rp == appliedPort) return;
    allRelaysOff();
    if (rb >= 0) digitalWrite(relayPin(rb, rp), LOW);
    appliedBand = rb; appliedPort = rp;
    lcdDirty = true;
    stateVer++;
  }

  int8_t readHwRaw() {
    int8_t found = -1;
    for (uint8_t i = 0; i < BAND_COUNT; i++) {
      if (digitalRead(BAND_PINS[i]) == LOW) {
        if (found >= 0) return -1;    // >1 активной линии — мусор
        found = i;
      }
    }
    return found;
  }

  void pollInputs() {
    int8_t s = readHwRaw();
    if (s != hwCandidate) {
      hwCandidate = s;
      hwSince = millis();
    } else if (s != hwBand && millis() - hwSince >= HW_STABLE_MS) {
      hwBand = s;
      syncRelays();
    }
  }

  // b = -1 → текущий диапазон; p = -1 → lastPort
  // Возврат: HTTP-код (200 OK / 400 / 409 / 423)
  uint16_t doSelect(int8_t b, int8_t p) {
    int8_t band = (b >= 0) ? b : curBand;
    if (band < 0 || band >= BAND_COUNT) return 400;
    if (p < -1 || p >= PORT_COUNT) return 400;   // мусор в query ≠ lastPort
    if (hwBand >= 0 && band != hwBand) return 423;   // диапазон задан аппаратно
    if (hwBand < 0) return 423;                      // нет HW-сигнала — выбирать нечего
    if (band == peerBand) return 409;                // занято пиром

    /* ВЕБ-ВЫБОР ДИАПАЗОНА ОТКЛЮЧЁН — нет аппаратных средств смены диапазона,
      его задаёт контроллер 6×2. Оставлено на случай расширения:
    if (hwBand < 0 && b >= 0) {
      if (webBand == b && p < 0) {
        webBand = -1;                                // повторный клик — снять диапазон
        EEPROM.update(EE_WEBBAND, 0xFF);
        syncRelays();
        return 200;
      }
      webBand = b;
      EEPROM.update(EE_WEBBAND, (uint8_t)webBand);
    }
    */

    if (p >= 0 && lastPort[band] != p) {
      lastPort[band] = p;
      EEPROM.update(EE_LASTPORT + band, (uint8_t)p);
    }
    syncRelays();
    return 200;
  }

  // ------------------------- АНТИФЛУД -------------------------

  bool rateOk(IPAddress ip, uint8_t cls, uint16_t minMs) {
    RlSlot* rl = rlAll[cls];
    uint32_t u   = (uint32_t)ip;
    uint32_t now = millis();
    uint8_t freeSlot = 255, oldIdx = 0;
    uint32_t oldest = 0xFFFFFFFF;
    for (uint8_t i = 0; i < 3; i++) {
      if (rl[i].ip == u) {
        if (now - rl[i].ms < minMs) return false;
        rl[i].ms = now;
        return true;
      }
      if (rl[i].ip == 0) freeSlot = i;
      if (rl[i].ms < oldest) { oldest = rl[i].ms; oldIdx = i; }
    }
    uint8_t s = (freeSlot != 255) ? freeSlot : oldIdx;
    rl[s].ip = u; rl[s].ms = now;
    return true;
  }

  // ------------------------- HTTP ОТВЕТЫ -------------------------

  void sendHead(EthernetClient &c, const char* status, const char* ctype) {
    c.print(F("HTTP/1.0 "));
    c.println(status);
    c.print(F("Content-Type: "));
    c.println(ctype);
    c.println(F("Connection: close"));
    c.println();
  }

  void sendJson(EthernetClient &c, const char* status, const char* body) {
    sendHead(c, status, "application/json");
    c.print(body);
  }

  void sendErr(EthernetClient &c, const char* status, const char* msg) {
    sendHead(c, status, "text/html; charset=utf-8");
    c.print(F("<meta charset=utf-8><body style='background:#222;color:#eee;"
              "font-family:sans-serif;text-align:center'><h3>"));
    c.print(msg);
    c.print(F("</h3><a href='/' style='color:#8af'>← Назад</a>"));
  }

  void redirect(EthernetClient &c, const char* to) {
    c.println(F("HTTP/1.0 302 Found"));
    c.print(F("Location: "));
    c.println(to);
    c.println(F("Connection: close"));
    c.println();
  }

  void buildState(char* b, uint8_t n) {
    // Сырые статусы аппаратных сокетов (SnSR hex) — видно зомби вживую
    char sk[2 * MAX_SOCK_NUM + 1];
    for (uint8_t i = 0; i < MAX_SOCK_NUM; i++)
      snprintf(sk + 2 * i, 3, "%02x", EthernetClient(i).status());
    snprintf(b, n, "{\"band\":%d,\"port\":%d,\"peer\":%d,\"pport\":%d,\"hw\":%d,\"net\":%d,\"ls\":%d,\"hs\":%d,\"sk\":\"%s\",\"ver\":%u,\"fw\":\"%s\"}",
            curBand, curPort, peerBand, peerPort, hwBand >= 0 ? 1 : 0,
            peerLost ? 0 : 1, Ethernet.linkStatus(), Ethernet.hardwareStatus(),
            sk, stateVer, FW_VERSION);
  }

  // ------------------------- ПАРСИНГ ЗАПРОСА -------------------------

  int getParamInt(const char* q, const char* key, int def) {
    char pat[16];
    snprintf(pat, sizeof(pat), "%s=", key);
    const char* p = strstr(q, pat);
    if (!p) return def;
    if (p > q && p[-1] != '?' && p[-1] != '&') return def;
    return atoi(p + strlen(pat));
  }

  uint8_t hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
  }

  void getParamStr(const char* q, const char* key, char* out, uint8_t n) {
    out[0] = 0;
    char pat[16];
    snprintf(pat, sizeof(pat), "%s=", key);
    const char* p = strstr(q, pat);
    if (!p || (p > q && p[-1] != '?' && p[-1] != '&')) return;
    p += strlen(pat);
    uint8_t i = 0;
    while (*p && *p != '&' && *p != ' ' && i < n - 1) {
      if (*p == '%' && isxdigit(p[1]) && isxdigit(p[2])) {
        out[i++] = (char)(hexVal(p[1]) * 16 + hexVal(p[2]));
        p += 3;
      } else if (*p == '+') {
        out[i++] = ' ';
        p++;
      } else {
        out[i++] = *p++;
      }
    }
    out[i] = 0;
  }

  // Лейбл: только [A-Za-z0-9 _ . -], макс. 15 символов
  void sanitizeLabel(char* t) {
    uint8_t w = 0;
    for (uint8_t i = 0; t[i] && w < LABEL_LEN - 1; i++) {
      char ch = t[i];
      if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
          (ch >= '0' && ch <= '9') || ch == ' ' || ch == '-' ||
          ch == '_' || ch == '.') {
        t[w++] = ch;
      }
    }
    t[w] = 0;
  }

  // ------------------------- СТРАНИЦА УПРАВЛЕНИЯ -------------------------

  void sendMainPage(EthernetClient &c) {
    sendHead(c, "200 OK", "text/html; charset=utf-8");
    c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
              "<meta name=viewport content='width=device-width,initial-scale=1'>"
              "<title>Коммутатор</title><style>"
              "*{box-sizing:border-box}"
              "body{font-family:sans-serif;background:#222;color:#eee;"
              "margin:0 auto;padding:12px;max-width:none}"
              ".top{display:flex;justify-content:space-between;align-items:baseline;"
              "flex-wrap:wrap;gap:6px;border-bottom:1px solid #444;padding-bottom:8px}"
              ".ip{color:#bbb;font-size:14px}"
              ".ver{color:#777;font-size:12px}"
              ".cur{font-size:18px;font-weight:700}"
              ".peer{color:#aaa;font-size:15px;margin-top:8px;text-align:center}"
              ".warn{background:#a33;color:#fff;font-weight:700;padding:10px;"
              "font-size:18px;border-radius:8px;text-align:center;margin:10px 0}"
              ".lbl{color:#999;font-size:14px;margin:16px 0 8px;text-align:center}"
              ".bands{display:flex;gap:8px;flex-wrap:wrap}"
              ".sq{flex:1 1 0;min-width:58px;padding:20px 4px;border-radius:10px;"
              "text-align:center;font-weight:700;font-size:20px}"
              ".off{background:#555;color:#ccc}"
              ".on{background:#28a428;color:#fff}"
              ".busy{background:#a33;color:#fff}"
              ".ports{display:flex;gap:8px;flex-wrap:wrap}"
              ".pwrap{flex:1 1 0;min-width:72px;text-align:center}"
              ".port{width:100%;padding:18px 6px;border-radius:10px;font-size:18px;"
              "border:0;cursor:pointer;word-break:break-word}"
              ".port.on{background:#28a428;color:#fff;"
              "box-shadow:0 0 0 2px #6d6,0 0 12px #4a4;font-weight:700}"
              ".port.dis{cursor:not-allowed;opacity:.55}"
              ".ed{background:none;border:0;color:#999;font-size:13px;"
              "cursor:pointer;padding:4px}"
              ".foot{margin-top:14px;text-align:right}"
              "a{color:#8af;font-size:13px}"
              // ПК: «диапазон» по центру шапки, «2 место» ниже; мобильная — как была
              "@media(min-width:700px){"
              ".top{position:relative}"
              ".cur{position:absolute;left:50%;transform:translateX(-50%);top:0}"
              ".peer{margin-top:58px}}"
              "</style></head><body>"));

    char buf[128];                 // UTF-8 кириллица = 2 байта/символ!
    IPAddress lip = Ethernet.localIP();
    // Шапка: название + IP + версия | текущий диапазон.
    // Статика — через F() в PROGMEM, snprintf только под числа:
    // так переполнение невозможно в принципе.
    c.print(F("<div class=top><div><b>КОММУТАТОР</b> <span class=ip>"));
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
    c.print(buf);
    c.print(F("</span> <span class=ver>v"));
    c.print(FW_VERSION);
    c.print(F("</span></div><div class=cur>диапазон: "));
    c.print(curBand >= 0 ? BAND_NAMES[curBand] : "—");
    c.print(F("</div></div>"));

    // Вторая строка: состояние второй станции + HW + ссылка настроек
    c.print(F("<div class=peer>2 место: "));
    if (peerBand == PEER_OFFLINE) {
      c.print(F("<b style='color:#d66'>OFFLINE</b>"));
    } else if (peerBand < 0) {
      c.print(F("свободно"));
    } else {
      snprintf(buf, sizeof(buf), "<b>%s</b>", BAND_NAMES[peerBand]);
      c.print(buf);
      if (peerPort >= 0) {
        snprintf(buf, sizeof(buf), " антенна (P%d)", peerPort + 1);
        c.print(buf);
      }
    }
    if (hwBand >= 0) c.print(F(" | диапазон: HW"));
    else c.print(F(" | <b style='color:#da6'>нет HW-сигнала</b>"));
    c.print(F("</div>"));

    // Место под варнинг: конфликт = HW-команда на занятый диапазон
    bool conflict = bandConflict();
    if (conflict) c.print(F("<div class=warn>ДИАПАЗОН ЗАНЯТ!!!!!</div>"));

    // Диапазоны — цветные квадраты (индикаторы, выбор только аппаратно)
    c.print(F("<div class=lbl>Диапазоны:</div><div class=bands>"));
    for (uint8_t ui = 0; ui < BAND_COUNT; ui++) {
      uint8_t b = BAND_UI_ORDER[ui];
      c.print(F("<div class='sq "));
      c.print(b == peerBand ? F("busy") : (b == curBand ? F("on") : F("off")));
      c.print(F("'>"));
      c.print(BAND_NAMES[b]);
      c.print(F("</div>"));
    }
    c.print(F("</div>"));

    // Один ряд портов — только на активном диапазоне
    if (curBand >= 0) {
      snprintf(buf, sizeof(buf), "<div class=lbl>Порты на %s:</div>",
              BAND_NAMES[curBand]);
      c.print(buf);
      c.print(F("<div class=ports>"));
      for (uint8_t p = 0; p < PORT_COUNT; p++) {
        // Зелёный = реле физически включено (при конфликте ничего не включено)
        bool act = (curBand == appliedBand && appliedPort >= 0 &&
                    p == (uint8_t)appliedPort);
        c.print(F("<div class=pwrap><button class='port "));
        c.print(act ? F("on") : F("off"));
        if (conflict) {
          c.print(F(" dis' disabled>"));
        } else {
          snprintf(buf, sizeof(buf),
                  "' onclick=\"location='/set?band=%d&port=%u'\">", curBand, p);
          c.print(buf);
        }
        if (labels[curBand][p][0]) {
          c.print(labels[curBand][p]);
        } else {
          c.print('P');
          c.print(p + 1);
        }
        snprintf(buf, sizeof(buf),
                "</button><button class=ed onclick=\"edL(%d,%u,'%s')\">"
                "✎ править</button></div>", curBand, p, labels[curBand][p]);
        c.print(buf);
      }
      c.print(F("</div>"));
    } else {
      c.print(F("<div class=lbl>Нет активного диапазона</div>"));
    }

    // Футер: ссылка на настройки
    c.print(F("<div class=foot><a href='/settings'>Настройки</a></div>"));

    // Перезагрузка только при смене ver — сырые поля (sk) меняются каждый опрос
    snprintf(buf, sizeof(buf), "%u", stateVer);
    c.print(F("<script>var S="));
    c.print(buf);
    c.print(F(";setInterval(function(){fetch('/api/state').then(function(r){"
              "return r.json()}).then(function(j){if(j.ver!=S)location.reload()})"
              ".catch(function(){})},3000);"
              "function edL(b,p,cur){var t=prompt('LABEL порта (лат., до 15):',cur);"
              "if(t!==null){fetch('/label?b='+b+'&p='+p+'&t='+"
              "encodeURIComponent(t.slice(0,15))).then(function(){location.reload()})}}"
              "</script></body></html>"));
  }

  // ------------------------- СТРАНИЦА НАСТРОЕК -------------------------

  void ipInputs(EthernetClient &c, const char* prefix, IPAddress ip) {
    char buf[64];
    for (uint8_t i = 0; i < 4; i++) {
      snprintf(buf, sizeof(buf),
              "<input name=%c size=3 maxlength=3 value=%u>", prefix[0] + i, ip[i]);
      c.print(buf);
      if (i < 3) c.print('.');
    }
  }

  void sendSettingsPage(EthernetClient &c) {
    sendHead(c, "200 OK", "text/html; charset=utf-8");
    c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
              "<meta name=viewport content='width=device-width'>"
              "<title>Настройки</title><style>"
              "body{font-family:sans-serif;background:#222;color:#eee;"
              "text-align:center;margin:10px}"
              "input{background:#333;color:#eee;border:1px solid #555;"
              "padding:6px;font-size:15px;text-align:center}"
              "button{border:0;border-radius:8px;padding:8px 14px;cursor:pointer;"
              "font-size:15px;background:#666;color:#fff}"
              "form{margin:10px}pre{color:#8f8}a{color:#8af}.note{color:#aa8}"
              "</style></head><body><h3>НАСТРОЙКИ СЕТИ</h3>"));

    char buf[96];
    IPAddress lip = Ethernet.localIP();
    snprintf(buf, sizeof(buf), "<div>Текущий IP: <b>%u.%u.%u.%u</b> | v%s</div>",
            lip[0], lip[1], lip[2], lip[3], FW_VERSION);
    c.print(buf);

    c.print(F("<form action='/setip'>Наш IP: "));
    ipInputs(c, "a", myIP);
    c.print(F(" <button>Сохранить</button></form>"
              "<div class=note>Наш IP применится после перезагрузки</div>"
              "<form action='/setpeer'>IP второго мозга: "));
    ipInputs(c, "a", peerIP);
    c.print(F(" <button>Сохранить</button></form>"
              "<button onclick=\"testP()\">Тест связи с пиром</button>"
              "<pre id=tr></pre>"
              "<button onclick=\"if(confirm('Перезагрузить устройство?'))fetch('/reboot')\">Reboot</button>"
              "<a href='/relaytest'><button>ТЕСТ РЕЛЕ</button></a>"
              "<div style='margin:10px'><a href='/'>← На главную</a></div>"
              "<div class=note>Состояние (обновляется каждые 2 с):</div>"
              "<pre id=st style='text-align:left;font-size:12px;display:inline-block'></pre>"
              "<script>var BN=['160M','80M','40M','20M','15M','10M'];"
              "function testP(){var el=document.getElementById('tr');"
              "el.style.color='#8f8';el.textContent='Запрос...';"
              "fetch('/testpeer').then(function(r){if(!r.ok)throw'HTTP '+r.status;"
              "return r.json()})"
              ".then(function(j){"
              "if(j.ok){var b=(j.band>=0&&j.band<6)?(BN[j.band]):'нет (свободен)';"
              "el.style.color='#6d6';"
              "el.textContent='СВЯЗЬ OK — '+j.ms+' ms — peer band: '+b;}"
              "else{el.style.color='#d66';"
              "el.textContent='НЕТ СВЯЗИ: '+j.peer+' ('+j.ms+' ms)';}})"
              ".catch(function(e){el.style.color='#d66';"
              "el.textContent=(e=='HTTP 429')?'СЛИШКОМ ЧАСТО — подождите пару "
              "секунд и нажмите ещё раз':'ОШИБКА: '+e;})}"
              "function fmt(o){var s='';for(var k in o)s+=k+':  '+"
              "JSON.stringify(o[k])+'\\n';return s}"
              "function stPoll(){var el=document.getElementById('st');"
              "fetch('/dstate').then(function(r){return r.json()})"
              ".then(function(j){el.textContent='МЫ:\\n'+fmt(j.us)+"
              "'ПИР:\\n'+(j.peer.ok===false?'OFFLINE':fmt(j.peer));})"
              ".catch(function(){})}"
              "setInterval(stPoll,2000);stPoll();"
              "</script></body></html>"));
  }

  // ------------------------- КЛИЕНТ К ПИРУ -------------------------

  // Читает тело HTTP-ответа (пропуская заголовки) в buf. true = есть данные.
  bool readBody(EthernetClient &cl, char* buf, uint8_t n, uint16_t ms) {
    unsigned long dl = millis() + ms;
    uint8_t st = 0, i = 0;
    while (millis() < dl) {
      if (!cl.connected() && !cl.available()) break;
      if (!cl.available()) { delay(1); continue; }  // не жечь шину впустую
      char ch = cl.read();
      if (st < 4) {                     // ищем конец заголовков \r\n\r\n
        if (st == 0)      st = (ch == '\r') ? 1 : 0;
        else if (st == 1) st = (ch == '\n') ? 2 : (ch == '\r' ? 1 : 0);
        else if (st == 2) st = (ch == '\r') ? 3 : 0;
        else              st = (ch == '\n') ? 4 : (ch == '\r' ? 1 : 0);
      } else if (i < n - 1) {
        buf[i++] = ch;
      }
    }
    buf[i] = 0;
    return i > 0;
  }

  // Числовое значение поля из JSON-ответа вида {"band":2,"port":1}
  int parseField(const char* body, const char* key) {
    char pat[16];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(body, pat);
    if (!p) return -3;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ':') return -3;         // ключ найден, но это не пара key:value
    return atoi(p + 1);
  }

  // Запрос к пиру GET /api/band. Возврат: 0..5 диапазон, -1 свободен,
  // PEER_OFFLINE — нет связи/невалидный ответ. Порт пира кладёт в *pport.
  int8_t fetchPeerBand(int8_t *pport) {
    EthernetClient pc;
    // Мёртвый пир — короткие таймауты: нечего висеть 1.2с на трупе,
    // loop остаётся отзывчивым; «проснувшегося» за 300мс по LAN поймаем.
    bool off = (peerBand == PEER_OFFLINE);
    pc.setConnectionTimeout(off ? 150 : PEER_TIMEOUT_MS);
    int8_t res = PEER_OFFLINE;
    *pport = -1;
    if (pc.connect(peerIP, 80)) {
      pc.println(F("GET /api/band HTTP/1.0"));
      pc.println(F("Connection: close"));
      pc.println();
      char body[48];
      if (readBody(pc, body, sizeof(body), off ? 300 : 800)) {
        int v = parseField(body, "band");
        if (v >= -1 && v < BAND_COUNT) {
          res = (int8_t)v;
          int pp = parseField(body, "port");
          *pport = (pp >= -1 && pp < PORT_COUNT) ? (int8_t)pp : -1;
        }
      }
    }
    pc.stop();
    return res;
  }

  unsigned long lastPeerPoll = 0;
  uint8_t      peerFails = 0;        // подряд неудачных опросов — антидребезг
  // Детект потери сети (W5100 не видит PHY): последний ответ пира / клиент
  unsigned long lastPeerOk   = 0;   // 0 = ни разу не отвечал → без аларма
  void pollPeer() {
    // Пир offline → редкий опрос. Фазовый сдвиг по октету нашего IP:
    // платы, стартовавшие одновременно, не ловят deadlock в readBody —
    // разведены фиксированно, без random (сид мог совпасть).
    uint32_t interval = ((peerBand == PEER_OFFLINE) ? PEER_POLL_OFF_MS : PEER_POLL_MS)
                        + (uint16_t)myIP[3] * 37 % 500;
    if (millis() - lastPeerPoll < interval) return;
    lastPeerPoll = millis();
    int8_t oldBand = peerBand, oldPort = peerPort;
    int8_t pp = -1;
    int8_t nb = fetchPeerBand(&pp);
    if (nb == PEER_OFFLINE) {
      if (peerBand == PEER_OFFLINE) return;   // уже offline — ничего не изменилось
      // Одиночный сбой — обычно занятость сокетов W5100; OFFLINE только после
      // 3 промахов подряд, иначе peer хлопает → ver++ → reload-шторм страницы
      if (++peerFails < 3) return;
      peerBand = PEER_OFFLINE;
      peerPort = -1;
    } else {
      peerFails = 0;                          // online принимаем сразу
      lastPeerOk = millis();                  // для детекта потери сети
      peerBand = nb;
      peerPort = pp;
    }
    if (peerBand != oldBand || peerPort != oldPort) {
      stateVer++;
      lcdDirty = true;              // конфликт мог появиться/исчезнуть
    }
  }

  // ------------------------- ТЕСТ СВЯЗИ (/testpeer) -------------------------

  void testPeer(EthernetClient &c) {
    unsigned long t0 = millis();
    EthernetClient pc;
    pc.setConnectionTimeout(PEER_TIMEOUT_MS);
    int8_t band = -3;
    if (pc.connect(peerIP, 80)) {
      pc.println(F("GET /api/band HTTP/1.0"));
      pc.println(F("Connection: close"));
      pc.println();
      char body[48];
      if (readBody(pc, body, sizeof(body), 800)) band = parseField(body, "band");
    }
    pc.stop();
    bool ok = (band >= -1 && band < BAND_COUNT);
    char out[96];
    if (ok) {
      snprintf(out, sizeof(out),
              "{\"ok\":true,\"ms\":%lu,\"peer\":\"%u.%u.%u.%u\",\"band\":%d}",
              (unsigned long)(millis() - t0),
              peerIP[0], peerIP[1], peerIP[2], peerIP[3], band);
    } else {
      snprintf(out, sizeof(out),
              "{\"ok\":false,\"ms\":%lu,\"peer\":\"%u.%u.%u.%u\"}",
              (unsigned long)(millis() - t0),
              peerIP[0], peerIP[1], peerIP[2], peerIP[3]);
    }
    sendJson(c, "200 OK", out);
  }

  // ------------------------- ТЕСТ РЕЛЕ (/relaytest) -------------------------

  void enterTest() {
    testMode = true;
    testModeUntil = millis() + TEST_MODE_MS;
    allRelaysOff();                  // предсказуемое состояние — всё выключено
    appliedBand = -1;                // иначе главная врёт: рисует «on» на
    appliedPort = -1;                // физически выключенном порту
    stateVer++;
    lcdDirty = true;
  }
  void exitTest() {
    testMode = false;
    appliedBand = -2;                // форсировать resync к реальному состоянию
    lcdDirty = true;
  }

  void sendRelayTestPage(EthernetClient &c) {
    sendHead(c, "200 OK", "text/html; charset=utf-8");
    c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
              "<meta name=viewport content='width=device-width'>"
              "<title>Тест реле</title><style>"
              "body{background:#222;color:#eee;font-family:sans-serif;text-align:center;margin:10px}"
              ".row{display:flex;gap:6px;justify-content:center;margin:6px 0}"
              ".bn{width:40px;line-height:50px;font-size:12px;color:#999}"
              "button.rel{width:60px;height:50px;border:0;border-radius:8px;cursor:pointer;"
              "font-size:12px;background:#444;color:#ccc}"
              "button.rel.on{background:#2a5;color:#fff}"
              ".ctl{margin:14px 0}button.big{padding:9px 16px;font-size:15px;border:0;"
              "border-radius:8px;cursor:pointer;background:#666;color:#fff;margin:0 5px}"
              "#msg{color:#8f8;min-height:18px}a{color:#8af}.note{color:#aa8;font-size:13px}"
              "</style></head><body><h3>ТЕСТ РЕЛЕ</h3>"
              "<div class=note>Штатная логика отключена на 5 мин. "
              "Клик — ВКЛ/ВЫКЛ и залипает (зелёный = ON, проверяйте линию). "
              "ПРОГОН — бегущий щелчок по всем 24.</div>"
              "<div class=ctl><button class=big onclick='swp()'>ПРОГОН</button>"
              "<button class=big onclick='off24()'>ВСЕ OFF</button>"
              "<button class=big onclick='quit()'>ЗАВЕРШИТЬ</button></div>"
              "<div id=grid></div><div id=msg></div>"
              "<div style='margin:12px'><a href='/settings'>← Настройки</a></div>"
              "<script>"
              "var BN=['160M','80M','40M','20M','15M','10M'],B=[],"
              "g=document.getElementById('grid'),"
              "m=document.getElementById('msg');"
              "for(var b=0;b<6;b++){var r=document.createElement('div');r.className='row';"
              "r.innerHTML='<div class=bn>'+BN[b]+'</div>';"
              "for(var p=0;p<4;p++){(function(i){var t=document.createElement('button');"
              "t.className='rel';t.innerHTML='P'+(i%4+1)+'<br>D'+(22+i);"
              "t.onclick=function(){tgl(i)};B.push(t);r.appendChild(t)})(b*4+p)}"
              "g.appendChild(r)}"
              "function pt(i,o){B[i].className='rel'+(o?' on':'');"
              "B[i].innerHTML='P'+(i%4+1)+'<br>'+(o?'ON D':'D')+(22+i);}"
              "function st(){fetch('/trelstate').then(function(r){return r.json()})"
              ".then(function(j){if(j.ok){var q=parseInt(j.m,16);"
              "for(var i=0;i<24;i++)pt(i,(q>>i)&1)}})}"
              "function tgl(i){fetch('/trel?i='+i).then(function(r){return r.json()})"
              ".then(function(j){j.ok?pt(i,j.on):m.textContent='не в тесте'})"
              ".catch(function(){m.textContent='ERR — сервер молчит'})}"
              "function off24(){fetch('/trelall').then(function(r){"
              "if(r.ok)st();else m.textContent=r.status==429?"
              "'слишком часто, подождите':'HTTP '+r.status})"
              ".catch(function(){m.textContent='ERR — сервер молчит'})}"
              "function swp(){m.textContent='прогон...';var i=0,e=0;(function nx(){"
              "if(i>=24){m.textContent=e?('готово, сбоев '+e):'готово';return}"
              "fetch('/trel?i='+i+'&v=1').then(function(r){if(!r.ok)e++;"
              "setTimeout(function(){fetch('/trel?i='+i+'&v=0')"
              ".then(function(){i++;setTimeout(nx,200)})"
              ".catch(function(){e++;i++;setTimeout(nx,200)})},700)})"
              ".catch(function(){e++;i++;setTimeout(nx,200)})})()}"
              "function quit(){fetch('/tmode?on=0').then(function(){location='/settings'})}"
              "window.addEventListener('pagehide',function(){"
              "fetch('/tmode?on=0',{keepalive:true}).catch(function(){})});"
              "fetch('/tmode?on=1').then(function(){st()});"
              "</script></body></html>"));
  }

  // Тело /api/state пира в buf (или {"ok":false}). Браузер не может fetch
  // в чужой origin — сервер ходит сам.
  void fetchPeerBody(char* body, uint8_t n) {
    body[0] = 0;
    EthernetClient pc;
    pc.setConnectionTimeout(PEER_TIMEOUT_MS);
    if (pc.connect(peerIP, 80)) {
      pc.println(F("GET /api/state HTTP/1.0"));
      pc.println(F("Connection: close"));
      pc.println();
      readBody(pc, body, n, 800);
    }
    pc.stop();
    if (body[0] != '{') snprintf(body, n, "{\"ok\":false}");
  }

  void peerState(EthernetClient &c) {
    char body[200];
    fetchPeerBody(body, sizeof(body));
    sendJson(c, "200 OK", body);
  }

  // Один запрос = наш state + КЭШ пира (band/port с последнего pollPeer).
  // Живой fetchPeerBody тут нельзя: открытая /settings добавляла бы по
  // исходящему коннекту каждые 2с — на 4 сокетах W5100 это +50% чурна.
  void doubleState(EthernetClient &c) {
    char ub[180], out[280];
    buildState(ub, sizeof(ub));
    snprintf(out, sizeof(out),
             "{\"us\":%s,\"peer\":{\"band\":%d,\"port\":%d,\"ok\":%s}}",
             ub, peerBand, peerPort,
             (peerBand == PEER_OFFLINE) ? "false" : "true");
    sendJson(c, "200 OK", out);
  }

  // ------------------------- HTTP МАРШРУТИЗАТОР -------------------------

  void route(EthernetClient &c, char* path) {
    IPAddress rip = c.remoteIP();
    char buf[48];

    if (strcmp(path, "/") == 0) {
      if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      return sendMainPage(c);
    }
    if (strncmp(path, "/api/state", 10) == 0 && (path[10] == 0 || path[10] == '?')) {
      if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      char b[160];
      buildState(b, sizeof(b));
      return sendJson(c, "200 OK", b);
    }
    if (strncmp(path, "/api/band", 9) == 0 && (path[9] == 0 || path[9] == '?')) {
      if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      snprintf(buf, sizeof(buf), "{\"band\":%d,\"port\":%d}", curBand, curPort);
      return sendJson(c, "200 OK", buf);
    }
    if (strncmp(path, "/set?", 5) == 0) {
      if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      int b = getParamInt(path, "band", -1);
      int p = getParamInt(path, "port", -1);
      switch (doSelect((int8_t)b, (int8_t)p)) {
        case 200: return redirect(c, "/");
        case 409: return sendErr(c, "409 Conflict", "Диапазон занят другим оператором");
        case 423: return sendErr(c, "423 Locked", "Диапазон задан аппаратно (6x2)");
        default:  return sendErr(c, "400 Bad Request", "Некорректный запрос");
      }
    }
    if (strncmp(path, "/label?", 7) == 0) {
      if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      int b = getParamInt(path, "b", -1);
      int p = getParamInt(path, "p", -1);
      if (b < 0 || b >= BAND_COUNT || p < 0 || p >= PORT_COUNT)
        return sendJson(c, "400 Bad Request", "{\"ok\":false}");
      char t[LABEL_LEN];
      getParamStr(path, "t", t, sizeof(t));
      sanitizeLabel(t);
      strcpy(labels[b][p], t);
      saveLabel(b, p);
      stateVer++;
      lcdDirty = true;
      return sendJson(c, "200 OK", "{\"ok\":true}");
    }
    if (strcmp(path, "/settings") == 0) {
      if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      return sendSettingsPage(c);
    }
    if (strncmp(path, "/setip?", 7) == 0) {
      if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      IPAddress nip(getParamInt(path, "a", 0), getParamInt(path, "b", 0),
                    getParamInt(path, "c", 0), getParamInt(path, "d", 0));
      if (nip[0] == 0) return sendErr(c, "400 Bad Request", "Некорректный IP");
      myIP = nip;
      saveNet();
      return redirect(c, "/settings");
    }
    if (strncmp(path, "/setpeer?", 9) == 0) {
      if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      IPAddress nip(getParamInt(path, "a", 0), getParamInt(path, "b", 0),
                    getParamInt(path, "c", 0), getParamInt(path, "d", 0));
      if (nip[0] == 0) return sendErr(c, "400 Bad Request", "Некорректный IP");
      peerIP = nip;
      saveNet();
      return redirect(c, "/settings");
    }
    if (strcmp(path, "/testpeer") == 0) {
      if (!rateOk(rip, RL_C_TST, RL_TEST_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      return testPeer(c);
    }
    if (strcmp(path, "/peerstate") == 0) {
      if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      return peerState(c);
    }
    if (strcmp(path, "/dstate") == 0) {
      if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      return doubleState(c);
    }
    if (strcmp(path, "/relaytest") == 0) {
      if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      return sendRelayTestPage(c);
    }
    if (strncmp(path, "/tmode?", 7) == 0) {
      if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      if (getParamInt(path, "on", 0)) enterTest(); else exitTest();
      snprintf(buf, sizeof(buf), "{\"ok\":true,\"t\":%d}", testMode ? 1 : 0);
      return sendJson(c, "200 OK", buf);
    }
    if (strncmp(path, "/trel?", 6) == 0) {
      if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      int i = getParamInt(path, "i", -1);
      if (!testMode || i < 0 || i >= 24)
        return sendJson(c, "200 OK", "{\"ok\":false}");
      int v = getParamInt(path, "v", -1);
      uint8_t pin = 22 + i;                       // реле i → D22+i, активны LOW
      bool on = (v >= 0) ? (v == 1) : (digitalRead(pin) != LOW);
      digitalWrite(pin, on ? LOW : HIGH);
      testModeUntil = millis() + TEST_MODE_MS;    // активность продлевает тест
      snprintf(buf, sizeof(buf), "{\"ok\":true,\"i\":%d,\"on\":%d}", i, on ? 1 : 0);
      return sendJson(c, "200 OK", buf);
    }
    if (strcmp(path, "/trelall") == 0) {
      if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      if (!testMode) return sendJson(c, "200 OK", "{\"ok\":false}");
      allRelaysOff();
      testModeUntil = millis() + TEST_MODE_MS;
      return sendJson(c, "200 OK", "{\"ok\":true}");
    }
    if (strcmp(path, "/trelstate") == 0) {
      if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
      char m[7];                                  // 24 реле → 6 hex-ниббл, бит i = реле i
      for (uint8_t i = 0; i < 24; i += 4) {
        uint8_t nib = 0;
        for (uint8_t k = 0; k < 4; k++)
          if (digitalRead(22 + i + k) == LOW) nib |= (1 << k);
        snprintf(m + i / 4, 2, "%x", nib);
      }
      m[6] = 0;
      snprintf(buf, sizeof(buf), "{\"ok\":true,\"t\":%d,\"m\":\"%s\"}",
              testMode ? 1 : 0, m);
      return sendJson(c, "200 OK", buf);
    }
    if (strcmp(path, "/reboot") == 0) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<meta charset=utf-8><body style='background:#222;color:#eee;"
                "font-family:sans-serif;text-align:center'><h3>Rebooting...</h3>"));
      c.flush();
      c.stop();
      delay(200);
      // Мягкий рестарт: jmp 0. Периферия не сбрасывается, но: AVR-часть
      // переинициализируется в init()/setup(), W5500 сбрасывается
      // программно (MR_RST) внутри Ethernet.begin(), а пины реле
      // сохраняют OUTPUT/HIGH → реле не щёлкнут. WDT не используем:
      // старый бутлоадер Mega может уйти в boot-loop (WDT срабатывает
      // ещё в бутлоадере, wdt_disable() в setup() не успеет).
      asm volatile("jmp 0");
    }
    sendErr(c, "404 Not Found", "Not found");
  }

  void handleHttp() {
    EthernetClient client = server.available();
    if (!client) return;

    char req[160];
    uint8_t n = 0;
    // Нормальный GET приходит за ~1 мс; >150 мс молчания = брошенный клиент
    unsigned long dl = millis() + 150;
    while (client.connected() && millis() < dl) {
      if (client.available()) {
        char ch = client.read();
        if (ch == '\n') break;
        if (ch != '\r' && n < sizeof(req) - 1) req[n++] = ch;
      }
    }
    req[n] = 0;

    // слить остаток заголовков (короткое окно)
    dl = millis() + 30;
    while (client.available() && millis() < dl) client.read();

    if (strncmp(req, "GET ", 4) == 0) {
      char* path = req + 4;
      char* sp = strchr(path, ' ');
      if (sp) *sp = 0;
      route(client, path);
    } else {
      sendErr(client, "405 Method Not Allowed", "Only GET");
    }
    client.stop();
  }

  // ------------------------- LCD -------------------------

  void lcdDraw() {
    if (!lcdDirty) return;
    lcdDirty = false;
    // Диагностический оверлей без USB: раз в 30с на 2.5с — статусы
    // сокетов + аптайм. Мигает = loop жив. sk: 14=LISTEN 17=ESTABL
    if (dbgUntil && millis() < dbgUntil) {
      char d1[17], d2[17];
      snprintf(d1, sizeof(d1), "sk:%02x%02x%02x%02x",
               EthernetClient(0).status(), EthernetClient(1).status(),
               EthernetClient(2).status(), EthernetClient(3).status());
      snprintf(d2, sizeof(d2), "up:%lus pf:%u",
               millis() / 1000, peerFails);
      lcdLine(0, d1);
      lcdLine(1, d2);
      return;
    }
    if (testMode) {                         // ручной тест — реле под рукой;
      lcdLine(0, "RELAY TEST MODE");       // потерю пира покажем во 2-й строке
      lcdLine(1, peerLost ? "PEER LOST!" : "manual control");
      return;
    }
    if (peerLost) {                         // пир отвечал и пропал
      lcdLine(0, "PEER LOST!");
      lcdLine(1, "CHECK LAN/PEER");
      return;
    }
    char l1[20], l2[20];                    // "IP:192.168.100.200" = 18+1
    if (curBand >= 0) {
      if (hwBand >= 0) snprintf(l1, sizeof(l1), "BAND: %s", BAND_NAMES[curBand]);
      else             snprintf(l1, sizeof(l1), "BAND:%s WEB", BAND_NAMES[curBand]);
      if (bandConflict()) {
        snprintf(l2, sizeof(l2), "BAND ERROR");
      } else if (labels[curBand][curPort][0]) {
        snprintf(l2, sizeof(l2), "%s", labels[curBand][curPort]);
      } else {
        snprintf(l2, sizeof(l2), "PORT %u", curPort + 1);
      }
    } else {
      // Нет входов от 6×2: строка 1 = IP (видно, что жива), строка 2 = причина
      IPAddress lip = Ethernet.localIP();
      snprintf(l1, sizeof(l1), "IP:%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
      snprintf(l2, sizeof(l2), "NO HW BAND v%s", FW_VERSION);  // +версия, 15 симв.
    }
    lcdLine(0, l1);
    lcdLine(1, l2);
  }

  // ------------------------- СЕТЬ: ИНИЦИАЛИЗАЦИЯ -------------------------

  void netInit() {
    Ethernet.init(ETH_CS_PIN);
    lcdLine(0, "NET...");
    if (myIP[0] == 0) myIP = FALLBACK_IP;      // EEPROM пуст → статика
    Ethernet.begin(mac, myIP);                 // только статический IP
    server.begin();

    IPAddress lip = Ethernet.localIP();
    char buf[16];
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
    lcdLine(0, "NET OK");
    lcdLine(1, buf);                    // IP ≤15 символов — влезает всегда
    Serial.print(F("IP: "));
    Serial.println(lip);
    delay(2500);                               // показать IP при загрузке
    // lastPeerOk=0 → без аларма, пока пир ни разу не ответил (соло-режим).
    // Ответил и пропал >NET_LOST_MS → PEER LOST на LCD.
  }

  // ------------------------- SETUP / LOOP -------------------------

  void setup() {
    // Сначала входы и конфиг — чтобы при ТЁПЛОМ рестарте (jmp 0) сохранить
    // активное реле: keepPin держим LOW, остальные HIGH. При холодном старте
    // пины в Hi-Z, записи HIGH→OUTPUT идут микросекунды — ложного включения нет.
    for (uint8_t i = 0; i < BAND_COUNT; i++) pinMode(BAND_PINS[i], INPUT_PULLUP);
    cfgLoad();

    hwBand = readHwRaw();                  // сырое чтение (без антидребезга —
    hwCandidate = hwBand;                  // шум скорректирует pollInputs за ~30 мс)
    uint8_t keepPin = (hwBand >= 0) ? relayPin(hwBand, lastPort[hwBand]) : 0;
    for (uint8_t p = RELAY_FIRST; p <= RELAY_LAST; p++) {
      // keepPin: digitalWrite(LOW) до OUTPUT — реле включается сразу при
      // установке OUTPUT (микросекунды). Это ПЛАНИРУЕМОЕ включение, не щелчок.
      digitalWrite(p, (p == keepPin) ? LOW : HIGH);
      pinMode(p, OUTPUT);
    }
    for (uint8_t i = 0; i < BANK_COUNT; i++) {
      digitalWrite(BANK_PIN_START + i, HIGH);
      pinMode(BANK_PIN_START + i, OUTPUT);
    }
    // applied* уже соответствует железу → syncRelays не будет дёргать реле
    appliedBand = hwBand;
    appliedPort = (hwBand >= 0) ? (int8_t)lastPort[hwBand] : (int8_t)-1;

    Serial.begin(115200);
    Serial.print(F("mega_web v"));
    Serial.println(FW_VERSION);

    // Таймаут I2C 10 мс + авто-ресет TWI: глитч на шине LCD не повесит
    // loop навсегда (Wire без таймаута крутит while бесконечно — при этом
    // ping отвечает сам W5100 и похоже на «мёртвый веб»).
    Wire.setWireTimeout(10000, true);
    lcd.begin();
    lcd.backlight();
    // Сплэш: EW8ZO commutator / ver X.Y, пауза — успеть прочитать версию
    char bootL2[17];
    snprintf(bootL2, sizeof(bootL2), "ver %s", FW_VERSION);
    lcdLine(0, "EW8ZO commutator");
    lcdLine(1, bootL2);
    delay(3000);

    netInit();
    pollInputs();
    syncRelays();
    // Платы стартуют синхронно от одного БП — первый опрос пира тоже
    // разведём по фазе: чётный октет IP сразу, нечётный через ~0.7с.
    lastPeerPoll = millis() + (uint32_t)(myIP[3] & 1) * 700;
    lcdDirty = true;
  }

  // Санитар сокетов (каждую секунду). У W5100 всего 4 сокета: зомби
  // съедают слушателя :80 → веб мёртв при живом ping. Чистим:
  //  - полузакрытые: FIN_WAIT/CLOSING/TIME_WAIT/LAST_ACK/CLOSE_WAIT — сразу;
  //  - залёкшие: ЛЮБОЕ состояние ≠CLOSED/LISTEN старше 3с (браузер бросил
  //    коннект, SYN_SENT к мёртвому пиру и т.п.); живой запрос у нас ≤~0.5с.
  // Эскалация: 3 прохода без слушателя → полный ресет Ethernet.begin.
  unsigned long sockSeen[MAX_SOCK_NUM];
  uint8_t       sockPrev[MAX_SOCK_NUM];
  uint8_t       noListen = 0;             // подряд проходов без LISTEN
  unsigned long noListenSince = 0;        // когда слушатель впервые пропал

  void sockJanitor() {
    bool haveListen = false;
    for (uint8_t i = 0; i < MAX_SOCK_NUM; i++) {
      uint8_t s = EthernetClient(i).status();   // SnSR через friend-доступ клиента
      if (s != sockPrev[i]) { sockPrev[i] = s; sockSeen[i] = millis(); }
      if (s == SnSR::LISTEN) { haveListen = true; continue; }
      if (s == SnSR::CLOSED) continue;
      bool deadEnd = (s == SnSR::FIN_WAIT || s == SnSR::CLOSING ||
                      s == SnSR::TIME_WAIT || s == SnSR::LAST_ACK ||
                      s == SnSR::CLOSE_WAIT);
      if (deadEnd || millis() - sockSeen[i] > 3000)
        W5100Class::execCmdSn(i, Sock_CLOSE);  // → CLOSED, available() переслушает
    }
    if (!haveListen) {
      if (!noListenSince) noListenSince = millis();
      if (++noListen >= 10) {         // 10с без слушателя — ресет сети
        Ethernet.begin(mac, myIP);
        server.begin();
        noListen = 0;
      } else server.begin();          // слушатель потерян — поднять заново
    } else { noListen = 0; noListenSince = 0; }
  }

  unsigned long lastLinkCheck = 0;
  unsigned long lastJanitor   = 0;

  void loop() {
    pollInputs();
    syncRelays();                    // ловит и peer-события (конфликт вкл/выкл)

    // Детект связи раз в секунду. У W5100 нет PHY-регистра; входящий HTTP
    // не доказательство — своя же открытая страница глушила бы детект.
    // Честный признак: пир ОТВЕЧАЛ (lastPeerOk>0), а теперь молчит >20с
    // → наш кабель выдернут или пир умер → LCD PEER LOST. Лечится само.
    if (millis() - lastLinkCheck > 1000) {
      lastLinkCheck = millis();
      bool down = (lastPeerOk != 0) && (millis() - lastPeerOk > NET_LOST_MS);
      if (down != peerLost) {
        peerLost = down;
        if (down) peerBand = PEER_OFFLINE;
        lcdDirty = true;
        stateVer++;
      }
    }

    // W5100: всего 4 аппаратных сокета — TIME_WAIT/FIN_WAIT жрут их быстро.
    // Чистим каждую секунду, иначе «пингуется, но HTTP мёртв».
    if (millis() - lastJanitor > 1000) {
      lastJanitor = millis();
      sockJanitor();
    }

    // Последний рубеж самолечения: LISTEN отсутствует >60с несмотря на
    // janitor и ресеты сети → мягкий рестарт (jmp 0): реле сохранятся,
    // веб оживёт сам. Железная смерть чипа — ребут раз в ~1.5 мин, не хуже.
    if (noListenSince && millis() - noListenSince > 60000)
      asm volatile("jmp 0");

    // Sysinfo-оверлей на LCD: окно 2.5с раз в 30с, потом вернуть экран
    if (millis() > nextDbg) { nextDbg = millis() + 30000; dbgUntil = millis() + 2500; lcdDirty = true; }
    else if (dbgUntil && millis() > dbgUntil) { dbgUntil = 0; lcdDirty = true; }

    // Тест реле сам себя не завершит: забыли страницу → авто-выход
    if (testMode && millis() > testModeUntil) exitTest();

    // Дренируем очередь клиентов до 4 за итерацию — пока pollPeer
    // блокирует loop, входящие не должны копиться в очереди.
    for (uint8_t k = 0; k < 4; k++) handleHttp();
    pollPeer();                    // опрашиваем и при «потере» — это путь назад
    lcdDraw();
  }
