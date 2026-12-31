# tci2radioinfo — мост TCI (Thetis) → UDP RadioInfo

## Зачем

Проверено логом TCI: Thetis исправно рассылает состояние передачи
(`trx:0,true;` / `trx:0,false;`), но **DXLog не транслирует его в свой
RadioInfo broadcast** — по формату N1MM `IsTransmitting` отражает только
передачу, запущенную самим логгером. TX, нажатый в Thetis (MOX, педаль,
внешний PTT), ни DXLog, ни платы коммутатора не видят.

Мост слушает TCI напрямую и рассылает платам RadioInfo, где
`IsTransmitting` — **реальное** состояние передатчика. Платы прошивкой
v8.x это принимают без изменений: формат тот же, что у DXLog.

```
Thetis ──TCI/WebSocket──> tci2radioinfo ──UDP :12060 unicast──> платы .10/.11
```

## Запуск «одной кнопкой» — готовый exe (node.js НЕ нужен)

В `dist/` лежат собранные exe под две линейки Windows (внутри
node-runtime, ничего устанавливать не надо):

| файл | для ОС |
|---|---|
| `tci2radioinfo-win10.exe` (~36 МБ) | Windows 10/11, Server 2016+ |
| `tci2radioinfo-win7.exe` (~30 МБ) | Windows 7/8/8.1 64-бит |

Развёртывание на машине у трансивера:

1. Скопируйте в любую папку два файла:
   - exe **под вашу ОС** из таблицы выше
   - `tci2radioinfo.cfg.example` — переименуйте в `tci2radioinfo.cfg`
     и отредактируйте блокнотом (host/port/target — всё с комментариями)
2. Двойной клик по exe — мост работает, в консоли видно
   `TCI connected` и переключения `trx → TX/RX`.
3. Автозапуск вместе с Windows: `Win+R` → `shell:startup` → положите
   туда ярлык на exe. Кнопок станет ноль.

Приоритет настроек: `--cli-параметры` > `tci2radioinfo.cfg` > умолчания.
Exe без cfg запустится на умолчаниях (Thetis на той же машине, платы
.10/.11) — для типовой конфигурации cfg вообще может не понадобиться.

## ОБЯЗАТЕЛЬНО: отключите broadcast DXLog на платы

Если DXLog продолжит слать свой RadioInfo на те же платы, его вечное
`IsTransmitting=false` будет чередоваться с нашим `true` — TX-защёлка
начнёт хлопать туда-сюда. Варианты:

- выключить UDP broadcast в DXLog совсем (Options → Broadcast), если он
  больше никому не нужен;
- или направить его не на подсеть плат.

## Настройка плат

В `/settings` каждой платы `catIP` должен быть IP машины, где работает
мост (явный фильтр), либо `0.0.0.0` — тогда плата сама залочится на
первый источник. Если мост на той же машине, что был DXLog (например
.100), менять ничего не надо.

## Проверка в работе

На плате откройте `/cattest`: пакеты от `<app>TCI-bridge</app>` должны
быть приняты, при передаче в Thetis `tx=true` красным — сразу, без
участия DXLog.

## Проверка БЕЗ трансивера (стенд)

```
node devfake.js            — эмулятор Thetis (trx щёлкает каждые 6 с)
tci2radioinfo-win10.exe --port 44001 --target 127.0.0.1 --udpport 12660
```

## Разработка (на машине с node.js)

```
npm install
npm test                   # selftest: end-to-end 9 проверок
node tci2radioinfo.js --host 127.0.0.1 --port 40001 --target 192.168.0.10,192.168.0.11
```

Пересборка exe после правок (обе цели):

```
npx pkg tci2radioinfo.js --targets node18-win-x64 --output dist/tci2radioinfo-win10.exe
npx pkg tci2radioinfo.js --targets node14-win-x64 --output dist/tci2radioinfo-win7.exe
```
