    // z75_cat.ino — CAT DXLog UDP :12060: потоковый RadioInfo, auto-lock, TX-защёлка.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- CAT: DXLog UDP :12060 -------------------------
    // RadioInfo XML: <Freq> в единицах 10 Гц (1402500 = 14 025 000 Гц),
    // <isTransmitting> → TX-заморозка. XML читается потоково кусками с overlap,
    // поэтому длинный пакет не обрезается на границе старого буфера 351 байт.
    // catIP=0.0.0.0 — не «любой источник навсегда», а авто-lock на первый
    // валидный RadioInfo до таймаута CAT: иначе второй DXLog в сети мог бы
    // чужим False снять TX-защёлку во время нашей передачи.

    char lcAscii(char c) {
      return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
    }

    bool matchNoCaseN(const char* p, const char* word, uint8_t n) {
      for (uint8_t i = 0; i < n; i++) {
        if (!p[i] || lcAscii(p[i]) != lcAscii(word[i])) return false;
      }
      return true;
    }

    const char* findNoCase(const char* s, const char* needle) {
      uint8_t nl = strlen(needle);
      for (; *s; s++)
        if (matchNoCaseN(s, needle, nl)) return s;
      return NULL;
    }

    bool isDigitAscii(char c) { return c >= '0' && c <= '9'; }

    // Число принимаем только вместе с завершающим не-цифровым символом —
    // иначе на границе куска можно было бы принять обрезанную частоту.
    bool scanTaggedU32(const char* s, const char* tag, uint32_t& out) {
      const char* p = findNoCase(s, tag);
      if (!p) return false;
      p += strlen(tag);
      while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
      if (!isDigitAscii(*p)) return false;
      uint32_t v = 0;
      uint8_t digits = 0;
      while (isDigitAscii(*p)) {
        if (digits < 9) v = v * 10 + (uint8_t)(*p - '0');
        digits++;
        p++;
      }
      if (!digits || digits > 9 || !*p) return false;
      out = v;
      return true;
    }

    bool scanTaggedBool(const char* s, const char* tag, bool& out) {
      const char* p = findNoCase(s, tag);
      if (!p) return false;
      p += strlen(tag);
      while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
      if (matchNoCaseN(p, "true", 4))  { out = true;  return true; }
      if (matchNoCaseN(p, "false", 5)) { out = false; return true; }
      if (*p == '1')                   { out = true;  return true; }
      if (*p == '0')                   { out = false; return true; }
      return false;
    }

    void noteForeignCat(IPAddress from) {
      static uint8_t lastOctet = 255;
      static unsigned long lastLog = 0;
      if (catDrops < 255) catDrops++;
      // Чужой DXLog может слать несколько пакетов в секунду; без throttle
      // кольцевой лог на 96 записей затирался за полминуты.
      if ((uint8_t)from[3] != lastOctet || millis() - lastLog >= 10000UL) {
        lastOctet = (uint8_t)from[3];
        lastLog = millis();
        logEv('c', (int8_t)from[3], 0);
      }
    }

    void catReceive() {
      for (uint8_t k = 0; k < 4; k++) {
        int n = catUdp.parsePacket();
        if (n <= 0) return;
        IPAddress from = catUdp.remoteIP();

        // Диагностика /cattest: пакет занимает слот кольца до разбора —
        // видны и отвергнутые, и не-RadioInfo, а не только принятые.
        CatLogEnt &E = catlog[catlogHead];
        catlogHead = (uint8_t)((catlogHead + 1) % CATLOG_N);
        E.ip = from;
        E.ms = millis();
        E.plen = 0;
        E.st = 0;
        E.flags = 0;

        bool radioInfo = false;
        bool haveFreq = false, haveTx = false;
        uint32_t freqUnits = 0;
        bool tx = false;
        char carry[72];
        uint8_t clen = 0;

        while (catUdp.available() > 0) {
          uint8_t chunk[97];
          int avail = catUdp.available();
          int want = (avail > 96) ? 96 : avail;
          int len = catUdp.read(chunk, want);
          if (len <= 0) break;
          chunk[len] = 0;

          // первые 64 байта — в кольцо для сырого дампа
          uint8_t room = (uint8_t)(sizeof(E.data) - E.plen);
          uint8_t cp = ((uint8_t)len < room) ? (uint8_t)len : room;
          memcpy(E.data + E.plen, chunk, cp);
          E.plen = (uint8_t)(E.plen + cp);

          char work[170];                 // 71 overlap + 96 chunk + NUL
          memcpy(work, carry, clen);
          memcpy(work + clen, chunk, len);
          int wlen = clen + len;
          work[wlen] = 0;

          if (!radioInfo && findNoCase(work, "RadioInfo")) radioInfo = true;
          if (!haveFreq) {
            haveFreq = scanTaggedU32(work, "<freq>", freqUnits);
            if (haveFreq) E.flags |= 1;
          }
          if (!(E.flags & 2)) {
            const char* mt = findNoCase(work, "transmitting");
            if (mt) {
              E.flags |= 2 | 16;    // 16: дамп — контекст вокруг тега, не шапка
              // Заголовок XML одинаков во всех пакетах и ничего не даёт;
              // диагностическое золото — сам тег и его значение.
              int off = (int)(mt - work) - 16;
              if (off < 0) off = 0;
              int av = wlen - off;
              uint8_t cp2 = (av > (int)sizeof(E.data)) ? (uint8_t)sizeof(E.data)
                                                       : (uint8_t)av;
              memcpy(E.data, work + off, cp2);
              E.plen = cp2;
            }
          }
          if (!haveTx) {
            haveTx = scanTaggedBool(work, "<istransmitting>", tx);
            if (haveTx) { E.flags |= 4; if (tx) E.flags |= 8; }  // 8: значение true
          }

          uint8_t keep = (wlen > 71) ? 71 : (uint8_t)wlen;
          memcpy(carry, work + wlen - keep, keep);
          clen = keep;
          carry[clen] = 0;
        }

        if (!radioInfo) continue;          // чужой UDP на :12060 — не CAT

        bool accept;
        if (catIP[0]) {
          accept = (from == catIP);        // явно настроенный фильтр
        } else {
          if (!catLockIP[0]) {
            if (txHold) {
              // Тёплый рестарт/перерыв CAT во время TX: первому попавшемуся
              // источнику не доверяем — он мог бы чужим False снять защёлку.
              if (txCatKnown() && from == txCatAddress()) {
                catLockIP = from;
                logEv('C', 7, 1);
              }
            } else {
              catLockIP = from;            // первый валидный RadioInfo
              logEv('C', 7, 1);            // auto-lock источника CAT
            }
          }
          accept = (catLockIP[0] && from == catLockIP);
        }
        if (!accept) {
          E.st = 1;                      // /cattest: дошёл, но отвергнут
          noteForeignCat(from);
          continue;
        }

        E.st = 2;                        // /cattest: принят
        lastCatRx = millis();
        catLastFrom = from;
        if (!catActive) { catActive = true; logEv('C', -1, 1); stateVer++; lcdDirty = true; }

        if (haveFreq && freqUnits <= 429496729UL) {
          uint32_t nf = freqUnits * 10;    // DXLog/N1MM: единицы 10 Гц
          if (nf != catFreqHz) { catFreqHz = nf; lcdDirty = true; }
          int8_t nb = freqToBand(catFreqHz);
          if (nb != catBand) {
            catBand = nb;
            logEv('C', nb, 1);
            stateVer++; lcdDirty = true;
          }
        }
        if (haveTx) catTxLast = tx ? 1 : 0;   // последнее значение в потоке
        if (haveTx && tx != txHold) {
          if (tx) txCatRemember(from);     // только этот источник снимет TX
          else    txCatForget();
          txHold = tx;
          logEv('C', 9, tx ? 1 : 0);
          lcdDirty = true;        // без stateVer: веб берёт txh из опроса
        }
      }
    }

    void pollCat() {
      catReceive();
      if (catActive && millis() - lastCatRx > CAT_TIMEOUT) {
        catActive = false; catBand = -1; catFreqHz = 0;
        if (!txHold) catLockIP = IPAddress(0, 0, 0, 0); // вне TX можно пере lock'нуться
        logEv('C', 0, 0);
        stateVer++; lcdDirty = true;
      }
    }
