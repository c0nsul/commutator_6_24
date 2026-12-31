    // z72_cfgsync.ino — синхронизация labels+mbMask между платами (/cfgdata, pull).
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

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
