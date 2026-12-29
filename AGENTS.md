# AGENTS.md — правила проекта «коммутатор 6×24»

## Версионность прошивок (ОБЯЗАТЕЛЬНО)
- Любые правки прошивки → **версия +0.1**.
- `mega_web`: менять `FW_VERSION` (одно место) + строку `Версия:` в шапке файла.
  Версия выводится: LCD при загрузке, `/`, `/settings`, `/api/state` (`"fw"`), Serial.
- Текущая версия: mega_web **v3.4** (DHCP удалён — только статика;
  /relaytest — ручной тест 24 реле, testMode отключает syncRelays на 5 мин;
  reload страницы только по `ver`; OFFLINE пира после 3 сбоев подряд;
  W5100: 4 сокета → sockJanitor каждые 2с (полузакрытые — сразу, любое
  состояние ≠CLOSED/LISTEN старше 8с — убить; 3 прохода без LISTEN →
  полный ресет Ethernet.begin); /dstate = 1 запрос наш+пир (два подряд
  с одного IP ловили 429); потеря = пир отвечал и замолчал >20с →
  LCD PEER LOST; живой JSON внизу /settings; антифлуд per-class
  (IP×класс — штатные цепочки /set→/ и прогон реле не ловят 429)).

## Проверка компиляции без Arduino IDE
```bash
A15=/c/Users/d.shustik/AppData/Local/Arduino15
CORE=$A15/packages/arduino/hardware/avr/1.8.6
GCC=$A15/packages/arduino/tools/avr-gcc/7.3.0-atmel3.6.1-arduino7/bin
{ echo '#include <Arduino.h>'; cat firmware/mega_web/mega_web.ino; } > /tmp/x.cpp
"$GCC/avr-g++" -fsyntax-only -Wall -Os -mmcu=atmega2560 -DF_CPU=16000000L \
  -DARDUINO=10806 -DARDUINO_AVR_MEGA2560 -DARDUINO_ARCH_AVR -std=gnu++11 \
  -I"$CORE/cores/arduino" -I"$CORE/variants/mega" \
  -I"$A15/libraries/Ethernet/src" -I"$A15/libraries/Ethernet/src/utility" \
  -I"/c/Users/d.shustik/Documents/Arduino/libraries/LiquidCrystal_I2C" \
  -I"$CORE/libraries/SPI/src" -I"$CORE/libraries/Wire/src" \
  -I"$CORE/libraries/EEPROM/src" /tmp/x.cpp
```
Библиотека Ethernet — версия 2.0.2 (поддерживает W5500).

## Железо / ограничения
- Реле активные LOW; пины W5500 (D4, D10, D50–53) не трогать.
- Диапазон задаётся ТОЛЬКО железом (A8–A13); веб-выбор диапазона (webBand)
  закомментирован — не раскомментировать без аппаратных средств.
- Не использовать WDT для ребута — риск boot-loop на старом бутлоадере Mega
  (используется `asm jmp 0`).
- Плата — комбо Mega+ESP8266 с CH340: USB коммутируется DIP-блоком на 8
  переключателей (заклеен каптоновым скотчем — сначала снять). Для заливки
  ATmega2560: только **DIP 3,4 = ON** (USB->MCU), остальные OFF. Иначе
  avrdude даёт `stk500v2_getsync() timeout` на живом COM-порту.
- Плата Б: Ethernet-шилд определяется как **W5100** (`hs=1` в /api/state) —
  у него нет PHY-регистра, `linkStatus()` всегда Unknown, `netDown` не
  срабатывает. Падение считаем только по явному `LinkOFF` — не «≠LinkON».
- Документация прошивки: `firmware/mega_web/MANUAL.md`, спека: `SPEC.md`.
