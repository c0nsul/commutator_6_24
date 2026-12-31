# AGENTS.md — правила проекта «коммутатор 6×24»

## Версионность прошивок (ОБЯЗАТЕЛЬНО)
- Любые правки прошивки → **версия +0.1**.
- `mega_web`: менять `FW_VERSION` (одно место) + строку `Версия:` в шапке файла.
  Версия выводится: LCD при загрузке, `/`, `/settings`, `/api/state` (`"fw"`), Serial.
- Текущая версия: mega_web **v7.6** (главная: плитки TX/RX, частота,
  диапазон, CAT + сводка MB-групп; опрос `/api/state` 1 с цепочкой
  `setTimeout`, не `setInterval`; TX/RX не меняет `stateVer` — всё, что
  зависит от TX, переключает класс `body.tx`; на странице писать полными
  понятными словами, без LCD-сокращений вроде `HLD`.
  **v7.5**: держащая плата не снимается, если
  заявлявший пир пропал; keepPin/BANK на тёплом рестарте — только по
  фактическим `appliedBand/appliedPort` в `.noinit`, не по hwBand/holdBand;
  при смене состава `.noinit` менять `BB_MAGIC`; свой диапазон не `busy`.
  **v7.4**: протокол: пир шлёт `port=-1` при
  не-применённой заявке — «держу» отличается от «заявляю»; bandConflict:
  держит > заявляет, обе заявки → младший IP уступает → deadlock
  холодного старта на одном диапазоне самоустраняется; офлайн-пир
  по-прежнему = «держит» (липкая); /set → bandConflict() как единая
  точка проверки. **v7.3**: EEPROM **v3**: миграция v2→v3 —
  `mbMask` обнуляется, мусор 0xFF в 416..443 (не писался в v≤7.2)
  иначе блокировал ВСЕ порты на обеих платах: mbHeld/peerHeld=0x7F →
  выбор 409; `mbYield` не отбирает группу у держащего пира — IP
  tie-break только при applied==cur (двойной cold boot); `/mbcfg` —
  пункт меню «Мультибанд» + sendMenu, подпись `multiband G<n>`,
  ссылки `MB` у портов убраны. **v7.2**: глиф CAT = вышка-пилон/X — старая
  «мачта» с двумя перекладинами читалась как крест; /help перестроен по
  колонкам LCD 12→15 с подписями номеров; глифы по правилам 5×8 —
  ≤15px, штрих 1px, пустые края: пир = •—•/X,
  HLD = ‖ пауза (был якорь), HW≠CAT = обычный `!` (был треугольник);
  `.top .cur` — CSS-коллизия ломала меню
  на десктопе; rate-limit на `/reboot`; `holdBand` в `.noinit` — переживает
  WDT/jmp 0, keepPin на тёплом рестарте держит и липкий диапазон;
  фоновые опросы `/api/*`, `/dstate`,
  `/debuglog`, `/trelstate`, `/testpeer` НЕ логируются в кольцевой буфер —
  иначе лог был сплошной шум H/h; `debugLogJson` пропускает мусорные теги
  `.noinit` — битые `"`/`\` ломали JSON и страница /debug была пустой;
  верхнее меню на всех страницах —
  Главная/Настройки/Мультибанд/Тест реле/Лог/Помощь; `/help` — легенда LCD-иконок;
  LCD строка 1 без `BAND:` и без кодов пира —
  `OK/1W/NP` убраны, пир виден на веб-странице; явный `NOCAT` когда DXLog мёртв;
  LCD-маркер липкой коммутации `HLD` — `HOLD` не влезал в 13-колоночное поле;
  sysinfo-оверлей `sk`/`up` с LCD убран —
  сокеты смотреть в /debug; `NOBAND NOCAT` на LCD когда CAT мёртв;
  баннер «НЕТ СВЯЗИ С УСТРОЙСТВОМ» на главной и /settings при обрыве fetch,
  кнопки гаснут; липкая коммутация:
  пропали ВСЕ источники диапазона (HW+CAT) → `holdBand` держит последнюю
  коммутацию, LCD-маркер `HLD`; **DXLog CAT :12060** — `<Freq>`→диапазон
  когда нет HW, `<isTransmitting>`→TX-заморозка коммутации, `catIP` фильтр;
  выходные реле диапазона A0–A5 HIGH-активные; липкий peerBand + peerGone;
  **`/debug` — кольцевой лог в .noinit** с seq-хронологией +
  шапка up/rst/netr/sk/pa/miss/tx/rx/cf/txh/cip/cd) (только статика; обмен между платами —
  UDP :8888, несовместим с v4.4 → прошивать обе; watchdog в режиме
  прерывания + чёрный ящик `rst`/`hang` в `.noinit`; LCD маркеры
  `TX/CAT/!/HLD/NOCAT` + `*`;
  веб-ответы через буфер `BufOut`; W5100: 4 сокета, sockJanitor не трогает
  UDP; /relaytest не учитывает пира — режим отладки).

## Проверка компиляции без Arduino IDE
```bash
A15=/c/Users/d.shustik/AppData/Local/Arduino15
CORE=$A15/packages/arduino/hardware/avr/1.8.6
GCC=$A15/packages/arduino/tools/avr-gcc/7.3.0-atmel3.6.1-arduino7/bin
{ echo '#include <Arduino.h>'; sed 's/lcd\.begin();/lcd.init();/' firmware/mega_web/mega_web.ino; } > /tmp/x.cpp
"$GCC/avr-g++" -fsyntax-only -Wall -Os -mmcu=atmega2560 -DF_CPU=16000000L \
  -DARDUINO=10806 -DARDUINO_AVR_MEGA2560 -DARDUINO_ARCH_AVR -std=gnu++11 \
  -I"$CORE/cores/arduino" -I"$CORE/variants/mega" \
  -I"$A15/libraries/Ethernet/src" -I"$A15/libraries/Ethernet/src/utility" \
  -I"/c/Users/d.shustik/Documents/Arduino/libraries/LiquidCrystal_I2C" \
  -I"$CORE/libraries/SPI/src" -I"$CORE/libraries/Wire/src" \
  -I"$CORE/libraries/EEPROM/src" /tmp/x.cpp
```
Библиотека Ethernet — версия 2.0.2.

Заливают прошивку из Arduino IDE **на другом ПК** — там `lcd.begin()` без
аргументов компилируется и работает. Локальная LiquidCrystal_I2C (1.1.2) такой
сигнатуры не имеет, поэтому `sed` выше подменяет вызов только во временной
копии. В самом скетче `lcd.begin()` не менять.

## Железо / ограничения
- Реле активные LOW; пины Ethernet-шилда (D4, D10, D50–53) не трогать
  (D4 = CS SD-карты, скетч держит его в HIGH).
- Диапазон задаётся ТОЛЬКО железом (A8–A13); веб-выбор диапазона (webBand)
  закомментирован — не раскомментировать без аппаратных средств.
- Не использовать WDT с аппаратным сбросом (`WDE`) — риск boot-loop на старом
  бутлоадере Mega. Разрешён только режим прерывания (`WDIE`) с `asm jmp 0`
  из ISR (согласовано 30.12.2026).
- Плата — комбо Mega+ESP8266 с CH340: USB коммутируется DIP-блоком на 8
  переключателей (заклеен каптоновым скотчем — сначала снять). Для заливки
  ATmega2560: только **DIP 3,4 = ON** (USB->MCU), остальные OFF. Иначе
  avrdude даёт `stk500v2_getsync() timeout` на живом COM-порту.
- Обе платы: Ethernet-шилд **W5100** (`hs=1` в /api/state) — 4 сокета, нет
  PHY-регистра: кабель не виден. Судим только по пакетам от пира.
- Документация прошивки: `firmware/mega_web/MANUAL.md`, спека: `SPEC.md`.
