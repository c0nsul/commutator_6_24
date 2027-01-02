    // z60_page_main.ino — главная страница оператора (рабочий экран).
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- СТРАНИЦА УПРАВЛЕНИЯ -------------------------

    // Общее верхнее меню для всех страниц; cur — подсветка текущего пункта.
    enum { MN_MAIN, MN_SET, MN_MB, MN_TST, MN_DBG, MN_HELP };
    void menuItem(Print &c, uint8_t idx, uint8_t cur, const char* href,
                  const __FlashStringHelper* label) {
      c.print(F("<a href='"));
      c.print(href);
      c.print('\'');
      if (idx == cur) c.print(F(" class=cur"));
      c.print('>');
      c.print(label);
      c.print(F("</a>"));
    }
    void sendMenu(Print &c, uint8_t cur) {
      if (cur == MN_MB || cur == MN_TST || cur == MN_DBG) cur = MN_SET;
      c.print(F("<div class=menu>"));
      menuItem(c, MN_MAIN, cur, "/",         F("Главная"));
      menuItem(c, MN_SET,  cur, "/settings", F("Настройки"));
      menuItem(c, MN_HELP, cur, "/help",     F("Помощь"));
      c.print(F("</div>"));
    }

    // Общий CSS сервисных страниц (/labels, /mbcfg, /help) — единый стиль
    // с главной и /settings. Экономит flash за счёт дедупликации.
    // input font-size>=16px — иначе iOS зумит формы при фокусе.
    void svcCss(Print &c) {
      c.print(F("*{box-sizing:border-box}html{background:#0e1318}"
                "body{margin:0;background:#0e1318;color:#f1f5f9;"
                "font-family:system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;font-size:16px;line-height:1.4}"
                ".wrap{max-width:860px;margin:0 auto;padding:14px 16px 30px}"
                ".menu{display:flex;gap:8px;flex-wrap:wrap;padding-bottom:14px;"
                "border-bottom:1px solid #33414f;margin-bottom:16px}"
                ".menu a{color:#b9d7ff;text-decoration:none;font-size:14px;padding:7px 12px;"
                "border-radius:8px;background:#182029;border:1px solid #33414f}"
                ".menu a:hover{background:#22303d}"
                ".menu a.cur{background:#1f8a62;border-color:#1f8a62;color:#fff}"
                ".card{background:#182029;border:1px solid #33414f;border-radius:14px;padding:14px 16px;margin-bottom:10px}"
                ".note{color:#9fb0c0;font-size:13px}"
                ".sec-k{display:flex;justify-content:space-between;align-items:baseline;gap:10px;margin:18px 0 8px}"
                ".sec-k b{font-size:14px;letter-spacing:.08em;text-transform:uppercase;color:#9fb0c0}"
                "button{border:1px solid #3b4754;border-radius:8px;padding:9px 14px;cursor:pointer;"
                "font-size:15px;font-weight:700;background:#22303d;color:#f1f5f9;touch-action:manipulation}"
                "button:hover{background:#2c3e4f}"
                "button.primary{background:#1f8a62;border-color:#1f8a62}"
                "input{background:#0e1318;color:#f1f5f9;border:1px solid #3b4754;border-radius:8px;padding:7px 8px;font-size:16px}"
                "a{color:#8ccaff}"));
    }

    void printBlockReason(Print &c, uint8_t r) {
      switch (r) {
        case BLK_NO_BAND: c.print(F("нет сигнала диапазона")); break;
        case BLK_TX: c.print(F("TX — переключение после приёма")); break;
        case BLK_BAND: c.print(F("диапазон занят ")); c.print(peerRoleName()); break;
        case BLK_MB: c.print(F("антенна занята или заявлена ")); c.print(peerRoleName()); break;
        case BLK_BOOT: c.print(F("ожидание ")); c.print(peerRoleName()); break;
        case BLK_TEST: c.print(F("тест реле")); break;
        case BLK_SRC: c.print(F("другой диапазон")); break;
        case BLK_PSVC: c.print(F("обслуживание у ")); c.print(peerRoleName()); break;
        default: c.print(F("нет подключения")); break;
      }
    }

    void sendMainPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width,initial-scale=1'>"
                "<title>Коммутатор</title><style>"
                "*{box-sizing:border-box}"
                "html{background:#0e1318}"
                "body{margin:0;background:#0e1318;color:#f1f5f9;"
                "font-family:system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;"
                "font-size:16px;line-height:1.35}"
                ".wrap{max-width:1500px;margin:0 auto;padding:14px 18px 30px}"
                ".topbar{display:flex;flex-wrap:wrap;align-items:center;gap:14px;"
                "padding:12px 0 14px;border-bottom:1px solid #33414f}"
                ".brand{flex:1 1 260px;min-width:220px}"
                ".brand .name{font-size:20px;font-weight:800;letter-spacing:.04em}"
                ".brand .meta{color:#9fb0c0;font-size:13px;margin-top:2px}"
                ".pills{display:flex;gap:8px;flex-wrap:wrap}"
                ".pill{display:inline-flex;align-items:center;gap:6px;padding:6px 11px;"
                "border-radius:999px;font-size:13px;font-weight:700;"
                "border:1px solid #3b4754;background:#182029;color:#9fb0c0;white-space:nowrap}"
                ".pill.ok{color:#6ee7b7;border-color:#1f6b50;background:#0f2a22}"
                ".pill.peer{color:#8ccaff;border-color:#285a85;background:#102335}"
                ".pill.warn{color:#ffd08a;border-color:#8a5a12;background:#2e2108}"
                ".pill.bad{color:#ff9aa2;border-color:#8a2a32;background:#2f1014}"
                ".nav{display:flex;gap:8px;margin-left:auto}"
                ".nav a{color:#b9d7ff;text-decoration:none;font-size:14px;padding:7px 12px;"
                "border-radius:8px;background:#182029;border:1px solid #33414f}"
                ".nav a:hover{background:#22303d}"
                ".hero{display:grid;grid-template-columns:1.05fr 1.55fr 1.1fr;"
                "gap:12px;margin:16px 0}"
                ".hcard{background:#182029;border:1px solid #33414f;border-radius:16px;"
                "padding:16px 18px;min-width:0}"
                ".k{color:#9fb0c0;font-size:13px;font-weight:700;letter-spacing:.08em;"
                "text-transform:uppercase}"
                ".v{font-size:clamp(34px,5.2vw,68px);font-weight:800;line-height:1.05;"
                "margin:8px 0 4px}"
                ".s{color:#9fb0c0;font-size:15px;min-height:20px}"
                ".mono{font-family:ui-monospace,'SFMono-Regular',Consolas,'Liberation Mono',monospace;"
                "font-variant-numeric:tabular-nums;letter-spacing:.02em}"
                ".hcard.trx.rx{background:#0f3b2b;border-color:#1f8a62}"
                ".hcard.trx.tx{background:#4a1218;border-color:#b4232d}"
                ".hcard.trx.rx .v{color:#7ef0bd}.hcard.trx.tx .v{color:#ffb3b8}"
                ".hcard.band.warn{border-color:#a06a14;background:#241b0a}"
                ".hcard.band.warn .v{color:#ffd08a}"
                ".alert{display:none;margin:10px 0;padding:11px 14px;border-radius:10px;"
                "font-weight:700;font-size:16px;text-align:center}"
                ".alert.show{display:block}"
                ".alert.warn{background:#3a2808;border:1px solid #8a5a12;color:#ffd08a}"
                ".alert.bad{background:#3a1015;border:1px solid #8a2a32;color:#ffb3b8}"
                "#txw{display:none}body.tx #txw{display:block}"
                "#txcat{display:none}#txcat button{margin-top:8px;padding:8px 12px;border:0;"
                "border-radius:8px;background:#f1f5f9;color:#8a1c24;font-weight:800;cursor:pointer}"
                ".conn{display:flex;flex-direction:column;gap:4px;padding:16px 18px;"
                "border-radius:16px;margin:14px 0;border:1px solid #33414f;background:#182029}"
                ".conn.ok{border-color:#1f8a62;background:linear-gradient(90deg,#0f3b2b 0,#122a24 55%,#182029 100%)}"
                ".conn.warn{border-color:#a06a14;background:#241b0a}"
                ".conn.bad{border-color:#8a2a32;background:#2f1014}"
                ".conn-k{font-size:13px;font-weight:800;letter-spacing:.08em;color:#9fb0c0}"
                ".conn.ok .conn-k{color:#7ef0bd}.conn.warn .conn-k{color:#ffd08a}"
                ".conn.bad .conn-k{color:#ffb3b8}"
                ".conn-antenna{font-size:clamp(26px,3.5vw,44px);font-weight:800;line-height:1.1;"
                "word-break:break-word}"
                ".conn-meta{font-size:17px;color:#dbe7f3;font-weight:600}"
                ".conn-note{font-size:15px;color:#ffd08a}"
                ".sec{margin-top:18px}"
                ".sec-k{display:flex;justify-content:space-between;align-items:baseline;"
                "gap:10px;margin-bottom:8px}"
                ".sec-k b{font-size:14px;letter-spacing:.08em;text-transform:uppercase;color:#9fb0c0}"
                ".sec-k span{font-size:14px;color:#9fb0c0}"
                ".bands{display:grid;grid-template-columns:repeat(6,minmax(0,1fr));gap:8px}"
                ".band{padding:12px 6px;border-radius:12px;text-align:center;"
                "border:1px solid #33414f;background:#182029}"
                ".band b{display:block;font-size:20px;font-weight:800}"
                ".band span{display:block;margin-top:3px;font-size:12px;font-weight:700;color:#9fb0c0}"
                ".band.on{background:#0f3b2b;border-color:#1f8a62;color:#7ef0bd}"
                ".band.on span{color:#7ef0bd}"
                ".band.peer{background:#3a1015;border-color:#b4232d;color:#ffb3b8}"
                ".band.peer span{color:#ffb3b8}"
                ".band.req{background:#241b0a;border-color:#a06a14;color:#ffd08a}"
                ".band.req span{color:#ffd08a}"
                ".band.conflict{background:#3a1015;border-color:#8a2a32;color:#ffb3b8}"
                ".band.conflict span{color:#ffb3b8}"
                ".ports{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:10px}"
                ".portbtn{width:100%;min-height:118px;padding:13px 14px;border-radius:14px;"
                "border:1px solid #33414f;background:#182029;color:#f1f5f9;text-align:left;"
                "cursor:pointer;display:flex;flex-direction:column;gap:5px;font:inherit}"
                ".portbtn:hover:not(:disabled){background:#22303d;border-color:#4d6073}"
                ".portbtn .pnum{font-size:12px;font-weight:800;letter-spacing:.08em;color:#9fb0c0}"
                ".portbtn .pname{font-size:20px;font-weight:800;line-height:1.15;word-break:break-word}"
                ".portbtn .pstate{margin-top:auto;font-size:13px;font-weight:700;color:#9fb0c0}"
                ".portbtn.on{background:#0f3b2b;border-color:#1f8a62}"
                ".portbtn.on .pstate{color:#7ef0bd}"
                ".portbtn.busy{background:#102335;border-color:#285a85}"
                ".portbtn.busy .pstate{color:#8ccaff}"
                ".portbtn.conflict{background:#3a1015;border-color:#8a2a32}"
                ".portbtn.conflict .pstate{color:#ffb3b8}"
                ".portbtn:disabled{opacity:.55;cursor:not-allowed}"
                ".portbtn.locked{opacity:.45}"
                ".pmb{font-size:10px;font-weight:800;letter-spacing:.06em;color:#ffd08a;"
                "border:1px solid #8a5a12;border-radius:6px;padding:1px 5px;"
                "margin-left:6px;background:#2e2108}"
                ".peerpanel{display:flex;flex-wrap:wrap;align-items:center;gap:8px 18px;"
                "padding:14px 18px;border-radius:14px;border:1px solid #33414f;"
                "background:#182029;margin-top:18px}"
                ".peerpanel.ok{border-color:#285a85;background:#102335}"
                ".peerpanel.warn{border-color:#8a5a12;background:#241b0a}"
                ".peerpanel .pk{font-size:13px;font-weight:800;letter-spacing:.08em;color:#9fb0c0}"
                ".peerpanel .pv{font-size:20px;font-weight:800}"
                ".peerpanel .ps{color:#9fb0c0;font-size:14px}"
                ".mbwrap{display:flex;flex-wrap:wrap;gap:8px}"
                ".mbcard{padding:9px 12px;border-radius:10px;border:1px solid #33414f;"
                "background:#182029;font-size:14px;font-weight:600}"
                ".mbcard.on{border-color:#1f8a62;background:#0f2a22;color:#7ef0bd}"
                ".mbcard.busy{border-color:#285a85;background:#102335;color:#8ccaff}"
                ".mbcard.conflict{border-color:#8a2a32;background:#3a1015;color:#ffb3b8}"
                ".mbcard.off{color:#9fb0c0}"
                "#lost{display:none;position:fixed;top:0;left:0;right:0;background:#b4232d;"
                "color:#fff;font-size:17px;font-weight:800;padding:10px;text-align:center;z-index:20}"
                "body.dead .wrap{opacity:.35;pointer-events:none}"
                "@media(max-width:900px){.hero{grid-template-columns:1fr 1.4fr}"
                ".hero .hcard.band{grid-column:1/-1}"
                ".ports{grid-template-columns:repeat(2,minmax(0,1fr))}"
                ".bands{grid-template-columns:repeat(3,minmax(0,1fr))}}"
                "@media(max-width:620px){.wrap{padding:10px}.topbar{gap:10px}"
                ".nav{margin-left:0}.nav a{padding:11px 15px;font-size:15px}"
                ".hero{grid-template-columns:1fr}"
                ".hero .hcard.band{grid-column:auto}.v{font-size:42px}"
                ".portbtn{min-height:112px;padding:14px}"
                ".portbtn .pname{font-size:21px}"
                ".band b{font-size:22px}.band span{font-size:13px}"
                ".pill{padding:8px 12px;font-size:14px}}"
                ".portbtn,.nav a{touch-action:manipulation;"
                "-webkit-tap-highlight-color:transparent}"
                "</style></head><body>"));

      char buf[128];                 // UTF-8 кириллица = 2 байта/символ!
      IPAddress lip = Ethernet.localIP();
      int8_t showBand = (appliedBand >= 0) ? appliedBand : curBand;
      bool conflict = bandConflict();
      uint8_t br = blockReason();
      bool hardLock = (br == BLK_TX || br == BLK_BOOT ||
                       br == BLK_TEST || br == BLK_BAND);
      uint8_t peerHeldMask = activePeerHeld();
      uint8_t peerClaimMask = activePeerClaim();

      c.print(F("<div id=lost>НЕТ СВЯЗИ С УСТРОЙСТВОМ</div><div class=wrap>"
                "<header class=topbar><div class=brand>"
                "<div class=name>КОММУТАТОР 6×24</div><div class=meta>IP "));
      snprintf(buf, sizeof(buf), "%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
      c.print(buf);
      c.print(F(" · v"));
      c.print(FW_VERSION);
      c.print(F("</div></div><div class=pills>"
                "<span id=netPill class='pill ok'>● СВЯЗЬ</span><span id=catPill class='pill "));
      c.print(!catActive ? F("off") : catMismatch() ? F("warn") : F("ok"));
      c.print(F("'>"));
      c.print(!catActive ? F("○ CAT") : catMismatch() ? F("● CAT ≠") : F("● CAT"));
      c.print(F("</span><span class='pill "));
      c.print(!peerAlive ? (peerBand >= 0 ? F("warn") : F("off"))
              : !peerHearsUs ? F("warn") : F("peer"));
      c.print(F("'>"));
      if (!peerAlive) { c.print(F("○ ")); c.print(peerRoleName()); if (peerBand >= 0) c.print(F(" OFFLINE")); }
      else if (!peerHearsUs) { c.print(F("● ")); c.print(peerRoleName()); c.print(F(" 1W")); }
      else { c.print(F("● ")); c.print(peerRoleName()); }
      c.print(F("</span></div><nav class=nav><a href='/settings'>Настройки</a>"
                "<a href='/help'>Помощь</a></nav></header>"));

      c.print(F("<section class=hero>"
                "<div id=trxCard class='hcard trx unk'><div class=k>Трансивер</div>"
                "<div id=trxState class=v>—</div><div id=trxSub class=s></div></div>"
                "<div class='hcard freq'><div class=k>Частота</div>"
                "<div id=freqVal class='v mono'>—</div><div id=freqSub class=s></div></div>"
                "<div id=bandCard class='hcard band'><div class=k>Диапазон</div>"
                "<div id=bandVal class=v>—</div><div id=bandSub class=s></div></div>"
                "</section>"));
      c.print(F("<div id=txw class='alert bad'>TX — ПЕРЕДАЧА, ПЕРЕКЛЮЧЕНИЕ АНТЕНН ЗАБЛОКИРОВАНО</div>"
                "<div id=txcat class='alert bad'>СВЯЗЬ С DXLog ПОТЕРЯНА ВО ВРЕМЯ ПЕРЕДАЧИ<br>"
                "Коммутация остаётся заблокированной до подтверждения приёма.<br>"
                "<button type=button onclick='txc()'>НЕТ ПЕРЕДАЧИ — СНЯТЬ БЛОКИРОВКУ</button></div>"));
      c.print(F("<div id=psvc class='alert warn' style='display:none'>"));
      c.print(peerRoleName());
      c.print(F(" ПЕРЕВЁЛ КОММУТАТОР НА ОБСЛУЖИВАНИЕ — управление заблокировано"));
      c.print(F("</div>"));
      if (conflict) c.print(F("<div class='alert bad show'>ДИАПАЗОН ЗАНЯТ ВТОРОЙ СТАНЦИЕЙ</div>"));
      if (mbYield()) c.print(F("<div class='alert warn show'>АНТЕННА ЗАНЯТА ИЛИ ЗАЯВЛЕНА ВТОРОЙ СТАНЦИЕЙ</div>"));
      if (mbConflict()) c.print(F("<div class='alert bad show'>КОНФЛИКТ МУЛЬТИБАНД-АНТЕННЫ</div>"));
      if (testMode) c.print(F("<div class='alert warn show'>ТЕСТ РЕЛЕ — ШТАТНАЯ КОММУТАЦИЯ ОТКЛЮЧЕНА</div>"));

      c.print(F("<section class='conn "));
      if (appliedBand >= 0) c.print(F("ok"));
      else if (br == BLK_BAND || br == BLK_MB || mbConflict()) c.print(F("bad"));
      else c.print(F("warn"));
      c.print(F("'><div class=conn-k>"));
      if (appliedBand >= 0) c.print(F("● ПОДКЛЮЧЕНО"));
      else c.print(F("⚠ АНТЕННА НЕ ПОДКЛЮЧЕНА"));
      c.print(F("</div><div class=conn-antenna>"));
      if (appliedBand >= 0 && appliedPort >= 0) {
        if (labels[appliedBand][appliedPort][0]) c.print(labels[appliedBand][appliedPort]);
        else { c.print(F("ПОРТ ")); c.print(appliedPort + 1); }
      } else c.print(F("—"));
      c.print(F("</div><div class=conn-meta>"));
      if (appliedBand >= 0 && appliedPort >= 0) {
        c.print(BAND_NAMES[appliedBand]);
        c.print(F(" · P")); c.print(appliedPort + 1);
        int8_t cg = mbGroupOf((uint8_t)appliedBand, (uint8_t)appliedPort);
        if (cg >= 0) { c.print(F(" · группа ")); c.print(cg); }
      } else if (curBand >= 0) {
        c.print(F("Запрошен ")); c.print(BAND_NAMES[curBand]);
        if (curPort >= 0) { c.print(F(" · P")); c.print(curPort + 1); }
      } else c.print(F("Нет активного диапазона"));
      c.print(F("</div>"));
      if (appliedBand >= 0 && curBand >= 0 &&
          (curBand != appliedBand || curPort != appliedPort)) {
        c.print(F("<div class=conn-note>Запрошен "));
        c.print(BAND_NAMES[curBand]);
        if (curPort >= 0) { c.print(F(" · P")); c.print(curPort + 1); }
        c.print(F(" — ожидание переключения</div>"));
      } else if (appliedBand < 0 && curBand >= 0) {
        c.print(F("<div class=conn-note>"));
        printBlockReason(c, br);
        c.print(F("</div>"));
      }
      c.print(F("</section>"));

      c.print(F("<section class=sec><div class=sec-k><b>Диапазоны</b></div><div class=bands>"));
      for (uint8_t ui = 0; ui < BAND_COUNT; ui++) {
        uint8_t b = BAND_UI_ORDER[ui];
        bool ours = (b == appliedBand);
        bool peer = (b == peerBand && !ours);
        bool req = (b == curBand && !ours && !peer);
        bool conf = ours && b == peerBand && conflict;
        c.print(F("<div class='band "));
        if (conf) c.print(F("conflict"));
        else if (ours) c.print(F("on"));
        else if (peer) c.print(F("peer"));
        else if (req) c.print(F("req"));
        else c.print(F("off"));
        c.print(F("'><b>"));
        c.print(BAND_NAMES[b]);
        c.print(F("</b><span>"));
        if (conf) c.print(F("КОНФЛИКТ"));
        else if (ours) c.print(ownRoleName());
        else if (peer) { c.print(F("⛔ ")); c.print(peerRoleName()); }
        else if (req) c.print(F("ЗАПРОШЕН"));
        else c.print(F("СВОБОДЕН"));
        c.print(F("</span></div>"));
      }
      c.print(F("</div></section>"));

      c.print(F("<section class=sec><div class=sec-k><b>"));
      if (showBand >= 0) { c.print(F("Антенны на ")); c.print(BAND_NAMES[showBand]); }
      else c.print(F("Антенны"));
      c.print(F("</b></div>"));
      if (showBand < 0) {
        c.print(F("<div class='conn warn'><div class=conn-k>НЕТ АКТИВНОГО ДИАПАЗОНА</div></div>"));
      } else {
        c.print(F("<div class=ports>"));
        for (uint8_t p = 0; p < PORT_COUNT; p++) {
          bool act = (showBand == appliedBand && appliedPort >= 0 &&
                      p == (uint8_t)appliedPort);
          int8_t mbg = mbGroupOf((uint8_t)showBand, p);
          bool mbb = mbBlocked((uint8_t)showBand, p);
          bool peerHeldG = mbg >= 0 && ((peerHeldMask >> mbg) & 1);
          bool peerClaimG = mbg >= 0 && ((peerClaimMask >> mbg) & 1);
          bool grpConf = act && peerHeldG;
          c.print(F("<button type=button class='portbtn "));
          c.print(grpConf ? F("conflict") : act ? F("on") : mbb ? F("busy") : F("off"));
          c.print(F("'"));
          if (hardLock || mbb) c.print(F(" disabled"));
          snprintf(buf, sizeof(buf),
                  " data-mb=%u onclick=\"location='/set?band=%d&port=%u'\">",
                  mbb ? 1 : 0, showBand, p);
          c.print(buf);
          c.print(F("<span class=pnum>P"));
          c.print(p + 1);
          if (mbg >= 0) c.print(F("<span class=pmb>MULTIBAND</span>"));
          c.print(F("</span><span class=pname>"));
          if (labels[showBand][p][0]) c.print(labels[showBand][p]);
          else { c.print(F("ПОРТ ")); c.print(p + 1); }
          c.print(F("</span>"));
          c.print(F("<span class=pstate>"));
          if (grpConf) c.print(F("КОНФЛИКТ"));
          else if (act) c.print(F("✓ ПОДКЛЮЧЕНА"));
          else if (mbb && peerHeldG) { c.print(F("ЗАНЯТА ")); c.print(peerRoleName()); }
          else if (mbb && peerClaimG) { c.print(F("ЗАЯВКА ")); c.print(peerRoleName()); }
          else if (mbb) c.print(F("НЕДОСТУПНА"));
          else c.print(F("СВОБОДНА"));
          c.print(F("</span></button>"));
        }
        c.print(F("</div>"));
      }
      c.print(F("</section>"));

      c.print(F("<section class='peerpanel "));
      if (!peerAlive || !peerHearsUs) c.print(F("warn"));
      else c.print(F("ok"));
      c.print(F("'><div class=pk>"));
      c.print(peerRoleName());
      c.print(F("</div><div class=pv>"));
      if (!peerAlive) c.print(F("○ OFFLINE"));
      else c.print(F("● НА СВЯЗИ"));
      c.print(F("</div><div class=ps>"));
      if (!peerAlive) {
        if (peerBand >= 0) {
          c.print(F("Последний диапазон: ")); c.print(BAND_NAMES[peerBand]);
          if (peerPort >= 0) { c.print(F(" · P")); c.print(peerPort + 1); }
          c.print(peerGone ? F(" · блокировка снята") : F(" · блокировка сохраняется"));
        } else if (peerGone) { c.print(peerRoleName()); c.print(F(" отключена вручную")); }
        else c.print(F("Пакетов нет"));
      } else if (peerBand < 0) c.print(F("Диапазон не выбран"));
      else {
        c.print(BAND_NAMES[peerBand]);
        if (peerPort >= 0) { c.print(F(" · P")); c.print(peerPort + 1); c.print(F(" (держит)")); }
        else c.print(F(" · заявка (реле ещё не применены)"));
        if (!peerHearsUs) c.print(F(" · нас не слышит"));
      }
      c.print(F("</div></section>"));

      bool hasMb = false;
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        if (mbMask[g]) { hasMb = true; break; }
      if (hasMb) {
        c.print(F("<section class=sec><div class=sec-k><b>Мультибанд-антенны</b></div><div class=mbwrap>"));
        uint8_t ours = mbHeld();
        for (uint8_t g = 0; g < MB_GROUPS; g++) {
          if (!mbMask[g]) continue;
          bool mine = ours >> g & 1;
          bool held = peerHeldMask >> g & 1;
          bool claim = peerClaimMask >> g & 1;
          bool conf = mine && held;
          c.print(F("<div class='mbcard "));
          c.print(conf ? F("conflict") : mine ? F("on") : held ? F("busy") : claim ? F("busy") : F("off"));
          c.print(F("'>Группа "));
          c.print(g);
          c.print(F(": "));
          if (conf) c.print(F("КОНФЛИКТ — занята обеими станциями"));
          else if (mine) {
            c.print(F("наша — ")); c.print(BAND_NAMES[appliedBand]); c.print(F(" · "));
            if (labels[appliedBand][appliedPort][0]) c.print(labels[appliedBand][appliedPort]);
            else { c.print('P'); c.print(appliedPort + 1); }
          } else if (held) { c.print(F("занята ")); c.print(peerRoleName()); }
          else if (claim) { c.print(F("заявка ")); c.print(peerRoleName()); }
          else c.print(F("свободна"));
          c.print(F("</div>"));
        }
        c.print(F("</div></section>"));
      }
      c.print(F("</div>"));

      // Перезагрузка только при смене ver; TX/частота/источники/блокировки — на месте
      snprintf(buf, sizeof(buf), "%u", stateVer);
      c.print(F("<script>var S="));
      c.print(buf);
      c.print(F(",N=["));
      for (uint8_t i = 0; i < BAND_COUNT; i++) {
        snprintf(buf, sizeof(buf), "'%s',", BAND_NAMES[i]);
        c.print(buf);
      }
      char state[300];
      buildState(state, sizeof(state));
      c.print(F("],I="));
      c.print(state);
      c.print(F(";var PN='"));
      c.print(peerRoleName());
      c.print(F("';function $(i){return document.getElementById(i)}"
                "function SX(i,v){$(i).textContent=v}"
                "function FMT(n){var s=''+n,o='';while(s.length>3){o='.'+s.slice(-3)+o;s=s.slice(0,-3)}return s+o}"
                "function U(j){document.body.classList.toggle('tx',!!j.txh);"
                "$('txcat').style.display=(j.txh&&!j.ca)?'block':'none';"
                "$('psvc').style.display=j.ps?'block':'none';"
                "var tc=$('trxCard');"
                "if(j.txh){tc.className='hcard trx tx';SX('trxState','TX');"
                "SX('trxSub',j.ca?'передача — переключение заблокировано':'последнее состояние — передача, CAT потерян');}"
                "else if(!j.ca){tc.className='hcard trx unk';SX('trxState','—');SX('trxSub','нет данных от DXLog');}"
                "else{tc.className='hcard trx rx';SX('trxState','RX');SX('trxSub','приём — можно переключать');}"
                "var f=j.cf?FMT(j.cf):'';"
                "SX('freqVal',f||'—');SX('freqSub',f?'Гц':'нет данных от DXLog');"
                "var b=N[j.band],ab=N[j.ab],bc=$('bandCard'),bs='',bw=0;"
                "if(j.ab>=0){"
                "if(j.band==j.ab&&j.port==j.ap){"
                "if(j.hw){if(j.ms){bs='конфликт: CAT '+N[j.cb]+' ≠ HW — работает HW';bw=1}else bs='HW BAND SIGNAL'}"
                "else if(j.cb>=0)bs='по частоте из DXLog';"
                "else{bs='нет сигнала диапазона — остаётся последний';bw=1}"
                "}else if(j.band>=0){bs='запрошен '+b+(j.port>=0?' P'+(j.port+1):'');bw=1}"
                "else bs='порт '+(j.ap+1);"
                "SX('bandVal',ab);SX('bandSub',bs);bc.className='hcard band'+(bw?' warn':'');"
                "}else if(j.band>=0){"
                "var w=j.blk==2?'TX — переключение после приёма':"
                "j.blk==3?'диапазон занят '+PN:"
                "j.blk==4?'антенна занята или заявлена '+PN:"
                "j.blk==5?'ожидание '+PN:"
                "j.blk==6?'тест реле':"
                "j.blk==7?'другой диапазон':'нет подключения';"
                "SX('bandVal',b);SX('bandSub',w);bc.className='hcard band warn';"
                "}else{SX('bandVal','—');SX('bandSub','нет сигнала диапазона');bc.className='hcard band';}"
                "var cp=$('catPill');"
                "if(!j.ca){cp.className='pill off';cp.textContent='○ CAT';}"
                "else if(j.ms){cp.className='pill warn';cp.textContent='● CAT ≠';}"
                "else{cp.className='pill ok';cp.textContent='● CAT';}"
                "var h=!!j.txh||j.ps||j.blk==2||j.blk==3||j.blk==5||j.blk==6;"
                "var q=document.querySelectorAll('.portbtn');"
                "for(var i=0;i<q.length;i++){var x=q[i],mb=x.getAttribute('data-mb')=='1';"
                "x.disabled=h||mb;x.classList.toggle('locked',h||mb);}}"
                "function lost(x){document.body.classList.toggle('dead',x);"
                "$('lost').style.display=x?'block':'none';"
                "var p=$('netPill');p.className='pill '+(x?'bad':'ok');"
                "p.textContent=x?'● НЕТ СВЯЗИ':'● СВЯЗЬ';}"
                // следующий опрос — только после ответа: запросы не копятся на
                // 4 сокетах W5100; зависший запрос обрывается через 3 с
                "function P(){var a=new AbortController(),"
                "t=setTimeout(function(){a.abort()},3000);"
                "fetch('/api/state',{signal:a.signal}).then(function(r){"
                "if(!r.ok)return 0;lost(0);return r.json()})"
                ".then(function(j){if(j){if(j.ver!=S)location.reload();else U(j)}})"
                ".catch(function(){lost(1)})"
                ".then(function(){clearTimeout(t);setTimeout(P,1000)})}"
                "function txc(){if(confirm('Перед снятием блокировки убедитесь, что трансивер НЕ передаёт. Снять блокировку?'))"
                "fetch('/txclear').then(function(r){if(!r.ok)alert('Не удалось снять блокировку')})"
                ".catch(function(){alert('Нет связи с устройством')})}"
                "U(I);setTimeout(P,1000);"
                "</script></body></html>"));
    }
