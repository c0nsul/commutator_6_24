    /*
    * mega_web.ino — «Мозги» коммутатора 6×24: веб-управление реле
    * Версия: 8.9 (02.01.2027)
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

    /* ---------------------------------------------------------------
    * Раскладка по модулям (вкладки IDE, склейка по алфавиту):
    *   mega_web.ino        — константы, EEPROM-карта, состояние, WDT, setup/loop
    *   z10_storage.ino     — EEPROM: загрузка/сохранение конфига, labels, MAC, роли
    *   z20_band.ino        — реле, источники диапазона, bandConflict
    *   z30_multiband.ino   — мультибанд-группы, mbBlocked/mbYield
    *   z40_select.ino      — blockReason, syncRelays, pollInputs, doSelect
    *   z50_httpd.ino       — антифлуд, BufOut, JSON, парсинг запроса
    *   z60_page_main.ino   — главная страница оператора
    *   z61_pages_service.ino — /labels и /settings
    *   z62_page_mbcfg.ino  — страница мультибанд-групп
    *   z63_page_relaytest.ino — тест реле
    *   z64_page_debug_help.ino — /debug, /debuglog, /help
    *   z70_peer.ino        — UDP-обмен с пиром :8888
    *   z72_cfgsync.ino     — синхронизация конфига между платами
    *   z75_cat.ino         — CAT DXLog :12060, TX-заморозка
    *   z80_lcd.ino         — LCD 1602, CGRAM-глифы
    *   z90_routes.ino      — HTTP-маршрутизатор, handleHttp, testPeer/doubleState
    *   z95_net.ino         — подъём сети, санитар сокетов W5100
    */

    #include <Wire.h>
    #include <SPI.h>
    #include <Ethernet.h>
    #include <utility/w5100.h>    // SnSR-статусы / execCmdSn — санитар сокетов
    #include <LiquidCrystal_I2C.h>
    #include <EEPROM.h>
    #include <avr/wdt.h>

    const char FW_VERSION[] = "8.9";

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
    const uint8_t      PEER_PKT_LEN     = 8;     // magic0/1, band, port, hears|held, claim|svc, cfgVer, cfgCrc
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
      BLK_SRC,
      BLK_PSVC    // пир в обслуживании (тесте реле) — управление запрещено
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
    unsigned long netLastListenOk = 0;      // millis последнего успешного LISTEN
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

    // Диагностика CAT для /cattest: кольцо последних UDP-пакетов на :12060.
    // Храним начало пакета (сырые байты) + откуда/когда/итог разбора — видно,
    // доходят ли пакеты, кто их шлёт, не режет ли фильтр и есть ли tx-тег.
    // st: 0 = не RadioInfo, 1 = отвергнут фильтром, 2 = принят.
    // flags: бит0 — частота распознана, бит1 — тег transmitting виден,
    //        бит2 — значение tx распознано.
    struct CatLogEnt {
      uint8_t  data[64];
      IPAddress ip;
      uint32_t ms;
      uint8_t  plen;
      uint8_t  st;
      uint8_t  flags;
    };
    const uint8_t   CATLOG_N = 4;
    CatLogEnt       catlog[CATLOG_N];
    uint8_t         catlogHead = 0;
    // Последнее распознанное IsTransmitting в ПРИНЯТОМ потоке:
    // -1 — ещё не было, 0 — false, 1 — true. Для /cattest.
    int8_t catTxLast = -1;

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
    bool      peerService = false;      // пир в тесте реле (bit7 p[5]); НЕ липкий:
                                        // неслышный пир не может удерживать блок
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
