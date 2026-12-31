    // z30_multiband.ino — мультибанд-группы: маски, удержание, заявки, блокировки.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- МУЛЬТИБАНД-ГРУППЫ -------------------------
    // Антенна на тройнике забирает по порту с разных диапазонов. Пока наши
    // реле стоят на члене группы — группа «занята нами» (маска уходит пиру
    // в p[4]). Группа, занятая пиром, блокирует наши порты-члены на выбор.

    uint8_t mbHeld() {                 // группы, которые мы реально держим
      if (appliedBand < 0 || appliedPort < 0) return 0;
      uint32_t bit = 1UL << (appliedBand * PORT_COUNT + appliedPort);
      uint8_t m = 0;
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        if (mbMask[g] & bit) m |= 1 << g;
      return m;
    }

    uint8_t activePeerHeld() {         // группы пира с учётом ручного съёма
      return (peerGone && !peerAlive) ? 0 : peerHeld;
    }

    uint8_t activePeerClaim() {        // заявки пира с учётом ручного съёма
      return (peerGone && !peerAlive) ? 0 : peerClaim;
    }

    bool mbConflict() {                // обе станции реально держат одну группу
      return (mbHeld() & activePeerHeld()) != 0;
    }

    int8_t mbGroupOf(uint8_t b, uint8_t p) {   // группа порта или -1
      uint32_t bit = 1UL << (b * PORT_COUNT + p);
      for (uint8_t g = 0; g < MB_GROUPS; g++)
        if (mbMask[g] & bit) return (int8_t)g;
      return -1;
    }

    uint8_t mbWanted() {               // группа желаемого порта
      if (curBand < 0 || curPort < 0) return 0;
      int8_t g = mbGroupOf((uint8_t)curBand, (uint8_t)curPort);
      return (g >= 0) ? (uint8_t)(1 << g) : 0;
    }

    uint8_t mbClaim() {                // заявляем то, что ещё не держим
      if (testMode || txHold) return 0;
      return (uint8_t)(mbWanted() & ~mbHeld() & 0x7F);
    }

    // Порт запрещён к выбору: группа занята пиром или он выигрывает заявку
    bool mbBlocked(uint8_t b, uint8_t p) {
      int8_t g = mbGroupOf(b, p);
      if (g < 0) return false;
      if (peerGone && !peerAlive) return false;
      uint8_t bit = (uint8_t)(1 << g);
      if (activePeerHeld() & bit) return true;      // пир реально держит
      if (!(activePeerClaim() & bit)) return false;
      if (mbHeld() & bit) return false;             // мы держим — заявка не снимает
      if (!peerAlive) return true;                  // офлайн-заявка консервативна
      return weYieldToPeer();                       // оба заявляют — больший уступает
    }

    // Наш желаемый выбор попал в группу, занятую или заявленную пиром.
    // Иерархия: держу > заявляю. Если пир держит, а мы нет — уступаем;
    // если обе держим одну группу — уступает больший IP; если пир только
    // заявляет, а мы держим — остаёмся; обе заявки — уступает больший IP.
    bool mbYield() {
      if (curBand < 0 || curPort < 0) return false;
      int8_t g = mbGroupOf((uint8_t)curBand, (uint8_t)curPort);
      if (g < 0) return false;
      if (peerGone && !peerAlive) return false;
      uint8_t bit = (uint8_t)(1 << g);
      bool weHold = (appliedBand == curBand && appliedPort == curPort);
      bool weHoldGroup = (mbHeld() & bit) != 0;
      if (activePeerHeld() & bit) {
        // Консервативно: если пир физически держит группу, не разрешаем
        // перепрыгивать на другой порт той же антенны даже когда мы уже
        // держим соседний член группы. Tie-break — только для удержания
        // текущего exact-port состояния при аварийном двойном захвате.
        if (weHold) return weYieldToPeer();           // обе держим exact — больший уступает
        return true;                                  // пир держит, мы нет/меняем порт
      }
      if (activePeerClaim() & bit) {
        if (weHoldGroup) return false;                // мы держим — заявка не снимает
        if (!peerAlive) return true;                  // офлайн-заявка консервативна
        return weYieldToPeer();                       // обе заявляют — больший уступает
      }
      return false;
    }
