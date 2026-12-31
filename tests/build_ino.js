// build_ino.js — syntax-проверка скетча mega_web компилятором avr-g++.
// Имитирует препроцессинг Arduino IDE для multi-.ino скетча:
//   1) mega_web.ino первым, остальные .ino — в алфавитном порядке;
//   2) склейка в один translation unit с #include <Arduino.h> сверху;
//   3) автопрототипы функций верхнего уровня — после блока #include
//      (IDE вставляет их туда же; пользовательские типы в сигнатурах
//      у нас не используются — см. комментарий у RlSlot в прошивке).
// Запуск: node tests/build_ino.js   (exit 0 — компиляция чистая)
"use strict";
const fs = require("fs");
const path = require("path");
const os = require("os");
const { execFileSync } = require("child_process");

const SKETCH = path.join(__dirname, "..", "firmware", "mega_web");
const OUT = path.join(__dirname, "out");

// ---------- поиск тулчейна/путей ----------
function firstDir(p) {
  if (!fs.existsSync(p)) return null;
  const d = fs.readdirSync(p, { withFileTypes: true })
    .filter(e => e.isDirectory()).map(e => e.name).sort();
  return d.length ? path.join(p, d[d.length - 1]) : null; // последняя версия
}
const A15 = path.join(os.homedir(), "AppData", "Local", "Arduino15");
const gccRoot = firstDir(path.join(A15, "packages", "arduino", "tools", "avr-gcc"));
const hwRoot = firstDir(path.join(A15, "packages", "arduino", "hardware", "avr"));
if (!gccRoot || !hwRoot) {
  console.error("FAIL: не найден avr-gcc/avr-core в " + A15);
  process.exit(1);
}
const GXX = path.join(gccRoot, "bin", "avr-g++.exe");
const LIBS = path.join(os.homedir(), "Documents", "Arduino", "libraries");

const incs = [
  path.join(hwRoot, "cores", "arduino"),
  path.join(hwRoot, "variants", "mega"),
];
// библиотеки ядра (EEPROM/SPI/Wire) — include и корня, и /src (разные раскладки)
for (const l of ["EEPROM", "SPI", "Wire"]) {
  const base = path.join(hwRoot, "libraries", l);
  incs.push(base, path.join(base, "src"));
}
incs.push(path.join(LIBS, "Ethernet", "src"));
incs.push(path.join(LIBS, "Arduino-LiquidCrystal-I2C-library-master"));
for (const p of incs) {
  if (!fs.existsSync(p)) {
    console.error("FAIL: нет include-пути " + p);
    process.exit(1);
  }
}
if (!fs.existsSync(GXX)) {
  console.error("FAIL: нет " + GXX);
  process.exit(1);
}

// ---------- склейка .ino ----------
function sketchFiles() {
  const all = fs.readdirSync(SKETCH).filter(f => f.endsWith(".ino")).sort();
  all.sort((a, b) => (a === "mega_web.ino" ? -1 : b === "mega_web.ino" ? 1 : a < b ? -1 : a > b ? 1 : 0));
  return all;
}
const files = sketchFiles();
const chunks = files.map(f => ({
  name: f,
  src: fs.readFileSync(path.join(SKETCH, f), "utf8")
}));
let combined = "#include <Arduino.h>\n";
for (const ch of chunks) combined += "\n// ---- " + ch.name + " ----\n" + ch.src;

