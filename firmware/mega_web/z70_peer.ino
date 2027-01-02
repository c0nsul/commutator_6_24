    // z70_peer.ino — обмен с пиром UDP :8888: приём/передача, липкие блокировки.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- ОБМЕН С ПИРОМ (UDP) -------------------------

    void peerReset() {
      // peerBand/peerPort НЕ стираем: потеря связи ≠ пир выключился.
      // Последний известный диапазон продолжает считаться занятым (липкая
      // блокировка), пока пир не вернётся или оператор не поставит peerGone.
      peerAlive = false;
      peerHearsUs = false;
      peerService = false;   // НЕ липкий: неслышный пир не может держать блок
                             // обслуживания — тест самоистекающий (5 мин),
                             // а вечный запрет управления хуже риска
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
        // p[5]: биты 0-6 = маска заявок на mb-группы, bit7 = «я в обслуживании»
        // (тест реле). bit7 маскируется старыми прошивками — совместимо.
        bool hears = (p[4] & 1) != 0;
        uint8_t held = p[4] >> 1;
        uint8_t claim = p[5] & 0x7F;
        bool svc = (p[5] & 0x80) != 0;
        // p[6]/p[7]: версия и CRC конфига пира — решаем, не стянуть ли его
        // labels+mbMask (cfgSyncTick); на состояние веба не влияют.
        peerCfgVer = p[6];
        peerCfgCrc = p[7];
        if (b == peerBand && pp == peerPort && hears == peerHearsUs &&
            held == peerHeld && claim == peerClaim && svc == peerService) continue;
        peerBand = b; peerPort = pp; peerHearsUs = hears;
        peerHeld = held; peerClaim = claim; peerService = svc;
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
                                      (uint8_t)(mbClaim() | (testMode ? 0x80 : 0)),
                                      cfgVer, cfgCrc};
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
