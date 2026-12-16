// Long series: Flightline (native sbcli; --bot N-, N or N+) vs HaviEngine, full games scored by wins.
// Runs several games at once (one engine thread each), saves every finished game, and resumes
// where it left off. Our engine is the referee (engine-rules-spec.md).
//
//   node arena/havi_series.mjs --sbcli PATH [--models DIR] [--games 10000] [--dets 64] [--nodes 30000]
//                              [--havi-ms 1000] [--havi 5d092f9|shipped|fixed] [--workers N] [--seed 1]
//                              [--bot N-|N|N+]  which Flightline plays (N- no trained networks, N trained by chips,
//                                               N+ trained by game equity). Each bot gets its own default --dir.
//                              [--equity 1]     by game equity without naming a bot (use its own --dir)
//                              [--dir havi-series]
//                              [--env NAME=VALUE,NAME=VALUE]  environment variables for our engine (its
//                                               switches, e.g. SB_READ=1). Use a --dir of its own.
//
// Games come in pairs: games 2k and 2k+1 start from the same deal with seats swapped.
// Output: <dir>/games.csv (one line per game), <dir>/hands.csv (one line per hand: starting hands,
// bidding, lead, result), <dir>/games.sbg (every game's full record, both hands shown),
// <dir>/REPORT.md, <dir>/errors.log.

import fs from "fs";
import os from "os";
import vm from "vm";
import path from "path";
import readline from "readline";
import { spawn, fork } from "child_process";
import { createRequire } from "module";
import { fileURLToPath } from "url";

const here = path.dirname(fileURLToPath(import.meta.url));
const self = fileURLToPath(import.meta.url);
const args = {};
for (let i = 2; i < process.argv.length; i++) {
  const k = process.argv[i].replace(/^--/, "");
  const v = process.argv[i + 1];
  if (v === undefined || v.startsWith("--")) args[k] = "1"; else { args[k] = v; i++; }
}
const cfg = {
  sbcli: args.sbcli, models: args.models || "", games: +(args.games ?? 10000),
  dets: +(args.dets ?? 64), nodes: +(args.nodes ?? 30000), haviMs: +(args["havi-ms"] ?? 1000),
  havi: args.havi ?? "5d092f9", seed: +(args.seed ?? 1),
  equity: ["1", "on", "true"].includes(String(args.equity ?? "0")), bot: args.bot || "",
  workers: +(args.workers ?? Math.max(1, os.cpus().length - 1)),
  dir: args.dir ?? (args.bot === "N+" ? "havi-series-nplus" : args.bot === "N-" ? "havi-series-nminus" : "havi-series"),
};

cfg.envText = args.env || "";
cfg.env = Object.fromEntries(cfg.envText.split(",").filter(Boolean).map((kv) => { const i = kv.indexOf("="); return [kv.slice(0, i), kv.slice(i + 1)]; }));

if (args.worker) await workerMain(); else await masterMain();

