// json_sizes.js — расчёт худшего размера JSON-ответов mega_web v8.1.
// Сравнивает с фактическими буферами: state[300]/ub[300] (buildState),
// out[380] (doubleState), buf[192] (debugLogJson кусками).
// Запуск: node tests/json_sizes.js
"use strict";

// Имитация snprintf: подстановка строк и подсчёт итоговой длины (без NUL).
function fmtlen(format, args) {
  let out = "";
  let ai = 0;
  for (let i = 0; i < format.length; i++) {
    if (format[i] !== "%") { out += format[i]; continue; }
    const spec = format[++i];
    const a = args[ai++];
    if (spec === "s") out += a;
    else out += String(a); // %d %u %lu — десятичное представление
  }
  return out;
}

// ---------- Худшие значения типов ----------
// int8 %d: знак + цифра = 2 знака (band/port/peer/pport/cb/ab/ap)
const I8 = "-1";
const D1 = "1";            // флаги 0/1
const U8 = "255";          // uint8 %u — 3 знака (hs/netr/ver/cd/cip/miss...)
const U16 = "65535";       // uint16 %u — 5 знаков (rst)
const UP = "4294967";      // millis()/1000 max — 7 знаков
const U32MS = "4294967295";// uint32 миллисекунды — 10 знаков
const CF = "4294967290";   // catFreqHz max = 429496729 единиц × 10 — 10 знаков
const SK8 = "ffffffffffffffff"; // 8 сокетов × 2 hex = 16 знаков (non-W5100 fallback)
const SK4 = "ffffffff";         // W5100: 4 сокета = 8 знаков
const HANG = "SETUP";      // максимум из STAGE_NAMES — 5 знаков
const FW = "8.10";         // запас на двузначный минор — 4 знака
const BLK = "7";           // enum 0..7 — 1 знак по построению

// ---------- buildState ----------
const FMT_STATE = '{"band":%d,"port":%d,"peer":%d,"pport":%d,"pa":%d,"hears":%d,"hw":%d,"hs":%d,"sk":"%s","up":%lu,"rst":%u,"hang":"%s","netr":%u,"ver":%u,"fw":"%s","ca":%d,"cb":%d,"cf":%lu,"cd":%u,"txh":%d,"ms":%d,"ab":%d,"ap":%d,"blk":%u}';

function stateLen(sk) {
  return fmtlen(FMT_STATE, [
    I8, I8, I8, I8,      // band port peer pport
    D1, D1, D1, U8,      // pa hears hw hs
    sk, UP, U16, HANG,   // sk up rst hang
    U8, U8, FW,          // netr ver fw
    D1, I8, CF, U8,      // ca cb cf cd
    D1, D1, I8, I8, U8   // txh ms ab ap blk (blk как тип uint8 — 3 знака потолок)
  ]).length;
}

// blk по построению 0..7 — 1 знак; но считаем и типовой потолок
function stateLenRealBlk(sk) {
  return fmtlen(FMT_STATE, [
    I8, I8, I8, I8, D1, D1, D1, U8,
    sk, UP, U16, HANG, U8, U8, FW,
    D1, I8, CF, U8, D1, D1, I8, I8, BLK
  ]).length;
}

console.log("=== Худшие размеры JSON v8.1 ===");
const stW = stateLen(SK8), stW4 = stateLen(SK4);
const stR = stateLenRealBlk(SK8), stR4 = stateLenRealBlk(SK4);
console.log("buildState:");
console.log("  типовой потолок (8 sock): " + stW + " + NUL = " + (stW + 1) + " vs buf 300 → запас " + (300 - stW - 1));
console.log("  типовой потолок (4 sock): " + stW4 + " + NUL = " + (stW4 + 1) + " → запас " + (300 - stW4 - 1));
console.log("  реальный blk≤7  (8 sock): " + stR + " → запас " + (300 - stR - 1));
console.log("  реальный blk≤7  (4 sock): " + stR4 + " → запас " + (300 - stR4 - 1));

// ---------- doubleState: {"us":<state>,"peer":{"band":%d,"port":%d,"ok":%s}}} ----------
const FMT_DOUBLE = '{"us":%s,"peer":{"band":%d,"port":%d,"ok":%s}}}';
function doubleLen(inner) {
  return fmtlen(FMT_DOUBLE, ["x".repeat(inner), I8, I8, "false"]).length;
}
const dW = doubleLen(stW), dR4 = doubleLen(stR4);
console.log("doubleState (внутри типовой худший state):");
console.log("  " + dW + " + NUL = " + (dW + 1) + " vs buf 380 → запас " + (380 - dW - 1));
console.log("doubleState (реальный blk, 4 sock):");
console.log("  " + dR4 + " → запас " + (380 - dR4 - 1));

// ---------- debugLogJson header ----------
const FMT_DBGH = '{"up":%lu,"rst":%u,"netr":%u,"sk":"%s","pa":%d,' +
                 '"miss":%u,"tx":%lu,"rx":%lu,"cf":%lu,"txh":%d,' +
                 '"cip":%u,"cd":%u,"ev":[';
function dbgHeadLen(sk) {
  return fmtlen(FMT_DBGH, [
    UP, U16, U8, sk, D1,
    U8,           // udpMiss — uint8 → 3 знака
    UP, UP,       // tx/rx секунды — те же 7 знаков
    CF, D1, U8, U8
  ]).length;
}
const dh8 = dbgHeadLen(SK8), dh4 = dbgHeadLen(SK4);
console.log("debugLogJson header:");
console.log("  (8 sock): " + dh8 + " + NUL = " + (dh8 + 1) + " vs buf 192 → запас " + (192 - dh8 - 1));
console.log("  (4 sock): " + dh4 + " → запас " + (192 - dh4 - 1));

// ---------- debugLogJson event entry ----------
// "%s[%u,%lu,\"%c\",%d,%d]" — seq u16(5), t u32 ms(10), tag(1), a/b int8(-128=4)
const evMax = 1 + 1 + 5 + 1 + 10 + 1 + 1 + 1 + 1 + 1 + 4 + 1 + 4 + 1;
console.log("debugLogJson event: max " + evMax + " + NUL vs buf 192 → запас " + (192 - evMax - 1));

// ---------- вердикт ----------
let failures = 0;
function verdict(name, need, buf) {
  const ok = need + 1 <= buf;
  console.log((ok ? "PASS" : "FAIL") + ": " + name + " — худшее " + need + " + NUL vs буфер " + buf +
    (ok ? " (запас " + (buf - need - 1) + ")" : " — НЕ ХВАТАЕТ " + (need + 1 - buf)));
  if (!ok) failures++;
}
verdict("buildState → state[300] (типовой потолок)", stW, 300);
verdict("buildState → ub[300] (типовой потолок)", stW, 300);
verdict("doubleState → out[380] (типовой потолок)", dW, 380);
verdict("debugLogJson header → buf[192]", dh8, 192);
verdict("debugLogJson event → buf[192]", evMax, 192);

console.log(failures ? "\nFAILURES: " + failures : "\nБУФЕРЫ ДОСТАТОЧНЫ — увеличение не требуется");
process.exit(failures ? 1 : 0);
