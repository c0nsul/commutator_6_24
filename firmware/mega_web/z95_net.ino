    // z95_net.ino — сеть W5100: подъём, сброс чипа, санитар сокетов.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- СЕТЬ: ИНИЦИАЛИЗАЦИЯ -------------------------

    // Полный подъём сети — при старте и после сброса чипа
    void netStart() {
      Ethernet.begin(mac, myIP);                 // только статический IP
      Ethernet.setRetransmissionTimeout(NET_RTR_MS);
      Ethernet.setRetransmissionCount(NET_RCR);
      udp.begin(PEER_PORT);
      catUdp.begin(CAT_PORT);                    // DXLog broadcast :12060
      server.begin();
    }

    // Повторный Ethernet.begin чип НЕ сбрасывает (библиотека считает его уже
    // инициализированным) — сбрасываем явно через MR.RST
    // Трекинг сокетов — до netReset(), который их обнуляет
    unsigned long sockSeen[MAX_SOCK_NUM] = {0};
    uint8_t       sockPrev[MAX_SOCK_NUM] = {0};
    uint8_t       noListen = 0;             // подряд проходов без LISTEN
    void netReset() {
      bb.netr++;                          // диагностика: сбросы чипа в /api/state
      udp.stop();
      catUdp.stop();
      SPI.beginTransaction(SPI_ETHERNET_SETTINGS);
      W5100.writeMR(0x80);
      SPI.endTransaction();
      delay(2);
      memset(sockSeen, 0, sizeof(sockSeen));   // старые метки мгновенно убили бы
      memset(sockPrev, 0, sizeof(sockPrev));   // свежие сокеты
      noListen = 0;
      udpMiss = 0;
      netStart();
    }

    void netInit() {
      Ethernet.init(ETH_CS_PIN);
      lcdLine(0, "NET...");
      if (myIP[0] == 0) myIP = FALLBACK_IP;      // EEPROM пуст → статика
      netStart();

      IPAddress lip = Ethernet.localIP();
      char buf[16];
      snprintf(buf, sizeof(buf), "%u.%u.%u.%u", lip[0], lip[1], lip[2], lip[3]);
      lcdLine(0, "NET OK");
      lcdLine(1, buf);                    // IP ≤15 символов — влезает всегда
      Serial.print(F("IP: "));
      Serial.println(lip);
      delay(2500);                               // показать IP при загрузке
    }

    // Санитар сокетов (каждую секунду). У W5100 всего 4 сокета: зомби
    // съедают слушателя :80 → веб мёртв при живом ping. Чистим:
    //  - полузакрытые: FIN_WAIT/CLOSING/TIME_WAIT/LAST_ACK/CLOSE_WAIT — сразу;
    //  - залёкшие: ESTABLISHED и прочие ≠CLOSED/LISTEN/UDP — старше 10с
    //    (медленный клиент не режем; живой запрос у нас ≤~0.5с).
    // Эскалация: 10 проходов без LISTEN или 3 прохода без UDP → сброс чипа.
    // (Глитч-пропуск UDP раньше ронял всю сеть за один тик.)
    void sockJanitor() {
      bool haveListen = false;
      uint8_t udpPeer = 0, udpCat = 0;          // UDP-сокеты различаем по SnPORT
      for (uint8_t i = 0; i < sockCount(); i++) {
        uint8_t s = EthernetClient(i).status();   // SnSR через friend-доступ клиента
        if (s != sockPrev[i]) { sockPrev[i] = s; sockSeen[i] = millis(); }
        if (s == SnSR::LISTEN) { haveListen = true; continue; }
        if (s == SnSR::UDP) {                     // каналы пира и CAT
          uint16_t p = W5100.readSnPORT(i);
          if (p == PEER_PORT) udpPeer++; else if (p == CAT_PORT) udpCat++;
          continue;
        }
        if (s == SnSR::CLOSED) continue;
        bool deadEnd = (s == SnSR::FIN_WAIT || s == SnSR::CLOSING ||
                        s == SnSR::TIME_WAIT || s == SnSR::LAST_ACK ||
                        s == SnSR::CLOSE_WAIT);
        if (deadEnd || millis() - sockSeen[i] > 10000) {
          SPI.beginTransaction(SPI_ETHERNET_SETTINGS);
          W5100Class::execCmdSn(i, Sock_CLOSE);  // → CLOSED, available() переслушает
          SPI.endTransaction();
          logEv('S', i, s);                  // кто и в каком статусе убит
        }
      }
      if (haveListen) {
        noListen = 0;
        netLastListenOk = millis();       // не сбрасывается в netReset()
      } else {
        noListen++;
      }
      if (udpPeer) udpMiss = 0; else udpMiss++;      // пир — критичный канал
      // CAT — опциональный: сокет слетел → просто переоткрываем, сеть не роняем
      if (!udpCat) {
        catUdp.begin(CAT_PORT);
        if (!catSockDead) { catSockDead = true; logEv('N', 2, 0); }
      } else catSockDead = false;
      if (noListen >= 10 || udpMiss >= 3) {   // сброс чипа и сети
        logEv('N', 0, noListen + udpMiss);
        netReset();
      } else if (!haveListen) {
        server.begin();                     // слушатель потерян — поднять заново
        logEv('N', 1, noListen);
      }
    }
