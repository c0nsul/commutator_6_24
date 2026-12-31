    // z64_page_debug_help.ino — страницы /debug + /debuglog (кольцевой лог) и /help.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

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
