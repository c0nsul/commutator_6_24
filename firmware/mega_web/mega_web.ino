    /*
    * mega_web.ino — «Мозги» коммутатора 6×24: веб-управление реле
    * Версия: 7.8 (31.12.2026)
    * ---------------------------------------------------------------
    * УНИВЕРСАЛЬНАЯ прошивка: один бинарник для обоих устройств (А и Б).
    * Различие — только настройки в EEPROM (страница /settings).
    *
    * Функции:
    *   1. Веб-сервер :80 — адаптивная страница (телефон/монитор): шапка
    *      с IP+версией+текущим диапазоном, строка «2 место» (band+port пира),
    *      6 цветных квадратов-диапазонов, один ряд из 4 портов на активном
    *      диапазоне, лейблы портов (EEPROM), плитки TX/RX, частоты,
    *      диапазона и CAT (обновляются раз в 1 с без перезагрузки)
    *   2. Диапазон: ТОЛЬКО входы A8–A13 (PC817, акт. LOW) — у нас нет
    *      аппаратных средств смены диапазона, его задаёт контроллер 6×2.
    *      Веб-выбор диапазона (webBand) ЗАКОММЕНТИРОВАН. Порт выбирается
    *      вебом на активном диапазоне; включается его lastPort.
    *   3. Межстанционная блокировка: обмен UDP :8888 каждые 300 мс (пира нет —
    *      каждые 2 с); 5 с без пакетов → OFFLINE; занятый диапазон на странице —
    *      красный, выбор запрещён (409). С v4.4 и старше НЕ совместимо.
    *   4. API: /api/band, /api/state — антифлуд по IP (429).
    *   5. /settings — смена нашего IP (EEPROM+reboot), IP пира (сразу),
    *      тест связи с пиром, Reboot (jmp 0), живой JSON наш + пира (/dstate).
    *      /help — легенда иконок LCD и статусов. Меню наверху каждой страницы.
    *   6. LCD 1602: строка1 "160M" (+" CAT" если диапазон из DXLog) +
    *      фикс. блок CGRAM-иконок: кол.12 состояние (замок=TX, !=HW≠CAT,
    *      пауза=HLD), кол.13 вышка/X (CAT жив/мёртв), кол.14
    *      •—•/X (пир; мигает = 1W — нас не слышат), кол.15 сердце
    *      (мигает = loop жив). Строка2 "PORT n" / лейбл / IP / частота DXLog.
    *   7. Сеть: только статика — IP из EEPROM → fallback 192.168.0.10.
    *      MAC генерируется при 1-м старте и хранится в EEPROM.
    *   8. Watchdog в режиме прерывания (8 с, без аппаратного сброса): зависший
    *      loop → jmp 0. Счётчик и этап зависания — в .noinit (LCD, /api/state).
    *      W5100 не видит кабель: знаем только, слышим ли вторую плату.
    *   9. /relaytest — тест 24 реле: кнопки ON/OFF + прогон; штатная логика
    *      отключена (testMode) на 5 мин / до ЗАВЕРШИТЬ / ухода со страницы.
    *      Вход только ручной кнопкой; при TX вход и переключения запрещены.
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
    #include <avr/wdt.h>

    const char FW_VERSION[] = "7.8";

    // ------------------------- ПИНЫ (pins.txt) -------------------------

    // Входы диапазонов от контроллера 6×2 через PC817 (активный LOW)
    const uint8_t  BAND_PINS[6]  = {A8, A9, A10, A11, A12, A13};
    const char*    BAND_NAMES[6] = {"160M", "80M", "40M", "20M", "15M", "10M"};
    const uint8_t  BAND_COUNT    = 6;
    const uint8_t  PORT_COUNT    = 4;
    const uint8_t  BANK_COUNT    = 8;
    // Порядок колонок на странице: 10,15,20,40,80,160
    const uint8_t  BAND_UI_ORDER[6] = {5, 4, 3, 2, 1, 0};

    // БАНКИ РЕЛЕ: из общего пула 32 каналов на диапазон выделено по 4.
    // Номер реле = номер канала 16-канальных плат №1/№2 (активный LOW).
    // При смене разводки правится ТОЛЬКО эта таблица.
    const uint8_t RELAY_MAP[BAND_COUNT][PORT_COUNT] = {
      // пины    реле    диапазон
      {22, 23, 24, 25},   //  1–4   160м
      {26, 27, 28, 29},   //  5–8   80м
      {30, 31, 32, 33},   //  9–12  40м
      {34, 35, 36, 37},   // 13–16  20м
      {38, 39, 40, 41},   // 17–20  15м
      {42, 43, 44, 45},   // 21–24  10м
    };
    // Банк внешних пинов: реле 25–32 (плата №2, каналы 9–16) — резерв
    const uint8_t BANK_MAP[BANK_COUNT] = {A0, A1, A2, A3, A4, A5, A6, A7};

    inline uint8_t relayPin(uint8_t band, uint8_t port) {
      return RELAY_MAP[band][port];
    }
    const uint8_t  RELAY_FIRST = 22;       // D22 = 160м порт A
    const uint8_t  RELAY_LAST  = 45;       // D45 = 10м порт D

    const uint8_t  LCD_ADDR   = 0x27;
    const uint8_t  ETH_CS_PIN = 10;
    const uint8_t  SD_CS_PIN  = 4;

    // ------------------------- СЕТЬ -------------------------

    IPAddress FALLBACK_IP(192, 168, 0, 10);    // если EEPROM-IP пуст
    IPAddress FALLBACK_PEER(192, 168, 0, 11);  // пир по умолчанию

    // Обмен между платами — UDP: без соединений, нечему взаимно ждать
    const uint16_t     PEER_PORT        = 8888;
    // CAT: DXLog RadioInfo broadcast — запасной источник диапазона + частота/TX
    const uint16_t     CAT_PORT         = 12060;
    const uint16_t     CAT_TIMEOUT      = 5000;  // без пакетов 5с → CAT нет
    // Частоты диапазонов в Гц (порядок = BAND_NAMES) для freq → band
    const uint32_t FREQ_LO[BAND_COUNT] = {1800000, 3500000, 7000000,
                                          14000000, 21000000, 28000000};
    const uint32_t FREQ_HI[BAND_COUNT] = {2000000, 3800000, 7350000,
                                          14350000, 21450000, 29700000};
    // Мультибанд-группы: порты одной антенны на тройнике (bit = band*4+port).
    // Групп до 7 — столько влезает в свободные биты p[4] пакета пира.
    const uint8_t      MB_GROUPS      = 7;
    const uint16_t     PEER_SEND_MS     = 300;   // период, когда пир слышен
    const uint16_t     PEER_SEND_OFF_MS = 2000;  // пира нет: ARP блокирует ~0.4с
    const uint32_t     PEER_LOST_MS     = 5000;  // нет пакетов → peerAlive=false
    const uint8_t      PEER_MAGIC0      = 0xC6;
    const uint8_t      PEER_MAGIC1      = 0x24;
    const uint8_t      PEER_PKT_LEN     = 5;     // magic0, magic1, band, port, hears
    const uint16_t     PEER_WAIT_MS     = 2000;  // холодный старт: ждать пира
    const uint32_t     TEST_MODE_MS     = 300000;// авто-выход из теста реле, 5 мин

    // Причины блокировки коммутации (blk в /api/state)
    enum {
      BLK_NONE = 0,
      BLK_NO_BAND,
      BLK_TX,
      BLK_BAND,
      BLK_MB,
      BLK_BOOT,
      BLK_TEST,
      BLK_SRC
    };

    // Повторы W5100: 100мс ×3 → пропавший клиент отпускает чип за ~1.5с
    const uint16_t     NET_RTR_MS       = 100;
    const uint8_t      NET_RCR          = 3;
    const uint16_t     SEND_WAIT_MS     = 500;   // нет места в TX → бросаем клиента

    // Антифлуд: мин. интервал между запросами с одного IP
    const uint16_t RL_PAGE_MS = 40;
    const uint16_t RL_API_MS  = 80;
    const uint16_t RL_SET_MS  = 150;
    const uint16_t RL_TEST_MS = 400;

    // ------------------------- EEPROM -------------------------
    // 0-1 magic 0xC6,0x24 | 2 ver | 3 webBand | 4-9 lastPort[6] |
    // 10-13 наш IP | 14-17 IP пира | 18-23 MAC | 24..407 labels[6][4][16]
    // 408 peerGone (оператор: пир физически выключен → липкую блокировку снять)

    const uint8_t  EE_MAGIC0   = 0xC6;
    const uint8_t  EE_MAGIC1   = 0x24;
    const uint8_t  EE_VER      = 3;   // v3: +mbMask (416..443); миграция v2→v3 в cfgLoad
    const uint16_t EE_WEBBAND  = 3;
    const uint16_t EE_LASTPORT = 4;
    const uint16_t EE_IP       = 10;
    const uint16_t EE_PEER     = 14;
    const uint16_t EE_MAC      = 18;
    const uint16_t EE_LABELS   = 24;
    const uint16_t EE_GONE     = 408;   // = EE_LABELS + BAND*PORT*LABEL_LEN
    const uint16_t EE_CAT      = 412;   // catIP: источник DXLog (4 байта)
  const uint16_t EE_MB       = 416;   // mbMask[7] по 4 байта → 416..443
    const uint8_t  LABEL_LEN   = 16;   // 15 символов + '\0'

    // ------------------------- СОСТОЯНИЕ -------------------------

    LiquidCrystal_I2C lcd(LCD_ADDR, 16, 2);
    EthernetServer    server(80);

    int8_t    hwBand  = -1;          // диапазон со входов A8–A13
    int8_t    webBand = -1;          // зарезервировано (веб-выбор диапазона отключён)
    int8_t    curBand = -1;          // эффективный диапазон (hw ? hw : web)
    int8_t    curPort = -1;          // эффективный порт
    // Липкий диапазон: пропали источники → держим последнюю коммутацию.
    // .noinit — переживает тёплый рестарт (WDT/jmp 0); сбрасывается только
    // выключением питания (инициализируется в setup при coldBoot).
    int8_t    holdBand __attribute__((section(".noinit")));
    // что реально включено в реле; .noinit — по нему тёплый рестарт
    // восстанавливает реле (задаётся в setup)
    int8_t    appliedBand __attribute__((section(".noinit")));
    int8_t    appliedPort __attribute__((section(".noinit")));
    int8_t    peerBand = -1;         // ЛИПКИЙ: последний известный диапазон пира —
                                    // при потере связи остаётся занятым до
                                    // возврата пира или флага peerGone
    int8_t    peerPort = -1;           // выбранный порт у пира (для строки «2 место»)
    bool      peerAlive = false;       // пакеты пира приходят (< PEER_LOST_MS)
    bool      peerGone  = false;       // оператор: пир выключен физически (EEPROM)
    uint32_t  bootGraceUntil = 0;      // холодный старт: до пакета пира или +2с
    uint8_t   lastPort[BAND_COUNT];
    char      labels[BAND_COUNT][PORT_COUNT][LABEL_LEN];
    IPAddress myIP, peerIP;
    byte      mac[6];
    bool      peerHearsUs = false;   // пир получает наши пакеты
    bool      peerTxNow   = false;   // наше состояние сменилось — слать сразу
    unsigned long lastPeerRx = 0;
    unsigned long lastPeerTx = 0;
    uint8_t       udpMiss    = 0;   // подряд проходов janitor без UDP-сокета
    EthernetUDP   udp;
    // CAT (DXLog broadcast :12060): частота → диапазон (когда HW молчит),
    // статус TX → заморозка коммутации
    EthernetUDP   catUdp;
    uint32_t      catFreqHz  = 0;
    int8_t        catBand    = -1;
    bool          catActive  = false;
    bool          txHold     = false;   // TX: управление коммутацией запрещено,
    unsigned long lastCatRx  = 0;       // реле держат текущее состояние до RX
                                        // (потеря CAT после TX его не снимает)
    uint8_t       catDrops   = 0;       // пакеты не с catIP (диагностика)
    IPAddress     catIP;                // фильтр источника; 0.0.0.0 = любой
    IPAddress     catLastFrom;          // откуда пришёл последний пакет
    bool          catSockDead = false;  // janitor: CAT-сокет переоткрывался
    // Мультибанд: наши маски портов-участников и группы, занятые пиром
    uint32_t      mbMask[MB_GROUPS];
    uint8_t       peerHeld = 0;         // sticky, как peerBand
    bool      rebootPending = false; // /reboot: jmp 0 после отправки ответа
    bool          beat     = false;  // мигающая * на LCD
    unsigned long lastBeat = 0;
    uint8_t   stateVer = 0;          // версия состояния для авто-refresh страницы
    bool      lcdDirty = true;
    // Тест реле: ручной режим — штатная логика не трогает реле, авто-выход
    bool          testMode      = false;
    unsigned long testModeUntil = 0;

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

    // ------------------------- WATCHDOG + ЧЁРНЫЙ ЯЩИК -------------------------
    // WDT только в режиме прерывания (без аппаратного сброса → бутлоадер не
    // участвует, boot-loop невозможен): loop завис на 8с → ISR → jmp 0.
    // .noinit переживает jmp 0, теряется только при выключении питания.
    enum { ST_SETUP, ST_NET, ST_HTTP, ST_PEER, ST_LCD, ST_N };
    const char* const STAGE_NAMES[ST_N] = {"SETUP", "NET", "HTTP", "PEER", "LCD"};
    struct BlackBox { uint16_t magic; uint16_t resets; uint8_t stage; uint8_t hang;
                      uint8_t netr; };             // сбросы W5100 (netReset)
    BlackBox bb __attribute__((section(".noinit")));
    // менять при смене состава .noinit: после прошивки RAM может уцелеть
    const uint16_t BB_MAGIC = 0x5AC4;

    // Кольцевой лог событий в .noinit: переживает jmp 0 — видно не только
    // смерть, но и события, которые ей предшествовали (страница /debug).
    struct Ev { uint32_t t; uint16_t seq; int8_t a, b; char tag; };
    const uint8_t EV_N = 96;
    Ev       evLog[EV_N] __attribute__((section(".noinit")));
    uint8_t  evHead __attribute__((section(".noinit")));
    uint16_t evSeq  __attribute__((section(".noinit")));   // сквозной номер —
                                                        // millis сбрасывается
                                                        // при jmp 0, seq — нет
    void logEv(char tag, int8_t a, int8_t b) {
      evLog[evHead].t = millis() / 1000;
      evLog[evHead].seq = ++evSeq;
      evLog[evHead].tag = tag; evLog[evHead].a = a; evLog[evHead].b = b;
      evHead = (evHead + 1) % EV_N;
    }

    void selfRestart() {
      bb.hang = bb.stage;
      bb.resets++;
      logEv('X', bb.stage, 0);          // остаётся в .noinit — видно после рестарта
      asm volatile("jmp 0");
    }

    ISR(WDT_vect) { selfRestart(); }

    void stage(uint8_t s) {
      bb.stage = s;
      wdt_reset();
    }

    void wdtStart() {
      cli();
      wdt_reset();
      MCUSR &= ~_BV(WDRF);
      WDTCSR = _BV(WDCE) | _BV(WDE);
      WDTCSR = _BV(WDIE) | _BV(WDP3) | _BV(WDP0);    // 8 с, только прерывание
      sei();
    }

    const char* hangName() {
      if (!bb.resets) return "-";
      return (bb.hang < ST_N) ? STAGE_NAMES[bb.hang] : "?";   // .noinit битый → guard
    }

    // ------------------------- УТИЛИТЫ -------------------------

    // У W5100 4 сокета, а MAX_SOCK_NUM на Mega = 8
    uint8_t sockCount() {
      return Ethernet.hardwareStatus() == EthernetW5100 ? 4 : MAX_SOCK_NUM;
    }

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
        EEPROM.update(EE_CAT + i, catIP[i]);
      }
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        for (uint8_t i = 0; i < 4; i++)
          EEPROM.update(EE_MB + g * 4 + i, (mbMask[g] >> (8 * i)) & 0xFF);
      for (uint8_t i = 0; i < 6; i++) EEPROM.update(EE_MAC + i, mac[i]);
      for (uint8_t b = 0; b < BAND_COUNT; b++)
        for (uint8_t p = 0; p < PORT_COUNT; p++)
          for (uint8_t i = 0; i < LABEL_LEN; i++)
            EEPROM.update(EE_LABELS + (b * PORT_COUNT + p) * LABEL_LEN + i,
                          labels[b][p][i]);
      EEPROM.update(EE_GONE, peerGone ? 1 : 0);
    }

    void cfgDefaults() {
      webBand = -1;
      for (uint8_t i = 0; i < BAND_COUNT; i++) lastPort[i] = 0;
      myIP   = IPAddress(0, 0, 0, 0);      // 0.0.0.0 → fallback 192.168.0.10
      peerIP = FALLBACK_PEER;
      catIP  = IPAddress(0, 0, 0, 0);      // 0.0.0.0 → CAT принимаем с любого
    memset(mbMask, 0, sizeof(mbMask));   // мультибанд-групп нет
      genMac();
      memset(labels, 0, sizeof(labels));
      peerGone = false;
    }

    void cfgLoad() {
      uint8_t ver = EEPROM.read(2);
      if (EEPROM.read(0) != EE_MAGIC0 || EEPROM.read(1) != EE_MAGIC1 ||
          ver < 2 || ver > EE_VER) {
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
        catIP[i]  = EEPROM.read(EE_CAT + i);
      }
      if (catIP[0] == 255) catIP = IPAddress(0, 0, 0, 0);   // EEPROM не писали
      if (ver < 3) {
        // Миграция v2→v3: mbMask в v2 не существовала — 416..443
        // содержат 0xFF → читать их нельзя (все порты во всех группах →
        // обе платы заблокированы: mbHeld/peerHeld = 0x7F, выбор → 409).
        memset(mbMask, 0, sizeof(mbMask));
        for (uint8_t g = 0; g < MB_GROUPS; g++)
          for (uint8_t i = 0; i < 4; i++)
            EEPROM.update(EE_MB + g * 4 + i, 0);
        EEPROM.update(2, EE_VER);
      } else {
        for (uint8_t g = 0; g < MB_GROUPS; g++) {
          uint32_t m = 0;
          for (uint8_t i = 0; i < 4; i++)
            m |= (uint32_t)EEPROM.read(EE_MB + g * 4 + i) << (8 * i);
          mbMask[g] = m & 0xFFFFFFUL;    // только 24 бита портов
        }
      }
      for (uint8_t i = 0; i < 6; i++) mac[i] = EEPROM.read(EE_MAC + i);
      if (mac[0] != 0x02 || mac[1] != 0xDE || mac[2] != 0xAD) {   // мусор → новый MAC
        genMac();
        for (uint8_t i = 0; i < 6; i++) EEPROM.update(EE_MAC + i, mac[i]);
      }
      peerGone = (EEPROM.read(EE_GONE) == 1);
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
        EEPROM.update(EE_CAT + i, catIP[i]);
      }
    }

    // ------------------------- РЕЛЕ / ДИАПАЗОН -------------------------

    void allRelaysOff() {
      for (uint8_t p = RELAY_FIRST; p <= RELAY_LAST; p++) digitalWrite(p, HIGH);
      // BANK A0–A7 — HIGH-активные выходные реле (плата диапазонов) → LOW = off
      for (uint8_t i = 0; i < BANK_COUNT; i++) digitalWrite(BANK_MAP[i], LOW);
    }

    // Выходные реле диапазона (A0–A5): активный HIGH, один из шести —
    // аппаратный сигнал диапазона для внешней платы реле. Дёргаются только
    // из syncRelays → TX-заморозка и тест реле их не трогают.
    void driveBandOut(int8_t b) {
      for (uint8_t i = 0; i < BAND_COUNT; i++)
        digitalWrite(BANK_MAP[i], (int8_t)i == b ? HIGH : LOW);
    }

    int8_t freqToBand(uint32_t hz) {
      for (uint8_t i = 0; i < BAND_COUNT; i++)
        if (hz >= FREQ_LO[i] && hz <= FREQ_HI[i]) return (int8_t)i;
      return -1;
    }

    // Источник диапазона: HW (A8–A13) — основной; DXLog CAT — когда HW нет.
    // Пропали ВСЕ источники (сеть/контроллер) → липкий holdBand: коммутация
    // сохраняется — отпускать антенные реле посреди работы опаснее,
    // чем держать последний диапазон. Живёт в .noinit: переживает тёплый
    // рестарт, сбрасывается только выключением питания.
    // int8_t effBand() { return (hwBand >= 0) ? hwBand : webBand; }
    int8_t effBand() {
      int8_t b = (hwBand >= 0) ? hwBand : catBand;
      if (b >= 0) { holdBand = b; return b; }
      return holdBand;
    }

    // Конфликт: эффективный диапазон совпал с диапазоном пира.
    // peerPort различает «пир ДЕРЖИТ» (реле замкнуты, шлёт реальный порт)
    // и «пир ЗАЯВЛЯЕТ» (ещё не применился, шлёт -1). Иерархия: держу >
    // заявляю. Пир держит → уступаем всегда (если и мы применены на тот
    // же диапазон — гонка cold boot сходится: оба снимутся, заявки
    // разрешит tie-break). Пир заявляет, мы держим → остаёмся. Оба
    // заявляют → младший по IP уступает — deadlock'а нет.
    // Офлайн-пир = держит (липкая блокировка: молчащий мог продолжать
    // работу); снимается возвратом пира или peerGone в /settings. Но если
    // мы держим, а он только заявлял, его пропажа нас не снимает.
    // Аппаратно при конфликте ничего не делаем — веб-баннер +
    // "BAND ERROR" на LCD, кнопки портов заблокированы.
    bool bandConflict() {
      int8_t eb = effBand();
      if (eb < 0 || eb != peerBand) return false;
      if (peerGone && !peerAlive) return false;   // оператор снял блокировку
      if (peerPort < 0 && appliedBand == eb) return false;  // пир заявлял, мы держим
      if (!peerAlive || peerPort >= 0) return true;         // держит или молчит
      IPAddress me = myIP[0] ? myIP : FALLBACK_IP;
      return me[3] > peerIP[3];                   // оба заявляют — младший уступает
    }

    // HW и DXLog CAT не согласны — диагностический флаг (управление по HW)
    bool catMismatch() {
      return hwBand >= 0 && catActive && catBand >= 0 && catBand != hwBand;
    }

    // ------------------------- МУЛЬТИБАНД-ГРУППЫ -------------------------
    // Антенна на тройнике забирает по порту с разных диапазонов. Пока наши
    // реле стоят на члене группы — группа «занята нами» (маска уходит пиру
    // в p[4]). Группа, занятая пиром, блокирует наши порты-члены на выбор.

    uint8_t mbHeld() {                 // группы, которые мы реально держим
      if (appliedBand < 0 || appliedPort < 0) return 0;
      uint32_t bit = 1UL << (appliedBand * PORT_COUNT + appliedPort);
      uint8_t m = 0;
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        if (mbMask[g] & bit) m |= 1 << g;
      return m;
    }

    uint8_t activePeerHeld() {         // группы пира с учётом ручного съёма
      return (peerGone && !peerAlive) ? 0 : peerHeld;
    }

    bool mbConflict() {                // обе станции реально держат одну группу
      return (mbHeld() & activePeerHeld()) != 0;
    }

    int8_t mbGroupOf(uint8_t b, uint8_t p) {   // группа порта или -1
      uint32_t bit = 1UL << (b * PORT_COUNT + p);
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        if (mbMask[g] & bit) return (int8_t)g;
      return -1;
    }

    // Порт запрещён к выбору: входит в группу, занятую пиром
    bool mbBlocked(uint8_t b, uint8_t p) {
      uint8_t held = activePeerHeld();
      if (!held) return false;
      uint32_t bit = 1UL << (b * PORT_COUNT + p);
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        if ((held >> g & 1) && (mbMask[g] & bit)) return true;
      return false;
    }

    // Наш желаемый выбор попал в группу, занятую пиром. Мы ещё НЕ стоим
    // на нём (applied != cur) → просто не применяемся: отбирать группу
    // у держащего пира нельзя — два реле на одной антенне под TX.
    // IP tie-break только при applied == cur: обе платы УЖЕ стоят в
    // одной группе (двойной cold boot, peerHeld пришёл после применения)
    // — младший по IP разжимает, детерминированный победитель.
    bool mbYield() {
      if (curBand < 0 || curPort < 0 || !peerHeld) return false;
      if (peerGone && !peerAlive) return false;
      if (!mbBlocked((uint8_t)curBand, (uint8_t)curPort)) return false;
      if (appliedBand != curBand || appliedPort != curPort) return true;
      IPAddress me = myIP[0] ? myIP : FALLBACK_IP;
      return !(me[3] <= peerIP[3]);
    }

    uint8_t blockReason() {
      if (testMode) return BLK_TEST;
      if (txHold) return BLK_TX;
      if (curBand < 0) return BLK_NO_BAND;
      if (!peerAlive && (long)(millis() - bootGraceUntil) < 0) return BLK_BOOT;
      if (bandConflict()) return BLK_BAND;
      if (mbYield()) return BLK_MB;
      return BLK_NONE;
    }

    uint8_t selectBlockReason(int8_t band, int8_t port) {
      if (testMode) return BLK_TEST;
      if (txHold) return BLK_TX;
      if (band < 0) return BLK_NO_BAND;
      if (band != effBand()) return BLK_SRC;
      if (bandConflict()) return BLK_BAND;
      if (mbBlocked((uint8_t)band, (uint8_t)port)) return BLK_MB;
      return BLK_NONE;
    }

    // Применяет (band, port) к реле, если изменилось
    void syncRelays() {
      if (testMode) return;                    // тест реле — штатная логика молчит
      int8_t nb = effBand();
      int8_t np = (nb >= 0) ? (int8_t)lastPort[nb] : -1;
      if (nb != curBand || np != curPort) {        // реле могут не меняться (конфликт),
        curBand = nb; curPort = np;                // а UI/LCD и пир должны узнать
        lcdDirty = true;
        peerTxNow = true;
        stateVer++;
      }

      // Холодный старт: не коммутируем, пока не услышим пира (≤2с) —
      // убирает гонку «обе платы включили один диапазон до первого UDP».
      if (!peerAlive && (long)(millis() - bootGraceUntil) < 0) return;

      uint8_t br = blockReason();
      int8_t rb = (br == BLK_BAND || br == BLK_MB) ? -1 : nb;
      int8_t rp = (rb >= 0) ? np : -1;
      // TX: полная заморозка — реле (включая выход диапазона) держат текущее
      // состояние, пока трансивер не вернётся в RX. Защита от дурака:
      // никто и ничто не щёлкает антенными реле под излучением.
      if (txHold && (rb != appliedBand || rp != appliedPort)) return;
      if (rb == appliedBand && rp == appliedPort) return;
      allRelaysOff();
      if (rb >= 0) digitalWrite(relayPin(rb, rp), LOW);
      driveBandOut(rb);                          // внешний сигнал диапазона
      appliedBand = rb; appliedPort = rp;
      peerTxNow = true;
      logEv('R', rb, rp);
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
        logEv('W', s, 0);
      }
    }

    // b = -1 → текущий диапазон; p = -1 → lastPort
    // Возврат: HTTP-код (200 OK / 400 / 409 / 423)
    uint16_t doSelect(int b, int p) {
      // Диапазон ДО каста в int8_t: band=256 → 400, а не «диапазон 0»
      if (b < -1 || b >= BAND_COUNT || p < -1 || p >= PORT_COUNT) return 400;
      int8_t band = (b >= 0) ? (int8_t)b : curBand;
      if (band < 0 || band >= BAND_COUNT) return 400;
      int8_t rp2 = (p >= 0) ? (int8_t)p : (int8_t)lastPort[band];
      uint8_t br = selectBlockReason(band, rp2);
      if (br == BLK_TX || br == BLK_SRC || br == BLK_TEST) return 423;
      if (br != BLK_NONE) return 409;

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

    // print(F()) отдаёт по одному байту, а каждый write() клиента — отдельный SEND
    // в чип. Копим и шлём блоками; нет места за SEND_WAIT_MS — клиент брошен,
    // остаток ответа выкидываем.
    class BufOut : public Print {
    public:
      explicit BufOut(EthernetClient &client) : c(client) {}
      using Print::write;
      size_t write(uint8_t b) override {
        if (len == sizeof(buf)) send();
        buf[len++] = b;
        return 1;
      }
      void send() {
        unsigned long t0 = millis();
        while (!dead && len && c.availableForWrite() < (int)len) {
          delay(1);
          wdt_reset();                     // медленный клиент × несколько
          dead = millis() - t0 > SEND_WAIT_MS;   // flush'ей мог бы добить WDT
        }
        if (!dead && len) c.write(buf, len);
        len = 0;
        wdt_reset();
      }
    private:
      EthernetClient &c;
      uint8_t  buf[256];
      uint16_t len  = 0;
      bool     dead = false;
    };

    void sendHead(Print &c, const char* status, const char* ctype) {
      c.print(F("HTTP/1.0 "));
      c.println(status);
      c.print(F("Content-Type: "));
      c.println(ctype);
      c.println(F("Connection: close"));
      c.println();
    }

    void sendJson(Print &c, const char* status, const char* body) {
      sendHead(c, status, "application/json");
      c.print(body);
    }

    void sendErr(Print &c, const char* status, const char* msg) {
      sendHead(c, status, "text/html; charset=utf-8");
      c.print(F("<meta charset=utf-8><body style='background:#222;color:#eee;"
                "font-family:sans-serif;text-align:center'><h3>"));
      c.print(msg);
      c.print(F("</h3><a href='/' style='color:#8af'>← Назад</a>"));
    }

    void redirect(Print &c, const char* to) {
      c.println(F("HTTP/1.0 302 Found"));
      c.print(F("Location: "));
      c.println(to);
      c.println(F("Connection: close"));
      c.println();
    }

    void buildState(char* b, uint16_t n) {
      // Сырые статусы аппаратных сокетов (SnSR hex) — видно зомби вживую
      char sk[2 * MAX_SOCK_NUM + 1] = {0};
      for (uint8_t i = 0; i < sockCount(); i++)
        snprintf(sk + 2 * i, 3, "%02x", EthernetClient(i).status());
      snprintf(b, n, "{\"band\":%d,\"port\":%d,\"peer\":%d,\"pport\":%d,\"pa\":%d,\"hears\":%d,\"hw\":%d,\"hs\":%d,\"sk\":\"%s\",\"up\":%lu,\"rst\":%u,\"hang\":\"%s\",\"netr\":%u,\"ver\":%u,\"fw\":\"%s\",\"ca\":%d,\"cb\":%d,\"cf\":%lu,\"cd\":%u,\"txh\":%d,\"ms\":%d,\"ab\":%d,\"ap\":%d,\"blk\":%u}",
              curBand, curPort, peerBand, peerPort, peerAlive ? 1 : 0, peerHearsUs ? 1 : 0,
              hwBand >= 0 ? 1 : 0, Ethernet.hardwareStatus(), sk, millis() / 1000,
              bb.resets, hangName(), bb.netr, stateVer, FW_VERSION,
              catActive ? 1 : 0, catBand, (unsigned long)catFreqHz,
              catDrops, txHold ? 1 : 0, catMismatch() ? 1 : 0,
              appliedBand, appliedPort, blockReason());
    }

    // ------------------------- ПАРСИНГ ЗАПРОСА -------------------------

    // Строгий int: опциональный минус + ≥1 цифра, дальше & / пробел / конец.
    // «2abc», пустое значение и переполнение → def (раньше atoi давал 2/мусор).
    int getParamInt(const char* q, const char* key, int def) {
      char pat[16];
      snprintf(pat, sizeof(pat), "%s=", key);
      const char* p = strstr(q, pat);
      if (!p) return def;
      if (p > q && p[-1] != '?' && p[-1] != '&') return def;
      p += strlen(pat);
      bool neg = (*p == '-');
      if (neg) p++;
      if (*p < '0' || *p > '9') return def;
      long v = 0;
      while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p++ - '0');
        if (v > 32767) return def;
      }
      if (*p && *p != '&' && *p != ' ') return def;
      return (int)(neg ? -v : v);
    }

    // IP из четырёх октетов a.b.c.d: все обязаны быть и быть 0..255.
    bool parseQuad(const char* q, IPAddress &ip) {
      uint8_t o[4];
      char key[2] = {'a', 0};
      for (uint8_t i = 0; i < 4; i++) {
        key[0] = 'a' + i;
        int v = getParamInt(q, key, -1);
        if (v < 0 || v > 255) return false;
        o[i] = (uint8_t)v;
      }
      ip = IPAddress(o[0], o[1], o[2], o[3]);
      return true;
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

    // Лейбл: только [A-Za-z0-9 _ . - /], макс. 15 символов
    void sanitizeLabel(char* t) {
      uint8_t w = 0;
      for (uint8_t i = 0; t[i] && w < LABEL_LEN - 1; i++) {
        char ch = t[i];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == ' ' || ch == '-' ||
            ch == '_' || ch == '.' || ch == '/') {
          t[w++] = ch;
        }
      }
      t[w] = 0;
    }

    // ------------------------- СТРАНИЦА УПРАВЛЕНИЯ -------------------------

    // Общее верхнее меню для всех страниц; cur — подсветка текущего пункта.
    enum { MN_MAIN, MN_SET, MN_MB, MN_TST, MN_DBG, MN_HELP };
    void menuItem(Print &c, uint8_t idx, uint8_t cur, const char* href,
                  const __FlashStringHelper* label) {
      c.print(F("<a href='"));
      c.print(href);
      c.print('\'');
      if (idx == cur) c.print(F(" class=cur"));
      c.print('>');
      c.print(label);
      c.print(F("</a>"));
    }
    void sendMenu(Print &c, uint8_t cur) {
      c.print(F("<div class=menu>"));
      menuItem(c, MN_MAIN, cur, "/",         F("Главная"));
      menuItem(c, MN_SET,  cur, "/settings", F("Настройки"));
      menuItem(c, MN_MB,   cur, "/mbcfg",    F("Мультибанд"));
      menuItem(c, MN_TST,  cur, "/relaytest",F("Тест реле"));
      menuItem(c, MN_DBG,  cur, "/debug",    F("Лог"));
      menuItem(c, MN_HELP, cur, "/help",     F("Помощь"));
      c.print(F("</div>"));
    }

    void sendMainPage(Print &c) {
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
                ".sq.req{background:#665500;color:#ffd;box-shadow:inset 0 0 0 2px #da6}"
                // TX-заморозка: класс tx на body ставит скрипт, без reload
                "#txw{display:none}body.tx #txw{display:block}"
                "#txcat{display:none}#txcat button{margin-top:8px;padding:8px 12px;"
                "border:0;border-radius:8px;background:#eee;color:#a33;"
                "font-weight:700;cursor:pointer}"
                "body.tx .sq{background:#555;color:#ccc;opacity:.5}"
                "body.tx .port{opacity:.55;pointer-events:none}"
                // Статус-плитки и сводка мультибанд-групп
                ".tiles{display:flex;gap:10px;flex-wrap:wrap;margin-top:20px}"
                ".tile{flex:1 1 230px;padding:14px 10px;border-radius:12px;"
                "text-align:center;background:#333}"
                ".tile div{font-size:15px}"
                ".tile .big{font-size:40px;font-weight:700;margin:6px 0}"
                "#frq .big{font-family:monospace}"
                ".tile.g{background:#1e7a1e}.tile.r{background:#c22}"
                ".tile.y{background:#a66a00}"
                ".mbs{display:flex;gap:8px;flex-wrap:wrap;justify-content:center;"
                "margin-top:16px}"
                ".mbs div{padding:10px 14px;border-radius:8px;font-size:16px}"
                ".ports{display:flex;gap:8px;flex-wrap:wrap}"
                ".pwrap{flex:1 1 0;min-width:72px;text-align:center}"
                ".port{width:100%;padding:18px 6px;border-radius:10px;font-size:18px;"
                "border:0;cursor:pointer;word-break:break-word}"
                ".port.on{background:#28a428;color:#fff;"
                "box-shadow:0 0 0 2px #6d6,0 0 12px #4a4;font-weight:700}"
                ".port.dis{cursor:not-allowed;opacity:.55}"
                // «править» опущено ниже и приглушено — чтобы не попадать
                // туда случайно при выборе порта
                ".ed{display:block;margin:16px auto 0;background:none;border:0;"
                "color:#777;font-size:12px;cursor:pointer;padding:4px}"
                ".mbc{font-size:11px;color:#da6;margin-top:2px}"
                "a{color:#8af;font-size:13px}"
                // верхнее меню (общее для всех страниц)
                ".menu{display:flex;gap:10px;flex-wrap:wrap;margin-bottom:12px;"
                "border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                // Обрыв сети: баннер поверх + элементы управления гаснут
                "#lost{display:none;position:fixed;top:0;left:0;right:0;"
                "background:#c00;color:#fff;font-size:18px;font-weight:700;"
                "padding:10px;text-align:center;z-index:9}"
                "body.dead .bands,body.dead .ports,body.dead .tiles,body.dead .mbs"
                "{opacity:.35;pointer-events:none}"
                // ПК: «диапазон» по центру шапки, «2 место» ниже; мобильная — как была
                "@media(min-width:700px){"
                ".top{position:relative}"
                // .top .cur — только «диапазон:» в шапке; без .top правило
                // съезжало и активный пункт меню (.menu a.cur) — десктоп-баг
                ".top .cur{position:absolute;left:50%;transform:translateX(-50%);top:0}"
                ".peer{margin-top:58px}}"
                "</style></head><body>"));

      char buf[128];                 // UTF-8 кириллица = 2 байта/символ!
      IPAddress lip = Ethernet.localIP();
      int8_t showBand = (appliedBand >= 0) ? appliedBand : curBand;
      // Шапка: название + IP + версия | фактически подключённый диапазон.
      // Статика — через F() в PROGMEM, snprintf только под числа:
      // так переполнение невозможно в принципе.
      c.print(F("<div id=lost>НЕТ СВЯЗИ С УСТРОЙСТВОМ</div>"));
      sendMenu(c, MN_MAIN);
      c.print(F("<div class=top><div><b>КОММУТАТОР</b> <span class=ip>"));
      snprintf(buf, sizeof(buf), "%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
      c.print(buf);
      c.print(F("</span> <span class=ver>v"));
      c.print(FW_VERSION);
      c.print(F("</span></div><div class=cur>подключено: "));
      if (appliedBand >= 0) {
        c.print(BAND_NAMES[appliedBand]);
        if (appliedPort >= 0) { c.print(F(" P")); c.print(appliedPort + 1); }
      } else c.print(F("—"));
      c.print(F("</div></div>"));

      // Вторая строка: состояние второй станции
      c.print(F("<div class=peer>2 место: "));
      if (!peerAlive) {
        c.print(F("<b style='color:#d66'>OFFLINE</b>"));
        if (peerBand >= 0) {                      // липкая блокировка видна
          snprintf(buf, sizeof(buf),
                  " (последний: <b>%s</b>%s)", BAND_NAMES[peerBand],
                  peerGone ? " — разблок." : "");
          c.print(buf);
        } else if (peerGone) c.print(F(" (пир отключён)"));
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
      if (peerAlive && !peerHearsUs)
        c.print(F(" <b style='color:#da6'>(нас не слышит)</b>"));
      c.print(F("</div>"));

      // Место под варнинг: конфликт = HW-команда на занятый диапазон
      bool conflict = bandConflict();
      uint8_t br = blockReason();
      bool hardLock = (br == BLK_TX || br == BLK_BOOT ||
                       br == BLK_TEST || br == BLK_BAND);
      if (conflict) c.print(F("<div class=warn>ДИАПАЗОН ЗАНЯТ!!!!!</div>"));
      c.print(F("<div class=warn id=txw>TX — КОММУТАЦИЯ ЗАМОРОЖЕНА</div>"
                "<div class=warn id=txcat>СВЯЗЬ С DXLog ПОТЕРЯНА ВО ВРЕМЯ ПЕРЕДАЧИ<br>"
                "Коммутация остаётся заблокированной до подтверждения приёма.<br>"
                "<button type=button onclick='txc()'>НЕТ ПЕРЕДАЧИ — СНЯТЬ БЛОКИРОВКУ</button></div>"));
      if (mbYield()) c.print(F("<div class=warn>АНТЕННА ЗАНЯТА ВТОРОЙ СТАНЦИЕЙ</div>"));
      if (mbConflict()) c.print(F("<div class=warn>КОНФЛИКТ МУЛЬТИБАНД-АНТЕННЫ</div>"));
      if (testMode) c.print(F("<div class=warn>ТЕСТ РЕЛЕ — ШТАТНАЯ КОММУТАЦИЯ ОТКЛЮЧЕНА</div>"));

      // Диапазоны — цветные квадраты (индикаторы, выбор только аппаратно)
      c.print(F("<div class=lbl>Диапазоны:</div><div class=bands>"));
      for (uint8_t ui = 0; ui < BAND_COUNT; ui++) {
        uint8_t b = BAND_UI_ORDER[ui];
        c.print(F("<div class='sq "));
        c.print((b == appliedBand) ? F("on")
                : (b == peerBand && b != appliedBand) ? F("busy")
                : (b == curBand) ? F("req") : F("off"));
        c.print(F("'>"));
        c.print(BAND_NAMES[b]);
        c.print(F("</div>"));
      }
      c.print(F("</div>"));

      if (appliedBand >= 0 && curBand >= 0 &&
          (curBand != appliedBand || curPort != appliedPort)) {
        c.print(F("<div class=lbl>Запрошен: "));
        c.print(BAND_NAMES[curBand]);
        if (curPort >= 0) { c.print(F(" P")); c.print(curPort + 1); }
        c.print(F(" — ожидание переключения</div>"));
      }

      // Один ряд портов — по фактически подключённому диапазону
      if (showBand >= 0) {
        snprintf(buf, sizeof(buf), "<div class=lbl>Порты на %s:</div>",
                BAND_NAMES[showBand]);
        c.print(buf);
        c.print(F("<div class=ports>"));
        for (uint8_t p = 0; p < PORT_COUNT; p++) {
          // Зелёный = реле физически включено (при конфликте ничего не включено)
          bool act = (showBand == appliedBand && appliedPort >= 0 &&
                      p == (uint8_t)appliedPort);
          int8_t mbg = mbGroupOf((uint8_t)showBand, p);      // группа или -1
          bool mbb = mbBlocked((uint8_t)showBand, p);        // занят пиром
          c.print(F("<div class=pwrap><button class='port "));
          c.print(act ? F("on") : (mbb ? F("busy") : F("off")));
          if (hardLock || mbb) {
            c.print(F(" dis' disabled>"));
          } else {
            snprintf(buf, sizeof(buf),
                    "' onclick=\"location='/set?band=%d&port=%u'\">", showBand, p);
            c.print(buf);
          }
          if (labels[showBand][p][0]) {
            c.print(labels[showBand][p]);
          } else {
            c.print('P');
            c.print(p + 1);
          }
          snprintf(buf, sizeof(buf),
                  "</button><button class=ed onclick=\"edL(%d,%u,'%s')\">"
                  "✎ править</button>",
                  showBand, p, labels[showBand][p]);
          c.print(buf);
          if (mbg >= 0) {
            snprintf(buf, sizeof(buf), "<div class=mbc>мультибанд, группа %d</div>", mbg);
            c.print(buf);
          }
          c.print(F("</div>"));
        }
        c.print(F("</div>"));
      } else {
        c.print(F("<div class=lbl>Нет активного диапазона</div>"));
      }

      // Плитки наполняет только скрипт (U): при загрузке и из каждого опроса
      c.print(F("<div class=tiles>"
                "<div class=tile id=trx><div>Трансивер</div><div class=big></div><div></div></div>"
                "<div class=tile id=frq><div>Частота</div><div class=big></div><div></div></div>"
                "<div class=tile id=src><div>Диапазон</div><div class=big></div><div></div></div>"
                "<div class=tile id=cat><div>Связь с логом</div><div class=big></div><div></div></div>"
                "</div>"));

      // Сводка только настроенных мультибанд-групп (меняется редко → без live)
      c.print(F("<div class=mbs>"));
      uint8_t ours = mbHeld();
      uint8_t theirsMask = activePeerHeld();
      for (uint8_t g = 0; g < MB_GROUPS; g++) {
        if (!mbMask[g]) continue;
        bool mine = ours >> g & 1;
        bool theirs = theirsMask >> g & 1;
        bool conf = mine && theirs;
        snprintf(buf, sizeof(buf), "<div class=%s>Мультибанд-группа %u: ",
                conf ? "busy" : mine ? "on" : theirs ? "busy" : "off", g);
        c.print(buf);
        if (conf) c.print(F("КОНФЛИКТ — антенна занята обеими станциями"));
        else if (mine) {
          snprintf(buf, sizeof(buf), "занята нами — %s, ", BAND_NAMES[appliedBand]);
          c.print(buf);
          if (labels[appliedBand][appliedPort][0]) c.print(labels[appliedBand][appliedPort]);
          else { c.print('P'); c.print(appliedPort + 1); }
        } else c.print(theirs ? F("занята второй станцией") : F("свободна"));
        c.print(F("</div>"));
      }
      c.print(F("</div>"));

      // Перезагрузка только при смене ver; TX, частота и источники — на месте
      snprintf(buf, sizeof(buf), "%u", stateVer);
      c.print(F("<script>var S="));
      c.print(buf);
      c.print(F(",N=["));
      for (uint8_t i = 0; i < BAND_COUNT; i++) {
        snprintf(buf, sizeof(buf), "'%s',", BAND_NAMES[i]);
        c.print(buf);
      }
      char state[300];
      buildState(state, sizeof(state));
      c.print(F("],I="));
      c.print(state);
      c.print(F(";function $(i){return document.getElementById(i)}"
                "function T(i,c,v,s){var t=$(i);t.className='tile '+c;"
                "t.children[1].textContent=v;t.children[2].textContent=s}"
                "function U(j){document.body.classList.toggle('tx',!!j.txh);"
                "$('txcat').style.display=(j.txh&&!j.ca)?'block':'none';"
                // TX важнее потери CAT: последняя передача держит блокировку
                "if(j.txh)T('trx','r','TX',j.ca?'передача — переключение заблокировано':'последнее состояние — передача, CAT потерян');"
                "else if(!j.ca)T('trx','','—','нет данных от DXLog');"
                "else T('trx','g','RX','приём — можно переключать');"
                "var f=j.cf?(j.cf/1e6).toFixed(5):'';"
                "T('frq','',f?f.slice(0,-2)+'.'+f.slice(-2):'—',f?'МГц':'нет данных от DXLog');"
                "var b=N[j.band],ab=N[j.ab];"
                "if(j.ab>=0){var s='',c='';"
                "if(j.band==j.ab&&j.port==j.ap){"
                "if(j.hw)s='от контроллера';"
                "else if(j.cb>=0)s='по частоте из DXLog';"
                "else{s='нет сигнала диапазона — остаётся последний';c='y'}"
                "}else if(j.band>=0){s='запрошен '+b+(j.port>=0?' P'+(j.port+1):'');c='y'}"
                "else s='порт '+(j.ap+1);"
                "T('src',c,ab,s);"
                "}else if(j.band>=0){"
                "var w=j.blk==2?'TX — переключение после приёма':"
                "j.blk==3?'диапазон занят второй станцией':"
                "j.blk==4?'антенна занята второй станцией':"
                "j.blk==5?'ожидание второй станции':"
                "j.blk==6?'тест реле':"
                "j.blk==7?'другой диапазон':'нет подключения';"
                "T('src','y',b,w);"
                "}else T('src','','—','нет сигнала диапазона');"
                "if(!j.ca)T('cat','','CAT —','DXLog не отвечает');"
                "else if(j.ms)T('cat','y','CAT ≠','DXLog показывает '+N[j.cb]+"
                "', работаем по контроллеру');"
                "else T('cat','g','CAT','DXLog на связи')}"
                "function lost(x){document.body.classList.toggle('dead',x);"
                "$('lost').style.display=x?'block':'none'}"
                // следующий опрос — только после ответа: запросы не копятся на
                // 4 сокетах W5100; зависший запрос обрывается через 3 с
                "function P(){var a=new AbortController(),"
                "t=setTimeout(function(){a.abort()},3000);"
                "fetch('/api/state',{signal:a.signal}).then(function(r){"
                "if(!r.ok)return 0;lost(0);return r.json()})"
                ".then(function(j){if(j){if(j.ver!=S)location.reload();else U(j)}})"
                ".catch(function(){lost(1)})"
                ".then(function(){clearTimeout(t);setTimeout(P,1000)})}"
                "function txc(){if(confirm('Перед снятием блокировки убедитесь, что трансивер НЕ передаёт. Снять блокировку?'))"
                "fetch('/txclear').then(function(r){if(!r.ok)alert('Не удалось снять блокировку')})"
                ".catch(function(){alert('Нет связи с устройством')})}"
                "U(I);setTimeout(P,1000);"
                "function edL(b,p,cur){var t=prompt('LABEL порта (лат., до 15):',cur);"
                "if(t!==null){fetch('/label?b='+b+'&p='+p+'&t='+"
                "encodeURIComponent(t.slice(0,15))).then(function(){location.reload()})}}"
                "</script></body></html>"));
    }

    // ------------------------- СТРАНИЦА НАСТРОЕК -------------------------

    void ipInputs(Print &c, const char* prefix, IPAddress ip) {
      char buf[64];
      for (uint8_t i = 0; i < 4; i++) {
        snprintf(buf, sizeof(buf),
                "<input name=%c size=3 maxlength=3 value=%u>", prefix[0] + i, ip[i]);
        c.print(buf);
        if (i < 3) c.print('.');
      }
    }

    void sendSettingsPage(Print &c) {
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
                "#lost{display:none;position:fixed;top:0;left:0;right:0;"
                "background:#c00;color:#fff;font-size:18px;font-weight:700;"
                "padding:10px;z-index:9}"
                ".menu{display:flex;gap:10px;flex-wrap:wrap;justify-content:center;"
                "margin-bottom:12px;border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                "</style></head><body><div id=lost>НЕТ СВЯЗИ С УСТРОЙСТВОМ</div>"));
      sendMenu(c, MN_SET);
      c.print(F("<h3>НАСТРОЙКИ СЕТИ</h3>"));

      char buf[96];
      IPAddress lip = Ethernet.localIP();
      snprintf(buf, sizeof(buf), "<div>Текущий IP: <b>%u.%u.%u.%u</b> | v%s</div>",
              lip[0], lip[1], lip[2], lip[3], FW_VERSION);
      c.print(buf);

      c.print(F("<form action='/setip'>Наш IP: "));
      ipInputs(c, "a", myIP);
      c.print(F(" <button>Сохранить</button></form>"
                "<div class=note>Наш IP применится после перезагрузки</div>"
                "<form action='/setpeer'>IP второго CPU: "));
      ipInputs(c, "a", peerIP);
      c.print(F(" <button>Сохранить</button></form>"
                "<form action='/setcat'>CAT IP (DXLog): "));
      ipInputs(c, "a", catIP);
      c.print(F(" <button>Сохранить</button></form>"
                "<div class=note>0.0.0.0 = принимать DXLog от любого адреса</div>"
                "<form action='/setgone'><label>"
                "<input type=checkbox name=on value=1"));
      c.print(peerGone ? " checked" : "");
      c.print(F("> второй CPU выключен физически (снять блокировку диапазона)"
                "</label> <button>Сохранить</button></form>"
                "<button onclick=\"testP()\">Тест связи с пиром</button>"
                "<pre id=tr></pre>"
                "<button onclick=\"if(confirm('Перезагрузить устройство?'))fetch('/reboot')\">Reboot</button>"
                "<button onclick=\"location='/relaytest'\">ТЕСТ РЕЛЕ</button>"
                "<button onclick=\"location='/mbcfg'\">МУЛЬТИБАНД</button>"
                "<button onclick=\"location='/debug'\">DEBUG LOG</button>"
                "<div class=note>Состояние (обновляется каждые 2 с):</div>"
                "<pre id=st style='text-align:left;font-size:12px;display:inline-block'></pre>"
                "<script>var BN=['160M','80M','40M','20M','15M','10M'];"
                "function testP(){var el=document.getElementById('tr');"
                "el.style.color='#8f8';el.textContent='Запрос...';"
                "fetch('/testpeer').then(function(r){if(!r.ok)throw'HTTP '+r.status;"
                "return r.json()})"
                ".then(function(j){"
                "if(j.ok){var b=(j.band>=0&&j.band<6)?(BN[j.band]):'нет (свободен)';"
                "el.style.color=j.hears?'#6d6':'#da6';"
                "el.textContent='СВЯЗЬ OK — пакет '+j.age+' ms назад — peer band: '+b+"
                "(j.hears?'':' — НО пир нас не слышит');}"
                "else{el.style.color='#d66';"
                "el.textContent='НЕТ СВЯЗИ: '+j.peer;}})"
                ".catch(function(e){el.style.color='#d66';"
                "el.textContent=(e=='HTTP 429')?'СЛИШКОМ ЧАСТО — подождите пару "
                "секунд и нажмите ещё раз':'ОШИБКА: '+e;})}"
                "function fmt(o){var s='';for(var k in o)s+=k+':  '+"
                "JSON.stringify(o[k])+'\\n';return s}"
                "function lost(x){document.getElementById('lost').style.display="
                "x?'block':'none'}"
                "function stPoll(){var el=document.getElementById('st');"
                "fetch('/dstate').then(function(r){lost(0);return r.json()})"
                ".then(function(j){el.style.color='#8f8';el.textContent='МЫ:\\n'+"
                "fmt(j.us)+'ПИР:\\n'+(j.peer.ok===false?'OFFLINE':fmt(j.peer));})"
                ".catch(function(){lost(1);el.style.color='#f66';"
                "el.textContent='НЕТ СВЯЗИ С УСТРОЙСТВОМ'})}"
                "setInterval(stPoll,2000);stPoll();"
                "</script></body></html>"));
    }

    // ------------------------- ОБМЕН С ПИРОМ (UDP) -------------------------

    void peerReset() {
      // peerBand/peerPort НЕ стираем: потеря связи ≠ пир выключился.
      // Последний известный диапазон продолжает считаться занятым (липкая
      // блокировка), пока пир не вернётся или оператор не поставит peerGone.
      peerAlive = false;
      peerHearsUs = false;
      logEv('P', peerBand, 0);
      stateVer++;
      lcdDirty = true;
    }

    void peerForget() {                   // смена IP пира вручную — старая
      peerReset();                        // блокировка не канает: забываем всё
      peerBand = -1;
      peerPort = -1;
      peerHeld = 0;
    }

    void peerReceive() {
      for (uint8_t k = 0; k < 8; k++) {
        int n = udp.parsePacket();
        if (n <= 0) return;
        uint8_t p[PEER_PKT_LEN];
        // Пакет надо ДОЧИТАТЬ в любом случае: недочитанный _remaining
        // вернётся следующим parsePacket() тем же числом — мусорный пакет
        // без дренажа заблокирует канал пира навсегда (до ребута).
        if (n != PEER_PKT_LEN || udp.remoteIP() != peerIP ||
            udp.read(p, sizeof(p)) != PEER_PKT_LEN ||
            p[0] != PEER_MAGIC0 || p[1] != PEER_MAGIC1) {
          uint8_t dump[16];
          while (udp.read(dump, sizeof(dump)) > 0) {}
          continue;
        }
        int8_t b = (int8_t)p[2], pp = (int8_t)p[3];
        if (b < -1 || b >= BAND_COUNT || pp < -1 || pp >= PORT_COUNT) continue;
        lastPeerRx = millis();
        if (!peerAlive || peerGone) {         // пир вернулся — ручной съём
          peerAlive = true;                   // блокировки больше не актуален
          if (peerGone) EEPROM.update(EE_GONE, 0);
          peerGone = false;
          logEv('P', b, 1);
          stateVer++;
          lcdDirty = true;
        }
        // p[4]: bit0 = «я вас слышу», биты 1-7 = маска занятых mb-групп
        bool hears = (p[4] & 1) != 0;
        uint8_t held = p[4] >> 1;
        if (b == peerBand && pp == peerPort && hears == peerHearsUs &&
            held == peerHeld) continue;
        peerBand = b; peerPort = pp; peerHearsUs = hears; peerHeld = held;
        stateVer++;
        lcdDirty = true;              // конфликт мог появиться/исчезнуть
      }
    }

    void peerSend() {
      uint16_t every = peerAlive ? PEER_SEND_MS : PEER_SEND_OFF_MS;
      if (!peerTxNow && millis() - lastPeerTx < every) return;
      peerTxNow = false;
      lastPeerTx = millis();
      // Пир должен видеть ФИЗИЧЕСКОЕ состояние: при TX-заморозке шлём
      // appliedBand (диапазон, на котором реле реально стоят и излучают),
      // а не curBand (куда хотели перейти). Нет applied → ЗАЯВКА:
      // band = curBand (конфликт-вето и гонка cold boot работают по
      // заявке), port = -1 — так пир отличает «держу» от «заявляю»
      // и не снимает держащего чужой заявкой.
      int8_t sb = (appliedBand >= 0) ? appliedBand : curBand;
      int8_t sp = (appliedBand >= 0) ? appliedPort : (int8_t)-1;
      const uint8_t p[PEER_PKT_LEN] = {PEER_MAGIC0, PEER_MAGIC1, (uint8_t)sb,
                                      (uint8_t)sp,
                                      (uint8_t)(peerAlive | (mbHeld() << 1))};
      if (udp.beginPacket(peerIP, PEER_PORT)) {
        udp.write(p, sizeof(p));
        if (!udp.endPacket()) logEv('p', 1, 0);   // TX не ушёл
      } else logEv('p', 0, 0);          // нет свободного UDP-сокета
    }

    void pollPeerRx() {
      bool wasOffline = !peerAlive;
      peerReceive();
      if (wasOffline && peerAlive) peerTxNow = true;  // сразу ответить
      if (peerAlive && millis() - lastPeerRx > PEER_LOST_MS) peerReset();
    }

    // ------------------------- CAT: DXLog UDP :12060 -------------------------
    // RadioInfo XML: <Freq> (единицы 0.1 Гц) → диапазон, <isTransmitting> →
    // TX-заморозка. Принимаем только с catIP (0.0.0.0 = любой источник).
    // Чужие пакеты на порту — лог 'c' с последним октетом IP: сразу видно,
    // почему «частота не появляется».

    void catReceive() {
      for (uint8_t k = 0; k < 4; k++) {
        int n = catUdp.parsePacket();
        if (n <= 0) return;
        char buf[352];
        int len = catUdp.read(buf, sizeof(buf) - 1);
        if (len <= 0) continue;
        buf[len] = 0;
        if (n > len) {                    // хвост пакета — дочитать в никуда,
          uint8_t dump[32];               // иначе он вернётся «новым» пакетом
          while (catUdp.read(dump, sizeof(dump)) > 0) {}
        }
        IPAddress from = catUdp.remoteIP();
        if (catIP[0] && from != catIP) {
          if (catDrops < 255) catDrops++;
          logEv('c', (int8_t)from[3], 0);
          continue;
        }
        if (!strstr(buf, "RadioInfo")) continue;   // чужой UDP на :12060 — не CAT
        lastCatRx = millis();
        catLastFrom = from;
        if (!catActive) { catActive = true; logEv('C', -1, 1); stateVer++; lcdDirty = true; }
        char* f = strstr(buf, "<Freq>");
        if (f) {
          catFreqHz = (uint32_t)atol(f + 6) * 10;    // DXLog: единицы 0.1 Гц
          int8_t nb = freqToBand(catFreqHz);
          if (nb != catBand) {
            catBand = nb;
            logEv('C', nb, 1);
            stateVer++; lcdDirty = true;
          }
        }
        char* t = strstr(buf, "Transmitting>");      // isTransmitting/IsTransmitting
        if (t) {
          bool tx = (strncmp(t + 13, "True", 4) == 0);
          if (tx != txHold) {
            txHold = tx;
            logEv('C', 9, tx ? 1 : 0);
            lcdDirty = true;        // без stateVer: веб берёт txh из опроса
          }
        }
      }
    }

    void pollCat() {
      catReceive();
      if (catActive && millis() - lastCatRx > CAT_TIMEOUT) {
        catActive = false; catBand = -1; catFreqHz = 0;
        logEv('C', 0, 0);
        stateVer++; lcdDirty = true;
      }
    }

    // ------------------------- ТЕСТ СВЯЗИ (/testpeer) -------------------------

    void testPeer(Print &c) {
      char out[96];
      if (peerAlive) {
        snprintf(out, sizeof(out),
                "{\"ok\":true,\"age\":%lu,\"peer\":\"%u.%u.%u.%u\",\"band\":%d,\"hears\":%s}",
                (unsigned long)(millis() - lastPeerRx),
                peerIP[0], peerIP[1], peerIP[2], peerIP[3], peerBand,
                peerHearsUs ? "true" : "false");
      } else {
        snprintf(out, sizeof(out), "{\"ok\":false,\"peer\":\"%u.%u.%u.%u\"}",
                peerIP[0], peerIP[1], peerIP[2], peerIP[3]);
      }
      sendJson(c, "200 OK", out);
    }

    // ------------------------- МУЛЬТИБАНД (/mbcfg) -------------------------

    void sendMbCfgPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width'>"
                "<title>Мультибанд</title><style>"
                "body{font-family:sans-serif;background:#222;color:#eee;"
                "text-align:center;margin:10px}"
                ".grp{border:1px solid #444;border-radius:10px;margin:12px auto;"
                "padding:10px;max-width:560px;text-align:left}"
                ".row{display:flex;gap:10px;align-items:center;margin:4px 0}"
                ".bd{width:48px;font-weight:700;color:#8af;text-align:right}"
                "button{border:0;border-radius:8px;padding:6px 12px;cursor:pointer;"
                "font-size:14px;background:#666;color:#fff;margin:4px}"
                "label{font-size:12px;color:#999}"
                ".note{color:#aa8;font-size:13px;text-align:center}a{color:#8af}"
                ".menu{display:flex;gap:10px;flex-wrap:wrap;justify-content:center;"
                "margin-bottom:12px;border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                "</style></head><body>"));
      sendMenu(c, MN_MB);
      c.print(F("<h3>МУЛЬТИБАНД-ГРУППЫ</h3>"
                "<div class=note>Группа = порты одной антенны на тройнике "
                "(по одному на диапазон). Пока антенна занята — её порты "
                "блокируются у второй станции. Отметьте НАШИ порты-члены.<br>"
                "Тот же номер группы настройте и на второй плате — под её "
                "порты. Пустая группа не действует; «Удалить» = маска 0.</div>"));

      char buf[80];
      for (uint8_t g = 0; g < MB_GROUPS; g++) {
        snprintf(buf, sizeof(buf),
                "<div class=grp id=g%u><b>Группа %u</b>", g, g);
        c.print(buf);
        if (!mbMask[g]) c.print(F(" <span class=note>(пустая)</span>"));
        for (uint8_t b = 0; b < BAND_COUNT; b++) {
          snprintf(buf, sizeof(buf), "<div class=row><span class=bd>%s</span>",
                  BAND_NAMES[b]);
          c.print(buf);
          for (uint8_t p = 0; p < PORT_COUNT; p++) {
            snprintf(buf, sizeof(buf),
                    "<label><input type=checkbox data-i=%u%s>P%u</label>",
                    b * PORT_COUNT + p,
                    (mbMask[g] >> (b * PORT_COUNT + p) & 1) ? " checked" : "",
                    p + 1);
            c.print(buf);
          }
          c.print(F("</div>"));
        }
        c.print(F("<button onclick=\"save("));
        c.print(g);
        c.print(F(")\">Сохранить</button><button onclick=\"del("));
        c.print(g);
        c.print(F(")\">Удалить</button></div>"));
      }
      c.print(F("<div class=note><a href='/'>← На главную</a> · "
                "<a href='/settings'>Настройки</a></div>"
                "<script>function save(g){var m=0;"
                "document.querySelectorAll('#g'+g+' input')"
                ".forEach(function(cb){if(cb.checked)m|=(1<<+cb.dataset.i)});"
                "location='/mbset?g='+g+'&m='+m.toString(16)}"
                "function del(g){if(confirm('Удалить группу '+g+'?'))"
                "location='/mbset?g='+g+'&m=0'}</script></body></html>"));
    }

    // ------------------------- ТЕСТ РЕЛЕ (/relaytest) -------------------------

    void enterTest() {
      if (testMode) { testModeUntil = millis() + TEST_MODE_MS; return; }
      testMode = true;
      logEv('T', 1, 0);
      testModeUntil = millis() + TEST_MODE_MS;
      allRelaysOff();                  // предсказуемое состояние — всё выключено
      appliedBand = -1;                // иначе главная врёт: рисует «on» на
      appliedPort = -1;                // физически выключенном порту
      peerTxNow = true;
      stateVer++;
      lcdDirty = true;
    }
    void exitTest() {
      testMode = false;
      logEv('T', 0, 0);
      appliedBand = -2;                // форсировать resync к реальному состоянию
      stateVer++;
      lcdDirty = true;
    }

    void sendRelayTestPage(Print &c) {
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
                "button:disabled{opacity:.35;cursor:not-allowed}#start{background:#a63}"
                "#msg{color:#8f8;min-height:18px}a{color:#8af}.note{color:#aa8;font-size:13px}"
                ".menu{display:flex;gap:10px;flex-wrap:wrap;justify-content:center;"
                "margin-bottom:12px;border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                "</style></head><body>"));
      sendMenu(c, MN_TST);
      c.print(F("<h3>ТЕСТ РЕЛЕ</h3>"
                "<div class=note>Режим включается только кнопкой и с подтверждением. "
                "Штатная логика отключается на 5 мин. При передаче (TX) вход и "
                "переключения запрещены.<br>"
                "Клик — ВКЛ/ВЫКЛ и залипает (зелёный = ON, проверяйте линию). "
                "ПРОГОН — бегущий щелчок по всем 32; &#9654; — по строке.</div>"
                "<div class=ctl><button class=big id=start onclick='startT()'>ВКЛЮЧИТЬ ТЕСТ</button>"
                "<button class='big tctl' disabled onclick='swp()'>ПРОГОН</button>"
                "<button class='big tctl' disabled onclick='off24()'>ВСЕ OFF</button>"
                "<button class='big tctl' disabled onclick='quit()'>ЗАВЕРШИТЬ</button></div>"
                "<div id=grid></div><div id=msg></div>"
                "<script>"
                "var BN=['160M','80M','40M','20M','15M','10M','BANK'],B=[],"
                "g=document.getElementById('grid'),"
                "m=document.getElementById('msg'),busy=0,tm=0,own=0;"
                "for(var b=0;b<7;b++){var n=b<6?4:8,r=document.createElement('div');"
                "r.className='row';"
                "r.innerHTML='<div class=bn>'+BN[b]+'</div>';"
                "for(var p=0;p<n;p++){(function(i){var t=document.createElement('button');"
                "t.className='rel';t.disabled=true;t.innerHTML=nm(i)+'<br>#'+(i+1);"
                "t.onclick=function(){tgl(i)};B.push(t);r.appendChild(t)})(b<6?b*4+p:24+p)}"
                "var sw=document.createElement('button');sw.className='rel';sw.disabled=true;"
                "sw.innerHTML='&#9654;';sw.onclick=(function(s,c){"
                "return function(){swpR(s,c)}})(b<6?b*4:24,n);"
                "r.appendChild(sw);g.appendChild(r)}"
                "function nm(i){return i<24?'P'+(i%4+1):'B'+(i-23)}"
                "function pt(i,o){B[i].className='rel'+(o?' on':'');"
                "B[i].innerHTML=nm(i)+'<br>'+(o?'ON #':'#')+(i+1);}"
                "function ctl(x){var q=document.querySelectorAll('.rel,.tctl');"
                "for(var i=0;i<q.length;i++)q[i].disabled=!x;"
                "document.getElementById('start').style.display=x?'none':'';"
                "if(!x)m.textContent='режим теста выключен';}"
                "function st(){fetch('/trelstate').then(function(r){return r.json()})"
                ".then(function(j){if(j.ok){tm=!!j.t;if(!tm)own=0;"
                "var q=parseInt(j.m,16);"
                "for(var i=0;i<32;i++)pt(i,(q>>i)&1);ctl(tm)}})"
                ".catch(function(){m.textContent='ERR — сервер молчит'})}"
                "function tgl(i){if(!tm)return;"
                "fetch('/trel?i='+i).then(function(r){return r.json()})"
                ".then(function(j){if(j.ok)pt(i,j.on);"
                "else if(j.err=='tx')m.textContent='TX — переключение заморожено до RX';"
                "else m.textContent='не в тесте'})"
                ".catch(function(){m.textContent='ERR — сервер молчит'})}"
                "function off24(){if(!tm)return;fetch('/trelall')"
                ".then(function(r){return r.json()})"
                ".then(function(j){if(j.ok)st();"
                "else if(j.err=='tx')m.textContent='TX — переключение заморожено до RX';"
                "else m.textContent='не в тесте'})"
                ".catch(function(){m.textContent='ERR — сервер молчит'})}"
                "function swpR(s,c){if(busy||!tm)return;busy=1;"
                "m.textContent='прогон...';var i=0,e=0;(function nx(){"
                "if(i>=c){busy=0;m.textContent=e?('готово, сбоев '+e):'готово';return}"
                "fetch('/trel?i='+(s+i)+'&v=1').then(function(r){return r.json()})"
                ".then(function(j){if(j.err=='tx'){busy=0;"
                "m.textContent='TX — прогон остановлен до RX (проверьте ON)';st();return}"
                "if(!j.ok)e++;setTimeout(function(){fetch('/trel?i='+(s+i)+'&v=0')"
                ".then(function(r){return r.json()})"
                ".then(function(k){if(k.err=='tx'){busy=0;"
                "m.textContent='TX — прогон остановлен до RX (проверьте ON)';st();return}"
                "if(!k.ok)e++;i++;setTimeout(nx,200)})"
                ".catch(function(){e++;i++;setTimeout(nx,200)})},700)})"
                ".catch(function(){e++;i++;setTimeout(nx,200)})})()}"
                "function swp(){swpR(0,32)}"
                "function startT(){if(!confirm('ВНИМАНИЕ! Ручной тест отключает штатную логику и может разомкнуть антенну. Трансивер точно не передаёт?'))return;"
                "fetch('/tmode?on=1').then(function(r){return r.json()})"
                ".then(function(j){if(j.ok&&j.t){own=1;st()}"
                "else if(j.err=='tx')m.textContent='TX — вход в тест запрещён до RX';"
                "else m.textContent='не удалось включить тест'})"
                ".catch(function(){m.textContent='ERR — сервер молчит'})}"
                "function quit(){fetch('/tmode?on=0').then(function(){location='/settings'})}"
                "window.addEventListener('pagehide',function(){"
                "if(own)fetch('/tmode?on=0',{keepalive:true}).catch(function(){})});"
                "st();"
                "</script></body></html>"));
    }

    // Один запрос = наш state + пир (band/port из последнего UDP-пакета).
    void doubleState(Print &c) {
      char ub[300], out[380];
      buildState(ub, sizeof(ub));
      snprintf(out, sizeof(out),
              "{\"us\":%s,\"peer\":{\"band\":%d,\"port\":%d,\"ok\":%s}}",
              ub, peerBand, peerPort,
              peerAlive ? "true" : "false");
      sendJson(c, "200 OK", out);
    }

    // ------------------------- СТРАНИЦА ДЕБАГА (/debug) -------------------------

    void sendDebugPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width'>"
                "<title>Debug log</title><style>"
                "body{font-family:monospace;background:#222;color:#eee;text-align:center}"
                "table{margin:auto;border-collapse:collapse;font-size:13px}"
                "td{padding:1px 10px;text-align:left;border-bottom:1px solid #333}"
                "tr:nth-child(odd){background:#262626}.dead{color:#f66;font-size:18px}"
                ".lg{color:#8af;font-size:11px;line-height:1.6}"
                ".menu{display:flex;gap:10px;flex-wrap:wrap;justify-content:center;"
                "margin-bottom:12px;border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                "</style></head><body>"));
      sendMenu(c, MN_DBG);
      c.print(F("<h3>DEBUG LOG <span id=st></span></h3><div id=alive></div>"
                "<table id=log></table>"
                "<div class=lg>H=HTTP запрос(1-я буква пути,IP) h=ответ отправлен "
                "(фоновые опросы страниц в лог не пишутся) "
                "S=сокет убит(индекс,статус hex) N=сеть(0=netReset,1=begin,2=CAT-sock) "
                "P=пир(диапазон,1=жив/0=lost) W=HW-диапазон R=реле(band,port) "
                "T=тест p=UDP-отправка не удалась B=boot(1=холод) X=рестарт(этап) "
                "C=CAT(band/8=ручное снятие TX/9=TX,1=жив/0=lost) c=чужой UDP(октет IP) "
                "M=мультибанд(группа,1=есть/0=удалена)</div>"
                "<script>var T={'H':'HTTP req','h':'HTTP ok','S':'sock kill',"
                "'N':'net','P':'peer','W':'HW band','R':'relay','T':'test',"
                "'p':'UDP fail','B':'boot','X':'restart','C':'CAT','c':'CAT drop',"
                "'M':'multiband'};"
                "function poll(){fetch('/debuglog').then(function(r){"
                "if(!r.ok)throw 'HTTP '+r.status;return r.json()})"
                ".then(function(j){"
                "document.getElementById('alive').innerHTML='up:'+j.up+'s rst:'+j.rst"
                "+' netr:'+j.netr+' sk:'+j.sk+' pa:'+j.pa"
                "+' miss:'+j.miss+' tx:'+j.tx+'s rx:'+j.rx+'s"
                "+' cf:'+j.cf+' txh:'+j.txh+' cip:'+j.cip+' cd:'+j.cd;"
                "var h='';for(var i=j.ev.length-1;i>=0;i--){var e=j.ev[i];"
                "h+='<tr><td>#'+e[0]+'</td><td>'+e[1]+'s</td><td>'+e[2]+'</td><td>'+"
                "(T[e[2]]||'')+'</td><td>'+e[3]+'</td><td>'+e[4]+'</td></tr>'}"
                "if(!j.ev.length)h='<tr><td colspan=6>событий пока нет</td></tr>';"
                "document.getElementById('log').innerHTML=h;"
                "document.getElementById('st').textContent='';})"
                ".catch(function(e){document.getElementById('st').innerHTML="
                "'<span class=dead>НЕТ ДАННЫХ: '+e+'</span>'})}"
                "setInterval(poll,2000);poll();</script></body></html>"));
    }

    void debugLogJson(Print &c) {
      char sk[2 * MAX_SOCK_NUM + 1] = {0};
      for (uint8_t i = 0; i < sockCount(); i++)
        snprintf(sk + 2 * i, 3, "%02x", EthernetClient(i).status());
      sendHead(c, "200 OK", "application/json");
      char buf[192];
      snprintf(buf, sizeof(buf),
              "{\"up\":%lu,\"rst\":%u,\"netr\":%u,\"sk\":\"%s\",\"pa\":%d,"
              "\"miss\":%u,\"tx\":%lu,\"rx\":%lu,\"cf\":%lu,\"txh\":%d,"
              "\"cip\":%u,\"cd\":%u,\"ev\":[",
              millis() / 1000, bb.resets, bb.netr, sk, peerAlive ? 1 : 0,
              udpMiss,
              (millis() - lastPeerTx) / 1000, (millis() - lastPeerRx) / 1000,
              (unsigned long)catFreqHz, txHold ? 1 : 0,
              catLastFrom[3], catDrops);
      c.print(buf);
      bool first = true;
      for (uint8_t k = 0; k < EV_N; k++) {
        const Ev &e = evLog[(evHead + k) % EV_N];
        // пропускаем пустые и мусорные теги (.noinit от другой версии
        // прошивки мог оставить символы " или \ → они ломали JSON)
        if (e.tag < ' ' || e.tag > '~') continue;
        snprintf(buf, sizeof(buf), "%s[%u,%lu,\"%c\",%d,%d]", first ? "" : ",",
                (unsigned)e.seq, (unsigned long)e.t, e.tag, (int)e.a, (int)e.b);
        c.print(buf);
        first = false;
      }
      c.print(F("]}"));
    }

    // ------------------------- СТРАНИЦА ПОМОЩИ (/help) -------------------------

    void sendHelpPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width'>"
                "<title>Помощь</title><style>"
                "body{font-family:sans-serif;background:#222;color:#eee;"
                "margin:12px auto;max-width:640px;padding:0 10px}"
                ".menu{display:flex;gap:10px;flex-wrap:wrap;margin-bottom:12px;"
                "border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                "h3{font-size:15px;margin:16px 0 6px;color:#cc9}"
                "table{border-collapse:collapse;width:100%}"
                "td{padding:6px 8px;border-bottom:1px solid #333;"
                "vertical-align:top;font-size:14px;line-height:1.4}"
                "td.g{width:52px;font-size:15px;text-align:center;white-space:nowrap}"
                ".m{color:#999;font-size:13px}"
                "</style></head><body>"));
      sendMenu(c, MN_HELP);
      c.print(F("<h3>LCD: иконки в правой части строки 1</h3>"
                "<p class=m>Иконки занимают колонки 12&ndash;15 — таблица идёт "
                "слева направо, как на дисплее.</p><table>"
                "<tr><td class=g>&#128274;</td><td><b>Замок</b> (кол.12) — TX: трансивер "
                "передаёт. Коммутация полностью заморожена до возврата в RX — "
                "реле не щёлкнут под излучением.</td></tr>"
                "<tr><td class=g>&#10074;&#10074;</td><td><b>Пауза</b> (кол.12) — HLD: "
                "пропали все источники диапазона (нет HW-сигнала и CAT). "
                "Держится последняя коммутация (holdBand) — не отпускать "
                "антенну посреди работы.</td></tr>"
                "<tr><td class=g>&#10071;</td><td><b>Восклицательный знак</b> (кол.12) — "
                "HW и CAT не согласны в диапазоне. Управление идёт по HW; "
                "проверьте частоту DXLog.</td></tr>"
                "<tr><td class=g>&#128225;</td><td><b>Вышка</b> (кол.13) — DXLog CAT "
                "(UDP :12060). Вышка = CAT жив. <b>X</b> = CAT мёртв или не "
                "настроен (NOCAT): DXLog не запущен либо режет фильтр "
                "catIP.</td></tr>"
                "<tr><td class=g>&#8226;&mdash;&#8226;</td><td><b>Линия связи</b> (кол.14) — "
                "связь со второй платой (UDP :8888). Точка-линия-точка = связь "
                "OK. <b>Мигает</b> = пир слышен, но он нас не слышит. <b>X</b> = "
                "пакетов пира нет больше 5 с.</td></tr>"
                "<tr><td class=g>&#10084;</td><td><b>Сердце</b> (кол.15) — heartbeat: "
                "мигает 2 раза в секунду — основной цикл жив. Замерло = "
                "зависание, watchdog рестартнет плату через ~8 с.</td></tr>"
                "</table>"
                "<h3>LCD: текст</h3><table>"
                "<tr><td class=g>160M</td><td>эффективный диапазон; дописка "
                "<b>CAT</b> — диапазон выбран по частоте DXLog (HW-сигнала "
                "нет).</td></tr>"
                "<tr><td class=g>NOBAND</td><td><b>NOBAND NOCAT</b> — ни диапазона, "
                "ни CAT. <b>NO BAND v7.x</b> — CAT жив, но частота вне "
                "диапазонов.</td></tr>"
                "<tr><td class=g>строка 2</td><td><b>PORT n</b> или лейбл порта + "
                "частота DXLog; <b>IP</b> — когда диапазона нет; "
                "<b>BAND ERROR</b> — диапазон занят второй станцией "
                "(коммутация заблокирована).</td></tr>"
                "</table>"
                "<h3>Веб-страница</h3><table>"
                "<tr><td class=g>2 место</td><td>статус второй станции: "
                "<b>OFFLINE</b> (в скобках последний занятый диапазон — липкая "
                "блокировка) / свободно / диапазон+антенна; «нас не слышит» — "
                "односторонняя связь.</td></tr>"
                "<tr><td class=g>плитки</td><td><b>Трансивер</b>: зелёный RX — "
                "коммутировать можно, красный TX — заморозка, «—» — DXLog молчит. "
                "После потери CAT во время TX красный TX остаётся до подтверждения "
                "приёма. <b>Частота</b> из DXLog. <b>Диапазон</b>: подключённый "
                "из реле; если реле ещё не переключены — запрошенный и причина "
                "ожидания. «ДЕРЖИМ» — сигнал пропал, остаётся последний. "
                "<b>CAT</b> — связь с DXLog. Обновляются раз в секунду без "
                "перезагрузки.</td></tr>"
                "<tr><td class=g>баннеры</td><td><b>ДИАПАЗОН ЗАНЯТ!!!!!</b> — "
                "конфликт; <b>АНТЕННА ЗАНЯТА ВТОРОЙ СТАНЦИЕЙ</b> — мультибанд "
                "занят пиром; <b>КОНФЛИКТ МУЛЬТИБАНД-АНТЕННЫ</b> — обе станции "
                "держат одну группу; <b>ТЕСТ РЕЛЕ</b> — штатная коммутация "
                "отключена; <b>TX — КОММУТАЦИЯ ЗАМОРОЖЕНА</b> — передача; "
                "<b>СВЯЗЬ С DXLog ПОТЕРЯНА ВО ВРЕМЯ ПЕРЕДАЧИ</b> — блокировка "
                "остаётся до RX или кнопки подтверждения; "
                "<b>НЕТ СВЯЗИ С УСТРОЙСТВОМ</b> — браузер потерял связь "
                "(нет ответа 3 с, кнопки гаснут).</td></tr>"
                "<tr><td class=g>&#9998;</td><td><b>править</b> под портом — лейбл "
                "антенны (латиница, до 15: буквы, цифры, пробел, - _ . /). "
                "Сохраняется в EEPROM.</td></tr>"
                "<tr><td class=g>&#9881;</td><td><b>Настройки</b>: IP платы (после "
                "ребута), IP пира, CAT IP (0.0.0.0 = любой источник), чекбокс "
                "«второй CPU выключен» — снимает липкую блокировку, когда пир "
                "выключен физически.</td></tr>"
                "</table>"
                "<div class=m style='margin-top:14px'>Квадраты диапазонов: "
                "зелёный = реле применены, янтарный = запрошен и ещё не "
                "применён, красный = занят пиром, серый = свободен "
                "(выбор только аппаратно — контроллер 6×2 или DXLog). "
                "Зелёная кнопка порта = реле физически включено.</div>"
                "</body></html>"));
    }

    // ------------------------- HTTP МАРШРУТИЗАТОР -------------------------

    // «Тихие» эндпоинты: фоновые опросы страниц НЕ логируем — иначе кольцевой
    // лог за ~2 минуты забивается парами H/h и реальная хронология теряется.
    bool quietPath(const char* p) {
      return strncmp(p, "/api/", 5) == 0 || strcmp(p, "/dstate") == 0 ||
             strcmp(p, "/debuglog") == 0 || strcmp(p, "/trelstate") == 0 ||
             strcmp(p, "/testpeer") == 0;
    }

    void route(EthernetClient &cl, Print &c, char* path) {
      IPAddress rip = cl.remoteIP();
      if (!quietPath(path))
        logEv('H', path[0] == '/' && path[1] ? path[1] : path[0], (int8_t)rip[3]);
      char buf[48];

      if (strcmp(path, "/") == 0) {
        if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendMainPage(c);
      }
      if (strncmp(path, "/api/state", 10) == 0 && (path[10] == 0 || path[10] == '?')) {
        if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        char b[300];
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
        switch (doSelect(b, p)) {
          case 200: return redirect(c, "/");
          case 409: return sendErr(c, "409 Conflict", "Диапазон занят другим оператором");
          case 423: return sendErr(c, "423 Locked", txHold ? "TX — коммутация заморожена"
                                                  : testMode ? "Тест реле — штатная коммутация отключена"
                                                             : "Диапазон задаёт трансивер");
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
        IPAddress nip;
        if (!parseQuad(path, nip) || nip[0] == 0)
          return sendErr(c, "400 Bad Request", "Некорректный IP");
        myIP = nip;
        saveNet();
        return redirect(c, "/settings");
      }
      if (strncmp(path, "/setpeer?", 9) == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        IPAddress nip;
        if (!parseQuad(path, nip) || nip[0] == 0)
          return sendErr(c, "400 Bad Request", "Некорректный IP");
        IPAddress eff = myIP[0] ? myIP : FALLBACK_IP;
        if (nip == eff) return sendErr(c, "400 Bad Request", "Пир = мы сами?");
        peerIP = nip;
        saveNet();
        peerForget();
        return redirect(c, "/settings");
      }
      if (strncmp(path, "/setcat?", 8) == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        IPAddress nip;
        if (!parseQuad(path, nip))
          return sendErr(c, "400 Bad Request", "Некорректный IP");
        catIP = nip;                         // 0.0.0.0 разрешён = любой источник
        saveNet();
        return redirect(c, "/settings");
      }
      if (strcmp(path, "/mbcfg") == 0) {
        if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendMbCfgPage(c);
      }
      if (strncmp(path, "/mbset?", 7) == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        int g = getParamInt(path, "g", -1);
        char ms[12];
        getParamStr(path, "m", ms, sizeof(ms));
        uint32_t m = strtoul(ms, NULL, 16) & 0xFFFFFFUL;
        if (g < 0 || g >= MB_GROUPS)
          return sendErr(c, "400 Bad Request", "Некорректная группа");
        // Порт живёт в одной группе: снимаем эти биты с остальных масок
        for (uint8_t i = 0; i < MB_GROUPS; i++)
          if (i != (uint8_t)g) mbMask[i] &= ~m;
        mbMask[g] = m;
        for (uint8_t i = 0; i < MB_GROUPS; i++)
          for (uint8_t j = 0; j < 4; j++)
            EEPROM.update(EE_MB + i * 4 + j, (mbMask[i] >> (8 * j)) & 0xFF);
        logEv('M', (int8_t)g, (int8_t)(m ? 1 : 0));
        stateVer++;
        lcdDirty = true;
        return redirect(c, "/mbcfg");
      }
      if (strncmp(path, "/setgone?", 9) == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        int on = getParamInt(path, "on", 0);
        if (on != 0 && on != 1) return sendErr(c, "400 Bad Request", "on=0|1");
        peerGone = (on == 1);
        EEPROM.update(EE_GONE, peerGone ? 1 : 0);
        stateVer++;
        lcdDirty = true;
        return redirect(c, "/settings");
      }
      if (strcmp(path, "/testpeer") == 0) {
        if (!rateOk(rip, RL_C_TST, RL_TEST_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return testPeer(c);
      }
      if (strcmp(path, "/dstate") == 0) {
        if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return doubleState(c);
      }
      if (strcmp(path, "/debug") == 0) {
        if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendDebugPage(c);
      }
      if (strcmp(path, "/debuglog") == 0) {
        if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return debugLogJson(c);
      }
      if (strcmp(path, "/help") == 0) {
        if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendHelpPage(c);
      }
      if (strcmp(path, "/txclear") == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        if (!txHold || catActive) return sendJson(c, "409 Conflict", "{\"ok\":false}");
        txHold = false;
        logEv('C', 8, 0);
        lcdDirty = true;
        return sendJson(c, "200 OK", "{\"ok\":true}");
      }
      if (strcmp(path, "/relaytest") == 0) {
        if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendRelayTestPage(c);
      }
      if (strncmp(path, "/tmode?", 7) == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        int on = getParamInt(path, "on", -1);
        if (on != 0 && on != 1) return sendJson(c, "200 OK", "{\"ok\":false}");
        if (on && txHold) return sendJson(c, "423 Locked", "{\"ok\":false,\"err\":\"tx\"}");
        if (on) enterTest(); else exitTest();
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"t\":%d}", testMode ? 1 : 0);
        return sendJson(c, "200 OK", buf);
      }
      if (strncmp(path, "/trel?", 6) == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        int i = getParamInt(path, "i", -1);
        if (!testMode || i < 0 || i >= 32)
          return sendJson(c, "200 OK", "{\"ok\":false}");
        int v = getParamInt(path, "v", -1);
        if (v < -1 || v > 1)
          return sendJson(c, "200 OK", "{\"ok\":false}");
        if (txHold) return sendJson(c, "423 Locked", "{\"ok\":false,\"err\":\"tx\"}");
        uint8_t pin = (i < 24) ? (uint8_t)(RELAY_FIRST + i)
                              : BANK_MAP[i - 24];  // 1–24: D22+i; 25–32: A0–A7
        // Уровни разные: антенные реле — LOW-активные, BANK — HIGH-активные
        bool on = (v >= 0) ? (v == 1)
                          : (i < 24 ? digitalRead(pin) != LOW
                                    : digitalRead(pin) == HIGH);
        if (i < 24) digitalWrite(pin, on ? LOW : HIGH);
        else        digitalWrite(pin, on ? HIGH : LOW);
        testModeUntil = millis() + TEST_MODE_MS;    // активность продлевает тест
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"i\":%d,\"on\":%d}", i, on ? 1 : 0);
        return sendJson(c, "200 OK", buf);
      }
      if (strcmp(path, "/trelall") == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        if (!testMode) return sendJson(c, "200 OK", "{\"ok\":false}");
        if (txHold) return sendJson(c, "423 Locked", "{\"ok\":false,\"err\":\"tx\"}");
        allRelaysOff();
        testModeUntil = millis() + TEST_MODE_MS;
        return sendJson(c, "200 OK", "{\"ok\":true}");
      }
      if (strcmp(path, "/trelstate") == 0) {
        if (!rateOk(rip, RL_C_API, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        uint32_t m = 0;                             // 32 реле → 8 hex-ниббл, бит i = реле i
        for (uint8_t i = 0; i < 24; i++)
          if (digitalRead(RELAY_FIRST + i) == LOW) m |= 1UL << i;
        for (uint8_t i = 0; i < BANK_COUNT; i++)
          if (digitalRead(BANK_MAP[i]) == HIGH) m |= 1UL << (24 + i);  // HIGH-актив.
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"t\":%d,\"m\":\"%08lx\"}",
                testMode ? 1 : 0, m);
        return sendJson(c, "200 OK", buf);
      }
      if (strcmp(path, "/reboot") == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        sendHead(c, "200 OK", "text/html; charset=utf-8");
        c.print(F("<meta charset=utf-8><body style='background:#222;color:#eee;"
                  "font-family:sans-serif;text-align:center'><h3>Rebooting...</h3>"));
        rebootPending = true;
        return;
      }
      sendErr(c, "404 Not Found", "Not found");
    }

    void handleHttp() {
      EthernetClient client = server.available();
      if (!client) return;

      char req[160];
      uint8_t n = 0;
      bool reqLong = false;
      // Нормальный GET приходит за ~1 мс; >150 мс молчания = брошенный клиент
      unsigned long dl = millis() + 150;
      while (client.connected() && (long)(millis() - dl) < 0) {
        if (client.available()) {
          char ch = client.read();
          if (ch == '\n') break;
          if (ch == '\r') continue;
          if (n < sizeof(req) - 1) req[n++] = ch;
          else reqLong = true;
        }
      }
      req[n] = 0;

      // слить остаток заголовков (короткое окно)
      dl = millis() + 30;
      while (client.available() && (long)(millis() - dl) < 0) client.read();

      BufOut out(client);
      bool quiet = false;                // фоновой опрос — не пишем H/h в лог
      if (reqLong) {
        sendErr(out, "414 URI Too Long", "Запрос длиннее 159 байт");
      } else if (strncmp(req, "GET ", 4) == 0) {
        char* path = req + 4;
        char* sp = strchr(path, ' ');
        if (sp) *sp = 0;
        quiet = quietPath(path);
        route(client, out, path);
      } else {
        sendErr(out, "405 Method Not Allowed", "Only GET");
      }
      out.send();
      client.stop();
      if (!quiet)
        // «GET /» — req[5] уже '\0' (там был пробел) → пишем '/'
        logEv('h', req[0] == 'G' ? (req[5] ? req[5] : '/') : req[0], 0);

      if (rebootPending) {
        delay(200);
        // Мягкий рестарт: jmp 0. Периферия не сбрасывается, но: AVR-часть
        // переинициализируется в init()/setup(), чип Ethernet сбрасывается
        // программно (MR_RST) внутри Ethernet.begin(), а пины реле
        // сохраняют OUTPUT/HIGH → реле не щёлкнут. Аппаратный WDT-сброс не
        // используем: старый бутлоадер Mega может уйти в boot-loop.
        asm volatile("jmp 0");
      }
    }

    // ------------------------- LCD -------------------------

    // Кастомные глифы CGRAM (5×8, слоты 0–7) — иконки вместо криптичных
    // буквенных кодов. createChar копирует в память LCD — храним в PROGMEM.
    const uint8_t CH_HEART = 0, CH_TOWER = 1, CH_TOWERX = 2, CH_LINK = 3,
                  CH_LINKX = 4, CH_LOCK = 5, CH_PAUSE = 6, CH_WARN = 7;
    // Правила 5×8: пустые крайние строки, штрих 1px, ≤15 пикселей —
    // разреженные точечные глифы на LCD читаются как шум.
    const uint8_t GLYPHS[8][8] PROGMEM = {
      {0b00000,0b01010,0b11111,0b11111,0b11111,0b01110,0b00100,0b00000}, // сердце — heartbeat
      {0b00000,0b00100,0b01110,0b00100,0b01110,0b01010,0b10001,0b00000}, // вышка-пилон — CAT жив
      {0b00000,0b00000,0b10001,0b01010,0b00100,0b01010,0b10001,0b00000}, // X — CAT мёртв
      {0b00000,0b00000,0b00000,0b10001,0b11111,0b10001,0b00000,0b00000}, // •—• — пир OK
      {0b00000,0b00000,0b10001,0b01010,0b00100,0b01010,0b10001,0b00000}, // X — пира нет
      {0b00000,0b01110,0b10001,0b11111,0b11111,0b11011,0b11111,0b00000}, // замок — TX-заморозка
      {0b00000,0b01010,0b01010,0b01010,0b01010,0b00000,0b00000,0b00000}, // ‖ пауза — HLD, holdBand
      {0b00000,0b00100,0b00100,0b00100,0b00100,0b00000,0b00100,0b00000}, // ! — HW≠CAT
    };
    void lcdGlyphsInit() {
      for (uint8_t i = 0; i < 8; i++) {
        uint8_t g[8];
        memcpy_P(g, GLYPHS[i], 8);
        lcd.createChar(i, g);
      }
    }

    // Строка 1: текст (12 колонок) + глиф состояния (12) + CAT-вышка (13) +
    // линия пира (14) + сердце (15). Пир: •—•=OK, мигает=1W (нас не
    // слышат), X=нет пакетов. NOCAT = X вместо вышки.
    void lcdTop(const char* text, uint8_t sg) {
      char buf[13];
      snprintf(buf, sizeof(buf), "%-12.12s", text);
      lcd.setCursor(0, 0);
      lcd.print(buf);
      lcd.write(sg);
      lcd.write(catActive ? CH_TOWER : CH_TOWERX);
      lcd.write(!peerAlive ? CH_LINKX
               : peerHearsUs ? CH_LINK
               : (uint8_t)(beat ? CH_LINK : ' '));   // 1W — мигает
      lcd.write(beat ? CH_HEART : ' ');
    }

    void lcdDraw() {
      if (millis() - lastBeat >= 500) {       // сердце замерло → loop стоит
        lastBeat = millis();
        beat = !beat;
        lcd.setCursor(15, 0);
        lcd.write(beat ? CH_HEART : ' ');
      }
      if (!lcdDirty) return;
      lcdDirty = false;
      if (testMode) {                         // ручной тест — реле под рукой
        lcdTop("RELAY TEST", ' ');
        lcdLine(1, "manual control");
        return;
      }
      char l1[20], l2[20];
      uint8_t sg = ' ';                       // глиф состояния (колонка 12)
      bool applied = (appliedBand >= 0 && appliedPort >= 0);
      int8_t showB = applied ? appliedBand : curBand;
      int8_t showP = applied ? appliedPort : curPort;
      if (showB >= 0) {
        // « CAT» текстом — только если показанный диапазон совпадает
        // с желаемым и пришёл из DXLog. Состояние — глифом: замок=TX,
        // !=HW≠CAT, пауза=HLD. NOCAT показывает X вместо вышки (кол.13).
        bool fromCat = (showB == curBand && hwBand < 0 && catBand >= 0);
        const char* mk = fromCat ? " CAT" : "";
        sg = txHold ? CH_LOCK
           : catMismatch() ? CH_WARN
           : (hwBand < 0 && catBand < 0) ? CH_PAUSE : ' ';
        snprintf(l1, sizeof(l1), "%s%s", BAND_NAMES[showB], mk);
        // Частота DXLog — приоритет: резервируем её место в конце,
        // лейбл обрезаем до оставшейся ширины (16 колонок LCD).
        char tail[12] = "";
        if ((!applied || showB == curBand) && !bandConflict() &&
            catActive && catFreqHz)
          snprintf(tail, sizeof(tail), " %lu.%03lu",
                  (unsigned long)(catFreqHz / 1000000),
                  (unsigned long)(catFreqHz % 1000000 / 1000));
        if (!applied && bandConflict()) {
          snprintf(l2, sizeof(l2), "BAND ERROR");
        } else if (labels[showB][showP][0]) {
          snprintf(l2, 17 - strlen(tail), "%s", labels[showB][showP]);
          strncat(l2, tail, sizeof(l2) - strlen(l2) - 1);
        } else {
          snprintf(l2, sizeof(l2), "PORT %u%s", showP + 1, tail);
        }
      } else {
        // Нет ни HW, ни CAT: строка 1 = причина, строка 2 = IP.
        // Замок остаётся, если TX был подтверждён до потери CAT.
        IPAddress lip = Ethernet.localIP();
        if (catActive) snprintf(l1, sizeof(l1), "NO BAND v%s", FW_VERSION);
        else           snprintf(l1, sizeof(l1), "NOBAND NOCAT");
        sg = txHold ? CH_LOCK : ' ';
        snprintf(l2, sizeof(l2), "%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
      }
      lcdTop(l1, sg);
      lcdLine(1, l2);
    }

    // ------------------------- СЕТЬ: ИНИЦИАЛИЗАЦИЯ -------------------------

    // Полный подъём сети — при старте и после сброса чипа
    void netStart() {
      Ethernet.begin(mac, myIP);                 // только статический IP
      Ethernet.setRetransmissionTimeout(NET_RTR_MS);
      Ethernet.setRetransmissionCount(NET_RCR);
      udp.begin(PEER_PORT);
      catUdp.begin(CAT_PORT);                    // DXLog broadcast :12060
      server.begin();
    }

    // Повторный Ethernet.begin чип НЕ сбрасывает (библиотека считает его уже
    // инициализированным) — сбрасываем явно через MR.RST
    // Трекинг сокетов — до netReset(), который их обнуляет
    unsigned long sockSeen[MAX_SOCK_NUM] = {0};
    uint8_t       sockPrev[MAX_SOCK_NUM] = {0};
    uint8_t       noListen = 0;             // подряд проходов без LISTEN
    unsigned long noListenSince = 0;        // когда слушатель впервые пропал
    void netReset() {
      bb.netr++;                          // диагностика: сбросы чипа в /api/state
      udp.stop();
      catUdp.stop();
      SPI.beginTransaction(SPI_ETHERNET_SETTINGS);
      W5100.writeMR(0x80);
      SPI.endTransaction();
      delay(2);
      memset(sockSeen, 0, sizeof(sockSeen));   // старые метки мгновенно убили бы
      memset(sockPrev, 0, sizeof(sockPrev));   // свежие сокеты
      noListen = 0;
      noListenSince = 0;
      udpMiss = 0;
      netStart();
    }

    void netInit() {
      Ethernet.init(ETH_CS_PIN);
      lcdLine(0, "NET...");
      if (myIP[0] == 0) myIP = FALLBACK_IP;      // EEPROM пуст → статика
      netStart();

      IPAddress lip = Ethernet.localIP();
      char buf[16];
      snprintf(buf, sizeof(buf), "%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
      lcdLine(0, "NET OK");
      lcdLine(1, buf);                    // IP ≤15 символов — влезает всегда
      Serial.print(F("IP: "));
      Serial.println(lip);
      delay(2500);                               // показать IP при загрузке
    }

    // ------------------------- SETUP / LOOP -------------------------

    void setup() {
      wdt_disable();                       // после jmp 0 watchdog ещё взведён
      bool coldBoot = (bb.magic != BB_MAGIC || bb.hang >= ST_N);
      if (coldBoot) {                                // включение питания
        bb.magic = BB_MAGIC;
        bb.resets = 0;
        bb.hang = ST_SETUP;
        bb.netr = 0;
        holdBand = -1;                 // .noinit при холодном старте — мусор
      }
      bb.stage = ST_SETUP;
      if (coldBoot) {                      // лог с прошлого включения не нужен
        memset(evLog, 0, sizeof(evLog));
        evHead = 0;
        evSeq = 0;
      }
      logEv('B', coldBoot ? 1 : 0, 0);
      digitalWrite(SD_CS_PIN, HIGH);       // SD на шилде не должна лезть в SPI
      pinMode(SD_CS_PIN, OUTPUT);

      // Сначала входы и конфиг — чтобы при ТЁПЛОМ рестарте (jmp 0) сохранить
      // активное реле: keepPin держим LOW, остальные HIGH. При холодном старте
      // пины в Hi-Z, записи HIGH→OUTPUT идут микросекунды — ложного включения нет.
      for (uint8_t i = 0; i < BAND_COUNT; i++) pinMode(BAND_PINS[i], INPUT_PULLUP);
      cfgLoad();

      hwBand = readHwRaw();                  // сырое чтение (без антидребезга —
      hwCandidate = hwBand;                  // шум скорректирует pollInputs за ~30 мс)
      // Холодный старт — реле НЕ зажигаем сразу: ждём пакет пира ≤2с,
      // иначе обе платы успевают включить один диапазон до первого UDP.
      // Тёплый рестарт (jmp 0) — keepPin держит только то реле, что реально
      // было включено (applied* из .noinit). По желаемому диапазону нельзя:
      // уступившая плата замкнула бы реле на занятом пиром диапазоне.
      bool keep = !coldBoot && appliedBand >= 0 && appliedBand < BAND_COUNT &&
                  appliedPort >= 0 && appliedPort < PORT_COUNT;
      int8_t kb = keep ? appliedBand : (int8_t)-1;
      int8_t kp = keep ? appliedPort : (int8_t)-1;
      uint8_t keepPin = keep ? relayPin(kb, kp) : 0;
      for (uint8_t p = RELAY_FIRST; p <= RELAY_LAST; p++) {
        // keepPin: digitalWrite(LOW) до OUTPUT — реле включается сразу при
        // установке OUTPUT (микросекунды). Это ПЛАНИРУЕМОЕ включение, не щелчок.
        digitalWrite(p, (p == keepPin) ? LOW : HIGH);
        pinMode(p, OUTPUT);
      }
      for (uint8_t i = 0; i < BANK_COUNT; i++) {
        // BANK — HIGH-активные выходные реле диапазона: при тёплом рестарте
        // держим активный, остальные LOW (off). Холодный старт — все off.
        bool on = ((int8_t)i == kb);        // kb=-1 → все off
        digitalWrite(BANK_MAP[i], on ? HIGH : LOW);
        pinMode(BANK_MAP[i], OUTPUT);
      }
      // applied* = реальное состояние пинов: при тёплом рестарте keepPin
      // уже держит реле → syncRelays не дёргает; иначе всё выкл →
      // -1, чтобы после окна ожидания пира реле реально включилось.
      appliedBand = kb;
      appliedPort = kp;

      Serial.begin(115200);
      Serial.print(F("mega_web v"));
      Serial.println(FW_VERSION);

      // Таймаут I2C 10 мс + авто-ресет TWI: глитч на шине LCD не повесит
      // loop навсегда (Wire без таймаута крутит while бесконечно — при этом
      // ping отвечает сам W5100 и похоже на «мёртвый веб»).
      Wire.setWireTimeout(10000, true);
      lcd.begin();
      lcd.backlight();
      lcdGlyphsInit();                       // иконки статуса в CGRAM
      // Сплэш: EW8ZO commutator / ver X.Y, пауза — успеть прочитать версию
      char bootL2[17];
      snprintf(bootL2, sizeof(bootL2), "ver %s", FW_VERSION);
      lcdLine(0, "EW8ZO commutator");
      lcdLine(1, bootL2);
      delay(3000);

      wdtStart();                          // 8с с запасом покрывают netInit
      netInit();
      // Grace окна холодного старта — после delay'ов сплэша/netInit,
      // иначе она истекает до первого loop() и не работает вообще.
      bootGraceUntil = millis() + PEER_WAIT_MS;
      pollInputs();
      syncRelays();
      lcdDirty = true;
    }

    // Санитар сокетов (каждую секунду). У W5100 всего 4 сокета: зомби
    // съедают слушателя :80 → веб мёртв при живом ping. Чистим:
    //  - полузакрытые: FIN_WAIT/CLOSING/TIME_WAIT/LAST_ACK/CLOSE_WAIT — сразу;
    //  - залёкшие: ESTABLISHED и прочие ≠CLOSED/LISTEN/UDP — старше 10с
    //    (медленный клиент не режем; живой запрос у нас ≤~0.5с).
    // Эскалация: 10 проходов без LISTEN или 3 прохода без UDP → сброс чипа.
    // (Глитч-пропуск UDP раньше ронял всю сеть за один тик.)
    void sockJanitor() {
      bool haveListen = false;
      uint8_t udpPeer = 0, udpCat = 0;          // UDP-сокеты различаем по SnPORT
      for (uint8_t i = 0; i < sockCount(); i++) {
        uint8_t s = EthernetClient(i).status();   // SnSR через friend-доступ клиента
        if (s != sockPrev[i]) { sockPrev[i] = s; sockSeen[i] = millis(); }
        if (s == SnSR::LISTEN) { haveListen = true; continue; }
        if (s == SnSR::UDP) {                     // каналы пира и CAT
          uint16_t p = W5100.readSnPORT(i);
          if (p == PEER_PORT) udpPeer++; else if (p == CAT_PORT) udpCat++;
          continue;
        }
        if (s == SnSR::CLOSED) continue;
        bool deadEnd = (s == SnSR::FIN_WAIT || s == SnSR::CLOSING ||
                        s == SnSR::TIME_WAIT || s == SnSR::LAST_ACK ||
                        s == SnSR::CLOSE_WAIT);
        if (deadEnd || millis() - sockSeen[i] > 10000) {
          SPI.beginTransaction(SPI_ETHERNET_SETTINGS);
          W5100Class::execCmdSn(i, Sock_CLOSE);  // → CLOSED, available() переслушает
          SPI.endTransaction();
          logEv('S', i, s);                  // кто и в каком статусе убит
        }
      }
      if (haveListen) { noListen = 0; noListenSince = 0; }
      else {
        if (!noListenSince) noListenSince = millis();
        noListen++;
      }
      if (udpPeer) udpMiss = 0; else udpMiss++;      // пир — критичный канал
      // CAT — опциональный: сокет слетел → просто переоткрываем, сеть не роняем
      if (!udpCat) {
        catUdp.begin(CAT_PORT);
        if (!catSockDead) { catSockDead = true; logEv('N', 2, 0); }
      } else catSockDead = false;
      if (noListen >= 10 || udpMiss >= 3) {   // сброс чипа и сети
        logEv('N', 0, noListen + udpMiss);
        netReset();
      } else if (!haveListen) {
        server.begin();                     // слушатель потерян — поднять заново
        logEv('N', 1, noListen);
      }
    }

    unsigned long lastJanitor   = 0;

    void loop() {
      wdt_reset();
      stage(ST_PEER);
      pollPeerRx();
      pollCat();
      pollInputs();
      // Тест реле сам себя не завершит: забыли страницу → авто-выход
      if (testMode && (long)(millis() - testModeUntil) >= 0) exitTest();
      syncRelays();                    // свежие peer/CAT/HW → решение по реле

      // W5100: всего 4 аппаратных сокета — TIME_WAIT/FIN_WAIT жрут их быстро.
      // Чистим каждую секунду, иначе «пингуется, но HTTP мёртв».
      stage(ST_NET);
      if (millis() - lastJanitor > 1000) {
        lastJanitor = millis();
        sockJanitor();
      }

      // Последний рубеж самолечения: LISTEN отсутствует >60с несмотря на
      // janitor и ресеты сети → мягкий рестарт (jmp 0): реле сохранятся,
      // веб оживёт сам. Железная смерть чипа — ребут раз в ~1.5 мин, не хуже.
      if (noListenSince && millis() - noListenSince > 60000)
        selfRestart();

      // Дренируем очередь клиентов до 4 за итерацию — пока loop занят,
      // входящие не должны копиться в очереди.
      for (uint8_t k = 0; k < 4; k++) { stage(ST_HTTP); handleHttp(); }
      stage(ST_PEER);
      peerSend();
      stage(ST_LCD);
      lcdDraw();
    }
