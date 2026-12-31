// arbitration_sim.js — сценарии поверх arbitration_model.js.
// Сеть: очередь UDP-пакетов с задержкой; потери/асимметрия — по сценарию.
// Проверки: сходимость, отсутствие одновременного удержания группы обеими,
// иерархия держу>заявляю, консервативность офлайн-заявки, peerGone.
"use strict";
const M = require("./arbitration_model.js");
const { BLK } = M;

let failures = 0;
function check(name, cond, detail) {
  if (cond) console.log("  ok: " + name);
  else { failures++; console.error("  FAIL: " + name + (detail ? " — " + detail : "")); }
}

// ---------- Симуляция ----------
// ticks: длительность симуляции в мс. loop итерация = 10 мс.
function simulate(cfg) {
  const TICK = 10;
  const net = Object.assign({ delay: 5, lossAtoB: 0, lossBtoA: 0, disableAtoB: 0, disableBtoA: 0 }, cfg.net || {});
  const A = cfg.A, B = cfg.B;
  A.bootTime = cfg.bootA || 0; B.bootTime = cfg.bootB || 0;
  A.bootGraceUntil = A.bootTime + M.BOOT_GRACE_MS;
  B.bootGraceUntil = B.bootTime + M.BOOT_GRACE_MS;
  A.lastPeerTx = A.bootTime; B.lastPeerTx = B.bootTime;
  // детерминированный «случайный» генератор для потерь
  let rngState = cfg.seed || 12345;
  function rnd() { rngState = (rngState * 1103515245 + 12345) & 0x7FFFFFFF; return rngState / 0x7FFFFFFF; }

  const queue = []; // {at, to:'A'|'B', bytes}
  const events = [];
  const states = []; // снимок каждые 100мс для инвариантов

  function boardLoop(b, peerIP, isA, now) {
    if (now < b.bootTime) return;
    // приём пакетов — FIFO: старые первыми, свежие перезаписывают (как в прошивке)
    const wasAlive = b.peerAlive;
    const rest = [];
    for (let i = 0; i < queue.length; i++) {
      const q = queue[i];
      if (q.at <= now && (q.to === "A") === isA) M.peerReceiveOne(b, q, now);
      else rest.push(q);
    }
    queue.length = 0;
    for (const q of rest) queue.push(q);
    // pollPeerRx: пир появился → ответить сразу, не ждать периода
    if (!wasAlive && b.peerAlive) b.peerTxNow = true;
    // потеря пира
    if (b.peerAlive && now - b.lastPeerRx > M.PEER_LOST_MS) {
      b.peerAlive = false;
      b.peerHearsUs = false;
    }
    M.syncRelays(b, peerIP, now, events);
    // peerSend
    const every = b.peerAlive ? M.PEER_SEND_MS : M.PEER_SEND_OFF_MS;
    if ((b.peerTxNow || now - b.lastPeerTx >= every) && now >= b.bootTime) {
      b.peerTxNow = false;
      b.lastPeerTx = now;
      const bytes = M.peerSendBytes(b);
      const dirLoss = isA ? net.lossAtoB : net.lossBtoA;
      const dirOff = isA ? net.disableAtoB : net.disableBtoA;
      if (!dirOff && rnd() >= dirLoss) {
        queue.push({ at: now + net.delay, to: isA ? "B" : "A", bytes });
      }
    }
  }

  for (let now = 0; now <= cfg.ms; now += TICK) {
    if (cfg.at) for (const ev of cfg.at) {
      if (ev.t === now) ev.fn({ A, B, net });
    }
    boardLoop(A, B.ip, true, now);
    boardLoop(B, A.ip, false, now);
    if (now % 100 === 0) {
      states.push({
        t: now,
        aAb: A.appliedBand, aAp: A.appliedPort, aHeld: M.mbHeld(A),
        bAb: B.appliedBand, bAp: B.appliedPort, bHeld: M.mbHeld(B),
        aBlk: A.curBand >= 0 ? M.blockReason(A, B.ip, now) : -1,
        bBlk: B.curBand >= 0 ? M.blockReason(B, A.ip, now) : -1,
        aAlive: A.peerAlive, bAlive: B.peerAlive
      });
    }
  }
  return { A, B, events, states };
}

