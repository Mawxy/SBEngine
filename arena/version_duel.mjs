// Version against version: two builds of Flightline (two sbcli programs) play full games against
// each other, scored by games won. This is the back-test of VERSIONS.md: a new version plays the
// one before it before it builds a table or goes to the arena.
//
//   node arena/version_duel.mjs --a PATH --b PATH [--a-name v2] [--b-name v3] [--models DIR]
//                               [--bot N+] [--games 10000] [--dets 64] [--nodes 20000]
//                               [--workers N] [--seed 1] [--dir duel-v2-v3]
//                               [--a-dets N] [--a-nodes N] [--b-dets N] [--b-nodes N]
//                               [--a-bid-dets N] [--a-bid-nodes N] [--b-bid-dets N] [--b-bid-nodes N]
//                               [--a-env NAME=VALUE,NAME=VALUE] [--b-env ...]
//                               [--a-models DIR] [--b-models DIR]
// --pair-seeds  both games of a pair give the engines the same search seed at the same point of the
//            game (without it the seed also depends on which game of the pair it is). Two programs that
//            would choose the same then DO choose the same, so the two games of a pair stay move for
//            move alike until the versions really disagree, and a pair they never disagree in is an
//            exact split. arena/duel_divergences.py lists those first disagreements.
// A side's bid size is its search size unless given: with the same bid size on both sides and
// different search sizes, only the play decisions differ.
//
// --a, --b   the two sbcli programs. A is the older version, B the newer: the report is B's result.
// --bot      which Flightline both sides are: N- (no trained networks), N (trained, by chips),
//            N+ (trained, by game equity; the default). Both get the --models folder, unless
//            --a-models or --b-models gives a side its own (the same program can then play itself
//            with another set of networks).
//
// Games come in pairs: games 2k and 2k+1 are the same deals with the seats swapped, so the luck of
// the tiles cancels inside a pair. Each game is held by both programs at once (sbcli "arena" with
// the same seed deals the same tiles in every build). The side to move is asked for its move
// ("botchoice", which sees only that seat's side of the table), and the move is played in both. If
// the two ever disagree about the position, the game is thrown out and written to errors.log: it
// would mean the builds differ in the rules or the dealing, not in how well they play.
//
// Runs several games at once (one thread per program, one program thinking at a time per game),
// saves every finished game and resumes where it left off.
// Output: <dir>/games.csv (one line per game), <dir>/hands.csv (one line per hand), <dir>/games.sbg
// (every game's full record, both hands shown), <dir>/REPORT.md, <dir>/errors.log.

import fs from "fs";
import os from "os";
import path from "path";
import readline from "readline";
import { spawn, fork } from "child_process";
import { fileURLToPath } from "url";