// ---------- автопрототипы ----------
// Функция верхнего уровня в этом скетче: ровно 4 пробела отступа, сигнатура
// может занимать несколько строк, заканчивается ')...{'. Методы классов
// (6+ пробелов), управляющие конструкции и макросы сюда не попадают.
function extractPrototypes(src) {
  const lines = src.split("\n");
  const protos = [];
  const skip = /^(if|for|while|switch|return|sizeof|ISR|else|do|case)\b/;
  for (let i = 0; i < lines.length; i++) {
    const ln = lines[i];
    if (!/^    [A-Za-z_]/.test(ln)) continue;      // ровно 4 пробела + буква
    if (/^    \s*(\/\/|#|\/\*)/.test(ln)) continue;
    let sig = "";
    let j = i;
    let depth = 0;
    let ok = false;
    // накапливаем логическую строку до закрывающей ')' + '{'
    while (j < lines.length && j < i + 6) {
      const t = lines[j].replace(/\s+$/, "");
      sig += (sig ? " " : "") + t.trim();
      for (const c of t) {
        if (c === "(") depth++;
        else if (c === ")") depth--;
      }
      if (depth <= 0 && sig.includes("(") && /\{\s*$/.test(t) && !/=\s*[^;]*$/.test(t.replace(/\{\s*$/, "")) ) {
        ok = /\)\s*(const\s*)?(override\s*)?\{\s*$/.test(t) || /\)\s*:\s*[^{]*\{\s*$/.test(t);
        if (ok || /\)\s*\{\s*$/.test(t)) { ok = true; }
        break;
      }
      if (depth <= 0 && sig.includes("(")) break;   // ')' есть, а '{' нет — не определение
      j++;
    }
    if (!ok) continue;
    sig = sig.replace(/\{\s*$/, "").trim();
    const m = sig.match(/([A-Za-z_]\w*)\s*\(/);
    if (!m) continue;
    const nameStart = sig.indexOf(m[0]);
    const head = sig.slice(0, nameStart);
    if (skip.test(head.trim()) || skip.test(m[1])) continue;
    if (!/^[\w\s:<>,*&~]*$/.test(head)) continue;    // мусор — не сигнатура
    // тело должно начинаться на этой же строке; иначе это вызов/объявление
    protos.push(sig + ";");
    i = j;                                           // не пересматривать строки сигнатуры
  }
  // дедупликация (перегрузок нет, но мало ли)
  return [...new Set(protos)];
}

// точка вставки — после последнего #include в начале mega_web.ino
const mainSrc = chunks[0].src.split("\n");
let insLine = 0;
for (let i = 0; i < Math.min(mainSrc.length, 120); i++)
  if (/^\s*#include/.test(mainSrc[i])) insLine = i;

const protos = extractPrototypes(combined);
if (protos.length < 30) {
  console.error("FAIL: прототипов подозрительно мало (" + protos.length + ") — парсер сломан?");
  process.exit(1);
}

// собираем заново с прототипами после include-блока главного файла
let out = "#include <Arduino.h>\n";
const headLines = mainSrc.slice(0, insLine + 1);
const tailMain = mainSrc.slice(insLine + 1);
out += "\n// ---- mega_web.ino ----\n" + headLines.join("\n") + "\n\n";
out += "// ---- автопрототипы (имитация препроцессинга IDE) ----\n" + protos.join("\n") + "\n\n";
out += tailMain.join("\n");
for (const ch of chunks.slice(1)) out += "\n// ---- " + ch.name + " ----\n" + ch.src;

fs.mkdirSync(OUT, { recursive: true });
const cpp = path.join(OUT, "combined.cpp");
fs.writeFileSync(cpp, out);

// ---------- компиляция ----------
const args = [
  "-fsyntax-only", "-w", "-std=gnu++11", "-fpermissive",
  "-fno-exceptions", "-ffunction-sections", "-fdata-sections",
  "-fno-threadsafe-statics", "-mmcu=atmega2560",
  "-DF_CPU=16000000L", "-DARDUINO=10808", "-DARDUINO_AVR_MEGA2560",
  "-DARDUINO_ARCH_AVR",
  ...incs.map(p => "-I" + p),
  cpp
];
try {
  execFileSync(GXX, args, { encoding: "utf8", stdio: "pipe" });
  console.log("avr-g++ syntax: OK  (" + files.length + " .ino, " + protos.length + " прототипов)");
  for (const f of files) console.log("  + " + f);
} catch (e) {
  process.stdout.write((e.stdout || "") + (e.stderr || ""));
  console.error("avr-g++ syntax: FAIL (exit " + e.status + ")");
  process.exit(1);
}
