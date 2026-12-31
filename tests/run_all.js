// run_all.js — прогон всех host-проверок mega_web v8.1.
// Запуск: node tests/run_all.js  (exit 0 только если всё зелёное)
"use strict";
const { execFileSync } = require("child_process");
const path = require("path");

const steps = [
  ["avr-g++ syntax (склейка .ino + автопрототипы)", "build_ino.js"],
  ["extract_js + node --check", "extract_js.js"],
  ["UI smoke главной", "ui_smoke.js"],
  ["модель арбитража", "arbitration_sim.js"],
  ["CAT source model", "cat_model.js"],
  ["JSON-буферы", "json_sizes.js"]
];

let fail = 0;
for (const [name, file] of steps) {
  console.log("\n### " + name + " (" + file + ")");
  try {
    const out = execFileSync(process.execPath, [path.join(__dirname, file)], { encoding: "utf8" });
    process.stdout.write(out.replace(/^/gm, "  ").split("\n").filter(l => !/^\s*scenario|^\s*test \d|^\s*===/.test(l) || true).join("\n"));
    if (!/ALL PASS|БУФЕРЫ ДОСТАТОЧНЫ|scripts found|syntax: OK/.test(out)) {
      console.error("  !! неожиданное завершение без ALL PASS");
      fail++;
    }
  } catch (e) {
    process.stdout.write((e.stdout || "") + (e.stderr || ""));
    console.error("  !! FAIL (exit " + e.status + ")");
    fail++;
  }
}

// node --check извлечённых скриптов
const fs = require("fs");
const outDir = path.join(__dirname, "out");
if (fs.existsSync(outDir)) {
  for (const f of fs.readdirSync(outDir).filter(f => /^js_\d+\.js$/.test(f))) {
    try {
      execFileSync(process.execPath, ["--check", path.join(outDir, f)]);
      console.log("  node --check " + f + ": ok");
    } catch (e) {
      console.error("  node --check " + f + ": FAIL");
      fail++;
    }
  }
}

console.log(fail ? "\n=== ЕСТЬ ПАДЕНИЯ: " + fail : "\n=== ВСЕ ПРОВЕРКИ ЗЕЛЁНЫЕ");
process.exit(fail ? 1 : 0);
