// ui_smoke.js — smoke-тест главной страницы: извлечённый js_0.js гоняется
// на DOM-моке с репрезентативными состояниями /api/state.
// Проверяет: отсутствие исключений в U(j) и осмысленные классы/тексты
// для ключевых сценариев (RX, TX, потеря CAT, конфликт, ожидание, мультибанд).
"use strict";
const fs = require("fs");
const path = require("path");
const vm = require("vm");

const jsFile = path.join(__dirname, "out", "js_0.js");
if (!fs.existsSync(jsFile)) {
  console.error("FAIL: сначала запустите node tests/extract_js.js");
  process.exit(1);
}

// ---------- DOM-мок ----------
function makeEl(id) {
  const classes = new Set();
  return {
    id: id,
    className: "",
    textContent: "",
    innerHTML: "",
    disabled: false,
    style: {},
    attrs: {},
    classList: {
      toggle(c, v) {
        if (v === undefined) v = !classes.has(c);
        if (v) classes.add(c); else classes.delete(c);
      },
      contains(c) { return classes.has(c); },
      add(c) { classes.add(c); },
      remove(c) { classes.delete(c); }
    },
    _classes: classes,
    getAttribute(k) { return this.attrs[k] === undefined ? null : this.attrs[k]; },
    setAttribute(k, v) { this.attrs[k] = String(v); }
  };
}

const els = {};
const portBtns = [];
// 4 кнопки портов: у двух data-mb=1 (мультибанд-захват), у двух 0
for (let i = 0; i < 4; i++) {
  const b = makeEl("pb" + i);
  b.attrs["data-mb"] = i < 2 ? "1" : "0";
  portBtns.push(b);
}

const bodyEl = makeEl("body");
const documentMock = {
  body: bodyEl,
  getElementById(id) {
    if (!els[id]) els[id] = makeEl(id);
    return els[id];
  },
  querySelectorAll(sel) {
    if (sel === ".portbtn") return portBtns;
    return [];
  }
};

const sandbox = {
  document: documentMock,
  location: { reload() { sandbox._reloaded = true; } },
  fetch() { return new Promise(() => {}); }, // зависший fetch — polling не уходит дальше
  AbortController: function () { this.signal = {}; this.abort = function () {}; },
  setTimeout() { return 0; },
  clearTimeout() {},
  confirm() { return false; },
  alert() {},
  console
};
vm.createContext(sandbox);

// Подменяем начальное состояние I: extraction ставит 0 вместо JSON —
// вырезаем финальный "U(I);setTimeout(P,1000);" и гоняем U вручную.
let src = fs.readFileSync(jsFile, "utf8");
src = src.replace(/U\(I\);\s*setTimeout\(P,1000\);\s*$/, "");
vm.runInContext(src, sandbox);
const U = vm.runInContext("U", sandbox);
// N извлекается как [0] — имена диапазонов печатаются циклом, не литералами.
// Подменяем реальными значениями (порядок как в BAND_NAMES прошивки).
vm.runInContext("N.length=0;N.push('160M','80M','40M','20M','15M','10M')", sandbox);
// PN (имя роли пира) — server-side dynamic, в extraction пустая строка.
// Подменяем типичным значением: наша роль RUN → пир MULT.
vm.runInContext("PN='MULT'", sandbox);

// data-mb=1 на кнопке = порт заблокирован мультибандом на момент рендера
// страницы; живой U(j) держит такие порты disabled до перезагрузки.

// ---------- Сценарии ----------
let failures = 0;
function check(name, cond, detail) {
  if (cond) console.log("  ok: " + name);
  else { failures++; console.error("  FAIL: " + name + (detail ? " — " + detail : "")); }
}
function run(name, st, fn) {
  console.log("scenario: " + name);
  try {
    U(st);
    fn();
  } catch (e) {
    failures++;
    console.error("  FAIL: исключение " + e.message);
  }
}

const base = {
  band: 3, port: 1, ab: 3, ap: 1, blk: 0, hw: 1, cb: -1,
  ca: 1, cf: 14025000, cd: 0, txh: 0, ms: 0
};

run("RX на 20M, CAT жив", base, () => {
  check("trxState = RX", els.trxState.textContent === "RX", els.trxState.textContent);
  check("bandVal = 20M", els.bandVal.textContent === "20M", els.bandVal.textContent);
  check("bandSub HW BAND SIGNAL", els.bandSub.textContent === "HW BAND SIGNAL", els.bandSub.textContent);
  check("freq отформатирована 14.025.000", els.freqVal.textContent === "14.025.000", els.freqVal.textContent);
  check("catPill ok", els.catPill.className === "pill ok", els.catPill.className);
  check("свободные порты разблокированы", portBtns.filter(b => b.attrs["data-mb"] === "0").every(b => !b.disabled));
  check("mb-порты остаются disabled", portBtns.filter(b => b.attrs["data-mb"] === "1").every(b => b.disabled));
});

run("TX с живым CAT", Object.assign({}, base, { txh: 1 }), () => {
  check("trxState = TX", els.trxState.textContent === "TX");
  check("trxSub про блокировку", /заблокировано/.test(els.trxSub.textContent), els.trxSub.textContent);
  check("все порты disabled", portBtns.every(b => b.disabled));
  check("txcat скрыт (CAT жив)", els.txcat.style.display === "none", els.txcat.style.display);
});