const self = fileURLToPath(import.meta.url);
const args = {};
for (let i = 2; i < process.argv.length; i++) {
  const k = process.argv[i].replace(/^--/, "");
  const v = process.argv[i + 1];
  if (v === undefined || v.startsWith("--")) args[k] = "1"; else { args[k] = v; i++; }
}
const cfg = {
  a: args.a, b: args.b, aName: args["a-name"] || "A", bName: args["b-name"] || "B",
  models: args.models || "", bot: args.bot || "N+", games: +(args.games ?? 10000),
  dets: +(args.dets ?? 64), nodes: +(args.nodes ?? 20000), seed: +(args.seed ?? 1),
  workers: +(args.workers ?? Math.max(1, os.cpus().length - 1)),
};
// One side on other settings than the other (the same program can then play itself): its own
// search size, and environment variables for its program (the engine's switches, e.g. SB_PLAN=1).
const envOf = (s) => Object.fromEntries((s || "").split(",").filter(Boolean).map((kv) => { const i = kv.indexOf("="); return [kv.slice(0, i), kv.slice(i + 1)]; }));
const sideOf = (k) => {
  const dets = +(args[k + "-dets"] ?? cfg.dets), nodes = +(args[k + "-nodes"] ?? cfg.nodes);
  return { dets, nodes, bidDets: +(args[k + "-bid-dets"] ?? dets), bidNodes: +(args[k + "-bid-nodes"] ?? nodes), env: envOf(args[k + "-env"]), envText: args[k + "-env"] || "", models: args[k + "-models"] ?? cfg.models };
};
cfg.side = { a: sideOf("a"), b: sideOf("b") };
const sideText = (k) => { const x = cfg.side[k]; return `${x.dets}x${x.nodes}${x.bidDets !== x.dets || x.bidNodes !== x.nodes ? ` (bids ${x.bidDets}x${x.bidNodes})` : ""}${x.envText ? " " + x.envText : ""}`; };
const sideLong = (k) => { const x = cfg.side[k]; return `${x.dets} deals x ${x.nodes} nodes${x.bidDets !== x.dets || x.bidNodes !== x.nodes ? ` (bids: ${x.bidDets} x ${x.bidNodes})` : ""}${x.envText ? " with " + x.envText : ""}`; };
cfg.uneven = sideText("a") !== sideText("b") || sideText("a") !== `${cfg.dets}x${cfg.nodes}`;
cfg.pairSeeds = !!args["pair-seeds"];
// The models as the settings line and the report name them: one folder, or one for each side.
cfg.modelsText = cfg.side.a.models === cfg.side.b.models ? cfg.side.a.models || "none" : `${cfg.aName} ${cfg.side.a.models || "none"}, ${cfg.bName} ${cfg.side.b.models || "none"}`;
cfg.dir = args.dir ?? `duel-${cfg.aName}-${cfg.bName}`;

if (args.worker) await workerMain(); else await masterMain();

// ---------------------------------------------------------------- worker: plays the games it is sent
function startEngine(exe, label, side) {
  const proc = spawn(exe, [...(side.models && cfg.bot !== "N-" ? [side.models] : []), "--bot", cfg.bot], { env: { ...process.env, SB_THREADS: "1", ...side.env }, stdio: ["pipe", "pipe", "pipe"] });
  const E = { label, side, models: "none (untrained)", id: "" };
  let errBuf = "";
  proc.stderr.on("data", (d) => { errBuf += d; const m = /Engine models: (.*)\r?\n/.exec(errBuf); if (m) E.models = m[1]; });
  proc.on("error", (e) => { process.send({ type: "fatal", error: `${label}: cannot start ${exe}: ${e.message}` }); process.exit(1); });
  proc.on("exit", (code) => { process.send({ type: "fatal", error: `${label}: sbcli exited (${code}) ${errBuf.slice(-300)}` }); process.exit(1); });
  const waiting = [];
  readline.createInterface({ input: proc.stdout }).on("line", (l) => { const w = waiting.shift(); if (w) w(JSON.parse(l)); });
  E.cmd = (s) => new Promise((res) => { waiting.push(res); proc.stdin.write(s + "\n"); });
  return E;
}
// What both programs must agree on after every move.
const key = (S) => [S.phase, S.toMove, (S.pools || []).join("-"), S.handNumber, S.winner, (S.history || []).length].join("|");

