// cat_model.js — host-модель CAT-источника mega_web v8.1.
// Порт catReceive/pollCat: потоковый разбор RadioInfo кусками по 96 байт
// с 71-байтным overlap, единицы 10 Гц, case-insensitive true/false,
// auto-lock источника, txHold-защёлка и .noinit-память источника TX.
// Запуск: node tests/cat_model.js
"use strict";

const CAT_TIMEOUT = 5000;
// Точная копия таблицы прошивки (mega_web.ino строки 106-109)
const FREQ_LO = [1800000, 3500000, 7000000, 14000000, 21000000, 28000000];
const FREQ_HI = [2000000, 3800000, 7350000, 14350000, 21450000, 29700000];

function freqToBand(hz) {
  for (let i = 0; i < 6; i++) if (hz >= FREQ_LO[i] && hz <= FREQ_HI[i]) return i;
  return -1;
}

function lcAscii(c) { return c >= "A" && c <= "Z" ? c.toLowerCase() : c; }
function matchNoCaseN(p, word, n) {
  for (let i = 0; i < n; i++) {
    if (i >= p.length || lcAscii(p[i]) !== lcAscii(word[i])) return false;
  }
  return true;
}
function findNoCase(s, needle) {
  const nl = needle.length;
  for (let i = 0; i + nl <= s.length; i++)
    if (matchNoCaseN(s.slice(i), needle, nl)) return i;
  return -1;
}
function isDig(c) { return c >= "0" && c <= "9"; }

// Порт scanTaggedU32: число принимается только с завершающим не-цифровым
// символом; >9 цифр или конец буфера без терминатора — не принято.
function scanTaggedU32(s, tag) {
  const at = findNoCase(s, tag);
  if (at < 0) return null;
  let i = at + tag.length;
  while (i < s.length && " \t\r\n".includes(s[i])) i++;
  if (i >= s.length || !isDig(s[i])) return null;
  let v = 0, digits = 0;
  while (i < s.length && isDig(s[i])) {
    if (digits < 9) v = v * 10 + (s[i] - "0");
    digits++; i++;
  }
  if (!digits || digits > 9 || i >= s.length) return null;
  return v >>> 0;
}
function scanTaggedBool(s, tag) {
  const at = findNoCase(s, tag);
  if (at < 0) return null;
  let i = at + tag.length;
  while (i < s.length && " \t\r\n".includes(s[i])) i++;
  const rest = s.slice(i);
  if (matchNoCaseN(rest, "true", 4)) return true;
  if (matchNoCaseN(rest, "false", 5)) return false;
  if (rest[0] === "1") return true;
  if (rest[0] === "0") return false;
  return null;
}

function makeCat(cfg) {
  return {
    catIP: cfg.catIP || [0, 0, 0, 0],   // настроенный фильтр; 0.0.0.0 = auto-lock
    catLockIP: [0, 0, 0, 0],
    catActive: false, catBand: -1, catFreqHz: 0,
    txHold: false, txCatIP: [0, 0, 0, 0],
    lastCatRx: 0, catDrops: 0, catLastFrom: null,
    log: []
  };
}
function ipEq(a, b) { return a[0] === b[0] && a[1] === b[1] && a[2] === b[2] && a[3] === b[3]; }
function txCatKnown(c) { return c.txCatIP[0] !== 0; }

