    // z20_band.ino — реле и диапазон: источники HW/CAT/hold, bandConflict, tie-break.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- РЕЛЕ / ДИАПАЗОН -------------------------

    void allRelaysOff() {
      for (uint8_t p = RELAY_FIRST; p <= RELAY_LAST; p++) digitalWrite(p, HIGH);
      // BANK A0–A7 — HIGH-активные выходные реле (плата диапазонов) → LOW = off
      for (uint8_t i = 0; i < BANK_COUNT; i++) digitalWrite(BANK_MAP[i], LOW);
    }

    // Выходные реле диапазона (A0–A5): активный HIGH, один из шести —
    // аппаратный сигнал диапазона для внешней платы реле. Дёргаются только
    // из syncRelays → TX-заморозка и тест реле их не трогают.
    void driveBandOut(int8_t b) {
      for (uint8_t i = 0; i < BAND_COUNT; i++)
        digitalWrite(BANK_MAP[i], (int8_t)i == b ? HIGH : LOW);
    }

    int8_t freqToBand(uint32_t hz) {
      for (uint8_t i = 0; i < BAND_COUNT; i++)
        if (hz >= FREQ_LO[i] && hz <= FREQ_HI[i]) return (int8_t)i;
      return -1;
    }

    // Источник диапазона: HW (A8–A13) — основной; DXLog CAT — когда HW нет.
    // Пропали ВСЕ источники (сеть/контроллер) → липкий holdBand: коммутация
    // сохраняется — отпускать антенные реле посреди работы опаснее,
    // чем держать последний диапазон. Живёт в .noinit: переживает тёплый
    // рестарт, сбрасывается только выключением питания.
    void noteBandSource() {             // вызывается из pollInputs, не геттером
      int8_t b = (hwBand >= 0) ? hwBand : catBand;
      if (b >= 0) holdBand = b;
    }

    int8_t effBand() {                  // чистый геттер: не меняет holdBand
      int8_t b = (hwBand >= 0) ? hwBand : catBand;
      return (b >= 0) ? b : holdBand;
    }

    uint32_t ipKey(const IPAddress &ip) {
      return ((uint32_t)ip[0] << 24) | ((uint32_t)ip[1] << 16) |
             ((uint32_t)ip[2] << 8) | (uint32_t)ip[3];
    }

    // Младший IPv4 выигрывает симметричный конфликт, больший уступает.
    // Равенство — ошибка конфигурации: консервативно уступаем, а не щёлкаем реле.
    bool weYieldToPeer() {
      return ipKey(effectiveIP()) >= ipKey(peerIP);
    }

    // Конфликт: эффективный диапазон совпал с диапазоном пира.
    // peerPort различает «пир ДЕРЖИТ» (реле замкнуты, шлёт реальный порт)
    // и «пир ЗАЯВЛЯЕТ» (ещё не применился, шлёт -1). Иерархия: держу >
    // заявляю. Пир держит → уступаем всегда (если и мы применены на тот
    // же диапазон — гонка cold boot сходится: оба снимутся, заявки
    // разрешит tie-break). Пир заявляет, мы держим → остаёмся. Оба
    // заявляют → больший по IP уступает — deadlock'а нет.
    // Офлайн-пир = держит (липкая блокировка: молчащий мог продолжать
    // работу); снимается возвратом пира или peerGone в /settings. Но если
    // мы держим, а он только заявлял, его пропажа нас не снимает.
    // Аппаратно при конфликте ничего не делаем — веб-баннер +
    // "BAND ERROR" на LCD, кнопки портов заблокированы.
    bool bandConflict() {
      int8_t eb = effBand();
      if (eb < 0 || eb != peerBand) return false;
      if (peerGone && !peerAlive) return false;   // оператор снял блокировку
      if (peerPort < 0 && appliedBand == eb) return false;  // пир заявлял, мы держим
      if (!peerAlive || peerPort >= 0) return true;         // держит или молчит
      return weYieldToPeer();                     // оба заявляют — больший уступает
    }

    // HW и DXLog CAT не согласны — диагностический флаг (управление по HW)
    bool catMismatch() {
      return hwBand >= 0 && catActive && catBand >= 0 && catBand != hwBand;
    }