// Инвариант: никогда обе платы не держат одну mb-группу одновременно,
// кроме краткой гонки, которая должна рассасываться.
function maxDoubleHoldMs(states) {
  let worst = 0, cur = 0;
  for (const s of states) {
    const clash = (s.aHeld & s.bHeld) !== 0 ||
      (s.aAb >= 0 && s.aAb === s.bAb);
    if (clash) { cur += 100; worst = Math.max(worst, cur); }
    else cur = 0;
  }
  return worst;
}
function endState(states) { return states[states.length - 1]; }

function ipA() { return [192, 168, 1, 10]; }  // младший — выигрывает tie-break
function ipB() { return [192, 168, 1, 20]; }  // больший — уступает
function ports() { return [0, 0, 0, 0, 0, 0]; }

console.log("=== Модель арбитража v8.1 ===");

// --- 1. Холодный старт: обе заявляют группу G0 (A: 20M/P1, B: 40M/P1) ---
{
  console.log("scenario 1: cold boot, обе хотят G0");
  const r = simulate({
    ms: 12000,
    A: M.makeBoard(ipA(), 3, ports()),  // 20M, порт 1 → G0
    B: M.makeBoard(ipB(), 2, ports())   // 40M, порт 1 → G0
  });
  const e = endState(r.states);
  check("группу держит только младший IP (A)", e.aHeld !== 0 && e.bHeld === 0,
    "aHeld=" + e.aHeld + " bHeld=" + e.bHeld);
  check("B применён в никуда (отпустил)", e.bAb === -1, "bAb=" + e.bAb);
  check("нет постоянного double-hold", maxDoubleHoldMs(r.states) <= 1000,
    maxDoubleHoldMs(r.states) + "ms");
}

// --- 2. Холодный старт наоборот: младший IP у B ---
{
  console.log("scenario 2: cold boot, младший IP у B");
  const r = simulate({
    ms: 12000,
    A: M.makeBoard(ipB(), 3, ports()),
    B: M.makeBoard(ipA(), 2, ports())
  });
  const e = endState(r.states);
  check("группу держит младший (теперь B)", e.bHeld !== 0 && e.aHeld === 0,
    "aHeld=" + e.aHeld + " bHeld=" + e.bHeld);
}

// --- 3. Разные группы — конфликта нет, обе применяются ---
{
  console.log("scenario 3: разные антенны, нет конфликта");
  const pm = ports(); pm[3] = 0; // A 20M/P1(G0)
  const pm2 = ports(); pm2[1] = 2; // B 80M/P3 — не в группах
  const r = simulate({
    ms: 8000,
    A: M.makeBoard(ipA(), 3, pm),
    B: M.makeBoard(ipB(), 1, pm2)
  });
  const e = endState(r.states);
  check("A применена на 20M", e.aAb === 3, "aAb=" + e.aAb);
  check("B применена на 80M", e.bAb === 1, "bAb=" + e.bAb);
  check("double-hold отсутствует", maxDoubleHoldMs(r.states) === 0);
}

// --- 4. Держу > заявляю: B держит G0, A включается и заявляет G0 ---
{
  console.log("scenario 4: B держит G0, A включается позже");
  const r = simulate({
    ms: 14000,
    bootA: 6000,   // A включается, когда B уже держит
    A: M.makeBoard(ipA(), 3, ports()),
    B: M.makeBoard(ipB(), 2, ports())
  });
  const e = endState(r.states);
  check("B продолжает держать", e.bHeld !== 0, "bHeld=" + e.bHeld);
  check("A не захватила", e.aHeld === 0, "aHeld=" + e.aHeld);
}