// ---------------------------------------------------------------- worker: plays the games it is sent
async function workerMain() {
  const require = createRequire(import.meta.url);
  const bundle = { "5d092f9": "havi-bundle-5d092f9.js", shipped: "havi-bundle.js", fixed: "havi-bundle-signfix.js" }[cfg.havi];
  if (!bundle) throw new Error("unknown --havi " + cfg.havi);
  const adapter = require(cfg.havi === "5d092f9" ? "./havi_adapter_v2.js" : "./havi_adapter.js");
  const ctx = { console, Date, Math };
  vm.createContext(ctx);
  vm.runInContext(fs.readFileSync(path.join(here, bundle), "utf8") + "\nthis.HaviEngine = HaviEngine;", ctx);
  const H = ctx.HaviEngine;
  if (adapter.haviInit) adapter.haviInit(H, null);

  const proc = spawn(cfg.sbcli, [...(cfg.models ? [cfg.models] : []), ...(cfg.bot ? ["--bot", cfg.bot] : []), ...(cfg.equity ? ["--equity"] : [])], { env: { ...process.env, SB_THREADS: "1", ...cfg.env }, stdio: ["pipe", "pipe", "pipe"] });
  let errBuf = "", modelsLine = "none (untrained)";
  proc.stderr.on("data", (d) => { errBuf += d; const m = /Engine models: (.*)\r?\n/.exec(errBuf); if (m) modelsLine = m[1]; });
  proc.on("exit", (code) => { process.send({ type: "fatal", error: `sbcli exited (${code}) ${errBuf.slice(-300)}` }); process.exit(1); });
  const rl = readline.createInterface({ input: proc.stdout });
  const waiting = [];
  rl.on("line", (l) => waiting.shift()(JSON.parse(l)));
  const cmd = (s) => new Promise((res) => { waiting.push(res); proc.stdin.write(s + "\n"); });
  await cmd("log");  // wait for the engine (and its models) to load
  const id = await cmd("id");
  process.send({ type: "ready", models: modelsLine, bot: id.ok ? `${id.name} v${id.version}` : "" });

  process.on("message", async (m) => {
    if (m.type !== "game") return;
    const g = m.g;
    const stats = {};
    const t0 = Date.now();
    try {
      const ourSeat = g % 2 === 0 ? 1 : 2;
      let S = await cmd(`arena ${cfg.seed * 100003 + Math.floor(g / 2)}`);
      let start = [30, 30], handNet = [];
      const net = (P) => (P[ourSeat - 1] - start[ourSeat - 1]) - (P[2 - ourSeat] - start[2 - ourSeat]);
      while (S.phase !== "gameover") {
        if (S.phase === "handover") { handNet.push(net(S.pools)); start = S.pools.slice(); S = await cmd("next"); continue; }
        const who = S.toMove;
        let move;
        if (who === ourSeat) {
          const r = await cmd(`botchoice ${cfg.dets} ${cfg.nodes} ${g * 1000 + S.history.length}`);
          if (!r.ok) throw new Error("botchoice: " + r.error);
          move = r.move;
        } else {
          move = adapter.haviChoose(H, await cmd(`state ${who}`), { limitMs: cfg.haviMs, stats });
        }
        const next = await cmd(`move ${move}`);
        if (!next.ok) throw new Error(`illegal move ${move} by seat ${who}: ${next.error}`);
        S = next;
      }
      handNet.push(net(S.pools));
      const record = (await cmd("record")).text, legacy = (await cmd("record legacy")).text;
      process.send({ type: "result", g, ourSeat, record, legacy, won: S.winner === ourSeat ? 1 : 0, hands: S.handNumber,
        pools: S.pools, handNet, fallback: stats.fallback || 0, mapFail: stats.mapFail || 0, sec: (Date.now() - t0) / 1000 });
    } catch (e) {
      process.send({ type: "error", g, error: String(e && e.stack || e) });
    }
  });
}