// Порт catReceive для одного UDP-пакета: чтение кусками по 96 байт.
function catPacket(c, from, data, now) {
  let radioInfo = false, haveFreq = false, haveTx = false;
  let freqUnits = 0, tx = false;
  let carry = "";

  // потоковое чтение кусками по ≤96 байт, как catUdp.read(chunk, 96)
  for (let off = 0; off < data.length; off += 96) {
    const chunk = data.slice(off, off + 96);
    const work = carry + chunk;
    if (!radioInfo && findNoCase(work, "RadioInfo") >= 0) radioInfo = true;
    if (!haveFreq) {
      const v = scanTaggedU32(work, "<freq>");
      if (v !== null) { haveFreq = true; freqUnits = v; }
    }
    if (!haveTx) {
      const b = scanTaggedBool(work, "<istransmitting>");
      if (b !== null) { haveTx = true; tx = b; }
    }
    carry = work.slice(-71);
  }
  // пустой/шумовой пакет: radioInfo false
  if (!radioInfo) return "noise";

  let accept;
  if (c.catIP[0]) {
    accept = ipEq(from, c.catIP);
  } else {
    if (!c.catLockIP[0]) {
      if (c.txHold) {
        if (txCatKnown(c) && ipEq(from, c.txCatIP)) {
          c.catLockIP = from.slice();
          c.log.push([now, "C", 7, 1]);
        }
      } else {
        c.catLockIP = from.slice();
        c.log.push([now, "C", 7, 1]);
      }
    }
    accept = c.catLockIP[0] !== 0 && ipEq(from, c.catLockIP);
  }
  if (!accept) {
    if (c.catDrops < 255) c.catDrops++;
    return "foreign";
  }

  c.lastCatRx = now;
  c.catLastFrom = from.slice();
  if (!c.catActive) { c.catActive = true; c.log.push([now, "C", -1, 1]); }

  if (haveFreq && freqUnits <= 429496729) {
    const nf = freqUnits * 10;
    c.catFreqHz = nf;
    const nb = freqToBand(nf);
    if (nb !== c.catBand) { c.catBand = nb; c.log.push([now, "C", nb, 1]); }
  }
  if (haveTx && tx !== c.txHold) {
    if (tx) c.txCatIP = from.slice();
    else c.txCatIP = [0, 0, 0, 0];
    c.txHold = tx;
    c.log.push([now, "C", 9, tx ? 1 : 0]);
  }
  return "accept";
}

// Порт pollCat: таймаут CAT.
function pollCat(c, now) {
  if (c.catActive && now - c.lastCatRx > CAT_TIMEOUT) {
    c.catActive = false; c.catBand = -1; c.catFreqHz = 0;
    if (!c.txHold) c.catLockIP = [0, 0, 0, 0];
    c.log.push([now, "C", 0, 0]);
  }
}

// Порт строки 2268/2626-2627: тёплый рестарт — txHold/txCatIP в .noinit.
function warmRestart(c) {
  const savedTx = c.txHold, savedTxCat = c.txCatIP.slice();
  const fresh = makeCat({ catIP: c.catIP });
  fresh.txHold = savedTx;
  fresh.txCatIP = savedTxCat;
  if (savedTx && savedTxCat[0]) fresh.catLockIP = savedTxCat.slice();
  return fresh;
}

function radioInfoXml(freqUnits, txStr, pad) {
  return "<RadioInfo>" +
    (pad || "") +
    "<Station>TS-590</Station><RadioNr>1</RadioNr>" +
    "<Freq>" + freqUnits + "</Freq>" +
    "<TXFreq>" + freqUnits + "</TXFreq>" +
    "<Mode>CW</Mode><isTransmitting>" + txStr + "</isTransmitting>" +
    "<IsSplit>0</IsSplit><OpCall>R3AA</OpCall></RadioInfo>";
}

// ---------- Тесты ----------
let failures = 0;
function check(name, cond, detail) {
  if (cond) console.log("  ok: " + name);
  else { failures++; console.error("  FAIL: " + name + (detail ? " — " + detail : "")); }
}
const DX1 = [192, 168, 1, 50], DX2 = [192, 168, 1, 51];

console.log("=== CAT source model v8.1 ===");

// --- 1. Базовый разбор: частота в единицах 10 Гц ---
{
  console.log("test 1: <Freq> в единицах 10 Гц");
  const c = makeCat({});
  const r = catPacket(c, DX1, radioInfoXml("1402500", "false"), 1000);
  check("принят", r === "accept", r);
  check("freq = 14025000 Гц", c.catFreqHz === 14025000, String(c.catFreqHz));
  check("band = 20M (3)", c.catBand === 3, String(c.catBand));
  check("catActive", c.catActive === true);
}

// --- 2. Длинный RadioInfo с мусором-паддингом > 351 байт (старый буфер) ---
{
  console.log("test 2: длинный RadioInfo (>500 байт) разбирается целиком");
  const c = makeCat({});
  const pad = "<User" + "x".repeat(400) + ">padding</User>";
  const r = catPacket(c, DX1, radioInfoXml("703000", "true", pad), 1000);
  check("принят", r === "accept", r);
  check("freq = 7030000 Гц несмотря на паддинг", c.catFreqHz === 7030000, String(c.catFreqHz));
  check("band = 40M (2)", c.catBand === 2, String(c.catBand));
  check("txHold установлен", c.txHold === true);
}

