// extract_js.js — извлекает встроенный в mega_web.ino JavaScript.
// Прошивка строит страницы вызовами c.print(...): строковые литералы
// идут в вывод как есть, вычисляемые выражения заменяются на "0"
// (для проверки синтаксиса значение не важно). Из собранного потока
// вырезаются блоки <script>...</script> в tests/out/js_N.js.
// Запуск: node tests/extract_js.js
"use strict";
const fs = require("fs");
const path = require("path");

const SKETCH = path.join(__dirname, "..", "firmware", "mega_web");
const OUT = path.join(__dirname, "out");

// Скетч разбит на вкладки: mega_web.ino первым, дальше по алфавиту —
// как в препроцессинге Arduino IDE. Порядок важен: склейка c.print
// должна идти в том же порядке, что и в прошивке.
function sketchSources() {
  const files = fs.readdirSync(SKETCH).filter(f => f.endsWith(".ino")).sort();
  files.sort((a, b) => (a === "mega_web.ino" ? -1 : b === "mega_web.ino" ? 1 : a < b ? -1 : a > b ? 1 : 0));
  return files.map(f => fs.readFileSync(path.join(SKETCH, f), "utf8")).join("\n");
}

function stripComments(src) {
  // Убирает // и /* */ комментарии, не трогая строковые литералы и char-литералы.
  let out = "";
  let i = 0;
  const n = src.length;
  while (i < n) {
    const ch = src[i];
    if (ch === '"') {
      let j = i + 1;
      while (j < n && src[j] !== '"') {
        if (src[j] === "\\") j++;
        j++;
      }
      out += src.slice(i, j + 1);
      i = j + 1;
    } else if (ch === "'") {
      let j = i + 1;
      while (j < n && src[j] !== "'") {
        if (src[j] === "\\") j++;
        j++;
      }
      out += src.slice(i, j + 1);
      i = j + 1;
    } else if (ch === "/" && src[i + 1] === "/") {
      while (i < n && src[i] !== "\n") i++;
    } else if (ch === "/" && src[i + 1] === "*") {
      i += 2;
      while (i < n && !(src[i] === "*" && src[i + 1] === "/")) i++;
      i += 2;
    } else {
      out += ch;
      i++;
    }
  }
  return out;
}

function unescapeC(s) {
  return s.replace(/\\(x[0-9a-fA-F]+|[0-7]{1,3}|.)/g, (m, g) => {
    if (g[0] === "x") return String.fromCharCode(parseInt(g.slice(1), 16));
    if (/^[0-7]/.test(g)) return String.fromCharCode(parseInt(g, 8));
    switch (g) {
      case "n": return "\n";
      case "r": return "\r";
      case "t": return "\t";
      case "0": return "\0";
      case "\\": return "\\";
      case '"': return '"';
      case "'": return "'";
      default: return g;
    }
  });
}

function parseStringLiteral(src, i) {
  // src[i] === '"'; возвращает {raw, end} — содержимое без кавычек.
  let j = i + 1;
  let raw = "";
  while (j < src.length && src[j] !== '"') {
    if (src[j] === "\\") {
      raw += src[j] + src[j + 1];
      j += 2;
    } else {
      raw += src[j];
      j++;
    }
  }
  return { raw, end: j + 1 };
}

function extractPrints(src) {
  // Идём по токенам; при встрече "c.print(" / "c.println(" разбираем
  // аргумент до закрывающей скобки: литералы склеиваем, прочее → "0".
  const out = [];
  let i = 0;
  const n = src.length;
  const re = /\bc\s*\.\s*print(ln)?\s*\(/g;
  let m;
  while ((m = re.exec(src)) !== null) {
    i = m.index + m[0].length;
    let depth = 1;
    let emitted = "";
    let hasExpr = false;
    while (i < n && depth > 0) {
      const ch = src[i];
      if (ch === '"') {
        // склейка соседних литералов: собираем подряд идущие
        let lit = "";
        while (i < n) {
          while (i < n && /\s/.test(src[i])) i++;
          if (src[i] !== '"') break;
          const p = parseStringLiteral(src, i);
          lit += p.raw;
          i = p.end;
        }
        emitted += unescapeC(lit);
        continue;
      }
      if (ch === "'") {
        // char-литерал: пропускаем целиком (внутри могут быть скобки),
        // это вычисляемый атом
        i++;
        while (i < n && src[i] !== "'") {
          if (src[i] === "\\") i++;
          i++;
        }
        hasExpr = true;
        i++;
        continue;
      }
      if (ch === "(") depth++;
      else if (ch === ")") {
        depth--;
        if (depth === 0) { i++; break; }
      } else if (!/\s/.test(ch)) {
        // идентификатор/число/вызов — не литерал; исключение — макрос F(),
        // он прозрачно оборачивает литерал(ы)
        if (/[A-Za-z0-9_]/.test(ch)) {
          let j = i;
          let id = "";
          while (j < n && /[A-Za-z0-9_]/.test(src[j])) id += src[j++];
          if (id === "F" && /\s*\(/.test(src.slice(j, j + 8))) {
            i = j; // скобку F( обработает общий цикл
            continue;
          }
          if (id) { hasExpr = true; i = j; continue; }
          hasExpr = true;
        }
      }
      i++;
    }
    if (hasExpr) {
      // выражение: литералы внутри F() могли частично попасть в emitted,
      // но смешанный аргумент в прошивке не используется — весь аргумент
      // считаем вычисляемым
      if (emitted.length === 0) out.push("0");
      else out.push(emitted); // редкий случай, оставляем как есть
    } else {
      out.push(emitted);
    }
  }
  return out;
}

function main() {
  const src = stripComments(sketchSources());
  const parts = extractPrints(src);
  const blob = parts.join("");
  fs.mkdirSync(OUT, { recursive: true });
  fs.writeFileSync(path.join(OUT, "blob.html"), blob);

  const scripts = [];
  const re = /<script>([\s\S]*?)<\/script>/g;
  let m;
  while ((m = re.exec(blob)) !== null) scripts.push(m[1]);

  let fail = 0;
  scripts.forEach((s, idx) => {
    const f = path.join(OUT, "js_" + idx + ".js");
    fs.writeFileSync(f, s);
    console.log("script#" + idx + ": " + s.length + " chars -> " + f);
  });
  console.log("scripts found: " + scripts.length);
  if (!scripts.length) { console.error("FAIL: ни одного <script>"); process.exit(1); }
}
if (require.main === module) main();
module.exports = { stripComments, extractPrints, sketchSources };