// ---------------------------------------------------------------- master: hands out games, saves, reports
async function masterMain() {
  if (!cfg.sbcli) { console.error("--sbcli PATH is required"); process.exit(1); }
  fs.mkdirSync(cfg.dir, { recursive: true });
  const csv = path.join(cfg.dir, "games.csv");
  const header = "game,our_seat,won,hands,pool_ours,pool_havi,net_chips,hand_nets,havi_fallbacks,havi_mapfails,seconds";
  const sbg = path.join(cfg.dir, "games.sbg");
  const hcsv = path.join(cfg.dir, "hands.csv");
  if (!fs.existsSync(hcsv)) fs.writeFileSync(hcsv, "game,hand,our_seat,type,jockey,bids,high_bidder,high_bid,price_paid,leader,lead_tile,end,hand1,hand2,pools_after,won1,won2,our_net\n");
  const rows = [];
  if (fs.existsSync(csv)) {
    for (const line of fs.readFileSync(csv, "utf8").split(/\r?\n/).slice(1)) {
      if (!line.trim()) continue;
      const c = line.split(",");
      rows.push({ g: +c[0], ourSeat: +c[1], won: +c[2], hands: +c[3], pools: [+c[4], +c[5]], handNet: c[7].split(";").map(Number), fallback: +c[8], mapFail: +c[9], sec: +c[10] });
    }
  } else fs.writeFileSync(csv, header + "\n");
  const done = new Set(rows.map((r) => r.g));
  const queue = [];
  for (let g = 0; g < cfg.games; g++) if (!done.has(g)) queue.push(g);
  let errors = 0, models = "?", us = cfg.bot ? `Flightline ${cfg.bot}` : "Flightline";  // the engine names itself once a worker is up
  const tSession = Date.now(), doneAtStart = rows.length;
  console.log(`${rows.length} of ${cfg.games} games already done. ${queue.length} to go on ${cfg.workers} workers.`);
  if (!queue.length) { writeReport(); return; }

  const kids = [];
  let active = 0;
  const startKid = () => {
    const k = fork(self, [...process.argv.slice(2), "--worker"], { stdio: ["inherit", "inherit", "inherit", "ipc"] });
    active++;
    const give = () => { if (queue.length) k.send({ type: "game", g: queue.shift() }); else { k.kill(); } };
    k.on("message", (m) => {
      if (m.type === "ready") { models = m.models; if (m.bot) us = m.bot; give(); }
      else if (m.type === "result") {
        rows.push(m);
        saveRecord(m);
        const ours = m.pools[m.ourSeat - 1], theirs = m.pools[2 - m.ourSeat];
        fs.appendFileSync(csv, [m.g, m.ourSeat, m.won, m.hands, ours, theirs, ours - theirs, m.handNet.join(";"), m.fallback, m.mapFail, m.sec.toFixed(1)].join(",") + "\n");
        const w = rows.reduce((a, r) => a + r.won, 0);
        console.log(`game ${m.g + 1}: ${m.won ? us : "HaviEngine"} wins (our seat ${m.ourSeat}), ${m.hands} hands, ${m.sec.toFixed(0)} s   [${w}-${rows.length - w}, ${(100 * w / rows.length).toFixed(1)}%]`);
        if (rows.length % 10 === 0 || !queue.length) writeReport();
        give();
      } else if (m.type === "error") {
        errors++;
        fs.appendFileSync(path.join(cfg.dir, "errors.log"), `game ${m.g}: ${m.error}\n`);
        console.log(`game ${m.g + 1}: error (see errors.log), skipped`);
        give();
      } else if (m.type === "fatal") {
        console.error("worker stopped: " + m.error);
      }
    });
    k.on("exit", () => { if (--active === 0) { writeReport(); console.log(`\nFinished. Report: ${path.join(cfg.dir, "REPORT.md")}`); } });
    kids.push(k);
  };
  for (let i = 0; i < Math.min(cfg.workers, queue.length); i++) startKid();
  process.on("SIGINT", () => { writeReport(); for (const k of kids) k.kill(); console.log("\nPaused. Run again to resume."); process.exit(0); });

  // Full record (.sbg) and one hands.csv line per hand. Written before games.csv, so a game
  // counted as done always has its record.
  function saveRecord(m) {
    const name = (s) => (s === m.ourSeat ? us : `HaviEngine ${cfg.havi}`);
    const text = m.record.replace(/^\[Event "[^"]*"\]/m, `[Event "${us} vs HaviEngine"]`)
      .replace(/^\[Round "[^"]*"\]/m, `[Round "${m.g + 1}"]`)
      .replace(/^\[P1 "[^"]*"\]/m, `[P1 "${name(1)}"]`).replace(/^\[P2 "[^"]*"\]/m, `[P2 "${name(2)}"]`);
    // Games in one .sbg file are separated by === lines.
    fs.appendFileSync(sbg, (fs.existsSync(sbg) && fs.statSync(sbg).size ? "\n===\n\n" : "") + text.trim() + "\n");
    const out = [];
    for (const block of (m.legacy || m.record).split(/\n(?=#\d+ )/).slice(1)) {
      const lines = block.split("\n");
      const [, num, kind, seatStr] = /^#(\d+) (lead|jockey) (\d)/.exec(lines[0]);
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
      let i = 0, bids = [], high = 0, highSeat = 0, leader = kind === "lead" ? +seatStr : jockey;
      if (jockey) {
        let seat = 3 - jockey;  // the opener (loser of the last hand) acts first
        while (i < moves.length && /^(b\d+|a)$/.test(moves[i])) {
          const t = moves[i++];
          bids.push(`${seat}:${t}`);
          if (t !== "a" && +t.slice(1) > 0) { high = +t.slice(1); highSeat = seat; }
          seat = 3 - seat;
        }
        if (highSeat) leader = highSeat;
      }
      const price = !highSeat ? 0 : highSeat === jockey ? Math.max(0, high - 3) : high;
      const net = won ? (m.ourSeat === 1 ? won[0] - won[1] : won[1] - won[0]) : "";
      out.push([m.g + 1, num, m.ourSeat, kind, jockey || "", bids.join(" "), highSeat || "", high, price,
        leader, moves[i] || "", end, h[1], h[2], score, won ? won[0] : "", won ? won[1] : "", net].join(","));
    }
    if (out.length) fs.appendFileSync(hcsv, out.join("\n") + "\n");
  }

  function writeReport() {
    const n = rows.length;
    if (!n) return;
    const wins = rows.reduce((a, r) => a + r.won, 0);
    const p = wins / n, half = 1.96 * Math.sqrt(p * (1 - p) / n);
    const pct = (x) => (100 * x).toFixed(1);
    const seat = (s) => { const r = rows.filter((x) => x.ourSeat === s); const w = r.reduce((a, x) => a + x.won, 0); return r.length ? `${w}-${r.length - w} (${pct(w / r.length)}%)` : "-"; };
    const hn = rows.flatMap((r) => r.handNet);
    const mean = hn.reduce((a, b) => a + b, 0) / hn.length;
    const sd = Math.sqrt(hn.reduce((a, b) => a + (b - mean) ** 2, 0) / hn.length);
    const fb = rows.reduce((a, r) => a + r.fallback, 0), mf = rows.reduce((a, r) => a + r.mapFail, 0);
    const avgSec = rows.reduce((a, r) => a + r.sec, 0) / n;
    const hrs = (Date.now() - tSession) / 3.6e6, rate = (n - doneAtStart) / Math.max(hrs, 1e-9);
    const left = cfg.games - n;
    const lines = [
      `# ${us} vs HaviEngine`,
      "",
      `| games | ${us} wins | win % | 95% range |`,
      `|---|---|---|---|`,
      `| ${n} of ${cfg.games} | ${wins}-${n - wins} | ${pct(p)} | ${pct(p - half)} to ${pct(p + half)} |`,
      "",
      `- By our seat: Seat 1 ${seat(1)}, Seat 2 ${seat(2)}.`,
      `- Net chips per hand for ${us}: ${mean >= 0 ? "+" : ""}${mean.toFixed(2)} (se ${(sd / Math.sqrt(hn.length)).toFixed(2)}, ${hn.length} hands, ${(hn.length / n).toFixed(1)} per game).`,
      `- HaviEngine fallbacks: ${fb}, mapping failures: ${mf}. Games skipped on errors this session: ${errors}.`,
      "",
      `Settings: ${us}${cfg.envText ? " with " + cfg.envText : ""}, ${cfg.dets} deals x ${cfg.nodes} nodes, 1 thread per game, models: ${models}${cfg.equity && !/equity play/.test(models) ? ", equity play" : ""}. HaviEngine ${cfg.havi}, ${cfg.haviMs} ms per move. ${cfg.workers} games at a time. Seed ${cfg.seed}; games 2k and 2k+1 share a deal with seats swapped.`,
      "",
      `Average ${avgSec.toFixed(0)} s per game.` + (n > doneAtStart && left > 0 ? ` This session: ${rate.toFixed(0)} games per hour, about ${(left / rate).toFixed(1)} h to go.` : ""),
      "",
    ];
    fs.writeFileSync(path.join(cfg.dir, "REPORT.md"), lines.join("\n"));
  }
}