run("TX + CAT потерян", Object.assign({}, base, { txh: 1, ca: 0, cf: 0 }), () => {
  check("txcat показан", els.txcat.style.display === "block", els.txcat.style.display);
  check("trxSub про потерю CAT", /CAT потерян/.test(els.trxSub.textContent), els.trxSub.textContent);
  check("catPill off", els.catPill.className === "pill off", els.catPill.className);
});

run("Нет CAT вовсе", Object.assign({}, base, { ca: 0, cf: 0 }), () => {
  check("trxState = —", els.trxState.textContent === "—", els.trxState.textContent);
  check("trxSub нет данных", /нет данных/.test(els.trxSub.textContent));
  check("freqVal = —", els.freqVal.textContent === "—");
  check("freqSub нет данных", /нет данных/.test(els.freqSub.textContent));
});

run("band != ab: запрошен 15M, применён 20M", Object.assign({}, base, { band: 4, port: 2 }), () => {
  check("bandVal = применённый 20M", els.bandVal.textContent === "20M", els.bandVal.textContent);
  check("bandSub «запрошен 15M P3»", els.bandSub.textContent === "запрошен 15M P3", els.bandSub.textContent);
  check("bandCard warn", /warn/.test(els.bandCard.className), els.bandCard.className);
});

run("blk=2 TX-ожидание переключения", Object.assign({}, base, { ab: -1, ap: -1, blk: 2, txh: 1 }), () => {
  check("bandVal = запрошенный 20M", els.bandVal.textContent === "20M", els.bandVal.textContent);
  check("bandSub про TX", /TX/.test(els.bandSub.textContent), els.bandSub.textContent);
  check("все порты disabled", portBtns.every(b => b.disabled));
});

run("blk=3 диапазон занят MULT", Object.assign({}, base, { ab: -1, ap: -1, blk: 3 }), () => {
  check("bandSub «занят MULT»", els.bandSub.textContent === "диапазон занят MULT", els.bandSub.textContent);
});

run("blk=4 мультибанд-захват", Object.assign({}, base, { ab: -1, ap: -1, blk: 4 }), () => {
  check("bandSub про антенну", /антенна занята/.test(els.bandSub.textContent), els.bandSub.textContent);
  // blk=4 не глушит все порты: свободные (data-mb=0) остаются доступны —
  // оператор может выбрать другую антенну; захваченные держат disabled
  check("свободные порты доступны", portBtns.filter(b => b.attrs["data-mb"] === "0").every(b => !b.disabled));
  check("захваченные порты disabled", portBtns.filter(b => b.attrs["data-mb"] === "1").every(b => b.disabled));
});

run("blk=5 ожидание второй станции", Object.assign({}, base, { ab: -1, ap: -1, blk: 5 }), () => {
  check("bandSub ожидание", /ожидание/.test(els.bandSub.textContent), els.bandSub.textContent);
  check("все порты disabled", portBtns.every(b => b.disabled));
});

run("blk=6 тест реле", Object.assign({}, base, { ab: -1, ap: -1, blk: 6 }), () => {
  check("bandSub тест реле", /тест реле/.test(els.bandSub.textContent), els.bandSub.textContent);
  check("все порты disabled", portBtns.every(b => b.disabled));
});

run("Нет диапазона вообще", { band: -1, port: -1, ab: -1, ap: -1, blk: 0, hw: 0, cb: -1, ca: 0, cf: 0, cd: 0, txh: 0, ms: 0 }, () => {
  check("bandVal = —", els.bandVal.textContent === "—", els.bandVal.textContent);
  check("bandSub нет сигнала", /нет сигнала/.test(els.bandSub.textContent), els.bandSub.textContent);
  check("свободные порты доступны (blk=0)", portBtns.filter(b => b.attrs["data-mb"] === "0").every(b => !b.disabled));
});

run("HW≠CAT: ms=1", Object.assign({}, base, { ms: 1 }), () => {
  check("catPill warn", els.catPill.className === "pill warn", els.catPill.className);
  check("catPill текст ≠", /≠/.test(els.catPill.textContent), els.catPill.textContent);
});

run("holdBand: нет источников, остаётся последний", Object.assign({}, base, { hw: 0, cb: -1 }), () => {
  check("bandSub про последний", /остаётся последний/.test(els.bandSub.textContent), els.bandSub.textContent);
  check("bandCard warn", /warn/.test(els.bandCard.className), els.bandCard.className);
});

run("CAT-источник диапазона", Object.assign({}, base, { hw: 0, cb: 3 }), () => {
  check("bandSub по частоте DXLog", /DXLog/.test(els.bandSub.textContent), els.bandSub.textContent);
});

run("Частота 1.8М с ведущими нулями-разделителями", Object.assign({}, base, { cf: 1823000 }), () => {
  check("freq 1.823.000", els.freqVal.textContent === "1.823.000", els.freqVal.textContent);
});

console.log(failures ? "\nFAILED: " + failures + " проверок" : "\nALL PASS");
process.exit(failures ? 1 : 0);
