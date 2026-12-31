    // z80_lcd.ino — LCD 1602: CGRAM-глифы статуса, отрисовка двух строк.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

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
