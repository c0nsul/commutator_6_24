    // z65_page_cattest.ino — диагностическая страница CAT (/cattest).
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- CAT-ТЕСТ (/cattest) -------------------------
    // Отвечает на три вопроса без стендового анализатора:
    //   1. Доходят ли UDP-пакеты DXLog до платы вообще (broadcast по WiFi
    //      часто не проходит — видно по пустому кольцу)?
    //   2. Не режет ли их фильтр catIP / авто-lock (статус ОТВЕРГНУТ)?
    //   3. Шлёт ли DXLog тег IsTransmitting (без него TX неоткуда взять)?

    void printIp4(Print &c, const IPAddress &ip) {
      c.print(ip[0]); c.print('.');
      c.print(ip[1]); c.print('.');
      c.print(ip[2]); c.print('.');
      c.print(ip[3]);
    }

    void sendCatTestPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width,initial-scale=1'>"
                "<meta http-equiv=refresh content=4>"
                "<title>CAT тест</title><style>"));
      svcCss(c);
      c.print(F("table{border-collapse:collapse;width:100%}"
                "td{padding:6px 8px;border-bottom:1px solid #2a3642;vertical-align:top;font-size:14px}"
                "td.k{color:#9fb0c0;white-space:nowrap}"
                ".mono{font-family:ui-monospace,Consolas,monospace;font-size:12px;color:#c7d3e0;word-break:break-all}"
                ".ok{color:#7ee2a8;font-weight:700}.warn{color:#ffd08a;font-weight:700}.bad{color:#ff9aa2;font-weight:700}"
                ".hint{border-left:3px solid #1f8a62;padding:2px 0 2px 10px;margin:8px 0;font-size:14px}"
                ".hint.wb{border-color:#d9a02b}.hint.bb{border-color:#b4232d}"
                "</style></head><body><div class=wrap>"));
      sendMenu(c, MN_SET);
      c.print(F("<div class=sec-k style='margin-top:0'><b>CAT-тест</b>"
                "<span>DXLog UDP :12060 · автообновление 4 с</span></div>"));

      char buf[176];

      // ---- карточка состояния ----
      c.print(F("<div class=card><table>"));
      c.print(F("<tr><td class=k>Состояние</td><td>"));
      if (catActive) c.print(F("<span class=ok>CAT АКТИВЕН</span>"));
      else if (txHold) c.print(F("<span class=warn>CAT молчит, TX-защёлка держится</span>"));
      else c.print(F("<span class=bad>НЕТ CAT</span>"));
      if (lastCatRx) {
        c.print(F(" · последний принятый пакет "));
        c.print((millis() - lastCatRx) / 1000);
        c.print(F(" с назад"));
      } else c.print(F(" · принятых пакетов с загрузки не было"));
      c.print(F("</td></tr>"));

      snprintf(buf, sizeof(buf), "<tr><td class=k>Частота</td><td class=mono>%lu Гц",
              (unsigned long)catFreqHz);
      c.print(buf);
      if (catBand >= 0) { c.print(' '); c.print(BAND_NAMES[catBand]); }
      if (!catFreqHz) c.print(F(" (нет данных)"));
      c.print(F("</td></tr>"));

      c.print(F("<tr><td class=k>TX</td><td>"));
      if (txHold) c.print(F("<span class=bad>TX — коммутация заморожена</span>"));
      else c.print(F("RX"));
      if (txCatKnown()) {
        c.print(F(" · источник TX "));
        printIp4(c, txCatAddress());
      }
      if (catTxLast >= 0) {
        c.print(F(" · DXLog шлёт IsTransmitting="));
        if (catTxLast) c.print(F("<span class=bad>true</span>"));
        else           c.print(F("false"));
      } else {
        c.print(F(" · значение IsTransmitting ни разу не распознано"));
      }
      c.print(F("</td></tr>"));

      c.print(F("<tr><td class=k>Фильтр catIP</td><td class=mono>"));
      printIp4(c, catIP);
      c.print(catIP[0] ? F(" (явный)") : F(" = auto-lock"));
      c.print(F(" · lock: "));
      if (catLockIP[0]) printIp4(c, catLockIP); else c.print(F("нет"));
      c.print(F(" · последний принят от: "));
      if (catLastFrom[0]) printIp4(c, catLastFrom); else c.print(F("—"));
      c.print(F("</td></tr>"));

      snprintf(buf, sizeof(buf),
              "<tr><td class=k>Отвергнуто фильтром</td><td>%u пакетов (с нуля после ребута)</td></tr>",
              (unsigned)catDrops);
      c.print(buf);
      c.print(F("</table></div>"));

      // ---- контекстные подсказки ----
      bool anyPkt = false, anyAcc = false, anyRej = false;
      bool accTxTag = false, accTxParsed = false, accNoTxTag = false;
      for (uint8_t i = 0; i < CATLOG_N; i++) {
        if (!catlog[i].plen) continue;
        anyPkt = true;
        if (catlog[i].st == 1) anyRej = true;
        if (catlog[i].st == 2) {
          anyAcc = true;
          if (catlog[i].flags & 2) accTxTag = true; else accNoTxTag = true;
          if (catlog[i].flags & 4) accTxParsed = true;
        }
      }
      c.print(F("<div class=card>"));
      if (!anyPkt) {
        c.print(F("<div class='hint bb'><b>Пакеты на :12060 не приходят вообще.</b><br>"
                  "Если DXLog стоит на машине с WiFi — типичная причина: broadcast "
                  "255.255.255.255 часто не проходит из WiFi-сегмента в кабель "
                  "(точка доступа/роутер его не транслирует). Что делать: в DXLog "
                  "задать направленный broadcast вашей сети (например 192.168.x.255) "
                  "или unicast-адрес платы; для двух плат — направленный broadcast "
                  "подсети, тогда услышат обе. Также проверьте, что DXLog вообще "
                  "вещает RadioInfo: сетевые интерфейсы, UDP broadcast, порт 12060.</div>"));
      } else {
        if (anyRej && !anyAcc)
          c.print(F("<div class='hint bb'><b>Пакеты доходят, но ВСЕ отвергаются фильтром.</b><br>"
                    "Сравните колонку «от» с фильтром catIP / lock выше. Если auto-lock "
                    "привязался не к тому ПК — задайте catIP явно в настройках "
                    "или перезагрузите плату, чтобы lock пересоздался.</div>"));
        else if (anyRej)
          c.print(F("<div class='hint wb'><b>Часть пакетов отвергается фильтром</b> — "
                    "в сети есть второй источник UDP :12060. Это штатно: чужие "
                    "пакеты игнорируются, счётчик выше.</div>"));
        if (anyAcc) {
          if (accTxParsed)
            c.print(F("<div class=hint><b>TX-статус приходит и распознаётся.</b> "
                      "Смотрите колонку разбора пакетов ниже:<br>"
                      "1. <span class=bad>tx=true</span> в КАЖДОМ пакете — DXLog "
                      "считает, что передача идёт постоянно: проверьте, не залипла "
                      "ли передача (MOX) в Thetis или в самом DXLog.<br>"
                      "2. tx=false даже в момент передачи в Thetis — внешний PTT "
                      "не доходит до DXLog: RadioInfo отражает только передачу, "
                      "запущенную самим логгером (особенность формата N1MM).<br>"
                      "3. tx=true только при реальной передаче — цепочка работает.</div>"));
          else if (accTxTag)
            c.print(F("<div class='hint wb'><b>Тег transmitting в пакетах есть, "
                      "но значение не распознано.</b><br>Пришлите сырой дамп ниже — "
                      "вероятно, формат отличается от true/false/1/0 и нужна "
                      "правка парсера.</div>"));
          else if (accNoTxTag)
            c.print(F("<div class='hint bb'><b>Принятые пакеты НЕ содержат тега "
                      "IsTransmitting</b> — поэтому переключение TX не видно.<br>"
                      "Либо DXLog не настроен слать статус передачи, либо тег "
                      "приходит только в момент TX (посмотрите страницу во время "
                      "передачи), либо DXLog шлёт неполный RadioInfo.</div>"));
        }
      }
      c.print(F("</div>"));

      // ---- кольцо последних пакетов ----
      c.print(F("<div class=sec-k><b>Последние UDP-пакеты на :12060</b>"
                "<span>новые сверху, макс 4; дамп: 64 байта вокруг тега transmitting, если он есть</span></div>"
                "<div class=card><table>"));
      bool shown = false;
      for (uint8_t k = 0; k < CATLOG_N; k++) {
        uint8_t idx = (uint8_t)((catlogHead + CATLOG_N - 1 - k) % CATLOG_N);
        if (!catlog[idx].plen) continue;
        shown = true;
        c.print(F("<tr><td>"));
        c.print(k + 1);
        c.print(F("</td><td class=k>"));
        c.print((millis() - catlog[idx].ms) / 1000);
        c.print(F(" с</td><td class=mono>"));
        printIp4(c, catlog[idx].ip);
        c.print(F("</td><td>"));
        c.print(catlog[idx].plen);
        c.print(F("</td><td>"));
        switch (catlog[idx].st) {
          case 2: c.print(F("<span class=ok>принят</span>")); break;
          case 1: c.print(F("<span class=warn>ОТВЕРГНУТ фильтром</span>")); break;
          default: c.print(F("<span class=warn>не RadioInfo</span>")); break;
        }
        c.print(F("</td><td class=mono>"));
        if (catlog[idx].st == 2) {
          c.print((catlog[idx].flags & 1) ? F("freq+") : F("freq−"));
          c.print(' ');
          if (catlog[idx].flags & 4) {
            if (catlog[idx].flags & 8) c.print(F("<span class=bad>tx=true</span>"));
            else c.print(F("tx=false"));
          }
          else if (catlog[idx].flags & 2) c.print(F("tx-тег нераспознан"));
          else c.print(F("tx-тега нет"));
        } else c.print('—');
        c.print(F("</td></tr><tr><td></td><td colspan=5 class=mono>"));
        for (uint8_t i = 0; i < catlog[idx].plen; i++) {
          char ch = (char)catlog[idx].data[i];
          if (ch == '<') c.print(F("&lt;"));
          else if (ch == '>') c.print(F("&gt;"));
          else if (ch == '&') c.print(F("&amp;"));
          else if (ch >= 32 && ch <= 126) c.print(ch);
          else c.print(F("·"));
        }
        c.print(F("</td></tr>"));
      }
      if (!shown)
        c.print(F("<tr><td colspan=6 class=note>пакетов пока не было — "
                  "если DXLog работает, смотрите подсказку выше про WiFi/broadcast</td></tr>"));
      c.print(F("</table></div>"
                "<div class=note><a href='/settings'>← Настройки</a> · "
                "<a href='/'>Главная</a></div></div></body></html>"));
}
