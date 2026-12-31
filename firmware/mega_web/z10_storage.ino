    // z10_storage.ino — EEPROM-конфиг: загрузка/сохранение, labels, MAC, роли, версии.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.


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