// --- 5. Оба заявляют один ДИАПАЗОН (band conflict), tie-break ---
{
  console.log("scenario 5: обе на 20M, deadlock cold boot");
  const r = simulate({
    ms: 12000,
    A: M.makeBoard(ipA(), 3, ports()),
    B: M.makeBoard(ipB(), 3, ports())
  });
  const e = endState(r.states);
  const winnerA = e.aAb === 3 && e.bAb === -1;
  const winnerB = e.bAb === 3 && e.aAb === -1;
  check("ровно одна применена на 20M", (winnerA || winnerB) && !(winnerA && winnerB),
    "aAb=" + e.aAb + " bAb=" + e.bAb);
  check("победил младший IP (A)", winnerA, "aAb=" + e.aAb + " bAb=" + e.bAb);
  check("нет постоянного double-apply на диапазоне", maxDoubleHoldMs(r.states) <= 1000,
    maxDoubleHoldMs(r.states) + "ms");
}

// --- 6. Пир пропал молча: липкая блокировка держит ---
// B загружается первой и держит G0; A позже — заблокирована. Линк умирает.
{
  console.log("scenario 6: B держит G0 и замолчал, A заявляет G0");
  const r = simulate({
    ms: 22000,
    bootA: 3000, bootB: 0,
    A: M.makeBoard(ipA(), 3, ports()),
    B: M.makeBoard(ipB(), 2, ports()),
    at: [
      { t: 9000, fn: ({ net }) => { net.disableAtoB = 1; net.disableBtoA = 1; } }
    ]
  });
  const e = endState(r.states);
  check("до тишины A не захватывала", r.states.filter(s => s.t < 9000).every(s => s.aHeld === 0),
    "");
  check("A не захватила группу молчащего пира", e.aHeld === 0, "aHeld=" + e.aHeld);
  check("B продолжает держать", e.bHeld !== 0, "bHeld=" + e.bHeld);
}

// --- 7. peerGone: оператор снял блокировку — A забирает группу ---
{
  console.log("scenario 7: peerGone снимает липкую блокировку");
  const r = simulate({
    ms: 22000,
    bootA: 3000, bootB: 0,
    A: M.makeBoard(ipA(), 3, ports()),
    B: M.makeBoard(ipB(), 2, ports()),
    at: [
      { t: 9000, fn: ({ net }) => { net.disableAtoB = 1; net.disableBtoA = 1; } },
      { t: 16000, fn: ({ A }) => { A.peerGone = true; } }
    ]
  });
  const e = endState(r.states);
  check("после peerGone A захватывает группу", e.aHeld !== 0, "aHeld=" + e.aHeld);
}

// --- 8. Асимметрия: глухая сторона — БОЛЬШИЙ IP. A держит G0, B глухая ---
{
  console.log("scenario 8: B глухая (больший IP), A держит G0 и слышит B");
  const r = simulate({
    ms: 18000,
    bootA: 0, bootB: 4000,
    A: M.makeBoard(ipA(), 3, ports()),   // младший IP, 20M/P1 → G0
    B: M.makeBoard(ipB(), 2, ports()),   // больший IP, 40M/P1 → G0
    net: { lossAtoB: 1 }                 // B никогда не слышит A
  });
  const e = endState(r.states);
  // B глухая → применится неизбежно. A слышит held от B. Tie-break: A младший —
  // остаётся. B не может узнать → устойчивый double-hold. Это НАХОДКА модели:
  // протокол не разрешает асимметрию, когда уступить должна глухая сторона.
  console.log("  [info] end: aHeld=" + e.aHeld + " bHeld=" + e.bHeld +
    " — ожидаемый по дизайну v8.1 результат при глухом большем IP");
  // blk у победителя tie-break = NONE (он правомерно держит), но mbConflict —
  // пересечение масок — выставляет красную карточку КОНФЛИКТ в UI обеих плат.
  check("A видит аварийный двойной захват (mbConflict)",
    (M.mbHeld(r.A) & r.A.peerHeld) !== 0,
    "held=" + M.mbHeld(r.A) + " peerHeld=" + r.A.peerHeld);
}