async function workerMain() {
  const A = startEngine(cfg.a, cfg.aName, cfg.side.a), B = startEngine(cfg.b, cfg.bName, cfg.side.b);
  for (const E of [A, B]) {
    await E.cmd("log");  // wait for the engine (and its models) to load
    const id = await E.cmd("id");
    E.id = id.ok ? `${id.name} v${id.version}` : "unknown build";
  }
  process.send({ type: "ready", a: { id: A.id, models: A.models }, b: { id: B.id, models: B.models } });
  const both = async (c) => {
    const [x, y] = await Promise.all([A.cmd(c), B.cmd(c)]);
    if (!x.ok || !y.ok) throw new Error(`"${c}" refused: ${cfg.aName}: ${x.ok ? "ok" : x.error}; ${cfg.bName}: ${y.ok ? "ok" : y.error}`);
    if (key(x) !== key(y)) throw new Error(`the two builds disagree after "${c}": ${cfg.aName} ${key(x)}, ${cfg.bName} ${key(y)}`);
    return x;
  };

  process.on("message", async (m) => {
    if (m.type !== "game") return;
    const g = m.g, t0 = Date.now();
    try {
      const bSeat = g % 2 === 0 ? 1 : 2;  // the newer version's seat; the pair partner has it the other way round
      let S = await both(`arena ${cfg.seed * 100003 + Math.floor(g / 2)}`);
      let start = [30, 30];
      const handNet = [];
      const think = { a: 0, b: 0 }, asked = { a: 0, b: 0 };  // seconds spent on play decisions, and how many, by side
      const net = (P) => (P[bSeat - 1] - start[bSeat - 1]) - (P[2 - bSeat] - start[2 - bSeat]);
      for (let guard = 0; S.phase !== "gameover"; guard++) {
        if (guard > 5000) throw new Error("game did not end");
        if (S.phase === "handover") { handNet.push(net(S.pools)); start = S.pools.slice(); S = await both("next"); continue; }
        const mover = S.toMove === bSeat ? B : A;
        const tm = Date.now();
        const bid = S.phase === "bidding";
        const r = await mover.cmd(`botchoice ${bid ? mover.side.bidDets : mover.side.dets} ${bid ? mover.side.bidNodes : mover.side.nodes} ${(cfg.pairSeeds ? Math.floor(g / 2) * 2 : g) * 1000 + S.history.length}`);
        if (!bid) { think[mover === B ? "b" : "a"] += (Date.now() - tm) / 1000; asked[mover === B ? "b" : "a"]++; }
        if (!r.ok) throw new Error(`botchoice (${mover.label}): ${r.error}`);
        S = await both(`move ${r.move}`);
      }
      handNet.push(net(S.pools));
      const record = (await A.cmd("record")).text, legacy = (await A.cmd("record legacy")).text;
      if ((await B.cmd("record legacy")).text !== legacy) throw new Error("the two builds wrote different records of the same game");
      process.send({ type: "result", g, bSeat, record, legacy, won: S.winner === bSeat ? 1 : 0, hands: S.handNumber, pools: S.pools, handNet, sec: (Date.now() - t0) / 1000, think, asked });
    } catch (e) {
      process.send({ type: "error", g, error: String(e && e.message || e) });
    }
  });
}

