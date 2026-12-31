    // z62_page_mbcfg.ino — страница настройки мультибанд-групп (/mbcfg).
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- МУЛЬТИБАНД (/mbcfg) -------------------------

    void sendMbCfgPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width,initial-scale=1'>"
                "<title>Мультибанд</title><style>"));
      svcCss(c);
      c.print(F(".brow{display:flex;flex-wrap:wrap;gap:4px 12px;align-items:center;margin:6px 0}"
                ".bd{font-weight:800;color:#8ccaff;font-size:15px;min-width:48px}"
                ".brow label{display:inline-flex;align-items:center;gap:5px;font-size:14px;"
                "color:#c7d3e0;padding:5px 8px;border:1px solid #2a3642;border-radius:8px;cursor:pointer}"
                ".brow input{width:auto;transform:scale(1.25)}"
                ".gh{display:flex;align-items:baseline;gap:10px;margin-bottom:4px}"
                ".gh b{font-size:17px}"
                "</style></head><body><div class=wrap>"));
      sendMenu(c, MN_MB);
      c.print(F("<div class=sec-k style='margin-top:0'><b>Мультибанд-группы</b></div>"
                "<div class=card><div class=note>Группа = порты одной антенны на тройнике "
                "(по одному на диапазон). Пока антенна занята — её порты блокируются "
                "у второй станции. Отметьте НАШИ порты-члены.<br>"
                "Маски и названия антенн синхронизируются между платами автоматически — "
                "достаточно настроить на одной. Пустая группа не действует; "
                "«Удалить» = маска 0.</div></div>"));

      char buf[96];
      for (uint8_t g = 0; g < MB_GROUPS; g++) {
        snprintf(buf, sizeof(buf),
                "<div class=card id=g%u><div class=gh><b>Группа %u</b>", g, g);
        c.print(buf);
        if (!mbMask[g]) c.print(F("<span class=note>(пустая)</span>"));
        c.print(F("</div>"));
        for (uint8_t b = 0; b < BAND_COUNT; b++) {
          snprintf(buf, sizeof(buf), "<div class=brow><span class=bd>%s</span>",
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
        c.print(F("<button class=primary onclick='save("));
        c.print(g);
        c.print(F(")'>Сохранить</button> <button onclick='del("));
        c.print(g);
        c.print(F(")'>Удалить</button></div>"));
      }
      c.print(F("<div class=note><a href='/settings'>← Настройки</a> · "
                "<a href='/'>Главная</a></div></div>"
                "<script>function save(g){var m=0;"
                "document.querySelectorAll('#g'+g+' input')"
                ".forEach(function(cb){if(cb.checked)m|=(1<<+cb.dataset.i)});"
                "location='/mbset?g='+g+'&m='+m.toString(16)}"
                "function del(g){if(confirm('Удалить группу '+g+'?'))"
                "location='/mbset?g='+g+'&m=0'}</script></body></html>"));
    }