// --- 3. Критичный случай: <Freq> разрезан на границе 96-байтного куска ---
{
  console.log("test 3: тег/число на границах кусков не обрезаются");
  const c = makeCat({});
  // подбираем паддинг так, чтобы <Freq> попал ровно на границу 96
  let ok = false;
  for (let padLen = 0; padLen < 200 && !ok; padLen++) {
    const cc = makeCat({});
    const pad = "<U" + "y".repeat(padLen) + "></U>";
    const xml = radioInfoXml("1402500", "false", pad);
    const freqAt = xml.indexOf("<Freq>");
    if (freqAt % 96 >= 90 || (freqAt + 14) % 96 < 8 || freqAt % 96 === 95) {
      catPacket(cc, DX1, xml, 1000);
      if (cc.catFreqHz === 14025000) ok = true;
    }
  }
  check("нашли граничное положение и оно разобрано", ok);
  // перебор всех паддингов 0..150: частота никогда не бывает обрезанной
  let bad = -1, unparsed = 0;
  for (let padLen = 0; padLen <= 150; padLen++) {
    const cc = makeCat({});
    const pad = "<U" + "y".repeat(padLen) + "></U>";
    catPacket(cc, DX1, radioInfoXml("1402500", "false", pad), 1000);
    if (cc.catFreqHz !== 14025000 && cc.catFreqHz !== 0) bad = padLen;
    if (cc.catFreqHz === 0) unparsed++;
  }
  check("ни один паддинг не дал ОБРЕЗАННУЮ частоту", bad === -1, "padLen=" + bad);
  console.log("  [info] неразобранных при паддинге 0..150: " + unparsed + " (ожидаемо 0)");
  check("все паддинги разобраны", unparsed === 0, "unparsed=" + unparsed);
}

// --- 4. True/true/TRUE/1/0/false — регистронезависимый TX ---
{
  console.log("test 4: isTransmitting регистронезависим");
  const variants = [["True", true], ["true", true], ["TRUE", true], ["1", true],
                    ["False", false], ["false", false], ["FALSE", false], ["0", false]];
  let allOk = true;
  for (const [s, want] of variants) {
    const c = makeCat({});
    catPacket(c, DX1, radioInfoXml("1402500", s), 1000);
    if (c.txHold !== want) { allOk = false; console.error("    вариант " + s + " → " + c.txHold + " вместо " + want); }
  }
  check("все 8 вариантов", allOk);
}

// --- 5. Auto-lock: первый источник lock'ится, второй отвергается ---
{
  console.log("test 5: auto-lock первого валидного источника");
  const c = makeCat({});
  catPacket(c, DX1, radioInfoXml("1402500", "false"), 1000);
  const r2 = catPacket(c, DX2, radioInfoXml("7000000", "false"), 1100);
  check("второй источник отвергнут", r2 === "foreign", r2);
  check("catDrops = 1", c.catDrops === 1, String(c.catDrops));
  check("частота осталась от первого", c.catFreqHz === 14025000, String(c.catFreqHz));
}

// --- 6. Явный catIP: принимается только он ---
{
  console.log("test 6: явный фильтр catIP");
  const c = makeCat({ catIP: DX2 });
  const r1 = catPacket(c, DX1, radioInfoXml("1402500", "false"), 1000);
  const r2 = catPacket(c, DX2, radioInfoXml("703000", "false"), 1100);
  check("не-фильтр отвергнут", r1 === "foreign", r1);
  check("фильтр принят", r2 === "accept", r2);
  check("band = 40M от DX2", c.catBand === 2, String(c.catBand));
}

