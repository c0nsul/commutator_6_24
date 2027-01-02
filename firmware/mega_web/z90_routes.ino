    // z90_routes.ino — HTTP-маршрутизатор, handleHttp, testPeer/doubleState.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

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
        uint16_t selrc = doSelect(b, p);
        // 423 из-за обслуживания у пира — отдельное сообщение с ролью.
        // txHold/testMode приоритетнее: их ветки ниже не трогаем.
        if (selrc == 423 && peerService && !txHold && !testMode) {
          char svcm[64];
          snprintf(svcm, sizeof(svcm),
                   "%s перевёл коммутатор на обслуживание", peerRoleName());
          return sendErr(c, "423 Locked", svcm);
        }
        switch (selrc) {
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
      if (strcmp(path, "/cattest") == 0) {
        if (!rateOk(rip, RL_C_PAGE, RL_PAGE_MS)) return sendErr(c, "429 Too Many Requests", "Слишком часто");
        return sendCatTestPage(c);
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
