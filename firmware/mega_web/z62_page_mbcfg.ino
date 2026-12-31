    // z62_page_mbcfg.ino — страница настройки мультибанд-групп (/mbcfg).
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- МУЛЬТИБАНД (/mbcfg) -------------------------

    void sendMbCfgPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width'>"
                "<title>Мультибанд</title><style>"
                "body{font-family:sans-serif;background:#222;color:#eee;"
                "text-align:center;margin:10px}"
                ".grp{border:1px solid #444;border-radius:10px;margin:12px auto;"
                "padding:10px;max-width:560px;text-align:left}"
                ".row{display:flex;gap:10px;align-items:center;margin:4px 0}"
                ".bd{width:48px;font-weight:700;color:#8af;text-align:right}"
                "button{border:0;border-radius:8px;padding:6px 12px;cursor:pointer;"
                "font-size:14px;background:#666;color:#fff;margin:4px}"
                "label{font-size:12px;color:#999}"
                ".note{color:#aa8;font-size:13px;text-align:center}a{color:#8af}"
                ".menu{display:flex;gap:10px;flex-wrap:wrap;justify-content:center;"
                "margin-bottom:12px;border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                "</style></head><body>"));
      sendMenu(c, MN_MB);
      c.print(F("<h3>МУЛЬТИБАНД-ГРУППЫ</h3>"
                "<div class=note>Группа = порты одной антенны на тройнике "
                "(по одному на диапазон). Пока антенна занята — её порты "
                "блокируются у второй станции. Отметьте НАШИ порты-члены.<br>"
                "Маски и названия антенн синхронизируются между платами "
                "автоматически — достаточно настроить на одной. "
                "Пустая группа не действует; «Удалить» = маска 0.</div>"));

      char buf[80];
      for (uint8_t g = 0; g < MB_GROUPS; g++) {
        snprintf(buf, sizeof(buf),
                "<div class=grp id=g%u><b>Группа %u</b>", g, g);
        c.print(buf);
        if (!mbMask[g]) c.print(F(" <span class=note>(пустая)</span>"));
        for (uint8_t b = 0; b < BAND_COUNT; b++) {
          snprintf(buf, sizeof(buf), "<div class=row><span class=bd>%s</span>",
                  BAND_NAMES[b]);
          c.print(buf);
          for (uint8_t p = 0; p < PORT_COUNT; p++) {
            snprintf(buf, sizeof(buf),
                    "<label><input type=checkbox data-i=%u%s>P%u</label>",
                    b * PORT_COUNT + p,
                    (mbMask[g] >> (b * PORT_COUNT + p) & 1) ? " checked" : "",
                    p + 1);
            c.print(buf);
          }
          c.print(F("</div>"));
        }
        c.print(F("<button onclick=\"save("));
        c.print(g);
        c.print(F(")\">Сохранить</button><button onclick=\"del("));
        c.print(g);
        c.print(F(")\">Удалить</button></div>"));
      }
      c.print(F("<div class=note><a href='/'>← На главную</a> · "
                "<a href='/settings'>Настройки</a></div>"
                "<script>function save(g){var m=0;"
                "document.querySelectorAll('#g'+g+' input')"
                ".forEach(function(cb){if(cb.checked)m|=(1<<+cb.dataset.i)});"
                "location='/mbset?g='+g+'&m='+m.toString(16)}"
                "function del(g){if(confirm('Удалить группу '+g+'?'))"
                "location='/mbset?g='+g+'&m=0'}</script></body></html>"));
    }
