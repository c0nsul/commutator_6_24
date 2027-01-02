    // z50_httpd.ino — HTTP-инфраструктура: антифлуд, BufOut, заголовки, JSON, парсинг query.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- АНТИФЛУД -------------------------

    bool rateOk(IPAddress ip, uint8_t cls, uint16_t minMs) {
      RlSlot* rl = rlAll[cls];
      uint32_t u   = (uint32_t)ip;
      uint32_t now = millis();
      uint8_t freeSlot = 255, oldIdx = 0;
      uint32_t oldest = 0xFFFFFFFF;
      for (uint8_t i = 0; i < 3; i++) {
        if (rl[i].ip == u) {
          if (now - rl[i].ms < minMs) return false;
          rl[i].ms = now;
          return true;
        }
        if (rl[i].ip == 0) freeSlot = i;
        if (rl[i].ms < oldest) { oldest = rl[i].ms; oldIdx = i; }
      }
      uint8_t s = (freeSlot != 255) ? freeSlot : oldIdx;
      rl[s].ip = u; rl[s].ms = now;
      return true;
    }

    // ------------------------- HTTP ОТВЕТЫ -------------------------

    // print(F()) отдаёт по одному байту, а каждый write() клиента — отдельный SEND
    // в чип. Копим и шлём блоками; нет места за SEND_WAIT_MS — клиент брошен,
    // остаток ответа выкидываем.
    class BufOut : public Print {
    public:
      explicit BufOut(EthernetClient &client) : c(client) {}
      using Print::write;
      size_t write(uint8_t b) override {
        if (len == sizeof(buf)) send();
        buf[len++] = b;
        return 1;
      }
      void send() {
        unsigned long t0 = millis();
        while (!dead && len && c.availableForWrite() < (int)len) {
          delay(1);
          wdt_reset();                     // медленный клиент × несколько
          dead = millis() - t0 > SEND_WAIT_MS;   // flush'ей мог бы добить WDT
        }
        if (!dead && len) c.write(buf, len);
        len = 0;
        wdt_reset();
      }
    private:
      EthernetClient &c;
      uint8_t  buf[256];
      uint16_t len  = 0;
      bool     dead = false;
    };

    void sendHead(Print &c, const char* status, const char* ctype) {
      c.print(F("HTTP/1.0 "));
      c.println(status);
      c.print(F("Content-Type: "));
      c.println(ctype);
      c.println(F("Cache-Control: no-store, no-cache, must-revalidate"));
      c.println(F("Pragma: no-cache"));
      c.println(F("Connection: close"));
      c.println();
    }

    void sendJson(Print &c, const char* status, const char* body) {
      sendHead(c, status, "application/json");
      c.print(body);
    }

    void sendErr(Print &c, const char* status, const char* msg) {
      sendHead(c, status, "text/html; charset=utf-8");
      c.print(F("<meta charset=utf-8><body style='background:#222;color:#eee;"
                "font-family:sans-serif;text-align:center'><h3>"));
      c.print(msg);
      c.print(F("</h3><a href='/' style='color:#8af'>← Назад</a>"));
    }

    void redirect(Print &c, const char* to) {
      c.println(F("HTTP/1.0 302 Found"));
      c.print(F("Location: "));
      c.println(to);
      c.println(F("Connection: close"));
      c.println();
    }

    // snprintf безопасно обрезает, но молча. Логируем первый случай —
    // усечённый JSON хуже отсутствующего поля, потому что ломает весь опрос.
    void noteJsonTrunc(uint8_t id) {
      static uint8_t seen = 0;
      uint8_t bit = (uint8_t)(1 << id);
      if (!(seen & bit)) {
        seen |= bit;
        logEv('J', (int8_t)id, 1);
      }
    }

    void buildState(char* b, uint16_t n) {
      // Сырые статусы аппаратных сокетов (SnSR hex) — видно зомби вживую
      char sk[2 * MAX_SOCK_NUM + 1] = {0};
      for (uint8_t i = 0; i < sockCount(); i++)
        snprintf(sk + 2 * i, 3, "%02x", EthernetClient(i).status());
      int wr = snprintf(b, n, "{\"band\":%d,\"port\":%d,\"peer\":%d,\"pport\":%d,\"pa\":%d,\"hears\":%d,\"hw\":%d,\"hs\":%d,\"sk\":\"%s\",\"up\":%lu,\"rst\":%u,\"hang\":\"%s\",\"netr\":%u,\"ver\":%u,\"fw\":\"%s\",\"ca\":%d,\"cb\":%d,\"cf\":%lu,\"cd\":%u,\"txh\":%d,\"ms\":%d,\"ab\":%d,\"ap\":%d,\"blk\":%u,\"ps\":%d}",
              curBand, curPort, peerBand, peerPort, peerAlive ? 1 : 0, peerHearsUs ? 1 : 0,
              hwBand >= 0 ? 1 : 0, Ethernet.hardwareStatus(), sk, millis() / 1000,
              bb.resets, hangName(), bb.netr, stateVer, FW_VERSION,
              catActive ? 1 : 0, catBand, (unsigned long)catFreqHz,
              catDrops, txHold ? 1 : 0, catMismatch() ? 1 : 0,
              appliedBand, appliedPort, blockReason(), peerService ? 1 : 0);
      if (wr < 0 || wr >= (int)n) noteJsonTrunc(0);
    }

    // ------------------------- ПАРСИНГ ЗАПРОСА -------------------------

    // Первое валидное вхождение key= именно после ? или &, а не просто первое
    // совпадение подстроки (суффикс вроде xband= не должен прятать band= ниже).
    const char* findParam(const char* q, const char* key) {
      char pat[16];
      snprintf(pat, sizeof(pat), "%s=", key);
      const char* p = q;
      while ((p = strstr(p, pat)) != NULL) {
        if (p == q || p[-1] == '?' || p[-1] == '&') return p;
        p++;
      }
      return NULL;
    }

    // Строгий int: опциональный минус + ≥1 цифра, дальше & / пробел / конец.
    // «2abc», пустое значение и переполнение → def (раньше atoi давал 2/мусор).
    int getParamInt(const char* q, const char* key, int def) {
      char pat[16];
      snprintf(pat, sizeof(pat), "%s=", key);
      const char* p = findParam(q, key);
      if (!p) return def;
      p += strlen(pat);
      bool neg = (*p == '-');
      if (neg) p++;
      if (*p < '0' || *p > '9') return def;
      long v = 0;
      while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p++ - '0');
        if (v > 32767) return def;
      }
      if (*p && *p != '&' && *p != ' ') return def;
      return (int)(neg ? -v : v);
    }

    // IP из четырёх октетов a.b.c.d: все обязаны быть и быть 0..255.
    bool parseQuad(const char* q, IPAddress &ip) {
      uint8_t o[4];
      char key[2] = {'a', 0};
      for (uint8_t i = 0; i < 4; i++) {
        key[0] = 'a' + i;
        int v = getParamInt(q, key, -1);
        if (v < 0 || v > 255) return false;
        o[i] = (uint8_t)v;
      }
      ip = IPAddress(o[0], o[1], o[2], o[3]);
      return true;
    }

    bool isHexAscii(char c) {
      return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
             (c >= 'A' && c <= 'F');
    }

    uint8_t hexVal(char c) {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return 0;
    }

    void getParamStr(const char* q, const char* key, char* out, uint8_t n) {
      out[0] = 0;
      char pat[16];
      snprintf(pat, sizeof(pat), "%s=", key);
      const char* p = findParam(q, key);
      if (!p) return;
      p += strlen(pat);
      uint8_t i = 0;
      while (*p && *p != '&' && *p != ' ' && i < n - 1) {
        if (*p == '%' && isHexAscii(p[1]) && isHexAscii(p[2])) {
          out[i++] = (char)(hexVal(p[1]) * 16 + hexVal(p[2]));
          p += 3;
        } else if (*p == '+') {
          out[i++] = ' ';
          p++;
        } else {
          out[i++] = *p++;
        }
      }
      out[i] = 0;
    }

    // Лейбл: только [A-Za-z0-9 _ . - /], макс. 15 символов
    void sanitizeLabel(char* t) {
      uint8_t w = 0;
      for (uint8_t i = 0; t[i] && w < LABEL_LEN - 1; i++) {
        char ch = t[i];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == ' ' || ch == '-' ||
            ch == '_' || ch == '.' || ch == '/') {
          t[w++] = ch;
        }
      }
      t[w] = 0;
    }
