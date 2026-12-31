    /*
    * mega_web.ino — «Мозги» коммутатора 6×24: веб-управление реле
    * Версия: 8.3 (31.12.2026)
    * ---------------------------------------------------------------
    * УНИВЕРСАЛЬНАЯ прошивка: один бинарник для обоих устройств (А и Б).
    * Различие — только настройки в EEPROM (страница /settings).
    *
    * Функции:
    *   1. Веб-сервер :80 — рабочий экран оператора (телефон/монитор):
    *      верхняя панель (связь/CAT/2 место), крупные TX/RX, частота,
    *      диапазон, блок «Подключено», шкала диапазонов, карточки антенн,
    *      панель второй станции, мультибанд; обновление раз в 1 с без
    *      перезагрузки. Сервисные страницы — через /settings.
    *   2. Диапазон: ТОЛЬКО входы A8–A13 (PC817, акт. LOW) — у нас нет
    *      аппаратных средств смены диапазона, его задаёт контроллер 6×2.
    *      Веб-выбор диапазона (webBand) ЗАКОММЕНТИРОВАН. Порт выбирается
    *      вебом на активном диапазоне; включается его lastPort.
    *   3. Межстанционная блокировка: обмен UDP :8888 каждые 300 мс (пира нет —
    *      каждые 2 с); 5 с без пакетов → OFFLINE; занятый диапазон на странице —
    *      красный, выбор запрещён (409). Пакет 6 байт (v8.0): p[5] — заявки
    *      мультибанд-групп. С v7.x и старше НЕ совместимо — прошивать обе.
    *      v8.1: полный IPv4 tie-break, break-before-make реле, авто-lock
    *      источника CAT, потоковый разбор RadioInfo и TX-защёлка в .noinit.
    *   4. API: /api/band, /api/state — антифлуд по IP (429).
    *   5. /settings — смена нашего IP (EEPROM+reboot), IP пира (сразу),
    *      тест связи с пиром, Reboot (jmp 0), обслуживание (тест реле,
    *      мультибанд, debug), названия антенн (/labels), живой JSON наш + пира
    *      (/dstate). /help — легенда иконок LCD и статусов.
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
    #include <utility/w5100.h>    // SnSR-статусы / execCmdSn — санитар сокетов
    #include <LiquidCrystal_I2C.h>
    #include <EEPROM.h>
    #include <avr/wdt.h>

    const char FW_VERSION[] = "8.3";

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
    const uint8_t  RELAY_BREAK_MS = 15;    // break-before-make механических реле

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
    const uint8_t      PEER_PKT_LEN     = 8;     // magic0/1, band, port, hears|held, claim, cfgVer, cfgCrc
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
    // 408 peerGone | 412-415 catIP | 416-443 mbMask[7] по 4 байта little-endian

    const uint8_t  EE_MAGIC0   = 0xC6;
    const uint8_t  EE_MAGIC1   = 0x24;
    const uint8_t  EE_VER      = 4;   // v4: +cfgVer(444)/role(445); миграции в cfgLoad
    const uint16_t EE_WEBBAND  = 3;
    const uint16_t EE_LASTPORT = 4;
    const uint16_t EE_IP       = 10;
    const uint16_t EE_PEER     = 14;
    const uint16_t EE_MAC      = 18;
    const uint16_t EE_LABELS   = 24;
    const uint16_t EE_GONE     = 408;   // = EE_LABELS + BAND*PORT*LABEL_LEN
    const uint16_t EE_CAT      = 412;   // catIP: источник DXLog (4 байта)
    const uint16_t EE_MB       = 416;   // mbMask[7] по 4 байта → 416..443
    const uint16_t EE_CFGVER   = 444;   // версия синхронизируемого конфига (labels+mbMask)
    const uint16_t EE_ROLE     = 445;   // роль станции: 0=RUN, 1=MULT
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
    int8_t    peerPort = -1;           // выбранный порт у пира (для строки роли RUN/MULT)
    uint8_t   myRole = 0;            // 0=RUN, 1=MULT — роль ЭТОЙ станции (не синхронизируется!)
    uint8_t   cfgVer = 1;            // версия синхронизируемого конфига labels+mbMask
    uint8_t   cfgCrc = 0;            // CRC8 labels+mbMask, перевычисляется при изменении
    uint8_t   peerCfgVer = 0, peerCfgCrc = 0;   // из пакета пира p[6]/p[7]
    unsigned long lastCfgPullMs = 0; // rate-limit попыток синхронизации
    bool      peerAlive = false;       // пакеты пира приходят (< PEER_LOST_MS)
    bool      peerGone  = false;       // оператор: пир выключен физически (EEPROM)
    uint32_t  bootGraceUntil = 0;      // холодный старт: до пакета пира или +2с
    uint8_t   lastPort[BAND_COUNT];
    char      labels[BAND_COUNT][PORT_COUNT][LABEL_LEN];
    void sanitizeLabel(char* t);   // для cfgLoad до определения ниже
    IPAddress myIP, peerIP;
    IPAddress effectiveIP() { return myIP[0] ? myIP : FALLBACK_IP; }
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
    bool          txHold __attribute__((section(".noinit")));  // TX-защёлка:
                                        // потеря CAT после TX её не снимает
    uint8_t       txCatIP[4] __attribute__((section(".noinit"))); // IP источника TX
    unsigned long lastCatRx  = 0;
    uint8_t       catDrops   = 0;       // пакеты не с catIP (диагностика)
    IPAddress     catIP;                // фильтр источника; 0.0.0.0 = авто-lock
    IPAddress     catLastFrom;          // откуда пришёл последний пакет
    IPAddress     catLockIP;            // авто-источник при catIP=0.0.0.0
    bool          catSockDead = false;  // janitor: CAT-сокет переоткрывался

    bool txCatKnown() { return txCatIP[0] != 0; }

    IPAddress txCatAddress() {
      return IPAddress(txCatIP[0], txCatIP[1], txCatIP[2], txCatIP[3]);
    }

    void txCatRemember(IPAddress from) {
      for (uint8_t i = 0; i < 4; i++) txCatIP[i] = from[i];
    }

    void txCatForget() {
      memset(txCatIP, 0, sizeof(txCatIP));
    }
    // Мультибанд: наши маски портов-участников и группы, занятые пиром
    uint32_t      mbMask[MB_GROUPS];
    uint8_t       peerHeld = 0;         // sticky, как peerBand
    uint8_t       peerClaim = 0;        // sticky: заявки пира на mb-группы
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
    enum { RL_C_PAGE, RL_C_API, RL_C_SET, RL_C_TST, RL_C_DBG, RL_C_DSTATE, RL_C_N };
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
    const uint16_t BB_MAGIC = 0x5AC6;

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
      evHead = evHead % EV_N;          // .noinit после просадки — не индекс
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

    // Роль отображается словами RUN/MULT: своя — из EEPROM, пира — как
    // противоположная (две станции, одна RUN и одна MULT). Бит в протоколе
    // не нужен: при ошибочно одинаковой настройке подпись пира будет неверной,
    // но логика арбитража от роли не зависит.
    const char* ownRoleName()  { return myRole ? "MULT" : "RUN"; }
    const char* peerRoleName() { return myRole ? "RUN"  : "MULT"; }

    // CRC8 (poly 0x07) по labels + mbMask — детект расхождения конфигов.
    // Считается только при изменении (cfgTouch/cfgLoad/применение sync),
    // перепроверять каждые 300 мс в peerSend не нужно.
    uint8_t cfgCrcCalc() {
      uint8_t crc = 0;
      const uint8_t* d = (const uint8_t*)labels;
      for (uint16_t i = 0; i < sizeof(labels); i++) {
        crc ^= d[i];
        for (uint8_t b = 0; b < 8; b++)
          crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
      }
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        for (uint8_t i = 0; i < 4; i++) {
          crc ^= (uint8_t)(mbMask[g] >> (8 * i));
          for (uint8_t b = 0; b < 8; b++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
        }
      return crc;
    }

    // Любая локальная правка labels/mbMask: версия++ → пир увидит и стянет.
    void cfgTouch() {
      cfgVer++;
      cfgCrc = cfgCrcCalc();
      EEPROM.update(EE_CFGVER, cfgVer);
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
      EEPROM.update(EE_CFGVER, cfgVer);
      EEPROM.update(EE_ROLE, myRole);
    }

    void cfgDefaults() {
      webBand = -1;
      for (uint8_t i = 0; i < BAND_COUNT; i++) lastPort[i] = 0;
      myIP   = IPAddress(0, 0, 0, 0);      // 0.0.0.0 → fallback 192.168.0.10
      peerIP = FALLBACK_PEER;
      catIP  = IPAddress(0, 0, 0, 0);      // 0.0.0.0 → auto-lock первого CAT
      memset(mbMask, 0, sizeof(mbMask));   // мультибанд-групп нет
      genMac();
      memset(labels, 0, sizeof(labels));
      peerGone = false;
      cfgVer = 1;
      myRole = 0;                    // RUN по умолчанию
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
      if (ver < 4) {
        // Миграция v3→v4: cfgVer/role раньше не писались (мусор/0xFF).
        // Bootstrap-синхронизация: если на плате уже есть лейблы/маски,
        // даём версию 10, пустой — 1: первая же синхронизация потечёт
        // ОТ настроенной платы К пустой, а не наоборот (иначе tie-break
        // по IP мог затереть только что созданные группы пустым конфигом
        // соседа). Обе настроены по-разному — tie-break по IP, как всегда.
        bool hasCfg = false;
        for (uint16_t a = EE_LABELS; a < EE_LABELS + 384 && !hasCfg; a++)
          if (EEPROM.read(a) != 0) hasCfg = true;
        for (uint16_t a = EE_MB; a < EE_MB + 28 && !hasCfg; a++)
          if (EEPROM.read(a) != 0) hasCfg = true;
        cfgVer = hasCfg ? 10 : 1;
        myRole = 0;
        EEPROM.update(EE_CFGVER, cfgVer);
        EEPROM.update(EE_ROLE, myRole);
        EEPROM.update(2, EE_VER);
      } else {
        cfgVer = EEPROM.read(EE_CFGVER);
        myRole = EEPROM.read(EE_ROLE);
        if (myRole > 1) myRole = 0;
      }
      for (uint8_t b = 0; b < BAND_COUNT; b++)
        for (uint8_t p = 0; p < PORT_COUNT; p++) {
          for (uint8_t i = 0; i < LABEL_LEN; i++)
            labels[b][p][i] = EEPROM.read(EE_LABELS + (b * PORT_COUNT + p) * LABEL_LEN + i);
          labels[b][p][LABEL_LEN - 1] = 0;
          sanitizeLabel(labels[b][p]);       // мусор EEPROM не уходит в HTML
        }
      cfgCrc = cfgCrcCalc();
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
    void noteBandSource() {             // вызывается из pollInputs, не геттером
      int8_t b = (hwBand >= 0) ? hwBand : catBand;
      if (b >= 0) holdBand = b;
    }

    int8_t effBand() {                  // чистый геттер: не меняет holdBand
      int8_t b = (hwBand >= 0) ? hwBand : catBand;
      return (b >= 0) ? b : holdBand;
    }

    uint32_t ipKey(const IPAddress &ip) {
      return ((uint32_t)ip[0] << 24) | ((uint32_t)ip[1] << 16) |
             ((uint32_t)ip[2] << 8) | (uint32_t)ip[3];
    }

    // Младший IPv4 выигрывает симметричный конфликт, больший уступает.
    // Равенство — ошибка конфигурации: консервативно уступаем, а не щёлкаем реле.
    bool weYieldToPeer() {
      return ipKey(effectiveIP()) >= ipKey(peerIP);
    }

    // Конфликт: эффективный диапазон совпал с диапазоном пира.
    // peerPort различает «пир ДЕРЖИТ» (реле замкнуты, шлёт реальный порт)
    // и «пир ЗАЯВЛЯЕТ» (ещё не применился, шлёт -1). Иерархия: держу >
    // заявляю. Пир держит → уступаем всегда (если и мы применены на тот
    // же диапазон — гонка cold boot сходится: оба снимутся, заявки
    // разрешит tie-break). Пир заявляет, мы держим → остаёмся. Оба
    // заявляют → больший по IP уступает — deadlock'а нет.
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
      return weYieldToPeer();                     // оба заявляют — больший уступает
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

    uint8_t activePeerClaim() {        // заявки пира с учётом ручного съёма
      return (peerGone && !peerAlive) ? 0 : peerClaim;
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

    uint8_t mbWanted() {               // группа желаемого порта
      if (curBand < 0 || curPort < 0) return 0;
      int8_t g = mbGroupOf((uint8_t)curBand, (uint8_t)curPort);
      return (g >= 0) ? (uint8_t)(1 << g) : 0;
    }

    uint8_t mbClaim() {                // заявляем то, что ещё не держим
      if (testMode || txHold) return 0;
      return (uint8_t)(mbWanted() & ~mbHeld() & 0x7F);
    }

    // Порт запрещён к выбору: группа занята пиром или он выигрывает заявку
    bool mbBlocked(uint8_t b, uint8_t p) {
      int8_t g = mbGroupOf(b, p);
      if (g < 0) return false;
      if (peerGone && !peerAlive) return false;
      uint8_t bit = (uint8_t)(1 << g);
      if (activePeerHeld() & bit) return true;      // пир реально держит
      if (!(activePeerClaim() & bit)) return false;
      if (mbHeld() & bit) return false;             // мы держим — заявка не снимает
      if (!peerAlive) return true;                  // офлайн-заявка консервативна
      return weYieldToPeer();                       // оба заявляют — больший уступает
    }

    // Наш желаемый выбор попал в группу, занятую или заявленную пиром.
    // Иерархия: держу > заявляю. Если пир держит, а мы нет — уступаем;
    // если обе держим одну группу — уступает больший IP; если пир только
    // заявляет, а мы держим — остаёмся; обе заявки — уступает больший IP.
    bool mbYield() {
      if (curBand < 0 || curPort < 0) return false;
      int8_t g = mbGroupOf((uint8_t)curBand, (uint8_t)curPort);
      if (g < 0) return false;
      if (peerGone && !peerAlive) return false;
      uint8_t bit = (uint8_t)(1 << g);
      bool weHold = (appliedBand == curBand && appliedPort == curPort);
      bool weHoldGroup = (mbHeld() & bit) != 0;
      if (activePeerHeld() & bit) {
        // Консервативно: если пир физически держит группу, не разрешаем
        // перепрыгивать на другой порт той же антенны даже когда мы уже
        // держим соседний член группы. Tie-break — только для удержания
        // текущего exact-port состояния при аварийном двойном захвате.
        if (weHold) return weYieldToPeer();           // обе держим exact — больший уступает
        return true;                                  // пир держит, мы нет/меняем порт
      }
      if (activePeerClaim() & bit) {
        if (weHoldGroup) return false;                // мы держим — заявка не снимает
        if (!peerAlive) return true;                  // офлайн-заявка консервативна
        return weYieldToPeer();                       // обе заявляют — больший уступает
      }
      return false;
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
      if (rb >= 0) {
        // Пауза нужна всегда: при appliedBand=-2 (выход из ручного теста)
        // физическое состояние реле неизвестно, хотя appliedPort уже «отпущен».
        wdt_reset();
        delay(RELAY_BREAK_MS);
        digitalWrite(relayPin(rb, rp), LOW);
      }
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
      noteBandSource();       // holdBand обновляется здесь, а не в effBand()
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
      c.println(F("Cache-Control: no-store, no-cache, must-revalidate"));
      c.println(F("Pragma: no-cache"));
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

    // snprintf безопасно обрезает, но молча. Логируем первый случай —
    // усечённый JSON хуже отсутствующего поля, потому что ломает весь опрос.
    void noteJsonTrunc(uint8_t id) {
      static uint8_t seen = 0;
      uint8_t bit = (uint8_t)(1 << id);
      if (!(seen & bit)) {
        seen |= bit;
        logEv('J', (int8_t)id, 1);
      }
    }

    void buildState(char* b, uint16_t n) {
      // Сырые статусы аппаратных сокетов (SnSR hex) — видно зомби вживую
      char sk[2 * MAX_SOCK_NUM + 1] = {0};
      for (uint8_t i = 0; i < sockCount(); i++)
        snprintf(sk + 2 * i, 3, "%02x", EthernetClient(i).status());
      int wr = snprintf(b, n, "{\"band\":%d,\"port\":%d,\"peer\":%d,\"pport\":%d,\"pa\":%d,\"hears\":%d,\"hw\":%d,\"hs\":%d,\"sk\":\"%s\",\"up\":%lu,\"rst\":%u,\"hang\":\"%s\",\"netr\":%u,\"ver\":%u,\"fw\":\"%s\",\"ca\":%d,\"cb\":%d,\"cf\":%lu,\"cd\":%u,\"txh\":%d,\"ms\":%d,\"ab\":%d,\"ap\":%d,\"blk\":%u}",
              curBand, curPort, peerBand, peerPort, peerAlive ? 1 : 0, peerHearsUs ? 1 : 0,
              hwBand >= 0 ? 1 : 0, Ethernet.hardwareStatus(), sk, millis() / 1000,
              bb.resets, hangName(), bb.netr, stateVer, FW_VERSION,
              catActive ? 1 : 0, catBand, (unsigned long)catFreqHz,
              catDrops, txHold ? 1 : 0, catMismatch() ? 1 : 0,
              appliedBand, appliedPort, blockReason());
      if (wr < 0 || wr >= (int)n) noteJsonTrunc(0);
    }

    // ------------------------- ПАРСИНГ ЗАПРОСА -------------------------

    // Первое валидное вхождение key= именно после ? или &, а не просто первое
    // совпадение подстроки (суффикс вроде xband= не должен прятать band= ниже).
    const char* findParam(const char* q, const char* key) {
      char pat[16];
      snprintf(pat, sizeof(pat), "%s=", key);
      const char* p = q;
      while ((p = strstr(p, pat)) != NULL) {
        if (p == q || p[-1] == '?' || p[-1] == '&') return p;
        p++;
      }
      return NULL;
    }

    // Строгий int: опциональный минус + ≥1 цифра, дальше & / пробел / конец.
    // «2abc», пустое значение и переполнение → def (раньше atoi давал 2/мусор).
    int getParamInt(const char* q, const char* key, int def) {
      char pat[16];
      snprintf(pat, sizeof(pat), "%s=", key);
      const char* p = findParam(q, key);
      if (!p) return def;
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

    bool isHexAscii(char c) {
      return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
             (c >= 'A' && c <= 'F');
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
      const char* p = findParam(q, key);
      if (!p) return;
      p += strlen(pat);
      uint8_t i = 0;
      while (*p && *p != '&' && *p != ' ' && i < n - 1) {
        if (*p == '%' && isHexAscii(p[1]) && isHexAscii(p[2])) {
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
      if (cur == MN_MB || cur == MN_TST || cur == MN_DBG) cur = MN_SET;
      c.print(F("<div class=menu>"));
      menuItem(c, MN_MAIN, cur, "/",         F("Главная"));
      menuItem(c, MN_SET,  cur, "/settings", F("Настройки"));
      menuItem(c, MN_HELP, cur, "/help",     F("Помощь"));
      c.print(F("</div>"));
    }

    void printBlockReason(Print &c, uint8_t r) {
      switch (r) {
        case BLK_NO_BAND: c.print(F("нет сигнала диапазона")); break;
        case BLK_TX: c.print(F("TX — переключение после приёма")); break;
        case BLK_BAND: c.print(F("диапазон занят ")); c.print(peerRoleName()); break;
        case BLK_MB: c.print(F("антенна занята или заявлена ")); c.print(peerRoleName()); break;
        case BLK_BOOT: c.print(F("ожидание ")); c.print(peerRoleName()); break;
        case BLK_TEST: c.print(F("тест реле")); break;
        case BLK_SRC: c.print(F("другой диапазон")); break;
        default: c.print(F("нет подключения")); break;
      }
    }

    void sendMainPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width,initial-scale=1'>"
                "<title>Коммутатор</title><style>"
                "*{box-sizing:border-box}"
                "html{background:#0e1318}"
                "body{margin:0;background:#0e1318;color:#f1f5f9;"
                "font-family:system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;"
                "font-size:16px;line-height:1.35}"
                ".wrap{max-width:1500px;margin:0 auto;padding:14px 18px 30px}"
                ".topbar{display:flex;flex-wrap:wrap;align-items:center;gap:14px;"
                "padding:12px 0 14px;border-bottom:1px solid #33414f}"
                ".brand{flex:1 1 260px;min-width:220px}"
                ".brand .name{font-size:20px;font-weight:800;letter-spacing:.04em}"
                ".brand .meta{color:#9fb0c0;font-size:13px;margin-top:2px}"
                ".pills{display:flex;gap:8px;flex-wrap:wrap}"
                ".pill{display:inline-flex;align-items:center;gap:6px;padding:6px 11px;"
                "border-radius:999px;font-size:13px;font-weight:700;"
                "border:1px solid #3b4754;background:#182029;color:#9fb0c0;white-space:nowrap}"
                ".pill.ok{color:#6ee7b7;border-color:#1f6b50;background:#0f2a22}"
                ".pill.peer{color:#8ccaff;border-color:#285a85;background:#102335}"
                ".pill.warn{color:#ffd08a;border-color:#8a5a12;background:#2e2108}"
                ".pill.bad{color:#ff9aa2;border-color:#8a2a32;background:#2f1014}"
                ".nav{display:flex;gap:8px;margin-left:auto}"
                ".nav a{color:#b9d7ff;text-decoration:none;font-size:14px;padding:7px 12px;"
                "border-radius:8px;background:#182029;border:1px solid #33414f}"
                ".nav a:hover{background:#22303d}"
                ".hero{display:grid;grid-template-columns:1.05fr 1.55fr 1.1fr;"
                "gap:12px;margin:16px 0}"
                ".hcard{background:#182029;border:1px solid #33414f;border-radius:16px;"
                "padding:16px 18px;min-width:0}"
                ".k{color:#9fb0c0;font-size:13px;font-weight:700;letter-spacing:.08em;"
                "text-transform:uppercase}"
                ".v{font-size:clamp(34px,5.2vw,68px);font-weight:800;line-height:1.05;"
                "margin:8px 0 4px}"
                ".s{color:#9fb0c0;font-size:15px;min-height:20px}"
                ".mono{font-family:ui-monospace,'SFMono-Regular',Consolas,'Liberation Mono',monospace;"
                "font-variant-numeric:tabular-nums;letter-spacing:.02em}"
                ".hcard.trx.rx{background:#0f3b2b;border-color:#1f8a62}"
                ".hcard.trx.tx{background:#4a1218;border-color:#b4232d}"
                ".hcard.trx.rx .v{color:#7ef0bd}.hcard.trx.tx .v{color:#ffb3b8}"
                ".hcard.band.warn{border-color:#a06a14;background:#241b0a}"
                ".hcard.band.warn .v{color:#ffd08a}"
                ".alert{display:none;margin:10px 0;padding:11px 14px;border-radius:10px;"
                "font-weight:700;font-size:16px;text-align:center}"
                ".alert.show{display:block}"
                ".alert.warn{background:#3a2808;border:1px solid #8a5a12;color:#ffd08a}"
                ".alert.bad{background:#3a1015;border:1px solid #8a2a32;color:#ffb3b8}"
                "#txw{display:none}body.tx #txw{display:block}"
                "#txcat{display:none}#txcat button{margin-top:8px;padding:8px 12px;border:0;"
                "border-radius:8px;background:#f1f5f9;color:#8a1c24;font-weight:800;cursor:pointer}"
                ".conn{display:flex;flex-direction:column;gap:4px;padding:16px 18px;"
                "border-radius:16px;margin:14px 0;border:1px solid #33414f;background:#182029}"
                ".conn.ok{border-color:#1f8a62;background:linear-gradient(90deg,#0f3b2b 0,#122a24 55%,#182029 100%)}"
                ".conn.warn{border-color:#a06a14;background:#241b0a}"
                ".conn.bad{border-color:#8a2a32;background:#2f1014}"
                ".conn-k{font-size:13px;font-weight:800;letter-spacing:.08em;color:#9fb0c0}"
                ".conn.ok .conn-k{color:#7ef0bd}.conn.warn .conn-k{color:#ffd08a}"
                ".conn.bad .conn-k{color:#ffb3b8}"
                ".conn-antenna{font-size:clamp(26px,3.5vw,44px);font-weight:800;line-height:1.1;"
                "word-break:break-word}"
                ".conn-meta{font-size:17px;color:#dbe7f3;font-weight:600}"
                ".conn-note{font-size:15px;color:#ffd08a}"
                ".sec{margin-top:18px}"
                ".sec-k{display:flex;justify-content:space-between;align-items:baseline;"
                "gap:10px;margin-bottom:8px}"
                ".sec-k b{font-size:14px;letter-spacing:.08em;text-transform:uppercase;color:#9fb0c0}"
                ".sec-k span{font-size:14px;color:#9fb0c0}"
                ".bands{display:grid;grid-template-columns:repeat(6,minmax(0,1fr));gap:8px}"
                ".band{padding:12px 6px;border-radius:12px;text-align:center;"
                "border:1px solid #33414f;background:#182029}"
                ".band b{display:block;font-size:20px;font-weight:800}"
                ".band span{display:block;margin-top:3px;font-size:12px;font-weight:700;color:#9fb0c0}"
                ".band.on{background:#0f3b2b;border-color:#1f8a62;color:#7ef0bd}"
                ".band.on span{color:#7ef0bd}"
                ".band.peer{background:#3a1015;border-color:#b4232d;color:#ffb3b8}"
                ".band.peer span{color:#ffb3b8}"
                ".band.req{background:#241b0a;border-color:#a06a14;color:#ffd08a}"
                ".band.req span{color:#ffd08a}"
                ".band.conflict{background:#3a1015;border-color:#8a2a32;color:#ffb3b8}"
                ".band.conflict span{color:#ffb3b8}"
                ".ports{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:10px}"
                ".portbtn{width:100%;min-height:118px;padding:13px 14px;border-radius:14px;"
                "border:1px solid #33414f;background:#182029;color:#f1f5f9;text-align:left;"
                "cursor:pointer;display:flex;flex-direction:column;gap:5px;font:inherit}"
                ".portbtn:hover:not(:disabled){background:#22303d;border-color:#4d6073}"
                ".portbtn .pnum{font-size:12px;font-weight:800;letter-spacing:.08em;color:#9fb0c0}"
                ".portbtn .pname{font-size:20px;font-weight:800;line-height:1.15;word-break:break-word}"
                ".portbtn .pstate{margin-top:auto;font-size:13px;font-weight:700;color:#9fb0c0}"
                ".portbtn.on{background:#0f3b2b;border-color:#1f8a62}"
                ".portbtn.on .pstate{color:#7ef0bd}"
                ".portbtn.busy{background:#102335;border-color:#285a85}"
                ".portbtn.busy .pstate{color:#8ccaff}"
                ".portbtn.conflict{background:#3a1015;border-color:#8a2a32}"
                ".portbtn.conflict .pstate{color:#ffb3b8}"
                ".portbtn:disabled{opacity:.55;cursor:not-allowed}"
                ".portbtn.locked{opacity:.45}"
                ".pmb{font-size:10px;font-weight:800;letter-spacing:.06em;color:#ffd08a;"
                "border:1px solid #8a5a12;border-radius:6px;padding:1px 5px;"
                "margin-left:6px;background:#2e2108}"
                ".peerpanel{display:flex;flex-wrap:wrap;align-items:center;gap:8px 18px;"
                "padding:14px 18px;border-radius:14px;border:1px solid #33414f;"
                "background:#182029;margin-top:18px}"
                ".peerpanel.ok{border-color:#285a85;background:#102335}"
                ".peerpanel.warn{border-color:#8a5a12;background:#241b0a}"
                ".peerpanel .pk{font-size:13px;font-weight:800;letter-spacing:.08em;color:#9fb0c0}"
                ".peerpanel .pv{font-size:20px;font-weight:800}"
                ".peerpanel .ps{color:#9fb0c0;font-size:14px}"
                ".mbwrap{display:flex;flex-wrap:wrap;gap:8px}"
                ".mbcard{padding:9px 12px;border-radius:10px;border:1px solid #33414f;"
                "background:#182029;font-size:14px;font-weight:600}"
                ".mbcard.on{border-color:#1f8a62;background:#0f2a22;color:#7ef0bd}"
                ".mbcard.busy{border-color:#285a85;background:#102335;color:#8ccaff}"
                ".mbcard.conflict{border-color:#8a2a32;background:#3a1015;color:#ffb3b8}"
                ".mbcard.off{color:#9fb0c0}"
                "#lost{display:none;position:fixed;top:0;left:0;right:0;background:#b4232d;"
                "color:#fff;font-size:17px;font-weight:800;padding:10px;text-align:center;z-index:20}"
                "body.dead .wrap{opacity:.35;pointer-events:none}"
                "@media(max-width:900px){.hero{grid-template-columns:1fr 1.4fr}"
                ".hero .hcard.band{grid-column:1/-1}"
                ".ports{grid-template-columns:repeat(2,minmax(0,1fr))}"
                ".bands{grid-template-columns:repeat(3,minmax(0,1fr))}}"
                "@media(max-width:620px){.wrap{padding:10px}.topbar{gap:10px}"
                ".nav{margin-left:0}.hero{grid-template-columns:1fr}"
                ".hero .hcard.band{grid-column:auto}.v{font-size:42px}"
                ".portbtn{min-height:100px}}"
                "</style></head><body>"));

      char buf[128];                 // UTF-8 кириллица = 2 байта/символ!
      IPAddress lip = Ethernet.localIP();
      int8_t showBand = (appliedBand >= 0) ? appliedBand : curBand;
      bool conflict = bandConflict();
      uint8_t br = blockReason();
      bool hardLock = (br == BLK_TX || br == BLK_BOOT ||
                       br == BLK_TEST || br == BLK_BAND);
      uint8_t peerHeldMask = activePeerHeld();
      uint8_t peerClaimMask = activePeerClaim();

      c.print(F("<div id=lost>НЕТ СВЯЗИ С УСТРОЙСТВОМ</div><div class=wrap>"
                "<header class=topbar><div class=brand>"
                "<div class=name>КОММУТАТОР 6×24</div><div class=meta>IP "));
      snprintf(buf, sizeof(buf), "%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
      c.print(buf);
      c.print(F(" · v"));
      c.print(FW_VERSION);
      c.print(F("</div></div><div class=pills>"
                "<span id=netPill class='pill ok'>● СВЯЗЬ</span><span id=catPill class='pill "));
      c.print(!catActive ? F("off") : catMismatch() ? F("warn") : F("ok"));
      c.print(F("'>"));
      c.print(!catActive ? F("○ CAT") : catMismatch() ? F("● CAT ≠") : F("● CAT"));
      c.print(F("</span><span class='pill "));
      c.print(!peerAlive ? (peerBand >= 0 ? F("warn") : F("off"))
              : !peerHearsUs ? F("warn") : F("peer"));
      c.print(F("'>"));
      if (!peerAlive) { c.print(F("○ ")); c.print(peerRoleName()); if (peerBand >= 0) c.print(F(" OFFLINE")); }
      else if (!peerHearsUs) { c.print(F("● ")); c.print(peerRoleName()); c.print(F(" 1W")); }
      else { c.print(F("● ")); c.print(peerRoleName()); }
      c.print(F("</span></div><nav class=nav><a href='/settings'>Настройки</a>"
                "<a href='/help'>Помощь</a></nav></header>"));

      c.print(F("<section class=hero>"
                "<div id=trxCard class='hcard trx unk'><div class=k>Трансивер</div>"
                "<div id=trxState class=v>—</div><div id=trxSub class=s></div></div>"
                "<div class='hcard freq'><div class=k>Частота</div>"
                "<div id=freqVal class='v mono'>—</div><div id=freqSub class=s></div></div>"
                "<div id=bandCard class='hcard band'><div class=k>Диапазон</div>"
                "<div id=bandVal class=v>—</div><div id=bandSub class=s></div></div>"
                "</section>"));
      c.print(F("<div id=txw class='alert bad'>TX — ПЕРЕДАЧА, ПЕРЕКЛЮЧЕНИЕ АНТЕНН ЗАБЛОКИРОВАНО</div>"
                "<div id=txcat class='alert bad'>СВЯЗЬ С DXLog ПОТЕРЯНА ВО ВРЕМЯ ПЕРЕДАЧИ<br>"
                "Коммутация остаётся заблокированной до подтверждения приёма.<br>"
                "<button type=button onclick='txc()'>НЕТ ПЕРЕДАЧИ — СНЯТЬ БЛОКИРОВКУ</button></div>"));
      if (conflict) c.print(F("<div class='alert bad show'>ДИАПАЗОН ЗАНЯТ ВТОРОЙ СТАНЦИЕЙ</div>"));
      if (mbYield()) c.print(F("<div class='alert warn show'>АНТЕННА ЗАНЯТА ИЛИ ЗАЯВЛЕНА ВТОРОЙ СТАНЦИЕЙ</div>"));
      if (mbConflict()) c.print(F("<div class='alert bad show'>КОНФЛИКТ МУЛЬТИБАНД-АНТЕННЫ</div>"));
      if (testMode) c.print(F("<div class='alert warn show'>ТЕСТ РЕЛЕ — ШТАТНАЯ КОММУТАЦИЯ ОТКЛЮЧЕНА</div>"));

      c.print(F("<section class='conn "));
      if (appliedBand >= 0) c.print(F("ok"));
      else if (br == BLK_BAND || br == BLK_MB || mbConflict()) c.print(F("bad"));
      else c.print(F("warn"));
      c.print(F("'><div class=conn-k>"));
      if (appliedBand >= 0) c.print(F("● ПОДКЛЮЧЕНО"));
      else c.print(F("⚠ АНТЕННА НЕ ПОДКЛЮЧЕНА"));
      c.print(F("</div><div class=conn-antenna>"));
      if (appliedBand >= 0 && appliedPort >= 0) {
        if (labels[appliedBand][appliedPort][0]) c.print(labels[appliedBand][appliedPort]);
        else { c.print(F("ПОРТ ")); c.print(appliedPort + 1); }
      } else c.print(F("—"));
      c.print(F("</div><div class=conn-meta>"));
      if (appliedBand >= 0 && appliedPort >= 0) {
        c.print(BAND_NAMES[appliedBand]);
        c.print(F(" · P")); c.print(appliedPort + 1);
        int8_t cg = mbGroupOf((uint8_t)appliedBand, (uint8_t)appliedPort);
        if (cg >= 0) { c.print(F(" · группа ")); c.print(cg); }
      } else if (curBand >= 0) {
        c.print(F("Запрошен ")); c.print(BAND_NAMES[curBand]);
        if (curPort >= 0) { c.print(F(" · P")); c.print(curPort + 1); }
      } else c.print(F("Нет активного диапазона"));
      c.print(F("</div>"));
      if (appliedBand >= 0 && curBand >= 0 &&
          (curBand != appliedBand || curPort != appliedPort)) {
        c.print(F("<div class=conn-note>Запрошен "));
        c.print(BAND_NAMES[curBand]);
        if (curPort >= 0) { c.print(F(" · P")); c.print(curPort + 1); }
        c.print(F(" — ожидание переключения</div>"));
      } else if (appliedBand < 0 && curBand >= 0) {
        c.print(F("<div class=conn-note>"));
        printBlockReason(c, br);
        c.print(F("</div>"));
      }
      c.print(F("</section>"));

      c.print(F("<section class=sec><div class=sec-k><b>Диапазоны</b></div><div class=bands>"));
      for (uint8_t ui = 0; ui < BAND_COUNT; ui++) {
        uint8_t b = BAND_UI_ORDER[ui];
        bool ours = (b == appliedBand);
        bool peer = (b == peerBand && !ours);
        bool req = (b == curBand && !ours && !peer);
        bool conf = ours && b == peerBand && conflict;
        c.print(F("<div class='band "));
        if (conf) c.print(F("conflict"));
        else if (ours) c.print(F("on"));
        else if (peer) c.print(F("peer"));
        else if (req) c.print(F("req"));
        else c.print(F("off"));
        c.print(F("'><b>"));
        c.print(BAND_NAMES[b]);
        c.print(F("</b><span>"));
        if (conf) c.print(F("КОНФЛИКТ"));
        else if (ours) c.print(F("МЫ"));
        else if (peer) { c.print(F("⛔ ")); c.print(peerRoleName()); }
        else if (req) c.print(F("ЗАПРОШЕН"));
        else c.print(F("СВОБОДЕН"));
        c.print(F("</span></div>"));
      }
      c.print(F("</div></section>"));

      c.print(F("<section class=sec><div class=sec-k><b>"));
      if (showBand >= 0) { c.print(F("Антенны на ")); c.print(BAND_NAMES[showBand]); }
      else c.print(F("Антенны"));
      c.print(F("</b></div>"));
      if (showBand < 0) {
        c.print(F("<div class='conn warn'><div class=conn-k>НЕТ АКТИВНОГО ДИАПАЗОНА</div></div>"));
      } else {
        c.print(F("<div class=ports>"));
        for (uint8_t p = 0; p < PORT_COUNT; p++) {
          bool act = (showBand == appliedBand && appliedPort >= 0 &&
                      p == (uint8_t)appliedPort);
          int8_t mbg = mbGroupOf((uint8_t)showBand, p);
          bool mbb = mbBlocked((uint8_t)showBand, p);
          bool peerHeldG = mbg >= 0 && ((peerHeldMask >> mbg) & 1);
          bool peerClaimG = mbg >= 0 && ((peerClaimMask >> mbg) & 1);
          bool grpConf = act && peerHeldG;
          c.print(F("<button type=button class='portbtn "));
          c.print(grpConf ? F("conflict") : act ? F("on") : mbb ? F("busy") : F("off"));
          c.print(F("'"));
          if (hardLock || mbb) c.print(F(" disabled"));
          snprintf(buf, sizeof(buf),
                  " data-mb=%u onclick=\"location='/set?band=%d&port=%u'\">",
                  mbb ? 1 : 0, showBand, p);
          c.print(buf);
          c.print(F("<span class=pnum>P"));
          c.print(p + 1);
          if (mbg >= 0) c.print(F("<span class=pmb>MULTIBAND</span>"));
          c.print(F("</span><span class=pname>"));
          if (labels[showBand][p][0]) c.print(labels[showBand][p]);
          else { c.print(F("ПОРТ ")); c.print(p + 1); }
          c.print(F("</span>"));
          c.print(F("<span class=pstate>"));
          if (grpConf) c.print(F("КОНФЛИКТ"));
          else if (act) c.print(F("✓ ПОДКЛЮЧЕНА"));
          else if (mbb && peerHeldG) { c.print(F("ЗАНЯТА ")); c.print(peerRoleName()); }
          else if (mbb && peerClaimG) { c.print(F("ЗАЯВКА ")); c.print(peerRoleName()); }
          else if (mbb) c.print(F("НЕДОСТУПНА"));
          else c.print(F("СВОБОДНА"));
          c.print(F("</span></button>"));
        }
        c.print(F("</div>"));
      }
      c.print(F("</section>"));

      c.print(F("<section class='peerpanel "));
      if (!peerAlive || !peerHearsUs) c.print(F("warn"));
      else c.print(F("ok"));
      c.print(F("'><div class=pk>"));
      c.print(peerRoleName());
      c.print(F("</div><div class=pv>"));
      if (!peerAlive) c.print(F("○ OFFLINE"));
      else c.print(F("● НА СВЯЗИ"));
      c.print(F("</div><div class=ps>"));
      if (!peerAlive) {
        if (peerBand >= 0) {
          c.print(F("Последний диапазон: ")); c.print(BAND_NAMES[peerBand]);
          if (peerPort >= 0) { c.print(F(" · P")); c.print(peerPort + 1); }
          c.print(peerGone ? F(" · блокировка снята") : F(" · блокировка сохраняется"));
        } else if (peerGone) { c.print(peerRoleName()); c.print(F(" отключена вручную")); }
        else c.print(F("Пакетов нет"));
      } else if (peerBand < 0) c.print(F("Диапазон не выбран"));
      else {
        c.print(BAND_NAMES[peerBand]);
        if (peerPort >= 0) { c.print(F(" · P")); c.print(peerPort + 1); c.print(F(" (держит)")); }
        else c.print(F(" · заявка (реле ещё не применены)"));
        if (!peerHearsUs) c.print(F(" · нас не слышит"));
      }
      c.print(F("</div></section>"));

      bool hasMb = false;
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        if (mbMask[g]) { hasMb = true; break; }
      if (hasMb) {
        c.print(F("<section class=sec><div class=sec-k><b>Мультибанд-антенны</b></div><div class=mbwrap>"));
        uint8_t ours = mbHeld();
        for (uint8_t g = 0; g < MB_GROUPS; g++) {
          if (!mbMask[g]) continue;
          bool mine = ours >> g & 1;
          bool held = peerHeldMask >> g & 1;
          bool claim = peerClaimMask >> g & 1;
          bool conf = mine && held;
          c.print(F("<div class='mbcard "));
          c.print(conf ? F("conflict") : mine ? F("on") : held ? F("busy") : claim ? F("busy") : F("off"));
          c.print(F("'>Группа "));
          c.print(g);
          c.print(F(": "));
          if (conf) c.print(F("КОНФЛИКТ — занята обеими станциями"));
          else if (mine) {
            c.print(F("наша — ")); c.print(BAND_NAMES[appliedBand]); c.print(F(" · "));
            if (labels[appliedBand][appliedPort][0]) c.print(labels[appliedBand][appliedPort]);
            else { c.print('P'); c.print(appliedPort + 1); }
          } else if (held) { c.print(F("занята ")); c.print(peerRoleName()); }
          else if (claim) { c.print(F("заявка ")); c.print(peerRoleName()); }
          else c.print(F("свободна"));
          c.print(F("</div>"));
        }
        c.print(F("</div></section>"));
      }
      c.print(F("</div>"));

      // Перезагрузка только при смене ver; TX/частота/источники/блокировки — на месте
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
      c.print(F(";var PN='"));
      c.print(peerRoleName());
      c.print(F("';function $(i){return document.getElementById(i)}"
                "function SX(i,v){$(i).textContent=v}"
                "function FMT(n){var s=''+n,o='';while(s.length>3){o='.'+s.slice(-3)+o;s=s.slice(0,-3)}return s+o}"
                "function U(j){document.body.classList.toggle('tx',!!j.txh);"
                "$('txcat').style.display=(j.txh&&!j.ca)?'block':'none';"
                "var tc=$('trxCard');"
                "if(j.txh){tc.className='hcard trx tx';SX('trxState','TX');"
                "SX('trxSub',j.ca?'передача — переключение заблокировано':'последнее состояние — передача, CAT потерян');}"
                "else if(!j.ca){tc.className='hcard trx unk';SX('trxState','—');SX('trxSub','нет данных от DXLog');}"
                "else{tc.className='hcard trx rx';SX('trxState','RX');SX('trxSub','приём — можно переключать');}"
                "var f=j.cf?FMT(j.cf):'';"
                "SX('freqVal',f||'—');SX('freqSub',f?'Гц':'нет данных от DXLog');"
                "var b=N[j.band],ab=N[j.ab],bc=$('bandCard'),bs='',bw=0;"
                "if(j.ab>=0){"
                "if(j.band==j.ab&&j.port==j.ap){"
                "if(j.hw)bs='HW BAND SIGNAL';"
                "else if(j.cb>=0)bs='по частоте из DXLog';"
                "else{bs='нет сигнала диапазона — остаётся последний';bw=1}"
                "}else if(j.band>=0){bs='запрошен '+b+(j.port>=0?' P'+(j.port+1):'');bw=1}"
                "else bs='порт '+(j.ap+1);"
                "SX('bandVal',ab);SX('bandSub',bs);bc.className='hcard band'+(bw?' warn':'');"
                "}else if(j.band>=0){"
                "var w=j.blk==2?'TX — переключение после приёма':"
                "j.blk==3?'диапазон занят '+PN:"
                "j.blk==4?'антенна занята или заявлена '+PN:"
                "j.blk==5?'ожидание '+PN:"
                "j.blk==6?'тест реле':"
                "j.blk==7?'другой диапазон':'нет подключения';"
                "SX('bandVal',b);SX('bandSub',w);bc.className='hcard band warn';"
                "}else{SX('bandVal','—');SX('bandSub','нет сигнала диапазона');bc.className='hcard band';}"
                "var cp=$('catPill');"
                "if(!j.ca){cp.className='pill off';cp.textContent='○ CAT';}"
                "else if(j.ms){cp.className='pill warn';cp.textContent='● CAT ≠';}"
                "else{cp.className='pill ok';cp.textContent='● CAT';}"
                "var h=!!j.txh||j.blk==2||j.blk==3||j.blk==5||j.blk==6;"
                "var q=document.querySelectorAll('.portbtn');"
                "for(var i=0;i<q.length;i++){var x=q[i],mb=x.getAttribute('data-mb')=='1';"
                "x.disabled=h||mb;x.classList.toggle('locked',h||mb);}}"
                "function lost(x){document.body.classList.toggle('dead',x);"
                "$('lost').style.display=x?'block':'none';"
                "var p=$('netPill');p.className='pill '+(x?'bad':'ok');"
                "p.textContent=x?'● НЕТ СВЯЗИ':'● СВЯЗЬ';}"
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
                "</script></body></html>"));
    }

    // ------------------------- НАЗВАНИЯ АНТЕНН (/labels) -------------------------

    void sendLabelsPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width'>"
                "<title>Названия антенн</title><style>"
                "body{font-family:sans-serif;background:#222;color:#eee;text-align:center;margin:10px}"
                ".grp{border:1px solid #444;border-radius:10px;margin:10px auto;padding:8px;"
                "max-width:900px;text-align:left}"
                ".row{display:flex;flex-wrap:wrap;gap:6px;align-items:center;margin:5px 0}"
                ".bd{width:48px;font-weight:700;color:#8af;text-align:right}"
                "form{display:flex;gap:4px;align-items:center}"
                "input{background:#333;color:#eee;border:1px solid #555;padding:5px;"
                "font-size:14px;width:120px}"
                "button{border:0;border-radius:7px;padding:6px 9px;cursor:pointer;"
                "font-size:13px;background:#666;color:#fff}"
                ".note{color:#aa8;font-size:13px;text-align:center}a{color:#8af}"
                ".menu{display:flex;gap:10px;flex-wrap:wrap;justify-content:center;"
                "margin-bottom:12px;border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                "</style></head><body>"));
      sendMenu(c, MN_SET);
      c.print(F("<h3>НАЗВАНИЯ АНТЕНН</h3>"
                "<div class=note>Латиница до 15 символов: буквы, цифры, пробел, - _ . /.<br>"
                "Название показывается на главной и на LCD.</div>"));
      for (uint8_t b = 0; b < BAND_COUNT; b++) {
        c.print(F("<div class=grp><div class=row><span class=bd>"));
        c.print(BAND_NAMES[b]);
        c.print(F("</span>"));
        for (uint8_t p = 0; p < PORT_COUNT; p++) {
          c.print(F("<form action='/label'><input type=hidden name=b value="));
          c.print(b);
          c.print(F("><input type=hidden name=p value="));
          c.print(p);
          c.print(F("><input type=hidden name=back value=1>"
                    "<input name=t maxlength=15 value='"));
          c.print(labels[b][p]);
          c.print(F("'><button>OK</button></form>"));
        }
        c.print(F("</div></div>"));
      }
      c.print(F("<div class=note><a href='/settings'>← Настройки</a> · "
                "<a href='/'>Главная</a></div></body></html>"));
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
                "*{box-sizing:border-box}html{background:#0e1318}"
                "body{margin:0;background:#0e1318;color:#f1f5f9;"
                "font-family:system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;"
                "font-size:16px;line-height:1.35}"
                ".wrap{max-width:860px;margin:0 auto;padding:14px 18px 30px}"
                ".menu{display:flex;gap:8px;flex-wrap:wrap;padding-bottom:14px;"
                "border-bottom:1px solid #33414f;margin-bottom:16px}"
                ".menu a{color:#b9d7ff;text-decoration:none;font-size:14px;"
                "padding:7px 12px;border-radius:8px;background:#182029;"
                "border:1px solid #33414f}"
                ".menu a:hover{background:#22303d}"
                ".menu a.cur{background:#1f8a62;border-color:#1f8a62;color:#fff}"
                ".sec{margin-top:18px}"
                ".sec-k{display:flex;justify-content:space-between;align-items:baseline;"
                "gap:10px;margin-bottom:8px}"
                ".sec-k b{font-size:14px;letter-spacing:.08em;text-transform:uppercase;"
                "color:#9fb0c0}"
                ".sec-k span{font-size:13px;color:#9fb0c0}"
                ".card{background:#182029;border:1px solid #33414f;border-radius:14px;"
                "padding:14px 16px;margin-bottom:10px}"
                ".row{display:flex;flex-wrap:wrap;align-items:center;gap:8px}"
                ".lbl{font-size:14px;color:#9fb0c0;font-weight:700;min-width:120px}"
                "input{background:#0e1318;color:#f1f5f9;border:1px solid #3b4754;"
                "border-radius:8px;padding:7px 6px;font-size:15px;width:46px;"
                "text-align:center}"
                "input[type=checkbox]{width:auto;transform:scale(1.3)}"
                "button{border:1px solid #3b4754;border-radius:8px;padding:8px 14px;"
                "cursor:pointer;font-size:14px;font-weight:700;background:#22303d;"
                "color:#f1f5f9;margin:2px}"
                "button:hover{background:#2c3e4f}"
                "button.primary{background:#1f8a62;border-color:#1f8a62}"
                "button.danger{background:#4a1218;border-color:#b4232d}"
                ".note{color:#9fb0c0;font-size:13px;margin-top:6px}"
                ".warnline{color:#ff9aa2;font-weight:700;margin-top:8px}"
                "pre{margin:8px 0 0;font-size:13px;font-family:ui-monospace,Consolas,monospace}"
                "#lost{display:none;position:fixed;top:0;left:0;right:0;background:#b4232d;"
                "color:#fff;font-size:17px;font-weight:800;padding:10px;"
                "text-align:center;z-index:20}"
                "body.dead .wrap{opacity:.35;pointer-events:none}"
                "</style></head><body><div id=lost>НЕТ СВЯЗИ С УСТРОЙСТВОМ</div>"
                "<div class=wrap>"));
      sendMenu(c, MN_SET);
      c.print(F("<section class=sec style='margin-top:0'><div class=sec-k>"
                "<b>Сеть</b><span>IP / пир / DXLog</span></div>"));

      char buf[160];
      IPAddress lip = Ethernet.localIP();
      snprintf(buf, sizeof(buf),
              "<div class=card><div class=row><span class=lbl>Текущий IP</span>"
              "<b>%u.%u.%u.%u</b><span class=note>прошивка v%s · cfg v%u %02x%s</span></div>",
              lip[0], lip[1], lip[2], lip[3], FW_VERSION, cfgVer, cfgCrc,
              !peerAlive ? "" : (peerCfgCrc == cfgCrc) ? " · sync OK" : " · sync расходится");
      c.print(buf);
      if (effectiveIP() == peerIP)
        c.print(F("<div class=warnline>ВНИМАНИЕ: наш IP совпадает с IP пира — конфликты не арбитруются!</div>"));
      c.print(F("</div>"));

      c.print(F("<div class=card><form action='/setip'><div class=row>"
                "<span class=lbl>Наш IP</span>"));
      ipInputs(c, "a", myIP);
      c.print(F("<button class=primary>Сохранить</button></div></form>"
                "<div class=note>Наш IP применится после перезагрузки</div></div>"
                "<div class=card><form action='/setpeer'><div class=row>"
                "<span class=lbl>IP второго CPU</span>"));
      ipInputs(c, "a", peerIP);
      c.print(F("<button class=primary>Сохранить</button></div></form></div>"
                "<div class=card><form action='/setcat'><div class=row>"
                "<span class=lbl>CAT IP (DXLog)</span>"));
      ipInputs(c, "a", catIP);
      c.print(F("<button class=primary>Сохранить</button></div></form>"
                "<div class=note>0.0.0.0 = auto-lock первого DXLog; для двух ПК "
                "лучше задать CAT IP явно</div></div>"
                "<div class=card><form action='/setrole'><div class=row>"
                "<span class=lbl>Эта станция</span>"
                "<label><input type=radio name=r value=0"));
      if (!myRole) c.print(F(" checked"));
      c.print(F("> RUN</label><label><input type=radio name=r value=1"));
      if (myRole) c.print(F(" checked"));
      c.print(F("> MULT</label><button class=primary>Сохранить</button></div></form>"
                "<div class=note>Названия антенн и мультибанд-группы синхронизируются "
                "между платами автоматически (правка на любой стороне); роль — нет</div>"
                "</div></section>"

                "<section class=sec><div class=sec-k><b>Станция "));
      c.print(peerRoleName());
      c.print(F("</b></div>"
                "<div class=card><form action='/setgone'><div class=row><label>"
                "<input type=checkbox name=on value=1"));
      if (peerGone) c.print(F(" checked"));
      c.print('>');
      c.print(peerRoleName());
      c.print(F(" выключена физически (снять блокировку диапазона)"
                "</label><button class=primary>Сохранить</button></div></form>"
                "<div class=row><button onclick=\"testP()\">Тест связи с пиром</button></div>"
                "<pre id=tr></pre></div></section>"

                "<section class=sec><div class=sec-k><b>Сервис</b></div>"
                "<div class=card><div class=row>"
                "<button onclick=\"location='/labels'\">НАЗВАНИЯ АНТЕНН</button>"
                "<button onclick=\"location='/mbcfg'\">МУЛЬТИБАНД</button>"
                "<button onclick=\"location='/relaytest'\">ТЕСТ РЕЛЕ</button>"
                "<button onclick=\"location='/debug'\">DEBUG LOG</button>"
                "<button class=danger onclick=\"if(confirm('Перезагрузить устройство?'))fetch('/reboot')\">REBOOT</button>"
                "</div></div></section></div>"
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
                "function lost(x){document.getElementById('lost').style.display="
                "x?'block':'none';document.body.className=x?'dead':''}"
                "function poll(){fetch('/api/state').then(function(r){"
                "if(!r.ok)throw 0;lost(0)}).catch(function(){lost(1)})}"
                "setInterval(poll,2500);poll();"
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
      peerClaim = 0;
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
        // p[5]: биты 0-6 = маска заявок на mb-группы
        bool hears = (p[4] & 1) != 0;
        uint8_t held = p[4] >> 1;
        uint8_t claim = p[5] & 0x7F;
        // p[6]/p[7]: версия и CRC конфига пира — решаем, не стянуть ли его
        // labels+mbMask (cfgSyncTick); на состояние веба не влияют.
        peerCfgVer = p[6];
        peerCfgCrc = p[7];
        if (b == peerBand && pp == peerPort && hears == peerHearsUs &&
            held == peerHeld && claim == peerClaim) continue;
        peerBand = b; peerPort = pp; peerHearsUs = hears;
        peerHeld = held; peerClaim = claim;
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
                                      (uint8_t)(peerAlive | (mbHeld() << 1)),
                                      (uint8_t)mbClaim(), cfgVer, cfgCrc};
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

    // ------------------------- СИНХРОНИЗАЦИЯ КОНФИГА -------------------------
    // labels + mbMask считаются ОБЩИМИ для обеих плат (симметричная разводка
    // антенн). Пакет пира несёт cfgVer/cfgCrc (p[6]/p[7]). CRC разошёлся:
    // большая cfgVer (serial-арифметика uint8) — источник; при равных версиях
    // источник — плата с меньшим IP. Проигравший стягивает /cfgdata по HTTP
    // и применяет целиком вместе с версией → обе сходятся детерминированно.
    // НЕ синхронизируются (идентичность станции): IP, роль RUN/MULT, catIP,
    // peerGone, lastPort.

    const uint16_t CFG_PAYLOAD = sizeof(labels) + MB_GROUPS * 4;   // 384+28=412
    uint8_t cfgStage[CFG_PAYLOAD];      // буфер приёма sync (static — не стек)

    uint8_t crc8mem(uint8_t crc, uint8_t v) {
      crc ^= v;
      for (uint8_t b = 0; b < 8; b++)
        crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
      return crc;
    }

    int8_t hexNibble(char c) {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
    }

    void hexPrint2(Print &c, uint8_t v) {
      const char* h = "0123456789abcdef";
      c.write(h[v >> 4]);
      c.write(h[v & 15]);
    }

    // /cfgdata — отдача конфига пиру. Маркер CFG1, дальше hex:
    // 2 байта ver+crc, 384 байта labels, 28 байт mbMask (little-endian).
    // Пробельные символы приёмник игнорирует — переносы только для читаемости.
    void sendCfgData(Print &c) {
      sendHead(c, "200 OK", "text/plain");
      char b[12];
      snprintf(b, sizeof(b), "CFG1 %02x%02x\n", cfgVer, cfgCrc);
      c.print(b);
      const uint8_t* d = (const uint8_t*)labels;
      for (uint16_t i = 0; i < sizeof(labels); i++) {
        if (i && (i % 32) == 0) c.write('\n');
        hexPrint2(c, d[i]);
      }
      c.write('\n');
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        for (uint8_t i = 0; i < 4; i++)
          hexPrint2(c, (uint8_t)(mbMask[g] >> (8 * i)));
      c.write('\n');
    }

    // Тянуть конфиг, если: CRC различаются и (у пира версия новее либо при
    // равных версиях у нас больший IP — меньший IP остаётся источником).
    // Одинаковые IP (misconfig) → никто не тянет, вечного цикла нет.
    bool cfgNeedPull() {
      if (!peerAlive) return false;
      if (peerCfgCrc == cfgCrc) return false;          // контент совпадает
      if (peerCfgVer != cfgVer)
        return (int8_t)(peerCfgVer - cfgVer) > 0;      // serial-newer с wrap
      return ipKey(effectiveIP()) > ipKey(peerIP);
    }

    // Синхронный HTTP GET /cfgdata у пира. Пир жив (UDP идёт), ответ обычно
    // <100 мс; худший случай ограничен дедлайном 2 с (WDT 8 с не задет).
    // Пока loop занят, наш HTTP встает на эти миллисекунды — операция редкая.
    bool cfgPullFromPeer() {
      EthernetClient cli;
      if (!cli.connect(peerIP, 80)) return false;
      cli.print(F("GET /cfgdata HTTP/1.0\r\n\r\n"));
      unsigned long start = millis();
      uint8_t mi = 0;             // прогресс поиска маркера CFG1
      uint16_t pos = 0;           // байт полезного потока (0/1=ver/crc, дальше payload)
      uint8_t hi = 0;
      bool half = false, done = false;
      uint8_t head[2];
      while (!done && millis() - start < 2000) {
        if (!cli.available()) {
          if (!cli.connected()) break;
          continue;
        }
        int ch = cli.read();
        if (ch < 0) continue;
        if (mi < 4) {
          const char* mk = "CFG1";
          mi = ((char)ch == mk[mi]) ? mi + 1 : ((char)ch == 'C' ? 1 : 0);
          continue;
        }
        int8_t nib = hexNibble((char)ch);
        if (nib < 0) continue;                 // пробелы/переносы строк
        hi = half ? (uint8_t)((hi << 4) | (uint8_t)nib) : (uint8_t)nib;
        half = !half;
        if (half) continue;                    // ждём второй полубайт
        if (pos < 2) head[pos] = hi;
        else if ((uint16_t)(pos - 2) < CFG_PAYLOAD) cfgStage[pos - 2] = hi;
        pos++;
        if (pos >= (uint16_t)(2 + CFG_PAYLOAD)) done = true;
      }
      cli.stop();
      if (!done) return false;
      // CRC тела обязан сойтись с объявленным в том же ответе —
      // иначе обрыв/рассинхрон, применять нельзя.
      uint8_t crc = 0;
      for (uint16_t i = 0; i < CFG_PAYLOAD; i++) crc = crc8mem(crc, cfgStage[i]);
      if (crc != head[1]) return false;
      // Применение: EEPROM.update пишет только отличающиеся байты, но в худшем
      // случае это ~413 записей ×3.3 мс ≈ 1.4 с блокировки loop — редкая
      // разовая операция при расхождении конфигов, WDT 8 с не задет.
      memcpy(labels, cfgStage, sizeof(labels));
      for (uint8_t b = 0; b < BAND_COUNT; b++)
        for (uint8_t p = 0; p < PORT_COUNT; p++) {
          labels[b][p][LABEL_LEN - 1] = 0;
          sanitizeLabel(labels[b][p]);          // страховка поверх санитайза пира
          for (uint8_t i = 0; i < LABEL_LEN; i++)
            EEPROM.update(EE_LABELS + (b * PORT_COUNT + p) * LABEL_LEN + i,
                          labels[b][p][i]);
        }
      const uint8_t* mp = cfgStage + sizeof(labels);
      for (uint8_t g = 0; g < MB_GROUPS; g++) {
        uint32_t m = 0;
        for (uint8_t i = 0; i < 4; i++) m |= (uint32_t)mp[g * 4 + i] << (8 * i);
        mbMask[g] = m & 0xFFFFFFUL;
        for (uint8_t i = 0; i < 4; i++)
          EEPROM.update(EE_MB + g * 4 + i, (mbMask[g] >> (8 * i)) & 0xFF);
      }
      cfgVer = head[0];                          // версию принимаем как есть —
      cfgCrc = head[1];                          // обе платы сходятся на одной
      EEPROM.update(EE_CFGVER, cfgVer);
      stateVer++;
      lcdDirty = true;
      return true;
    }

    void cfgSyncTick() {
      if (!cfgNeedPull()) return;
      if (millis() - lastCfgPullMs < 5000) return;   // не чаще раза в 5 с
      lastCfgPullMs = millis();
      bool ok = cfgPullFromPeer();
      logEv('Y', ok ? 1 : 0, ok ? (int8_t)cfgVer : 0);
    }

    // ------------------------- CAT: DXLog UDP :12060 -------------------------
    // RadioInfo XML: <Freq> в единицах 10 Гц (1402500 = 14 025 000 Гц),
    // <isTransmitting> → TX-заморозка. XML читается потоково кусками с overlap,
    // поэтому длинный пакет не обрезается на границе старого буфера 351 байт.
    // catIP=0.0.0.0 — не «любой источник навсегда», а авто-lock на первый
    // валидный RadioInfo до таймаута CAT: иначе второй DXLog в сети мог бы
    // чужим False снять TX-защёлку во время нашей передачи.

    char lcAscii(char c) {
      return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
    }

    bool matchNoCaseN(const char* p, const char* word, uint8_t n) {
      for (uint8_t i = 0; i < n; i++) {
        if (!p[i] || lcAscii(p[i]) != lcAscii(word[i])) return false;
      }
      return true;
    }

    const char* findNoCase(const char* s, const char* needle) {
      uint8_t nl = strlen(needle);
      for (; *s; s++)
        if (matchNoCaseN(s, needle, nl)) return s;
      return NULL;
    }

    bool isDigitAscii(char c) { return c >= '0' && c <= '9'; }

    // Число принимаем только вместе с завершающим не-цифровым символом —
    // иначе на границе куска можно было бы принять обрезанную частоту.
    bool scanTaggedU32(const char* s, const char* tag, uint32_t& out) {
      const char* p = findNoCase(s, tag);
      if (!p) return false;
      p += strlen(tag);
      while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
      if (!isDigitAscii(*p)) return false;
      uint32_t v = 0;
      uint8_t digits = 0;
      while (isDigitAscii(*p)) {
        if (digits < 9) v = v * 10 + (uint8_t)(*p - '0');
        digits++;
        p++;
      }
      if (!digits || digits > 9 || !*p) return false;
      out = v;
      return true;
    }

    bool scanTaggedBool(const char* s, const char* tag, bool& out) {
      const char* p = findNoCase(s, tag);
      if (!p) return false;
      p += strlen(tag);
      while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
      if (matchNoCaseN(p, "true", 4))  { out = true;  return true; }
      if (matchNoCaseN(p, "false", 5)) { out = false; return true; }
      if (*p == '1')                   { out = true;  return true; }
      if (*p == '0')                   { out = false; return true; }
      return false;
    }

    void noteForeignCat(IPAddress from) {
      static uint8_t lastOctet = 255;
      static unsigned long lastLog = 0;
      if (catDrops < 255) catDrops++;
      // Чужой DXLog может слать несколько пакетов в секунду; без throttle
      // кольцевой лог на 96 записей затирался за полминуты.
      if ((uint8_t)from[3] != lastOctet || millis() - lastLog >= 10000UL) {
        lastOctet = (uint8_t)from[3];
        lastLog = millis();
        logEv('c', (int8_t)from[3], 0);
      }
    }

    void catReceive() {
      for (uint8_t k = 0; k < 4; k++) {
        int n = catUdp.parsePacket();
        if (n <= 0) return;
        IPAddress from = catUdp.remoteIP();

        bool radioInfo = false;
        bool haveFreq = false, haveTx = false;
        uint32_t freqUnits = 0;
        bool tx = false;
        char carry[72];
        uint8_t clen = 0;

        while (catUdp.available() > 0) {
          uint8_t chunk[97];
          int avail = catUdp.available();
          int want = (avail > 96) ? 96 : avail;
          int len = catUdp.read(chunk, want);
          if (len <= 0) break;
          chunk[len] = 0;

          char work[170];                 // 71 overlap + 96 chunk + NUL
          memcpy(work, carry, clen);
          memcpy(work + clen, chunk, len);
          int wlen = clen + len;
          work[wlen] = 0;

          if (!radioInfo && findNoCase(work, "RadioInfo")) radioInfo = true;
          if (!haveFreq) haveFreq = scanTaggedU32(work, "<freq>", freqUnits);
          if (!haveTx)   haveTx   = scanTaggedBool(work, "<istransmitting>", tx);

          uint8_t keep = (wlen > 71) ? 71 : (uint8_t)wlen;
          memcpy(carry, work + wlen - keep, keep);
          clen = keep;
          carry[clen] = 0;
        }

        if (!radioInfo) continue;          // чужой UDP на :12060 — не CAT

        bool accept;
        if (catIP[0]) {
          accept = (from == catIP);        // явно настроенный фильтр
        } else {
          if (!catLockIP[0]) {
            if (txHold) {
              // Тёплый рестарт/перерыв CAT во время TX: первому попавшемуся
              // источнику не доверяем — он мог бы чужим False снять защёлку.
              if (txCatKnown() && from == txCatAddress()) {
                catLockIP = from;
                logEv('C', 7, 1);
              }
            } else {
              catLockIP = from;            // первый валидный RadioInfo
              logEv('C', 7, 1);            // auto-lock источника CAT
            }
          }
          accept = (catLockIP[0] && from == catLockIP);
        }
        if (!accept) {
          noteForeignCat(from);
          continue;
        }

        lastCatRx = millis();
        catLastFrom = from;
        if (!catActive) { catActive = true; logEv('C', -1, 1); stateVer++; lcdDirty = true; }

        if (haveFreq && freqUnits <= 429496729UL) {
          uint32_t nf = freqUnits * 10;    // DXLog/N1MM: единицы 10 Гц
          if (nf != catFreqHz) { catFreqHz = nf; lcdDirty = true; }
          int8_t nb = freqToBand(catFreqHz);
          if (nb != catBand) {
            catBand = nb;
            logEv('C', nb, 1);
            stateVer++; lcdDirty = true;
          }
        }
        if (haveTx && tx != txHold) {
          if (tx) txCatRemember(from);     // только этот источник снимет TX
          else    txCatForget();
          txHold = tx;
          logEv('C', 9, tx ? 1 : 0);
          lcdDirty = true;        // без stateVer: веб берёт txh из опроса
        }
      }
    }

    void pollCat() {
      catReceive();
      if (catActive && millis() - lastCatRx > CAT_TIMEOUT) {
        catActive = false; catBand = -1; catFreqHz = 0;
        if (!txHold) catLockIP = IPAddress(0, 0, 0, 0); // вне TX можно пере lock'нуться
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
                "Маски и названия антенн синхронизируются между платами "
                "автоматически — достаточно настроить на одной. "
                "Пустая группа не действует; «Удалить» = маска 0.</div>"));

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
      if (!testMode) return;             // /tmode?on=0 вне теста — не щёлкать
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
                "fetch('/trel?i='+i).then(function(r){if(r.status==429)throw 'rate';return r.json()})"
                ".then(function(j){if(j.ok)pt(i,j.on);"
                "else if(j.err=='tx')m.textContent='TX — переключение заморожено до RX';"
                "else m.textContent='не в тесте'})"
                ".catch(function(e){m.textContent=e=='rate'?'слишком часто — подождите':'ERR — сервер молчит'})}"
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
      int wr = snprintf(out, sizeof(out),
              "{\"us\":%s,\"peer\":{\"band\":%d,\"port\":%d,\"ok\":%s}}",
              ub, peerBand, peerPort,
              peerAlive ? "true" : "false");
      if (wr < 0 || wr >= (int)sizeof(out)) noteJsonTrunc(1);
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
                "<details class=lg><summary>расшифровка кодов</summary>"
                "H=HTTP запрос(1-я буква пути,IP) h=ответ отправлен "
                "(фоновые опросы страниц в лог не пишутся) "
                "S=сокет убит(индекс,статус hex) N=сеть(0=netReset,1=begin,2=CAT-sock) "
                "P=пир(диапазон,1=жив/0=lost) W=HW-диапазон R=реле(band,port) "
                "T=тест p=UDP-отправка не удалась B=boot(1=холод) X=рестарт(этап) "
                "J=JSON усечён C=CAT(band/7=auto-lock/8=снятие TX/9=TX,1=жив/0=lost) c=чужой UDP(октет IP) "
                "M=мультибанд(группа,1=есть/0=удалена) "
                "Y=синхронизация конфига(1=применена,0=сбой;версия)</details>"
                "<script>var T={'H':'HTTP req','h':'HTTP ok','S':'sock kill',"
                "'N':'net','P':'peer','W':'HW band','R':'relay','T':'test',"
                "'p':'UDP fail','B':'boot','X':'restart','C':'CAT','c':'CAT drop',"
                "'M':'multiband','J':'JSON trunc','Y':'cfg sync'};"
                "function poll(){fetch('/debuglog').then(function(r){"
                "if(!r.ok)throw 'HTTP '+r.status;return r.json()})"
                ".then(function(j){"
                "document.getElementById('alive').innerHTML='up:'+j.up+'s rst:'+j.rst"
                "+' netr:'+j.netr+' sk:'+j.sk+' pa:'+j.pa"
                "+' miss:'+j.miss+' tx:'+j.tx+'s rx:'+j.rx+'s'"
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
                "ни CAT. <b>NO BAND vX.Y</b> — CAT жив, но частота вне "
                "диапазонов (X.Y — версия прошивки).</td></tr>"
                "<tr><td class=g>строка 2</td><td><b>PORT n</b> или лейбл порта + "
                "частота DXLog; <b>IP</b> — когда диапазона нет; "
                "<b>BAND ERROR</b> — диапазон занят второй станцией "
                "(коммутация заблокирована).</td></tr>"
                "</table>"
                "<h3>Веб-страница</h3><table>"
                "<tr><td class=g>верх</td><td>индикаторы <b>СВЯЗЬ</b>, <b>CAT</b> "
                "и имя станции-пира — <b>RUN</b> или <b>MULT</b> (роль задаётся "
                "в настройках, пир показывается как противоположная). "
                "Красный/оранжевый — нет связи или проблема; синий — пир на связи.</td></tr>"
                "<tr><td class=g>показания</td><td><b>Трансивер</b>: зелёный RX — "
                "приём, красный TX — передача и заморозка, «—» — DXLog молчит. "
                "После потери CAT во время TX остаётся TX до подтверждения приёма. "
                "<b>Частота</b> из DXLog, в герцах. <b>Диапазон</b> — подключённый "
                "из реле; если реле ещё не переключены — запрошенный и причина "
                "ожидания. Обновляются раз в секунду без перезагрузки.</td></tr>"
                "<tr><td class=g>подключено</td><td>крупно: название антенны, "
                "диапазон, порт и группа; для ожидания/конфликта/удержания — "
                "причина. Фактически применённая коммутация, а не желаемая.</td></tr>"
                "<tr><td class=g>диапазоны</td><td>зелёный = реле применены, "
                "красный со знаком ⛔ = занят другой станцией (RUN/MULT), переход "
                "запрещён; янтарный = запрошен и ещё не применён, "
                "красный КОНФЛИКТ = обе станции на одном диапазоне, серый = свободен. "
                "Выбор только аппаратно — контроллер 6×2 или DXLog.</td></tr>"
                "<tr><td class=g>антенны</td><td>карточки портов: номер P1–P4, "
                "бейдж MULTIBAND у портов-членов группы, название и состояние. "
                "Зелёная = подключена; синяя = занята или заявлена другой станцией; "
                "красная = конфликт. "
                "Названия меняются в <b>Настройки → НАЗВАНИЯ АНТЕНН</b> и "
                "синхронизируются между платами.</td></tr>"
                "<tr><td class=g>RUN/MULT</td><td>панель станции-пира: OFFLINE "
                "(последний диапазон и липкая блокировка) / на связи / заявка; "
                "«нас не слышит» — односторонняя связь.</td></tr>"
                "<tr><td class=g>баннеры</td><td><b>ДИАПАЗОН ЗАНЯТ ВТОРОЙ "
                "СТАНЦИЕЙ</b>, <b>АНТЕННА ЗАНЯТА ИЛИ ЗАЯВЛЕНА ВТОРОЙ СТАНЦИЕЙ</b>, "
                "<b>КОНФЛИКТ МУЛЬТИБАНД-АНТЕННЫ</b>, <b>ТЕСТ РЕЛЕ</b>, "
                "<b>TX — ПЕРЕДАЧА...</b>, <b>СВЯЗЬ С DXLog ПОТЕРЯНА...</b>, "
                "<b>НЕТ СВЯЗИ С УСТРОЙСТВОМ</b>.</td></tr>"
                "<tr><td class=g>&#9881;</td><td><b>Настройки</b>: IP платы (после "
                "ребута), IP пира, CAT IP (0.0.0.0 = auto-lock первого DXLog), роль "
                "станции RUN/MULT, чекбокс «пир выключен», названия антенн, "
                "обслуживание (тест реле, мультибанд, debug log). Названия антенн и "
                "мультибанд-группы синхронизируются между платами автоматически.</td></tr>"
                "</table>"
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
      if (strcmp(path, "/labels") == 0) {
        if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendLabelsPage(c);
      }
      if (strncmp(path, "/label?", 7) == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        int b = getParamInt(path, "b", -1);
        int p = getParamInt(path, "p", -1);
        if (b < 0 || b >= BAND_COUNT || p < 0 || p >= PORT_COUNT)
          return sendJson(c, "400 Bad Request", "{\"ok\":false}");
        char t[LABEL_LEN];
        getParamStr(path, "t", t, sizeof(t));
        bool hadInput = (t[0] != 0);
        sanitizeLabel(t);
        if (hadInput && !t[0]) {         // например кириллица: maxlength её пропускает
          if (getParamInt(path, "back", 0) == 1)
            return sendErr(c, "400 Bad Request", "Название не содержит допустимых символов");
          return sendJson(c, "400 Bad Request", "{\"ok\":false,\"err\":\"charset\"}");
        }
        strcpy(labels[b][p], t);
        saveLabel(b, p);
        cfgTouch();                  // версия++ → пир стянет обновление
        stateVer++;
        lcdDirty = true;
        if (getParamInt(path, "back", 0) == 1) return redirect(c, "/labels");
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
        if (nip == effectiveIP()) return sendErr(c, "400 Bad Request", "Пир = мы сами?");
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
        catIP = nip;                         // 0.0.0.0 = авто-lock первого источника
        catLockIP = (txHold && txCatKnown()) ? txCatAddress()
                                             : IPAddress(0, 0, 0, 0);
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
        cfgTouch();                  // версия++ → пир стянет обновление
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
      if (strcmp(path, "/cfgdata") == 0) {
        if (!rateOk(rip, RL_C_TST, RL_TEST_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendCfgData(c);
      }
      if (strncmp(path, "/setrole?", 9) == 0) {
        if (!rateOk(rip, RL_C_SET, RL_SET_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        int r = getParamInt(path, "r", -1);
        if (r < 0 || r > 1) return sendErr(c, "400 Bad Request", "r=0 (RUN) | 1 (MULT)");
        myRole = (uint8_t)r;
        EEPROM.update(EE_ROLE, myRole);
        stateVer++;
        return redirect(c, "/settings");
      }
      if (strcmp(path, "/testpeer") == 0) {
        if (!rateOk(rip, RL_C_TST, RL_TEST_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return testPeer(c);
      }
      if (strcmp(path, "/dstate") == 0) {
        if (!rateOk(rip, RL_C_DSTATE, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return doubleState(c);
      }
      if (strcmp(path, "/debug") == 0) {
        if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendDebugPage(c);
      }
      if (strcmp(path, "/debuglog") == 0) {
        if (!rateOk(rip, RL_C_DBG, RL_API_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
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
        txCatForget();                     // оператор осознанно подтвердил RX/безопасность
        catLockIP = IPAddress(0, 0, 0, 0); // следующий CAT можно lock'нуть заново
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
                                    : digitalRead(pin) != HIGH);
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
        // Источник диапазона — явно в тексте: HW = сигнал от контроллера
        // 6×2, CAT = частота DXLog, HW CAT = оба источника согласны.
        // Расхождение — глифом «!» (управление по HW); HLD — пауза.
        const char* mk;
        if (hwBand >= 0)
          mk = (catActive && catBand == hwBand) ? " HW CAT" : " HW";
        else
          mk = (catActive && catBand >= 0) ? " CAT" : "";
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
    unsigned long netLastListenOk = 0;      // millis последнего успешного LISTEN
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
        txHold = false;
        txCatForget();
      } else {
        if (holdBand < -1 || holdBand >= BAND_COUNT) holdBand = -1;
        if (evHead >= EV_N) {            // частично уцелевшая RAM — не индекс
          memset(evLog, 0, sizeof(evLog));
          evHead = 0;
          evSeq = 0;
        }
        txHold = (txHold != 0);          // нормализация мусора в bool
        if (!txHold) txCatForget();
        else if (txCatKnown()) catLockIP = txCatAddress();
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
      if (haveListen) {
        noListen = 0;
        netLastListenOk = millis();       // не сбрасывается в netReset()
      } else {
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
      if (millis() - netLastListenOk > 60000)
        selfRestart();

      // Дренируем очередь клиентов до 4 за итерацию — пока loop занят,
      // входящие не должны копиться в очереди.
      for (uint8_t k = 0; k < 4; k++) { stage(ST_HTTP); handleHttp(); }
      stage(ST_PEER);
      peerSend();
      cfgSyncTick();                 // при расхождении конфига — стянуть с пира
      stage(ST_LCD);
      lcdDraw();
    }