// ---------------------------------------------------------------- master: hands out games, saves, reports
async function masterMain() {
  if (!cfg.a || !cfg.b) { console.error("--a PATH and --b PATH (two sbcli programs) are required"); process.exit(1); }
  for (const p of [cfg.a, cfg.b]) if (!fs.existsSync(p)) { console.error(`not found: ${p}`); process.exit(1); }
  for (const k of ["a", "b"]) if (args[k + "-models"] && !fs.existsSync(args[k + "-models"])) { console.error(`not found: ${args[k + "-models"]}`); process.exit(1); }
  fs.mkdirSync(cfg.dir, { recursive: true });
  const csv = path.join(cfg.dir, "games.csv"), sbg = path.join(cfg.dir, "games.sbg"), hcsv = path.join(cfg.dir, "hands.csv");
  const settings = `# ${cfg.aName} (${cfg.a}) against ${cfg.bName} (${cfg.b}), bot ${cfg.bot}, ${cfg.uneven ? `${cfg.aName} ${sideText("a")}, ${cfg.bName} ${sideText("b")}` : `${cfg.dets}x${cfg.nodes}`}, models ${cfg.modelsText}, seed ${cfg.seed}${cfg.pairSeeds ? ", pair seeds" : ""}`;
  const header = "game,b_seat,b_won,hands,pool_b,pool_a,net_chips_b,hand_nets_b,seconds,think_a,think_b,asked_a,asked_b";
  const rows = [];
  if (fs.existsSync(csv)) {
    const lines = fs.readFileSync(csv, "utf8").split(/\r?\n/);
    if (lines[0] !== settings) { console.error(`${csv} was made with other settings:\n  ${lines[0]}\nthis run:\n  ${settings}\nUse another --dir, or delete the folder to start again.`); process.exit(1); }
    for (const line of lines.slice(2)) {
      if (!line.trim()) continue;
      const c = line.split(",");
      rows.push({ g: +c[0], bSeat: +c[1], won: +c[2], hands: +c[3], pools: +c[1] === 1 ? [+c[4], +c[5]] : [+c[5], +c[4]], handNet: c[7].split(";").map(Number), sec: +c[8],
                  think: { a: +(c[9] || 0), b: +(c[10] || 0) }, asked: { a: +(c[11] || 0), b: +(c[12] || 0) } });
    }
  } else fs.writeFileSync(csv, settings + "\n" + header + "\n");
  if (!fs.existsSync(hcsv)) fs.writeFileSync(hcsv, "game,hand,b_seat,type,jockey,bids,high_bidder,high_bid,price_paid,leader,lead_tile,end,hand1,hand2,pools_after,won1,won2,b_net\n");
  const done = new Set(rows.map((r) => r.g));
  const queue = [];
  for (let g = 0; g < cfg.games; g++) if (!done.has(g)) queue.push(g);
  let errors = 0, ids = null;
  const tSession = Date.now(), doneAtStart = rows.length;
  console.log(`${cfg.bName} against ${cfg.aName}: ${rows.length} of ${cfg.games} games already done. ${queue.length} to go, ${cfg.workers} at a time.`);
  if (!queue.length) { writeReport(); console.log(`Report: ${path.join(cfg.dir, "REPORT.md")}`); return; }

  const kids = [];
  let active = 0, stopping = false;
  const startKid = () => {
    const k = fork(self, [...process.argv.slice(2), "--worker"], { stdio: ["inherit", "inherit", "inherit", "ipc"] });
    active++;
    const give = () => { if (queue.length && !stopping) k.send({ type: "game", g: queue.shift() }); else k.kill(); };
    k.on("message", (m) => {
      if (m.type === "ready") {
        if (!ids) { ids = m; console.log(`${cfg.aName}: ${m.a.id} [${m.a.models}]\n${cfg.bName}: ${m.b.id} [${m.b.models}]`); }
        give();
      } else if (m.type === "result") {
        saveRecord(m);
        rows.push(m);
        const pb = m.pools[m.bSeat - 1], pa = m.pools[2 - m.bSeat];
        fs.appendFileSync(csv, [m.g, m.bSeat, m.won, m.hands, pb, pa, pb - pa, m.handNet.join(";"), m.sec.toFixed(1), m.think.a.toFixed(2), m.think.b.toFixed(2), m.asked.a, m.asked.b].join(",") + "\n");
        const w = rows.reduce((a, r) => a + r.won, 0);
        console.log(`game ${m.g + 1}: ${m.won ? cfg.bName : cfg.aName} wins (${cfg.bName} in seat ${m.bSeat}), ${m.hands} hands, ${m.sec.toFixed(0)} s   [${cfg.bName} ${w}-${rows.length - w}, ${(100 * w / rows.length).toFixed(1)}%]`);
        if (rows.length % 10 === 0 || !queue.length) writeReport();
        give();
      } else if (m.type === "error") {
        errors++;
        fs.appendFileSync(path.join(cfg.dir, "errors.log"), `game ${m.g}: ${m.error}\n`);
        console.log(`game ${m.g + 1}: error (see errors.log), skipped`);
        k.kill();           // its two programs may no longer hold the same game: start a fresh pair
        if (queue.length && !stopping && errors < 50) startKid();
      } else if (m.type === "fatal") {
        console.error("worker stopped: " + m.error);
        stopping = true;
      }
    });
    k.on("exit", () => { if (--active === 0) { writeReport(); console.log(`\n${stopping ? "Stopped" : "Finished"}. Report: ${path.join(cfg.dir, "REPORT.md")}`); } });
    kids.push(k);
  };
  for (let i = 0; i < Math.min(cfg.workers, queue.length); i++) startKid();
  process.on("SIGINT", () => { writeReport(); for (const k of kids) k.kill(); console.log("\nPaused. Run again to resume."); process.exit(0); });

  // Full record (.sbg) and one hands.csv line per hand. Written before games.csv, so a game
  // counted as done always has its record.
  function saveRecord(m) {
    const name = (s) => (s === m.bSeat ? cfg.bName : cfg.aName);
    const text = m.record.replace(/^\[Event "[^"]*"\]/m, `[Event "Flightline ${cfg.bName} against ${cfg.aName}"]`)
      .replace(/^\[Round "[^"]*"\]/m, `[Round "${m.g + 1}"]`)
      .replace(/^\[P1 "[^"]*"\]/m, `[P1 "Flightline ${name(1)}"]`).replace(/^\[P2 "[^"]*"\]/m, `[P2 "Flightline ${name(2)}"]`);
    fs.appendFileSync(sbg, (fs.existsSync(sbg) && fs.statSync(sbg).size ? "\n===\n\n" : "") + text.trim() + "\n");
    const out = [];
    for (const block of m.legacy.split(/\n(?=#\d+ )/).slice(1)) {
      const lines = block.split("\n");
      const head = /^#(\d+) (lead|jockey) (\d)/.exec(lines[0]);
      if (!head) continue;
      const [, num, kind, seatStr] = head;
      const h = { 1: "", 2: "" };
      let moves = [], end = "", score = "", won = "";
      for (const l of lines.slice(1)) {
        if (/^h[12]:/.test(l)) h[l[1]] = l.slice(3).trim();
        else if (l.startsWith("end ")) end = l.slice(4).split(";")[0];
        else if (l.startsWith("game over")) end = "game over";  // a payment emptied a pool mid-hand
        else if (l.startsWith("score ")) { const r = /score (\d+-\d+), won (\d+)-(\d+)/.exec(l); if (r) { score = r[1]; won = [+r[2], +r[3]]; } }
        else if (!/^r[12]:/.test(l) && l.trim()) moves = l.trim().split(/\s+/).filter((t) => !t.startsWith("+"));
      }
      const jockey = kind === "jockey" ? +seatStr : 0;
      let i = 0, high = 0, highSeat = 0, leader = kind === "lead" ? +seatStr : jockey;
      const bids = [];
      if (jockey) {
        let seat = 3 - jockey;  // the challenger (loser of the last hand) acts first
        while (i < moves.length && /^(b\d+|a)$/.test(moves[i])) {
          const t = moves[i++];
          bids.push(`${seat}:${t}`);
          if (t !== "a" && +t.slice(1) > 0) { high = +t.slice(1); highSeat = seat; }
          seat = 3 - seat;
        }
        if (highSeat) leader = highSeat;
      }
      const price = !highSeat ? 0 : highSeat === jockey ? Math.max(0, high - 3) : high;
      const net = won ? (m.bSeat === 1 ? won[0] - won[1] : won[1] - won[0]) : "";
      out.push([m.g + 1, num, m.bSeat, kind, jockey || "", bids.join(" "), highSeat || "", high, price, leader, moves[i] || "", end, h[1], h[2], score, won ? won[0] : "", won ? won[1] : "", net].join(","));
    }
    if (out.length) fs.appendFileSync(hcsv, out.join("\n") + "\n");
  }

  function writeReport() {
    const n = rows.length;
    if (!n) return;
    const pct = (x, d = 1) => (100 * x).toFixed(d);
    const wins = rows.reduce((a, r) => a + r.won, 0);
    // Pairs: both games of a deal. The range comes from the pairs, because the two games share their tiles.
    const byG = new Map(rows.map((r) => [r.g, r]));
    let pairs = 0, sweepB = 0, sweepA = 0, split = 0, sum = 0, sq = 0;
    for (const r of rows) {
      if (r.g % 2) continue;
      const o = byG.get(r.g + 1);
      if (!o) continue;
      const s = (r.won + o.won) / 2;
      pairs++; sum += s; sq += s * s;
      if (s === 1) sweepB++; else if (s === 0) sweepA++; else split++;
    }
    const p = wins / n;
    let range = "needs finished pairs", verdict = "Too early to say.";
    if (pairs >= 20) {
      const mp = sum / pairs, se = Math.sqrt(Math.max(0, sq / pairs - mp * mp) / pairs);
      const lo = mp - 1.96 * se, hi = mp + 1.96 * se;
      range = `${pct(lo)} to ${pct(hi)}`;
      verdict = lo > 0.5 ? `${cfg.bName} is ahead: the whole range is above 50%.` : hi < 0.5 ? `${cfg.aName} is ahead: the whole range is below 50%.` : "No difference shown yet: the range includes 50%.";
    }
    const seat = (s) => { const r = rows.filter((x) => x.bSeat === s); const w = r.reduce((a, x) => a + x.won, 0); return r.length ? `${w}-${r.length - w} (${pct(w / r.length)}%)` : "-"; };
    const hn = rows.flatMap((r) => r.handNet);
    const mean = hn.reduce((a, b) => a + b, 0) / hn.length;
    const sd = Math.sqrt(hn.reduce((a, b) => a + (b - mean) ** 2, 0) / hn.length);
    const avgSec = rows.reduce((a, r) => a + r.sec, 0) / n;
    // Time each side spent on its play decisions (draws and passes included), where the games recorded it.
    const tk = { a: 0, b: 0 }, ak = { a: 0, b: 0 };
    for (const r of rows) if (r.asked && r.asked.a && r.asked.b) for (const k of ["a", "b"]) { tk[k] += r.think[k]; ak[k] += r.asked[k]; }
    const thinkLine = ak.a && ak.b
      ? `Time to choose a play, average per turn (forced ones included): ${cfg.aName} ${(1000 * tk.a / ak.a).toFixed(0)} ms, ${cfg.bName} ${(1000 * tk.b / ak.b).toFixed(0)} ms (${cfg.bName} took ${(tk.b / ak.b / (tk.a / ak.a)).toFixed(2)} times as long).`
      : "";
    const hrs = (Date.now() - tSession) / 3.6e6, rate = (n - doneAtStart) / Math.max(hrs, 1e-9), left = cfg.games - n;
    const lines = [
      `# Flightline ${cfg.bName} against ${cfg.aName}`,
      "",
      `**${verdict}**`,
      "",
      `| games | ${cfg.bName} wins | ${cfg.bName} win % | 95% range |`,
      `|---|---|---|---|`,
      `| ${n} of ${cfg.games} | ${wins}-${n - wins} | ${pct(p)} | ${range} |`,
      "",
      `- Pairs (the same deals with seats swapped): ${pairs}. ${cfg.bName} won both games in ${sweepB}, ${cfg.aName} won both in ${sweepA}, ${split} were split.`,
      `- By ${cfg.bName}'s seat: Seat 1 ${seat(1)}, Seat 2 ${seat(2)}.`,
      `- Net chips per hand for ${cfg.bName}: ${mean >= 0 ? "+" : ""}${mean.toFixed(2)} (se ${(sd / Math.sqrt(hn.length)).toFixed(2)}, ${hn.length} hands, ${(hn.length / n).toFixed(1)} per game).`,
      `- Games thrown out on errors this session: ${errors}.`,
      "",
      cfg.uneven
        ? `Settings: both sides Flightline ${cfg.bot}; ${cfg.aName} ${sideLong("a")}; ${cfg.bName} ${sideLong("b")}; 1 thread per program, models ${cfg.modelsText}, seed ${cfg.seed}${cfg.pairSeeds ? " (the same search seeds in both games of a pair)" : ""}, ${cfg.workers} games at a time.`
        : `Settings: both sides Flightline ${cfg.bot}, ${cfg.dets} deals x ${cfg.nodes} nodes, 1 thread per program, models ${cfg.modelsText}, seed ${cfg.seed}${cfg.pairSeeds ? " (the same search seeds in both games of a pair)" : ""}, ${cfg.workers} games at a time.`,
      ids ? `${cfg.aName}: ${cfg.a}, ${ids.a.id} [${ids.a.models}]. ${cfg.bName}: ${cfg.b}, ${ids.b.id} [${ids.b.models}].` : `${cfg.aName}: ${cfg.a}. ${cfg.bName}: ${cfg.b}.`,
      "",
      ...(thinkLine ? [thinkLine, ""] : []),
      `Average ${avgSec.toFixed(0)} s per game.` + (n > doneAtStart && left > 0 ? ` This session: ${rate.toFixed(0)} games per hour, about ${(left / rate).toFixed(1)} h to go.` : ""),
      "",
    ];
    fs.writeFileSync(path.join(cfg.dir, "REPORT.md"), lines.join("\n"));
  }
}
