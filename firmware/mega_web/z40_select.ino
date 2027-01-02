    // z40_select.ino — решение о коммутации: blockReason, syncRelays, входы HW, doSelect.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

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
      if (peerService) return BLK_PSVC;   // пир щёлкает реле вручную —
                                          // антенны в непредсказуемом состоянии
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
        lcdDirty = true;   // при потере HW диапазон держит holdBand — без этого
                           // флага syncRelays молчит и «HW» на LCD замирает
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
      if (br == BLK_TX || br == BLK_SRC || br == BLK_TEST || br == BLK_PSVC) return 423;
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