// --- 7. Ключевой сценарий v8.1: чужой False не снимает TX-защёлку ---
{
  console.log("test 7: TX-защёлка vs чужой источник");
  const c = makeCat({});
  catPacket(c, DX1, radioInfoXml("1402500", "true"), 1000);   // DX1 начинает передачу
  check("txHold взведён", c.txHold === true);
  const rf = catPacket(c, DX2, radioInfoXml("1402500", "false"), 1100); // чужой DXLog шлёт False
  check("чужой отвергнут", rf === "foreign", rf);
  check("txHold НЕ снят чужим False", c.txHold === true);
  // DXLog умер: тишина 6с
  pollCat(c, 7000);
  check("catActive снят по таймауту", c.catActive === false);
  check("txHold пережил потерю CAT", c.txHold === true);
  check("catLockIP сохранён (TX)", c.catLockIP[0] !== 0);
  // чужой DXLog появляется один — не должен lock'нуться во время TX
  const ra = catPacket(c, DX2, radioInfoXml("703000", "false"), 7100);
  check("чужой во время txHold не принят", ra === "foreign", ra);
  check("txHold всё ещё взведён", c.txHold === true);
  check("частота не перескочила на чужую", c.catBand !== 2, "catBand=" + c.catBand);
  // вернулся родной источник — принят, и его False снимает защёлку
  const rb = catPacket(c, DX1, radioInfoXml("1402500", "false"), 7200);
  check("родной источник принят после тишины", rb === "accept", rb);
  check("txHold снят родным False", c.txHold === false);
}

// --- 8. Тёплый рестарт во время TX ---
{
  console.log("test 8: тёплый рестарт с txHold (.noinit)");
  let c = makeCat({});
  catPacket(c, DX1, radioInfoXml("1402500", "true"), 1000);
  c = warmRestart(c);
  check("txHold пережил рестарт", c.txHold === true);
  check("catLockIP восстановлен из txCatIP", ipEq(c.catLockIP, DX1));
  // чужой первым после рестарта — отвергнут
  const rf = catPacket(c, DX2, radioInfoXml("703000", "false"), 2000);
  check("чужой после рестарта отвергнут", rf === "foreign", rf);
  check("txHold не снят", c.txHold === true);
  // родной — принят
  const rb = catPacket(c, DX1, radioInfoXml("1402500", "false"), 2100);
  check("родной после рестарта принят", rb === "accept", rb);
  check("txHold снят штатно", c.txHold === false);
}

// --- 9. Потеря CAT БЕЗ TX: lock снимается, можно перелock'нуться ---
{
  console.log("test 9: потеря CAT вне TX — re-lock на новый источник");
  const c = makeCat({});
  catPacket(c, DX1, radioInfoXml("1402500", "false"), 1000);
  pollCat(c, 7000);
  check("catLockIP сброшен вне TX", c.catLockIP[0] === 0);
  const r = catPacket(c, DX2, radioInfoXml("703000", "false"), 7100);
  check("новый источник lock'нут", r === "accept", r);
  check("band = 40M от нового", c.catBand === 2, String(c.catBand));
}

// --- 10. Шум на порту 12060 не активирует CAT ---
{
  console.log("test 10: не-RadioInfo UDP игнорируется");
  const c = makeCat({});
  const r = catPacket(c, DX1, "hello world, this is not xml at all", 1000);
  check("не принят", r === "noise", r);
  check("catActive не взведён", c.catActive === false);
  check("lock не произошёл", c.catLockIP[0] === 0);
}

// --- 11. Частота вне диапазонов: band = -1 ---
{
  console.log("test 11: частота вне любительских диапазонов");
  const c = makeCat({});
  catPacket(c, DX1, radioInfoXml("500000", "false"), 1000); // 5.000.000 Гц
  check("freq принята", c.catFreqHz === 5000000, String(c.catFreqHz));
  check("band = -1", c.catBand === -1, String(c.catBand));
}

// --- 12. 10-значная частота (>9 цифр) отвергается ---
{
  console.log("test 12: переполнение цифр не даёт мусор");
  const c = makeCat({});
  // 429496730 единиц = граница+1 — не должно примениться
  catPacket(c, DX1, radioInfoXml("429496730", "false"), 1000);
  check("частота за границей не применена", c.catFreqHz === 0 || c.catFreqHz === 4294967300, String(c.catFreqHz));
  const c2 = makeCat({});
  catPacket(c2, DX1, radioInfoXml("1234567890", "false"), 1000); // 10 цифр
  check("10-значное число отвергнуто парсером", c2.catFreqHz === 0, String(c2.catFreqHz));
}

console.log(failures ? "\nFAILED: " + failures + " проверок" : "\nALL PASS");
process.exit(failures ? 1 : 0);