// --- 9. Асимметрия: глухая сторона — МЕНЬШИЙ IP ---
{
  console.log("scenario 9: B глухая (младший IP), A держит и слышит");
  const r = simulate({
    ms: 18000,
    bootA: 0, bootB: 4000,
    A: M.makeBoard(ipB(), 3, ports()),   // больший IP
    B: M.makeBoard(ipA(), 2, ports()),   // младший IP, глухая
    net: { lossAtoB: 1 }
  });
  const e = endState(r.states);
  // A больший IP → tie-break в mbYield заставляет A уступить → сходимость,
  // потому что уступающая сторона как раз слышит.
  check("сходимость: уступила слышащая (больший IP)", e.aHeld === 0 && e.bHeld !== 0,
    "aHeld=" + e.aHeld + " bHeld=" + e.bHeld);
  const doubleMs = maxDoubleHoldMs(r.states);
  check("double-hold рассосался", doubleMs <= 2000, doubleMs + "ms");
}

// --- 10. TX-заморозка: держащая плата не отпускает при txHold ---
{
  console.log("scenario 10: TX на A, конфликт не снимает реле");
  const r = simulate({
    ms: 12000,
    A: M.makeBoard(ipA(), 3, ports()),
    B: M.makeBoard(ipB(), 3, ports()),
    at: [
      { t: 5000, fn: ({ A }) => { A.txHold = true; } }
    ],
    bootB: 5000
  });
  const e = endState(r.states);
  check("A держит диапазон под TX несмотря на конфликт", e.aAb === 3, "aAb=" + e.aAb);
}

// --- 11. Потери 30% на линке: сходимость сохраняется ---
{
  console.log("scenario 11: 30% потерь UDP, cold boot G0");
  const r = simulate({
    ms: 15000,
    A: M.makeBoard(ipA(), 3, ports()),
    B: M.makeBoard(ipB(), 2, ports()),
    net: { lossAtoB: 0.3, lossBtoA: 0.3 },
    seed: 777
  });
  const e = endState(r.states);
  check("сходимость: одна держит G0", (e.aHeld !== 0) !== (e.bHeld !== 0),
    "aHeld=" + e.aHeld + " bHeld=" + e.bHeld);
  check("младший IP выиграл", e.aHeld !== 0, "aHeld=" + e.aHeld);
}

// --- 12. Возврат пира после peerGone: peerGone сбрасывается пакетом,
//         двойное удержание разрешается tie-break по IP ---
{
  console.log("scenario 12: пир вернулся после захвата через peerGone");
  const r = simulate({
    ms: 26000,
    bootA: 3000, bootB: 0,
    A: M.makeBoard(ipA(), 3, ports()),
    B: M.makeBoard(ipB(), 2, ports()),
    at: [
      { t: 9000, fn: ({ net }) => { net.disableAtoB = 1; net.disableBtoA = 1; } },
      { t: 15000, fn: ({ A }) => { A.peerGone = true; } },
      { t: 19000, fn: ({ net }) => { net.disableAtoB = 0; net.disableBtoA = 0; } }
    ]
  });
  const e = endState(r.states);
  const A = r.A;
  check("peerGone сброшен возвратом пира", A.peerGone === false, "peerGone=" + A.peerGone);
  // Обе держали группу на момент возврата линка; exact tie-break по IP:
  // уступает больший (B) — детерминированная сходимость без старшинства.
  check("двойное удержание разрешено: осталась одна (младший IP)",
    e.aHeld !== 0 && e.bHeld === 0, "aHeld=" + e.aHeld + " bHeld=" + e.bHeld);
}

console.log(failures ? "\nFAILED: " + failures + " проверок" : "\nALL PASS");
process.exit(failures ? 1 : 0);
