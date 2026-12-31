    // z61_pages_service.ino — страницы /labels (названия антенн) и /settings.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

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
