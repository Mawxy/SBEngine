// BotArena endpoint for Flightline: one server, one address, a path per bot.
//   /nminus/api/health, /nminus/api/move   Flightline N-  (no trained networks)
//   /n/api/health,      /n/api/move        Flightline N   (trained networks, by chips)
//   /nplus/api/health,  /nplus/api/move    Flightline N+  (trained networks, by game equity)
//   /nplus-noraise/api/...                 Flightline N+ that never buys the post dear: as the
//                                          non-jockey it opens at 5 at most and never raises
//   /api/health, /api/move (also POST /)   the default bot (--bot, N unless told otherwise)
//   /api/bots                              which bots are up, and their paths
//   .../api/analyze beside every .../api/move: the best plays or bids here, ranked, with the chance of
//                                          winning the game after each (BotArena, 2026-12)
// Each bot is its own sbcli process (sbcli --bot ...), so the three can be in different games at
// once. A bot whose engine can't start (N and N+ need --models) answers 503 on its paths.
//
// Two request kinds on every move endpoint:
//   - .sbg (BotArena engine integration): the body is a One Side .sbg transcript (text/plain),
//     or JSON with an "sbg" or "prompt" text field. The engine imports it (sbcli "import"),
//     replays it, analyzes the position and replies with its move. JSON (what the arena asks for)
//     carries the fields of the BotArena move API v1.2: action, moveText, tile, arm, bid, bidPoints,
//     gwc (N+ only: its chance of winning the game, in percent), matchId. Beside them stay the
//     fields the arena has read from us since 2026-11: move, target, line, comment. A request that
//     does not accept JSON gets the moveText alone ("[4-5] →", "bid 015", "accept 015", "draw").
//   - OBDP v1.2 JSON (hand + openEnds): answered with the sbcli "position" command.
//
//   node arena/obdp_server.mjs --sbcli PATH [--models DIR] [--port 8080] [--dets 32] [--nodes 20000] [--engines 1]
//                              [--bot N] [--bots N-,N,N+] [--log obdp-log.jsonl]
//
// --bot:  the bot on the bare paths (/api/move). Default N, or the first bot that is up.
// --bots: which bots to start. Default all three.
//
// OBDP sends only my hand and a flat list of open-end pips, so the engine builds a board with
// those ends and searches it with no history (see "position" in src/session.cpp). Doubles on
// an end and spinner counting can't be told apart from that list. Every request and reply is
// logged, so we can see exactly what an arena sends.
// Listens on 127.0.0.1 only: make it public with "tailscale funnel <port>".

import fs from "fs";
import http from "http";
import readline from "readline";
import { spawn } from "child_process";
import { AsyncLocalStorage } from "async_hooks";

const args = {};
for (let i = 2; i < process.argv.length; i += 2) args[process.argv[i].replace(/^--/, "")] = process.argv[i + 1];
if (!args.sbcli) { console.error("--sbcli PATH is required"); process.exit(1); }
const port = +(args.port ?? 8080), dets = +(args.dets ?? 32), nodes = +(args.nodes ?? 20000);
// --engines N: that many sbcli programs per bot. A request is a whole transcript replayed from the
// start, so any of them can answer it; with more than one, games played at the same time (the
// arena runs two) do not wait on each other. Each request goes to the program with the fewest waiting.
const perBot = Math.max(1, Math.min(8, +(args.engines ?? 1) || 1));
const current = new AsyncLocalStorage();  // the program the request in hand was given to
const logFile = args.log ?? "obdp-log.jsonl";
const VARIANT = "dominoes_spectacular_bid";

// Native engines, one sbcli process per bot: one command per line, one JSON reply per line,
// one request at a time per bot.
const SLUG = { "N-": "nminus", "N": "n", "N+": "nplus" };
const SEGMENT = { nminus: "N-", "n-minus": "N-", "n-": "N-", n: "N", nplus: "N+", "n-plus": "N+", "n+": "N+", "nplus-noraise": "N+", "n-noraise": "N", "nminus-noraise": "N-" };  // first path segment -> bot
// Path variants of a bot: same engine, one rule changed in this file.
// noRaise (2026-12-05): against the BotArena bots the hands where we bought the post as the
// non-jockey netted about -17 points each (133 hands), against about -3 when the jockey kept it.
// With noRaise the non-jockey opens at 5 at most and accepts whatever the jockey bids over it.
const VARIANT_OF = { "nplus-noraise": { noRaise: true }, "n-noraise": { noRaise: true }, "nminus-noraise": { noRaise: true } };
function startEngine(key) {
  const E = { key, prefix: "/" + SLUG[key], bot: { name: `Flightline ${key}`, version: "1.0" }, modelsLine: "?", up: false, error: "starting", latencies: [] };
  const startOne = () => {
    const W = { up: false, error: "starting", pending: 0, lock: Promise.resolve() };
    const proc = spawn(args.sbcli, [...(args.models ? [args.models] : []), "--bot", key], { stdio: ["pipe", "pipe", "pipe"] });
    let errBuf = "", dead = false;
    const waiting = [];
    const stop = (why) => {
      dead = true; W.up = false; W.error = why;
      for (const w of waiting.splice(0)) w({ ok: false, error: "engine not running: " + why });
      E.up = workers.some((x) => x.up);
      if (!E.up) E.error = why;
    };
    proc.stderr.on("data", (d) => { errBuf += d; const m = /Engine models: (.*)\r?\n/.exec(errBuf); if (m) E.modelsLine = m[1]; });
    proc.stdin.on("error", () => {});
    proc.on("error", (e) => stop(String(e && e.message || e)));
    proc.on("exit", (c) => stop(errBuf.trim().split(/\r?\n/).pop() || `engine exited (${c})`));
    readline.createInterface({ input: proc.stdout }).on("line", (l) => { const w = waiting.shift(); if (w) w(JSON.parse(l)); });
    W.send = (s) => new Promise((res) => { if (dead) return res({ ok: false, error: "engine not running: " + W.error }); waiting.push(res); proc.stdin.write(s + "\n"); });
    return W;
  };
  const workers = [];
  for (let i = 0; i < perBot; i++) workers.push(startOne());
  // One request at a time per program: a .sbg request is several engine commands that must not interleave.
  const run = (W, fn) => {
    W.pending++;
    const go = () => current.run(W, fn);
    const r = W.lock.then(go, go);
    W.lock = r.catch(() => {});
    const done = () => { W.pending--; };
    r.then(done, done);
    return r;
  };
  E.exclusive = (fn) => {
    const live = workers.filter((w) => w.up);
    const pool = live.length ? live : workers;
    return run(pool.reduce((a, b) => (b.pending < a.pending ? b : a)), fn);
  };
  // Inside a request: the program that request was given to.
  E.send = (s) => (current.getStore() || workers.find((w) => w.up) || workers[0]).send(s);
  E.engine = (s) => E.exclusive(() => E.send(s));
  E.ready = Promise.all(workers.map((W) => run(W, () => W.send("id")).then((id) => {
    if (id.ok) { E.bot = { name: id.name, version: id.version }; W.up = true; W.error = ""; E.up = true; E.error = ""; }
    else if (W.error === "starting") { W.error = "this sbcli does not know the id command (older build)"; if (!E.up) E.error = W.error; }
  })));
  E.count = () => workers.filter((w) => w.up).length;
  return E;
}
const engines = {};
for (const key of String(args.bots ?? "N-,N,N+").split(",").map((s) => s.trim()).filter(Boolean)) {
  if (!SLUG[key]) { console.error(`unknown bot ${key} (use N-, N, N+)`); process.exit(1); }
  engines[key] = startEngine(key);
}
if (args.bot && !SLUG[args.bot]) { console.error(`unknown --bot ${args.bot} (use N-, N, N+)`); process.exit(1); }
// The bot on the bare paths: --bot, else N, else whichever is up.
const defaultEngine = () => {
  const order = [args.bot, "N", "N+", "N-"].filter(Boolean);
  for (const k of order) if (engines[k] && engines[k].up) return engines[k];
  return engines[order[0]] || Object.values(engines)[0];
};
const botList = () => Object.values(engines).map((E) => ({ bot: E.key, name: E.bot.name, version: E.bot.version, up: E.up, ...(E.up ? { models: E.modelsLine } : { error: E.error }), health: E.prefix + "/api/health", move: E.prefix + "/api/move", analyze: E.prefix + "/api/analyze", default: E === defaultEngine() }));

const health = (E, prefix) => ({
  status: "ok",
  engine: E.bot.name,
  author: "Max Walker",
  version: E.bot.version.split(".").length < 3 ? E.bot.version + ".0" : E.bot.version,
  protocol: "OBDP_REST",
  gameCategory: "dominoes",
  variant: VARIANT,
  affirmativeVariantMatching: true,
  scoringModel: "all_fives_open_ends",
  avgLatencyMs: E.latencies.length ? Math.round(E.latencies.reduce((a, b) => a + b, 0) / E.latencies.length) : 50,
  moveEndpoint: prefix + "/api/move",
  analyzeEndpoint: prefix + "/api/analyze",
});

const tileCode = (s) => {
  const m = /^\[?(\d)\D?(\d)\]?$/.exec(String(s ?? "").trim());
  if (!m || +m[1] > 6 || +m[2] > 6) return null;
  return +m[1] >= +m[2] ? m[1] + m[2] : m[2] + m[1];
};

let seq = 0;

const ARM = { L: "left", R: "right", U: "up", D: "down" };
const pts3 = (chips) => String(chips * 5).padStart(3, "0");

const DIRWORD = { C: "center", L: "left", R: "right", U: "up", D: "down" };
// ⥊ / ⥋: the non-double lead since the .sbg spec of 2026-12 (higher pip left / right). ↔ is the old glyph.
const ARROW = { "↕": "C", "↔": "C", "⥊": "C", "⥋": "C", "◎": "C", "○": "C", "←": "L", "→": "R", "↑": "U", "↓": "D" };
const tileRe = /\[(\d)\D?(\d)\]/;
const GLYPH = { L: "←", R: "→", U: "↑", D: "↓" };

// The last two columns of an action line can hold anything and are not needed to pick a move:
// GWC% (col 50, "64.20", written once a bot sends gwc) and a { ... } comment (col 56, PGN style,
// with \{ \} \\ escaped). Both are taken out before the transcript is read, here and by the
// engine: a comment can quote a play ("{better was [6-5] ←}"), and sbcli builds before 2026-12-11
// read the status and the points from the end of the line. Tags and hand headers are left alone.
function cleanTranscript(text) {
  return text.replace(/\r/g, "").split("\n").map((l) => {
    if (/^\s*[\[#]/.test(l) || (!l.includes("{") && !/\d\.\d/.test(l))) return l;
    let out = "", inComment = false;
    for (let i = 0; i < l.length; i++) {
      const c = l[i];
      if (inComment) { if (c === "\\") i++; else if (c === "}") inComment = false; }
      else if (c === "{") inComment = true;
      else out += c;
    }
    return out.replace(/\s+\d{1,3}\.\d{1,2}\s*$/, "").replace(/\s+$/, "");
  }).join("\n");
}

// Replies in the shape of the BotArena move API v1.2 (protocol tab, 2026-12-11).
//   play:    action "play", moveText "[4-2] →", tile {top, bottom, id}, arm
//   draw:    action "draw";  pass: action "pass"
//   bid:     action "bid", bid (chips), bidPoints, moveText "bid 015"
//   no bid:  action "pass", bid 0, moveText "no bid"      (the API has no "no bid" action)
//   accept:  action "pass", bid 0, moveText "accept 015"
// a and b are the pips as written: layout order for a play on an arm, high pip first for a lead.
// move, target, line and amount are what the arena read from us before these fields existed.
// ev is in equity points from our side (-50 lost .. +50 won). A play can end the game, so it may
// read 0 or 100; a pass in the auction cannot, and its value carries the bidding correction, so it
// is kept inside 0.01 .. 99.99.
const gwcOf = (ev, open = false) => {
  if (ev === null || ev === undefined || !Number.isFinite(ev)) return {};
  const [lo, hi] = open ? [0.01, 99.99] : [0, 100];
  return { gwc: Math.round(Math.max(lo, Math.min(hi, 50 + ev)) * 100) / 100 };
};
function playReply(a, b, dir, comment, ev) {
  const arm = DIRWORD[dir] || "center", mv = `${a}-${b}`;
  const glyph = arm === "center" ? (+a === +b ? "↕" : +a > +b ? "⥊" : "⥋") : GLYPH[dir];
  return { action: "play", moveText: `[${mv}] ${glyph}`, tile: { top: +a, bottom: +b, id: `${Math.min(a, b)}-${Math.max(a, b)}` }, arm, ...gwcOf(ev),
           move: mv, target: arm, line: `play ${mv} to ${arm}`, comment };
}
const plainReply = (action, comment) => ({ action, moveText: action, line: action, comment });
const bidReply = (points, comment) => ({ phase: "bidding", action: "bid", bid: points / 5, bidPoints: points, moveText: `bid ${pts3(points / 5)}`, amount: points, line: `bid ${pts3(points / 5)}`, comment });
const noBidReply = (comment, ev) => ({ phase: "bidding", action: "pass", bid: 0, moveText: "no bid", ...gwcOf(ev, true), line: "no bid", comment });
const acceptReply = (points, comment) => ({ phase: "bidding", action: "pass", bid: 0, moveText: `accept ${pts3(points / 5)}`, amount: points, line: `accept ${pts3(points / 5)}`, comment });

// BotArena turn prompts are .sbg-like but not always valid .sbg (the you: line is the current rack,
// not the deal; other tags and score lines). This reads what a decision needs: my rack, the tiles
// played this hand in order with their arms, scores and the boneyard count.
function parseTurnPrompt(text) {
  const lines = text.replace(/\r/g, "").split("\n");
  const tag = (k) => { const m = new RegExp(`^\\s*\\[${k}\\s+"?([^"\\]]*)"?\\]`, "mi").exec(text); return m ? m[1].trim() : null; };
  const yourSeat = tag("YourSeat") || tag("View");
  const meLabels = new Set(["you"]);
  if (yourSeat) meLabels.add("p" + yourSeat.replace(/\D/g, ""));
  let start = 0;
  lines.forEach((l, i) => { if (/^\s*#/.test(l)) start = i + 1; });
  const seg = lines.slice(start);
  const tilesOf = (l) => [...l.matchAll(/\[(\d)\D?(\d)\]/g)].map((m) => (+m[1] >= +m[2] ? m[1] + m[2] : m[2] + m[1]));
  let rackLine = null, oppLine = null, scoreLine = null, bone = null;
  for (const l of lines) if (/^\s*score\s*:/i.test(l)) scoreLine = l;
  for (const l of seg) {
    if (/^\s*(you|p\d)\s*:/i.test(l) && (meLabels.has(l.trim().split(/\s*:/)[0].toLowerCase()))) rackLine = l;
    else if (/^\s*(opp|p\d)\s*:/i.test(l)) oppLine = l;
    const b = /boneyard\s*:\s*(\d+)/i.exec(l); if (b) bone = +b[1];
  }
  const plays = [], myPlays = new Set(), myDraws = [];
  let actor = null, bidding = false, started = false;
  for (const l of seg) {
    if (/^\s*(you|opp|p\d)\s*:/i.test(l) || /holds|draws\s*:|^\s*score\s*:|boneyard\s*:|^\s*\[[A-Za-z]/i.test(l)) continue;
    const who = /^\s*(?:\d+\.?\s+)?(you|opp|p\d)\b/i.exec(l);
    if (who) actor = who[1].toLowerCase();
    const mine = actor && meLabels.has(actor);
    if (/\b(bid|no bid|accept)\b/i.test(l)) { bidding = true; if (/starts?\b/i.test(l)) started = true; continue; }
    if (/misplay|expose/i.test(l)) continue;
    const dr = /draw\s*\[(\d)\D?(\d)\]/i.exec(l);
    if (dr) { if (mine) myDraws.push(+dr[1] >= +dr[2] ? dr[1] + dr[2] : dr[2] + dr[1]); continue; }
    if (/\bdraw\b|\bpass\b/i.test(l) && !tileRe.test(l)) continue;
    const m = /\[(\d)\D?(\d)\]\s*([↕↔⥊⥋◎○←→↑↓])?\s*([LRUDClrudc]\b)?/.exec(l) || /(?:^|\s)(\d)-(\d)\s+([LRUDC])\b/.exec(l);
    if (!m) continue;
    const d = m[3] ? (ARROW[m[3]] || m[3].toUpperCase()) : m[4] ? m[4].toUpperCase() : "X";
    plays.push(m[1] + m[2] + d);
    if (mine) myPlays.add(+m[1] >= +m[2] ? m[1] + m[2] : m[2] + m[1]);
  }
  let rack = rackLine ? tilesOf(rackLine) : [];
  if (rack.some((t) => myPlays.has(t))) rack = [...new Set([...rack.filter((t) => !myPlays.has(t)), ...myDraws])];
  const onBoard = new Set(plays.map((p) => (+p[0] >= +p[1] ? p[0] + p[1] : p[1] + p[0])));
  rack = rack.filter((t) => !onBoard.has(t));
  let you = 0, opp = 0;
  if (scoreLine) {
    const named = /you\D*(\d+)\D+opp\D*(\d+)/i.exec(scoreLine);
    const nums = (scoreLine.match(/\d+/g) || []).map(Number);
    if (named) { you = +named[1]; opp = +named[2]; }
    else if (/p1|p2/i.test(scoreLine) && yourSeat === "2" && nums.length >= 4) { you = nums[3]; opp = nums[1]; }
    else if (nums.length >= 4 && /p1|p2/i.test(scoreLine)) { you = nums[1]; opp = nums[3]; }
    else if (nums.length >= 2) { you = nums[0]; opp = nums[1]; }
  }
  const target = +(tag("TargetScore") || 150) || 150;
  return { rack, plays, bone, oppCount: oppLine ? tilesOf(oppLine).length : null, you, opp, target, bidding: bidding && !started && plays.length === 0 };
}

// The engine command for a prompt read by parseTurnPrompt.
function positionCmd(t) {
  const mine = Math.max(1, Math.round((t.target - t.opp) / 5)), theirs = Math.max(1, Math.round((t.target - t.you) / 5));
  let cmd = `position ${t.rack.join(" ")} plays ${t.plays.join(" ")} pools ${mine} ${theirs}`;
  if (t.oppCount) cmd += ` opp ${t.oppCount}`; else if (t.bone !== null) cmd += ` bone ${t.bone}`;
  return cmd + ` search ${dets} ${nodes} ${++seq}`;
}

async function promptMove(E, text) {
  const t = parseTurnPrompt(text);
  if (t.bidding) return [200, noBidReply(`${E.bot.name} passes (bid read from a non-standard prompt)`)];
  if (!t.rack.length) return [400, { error: "INVALID_SBG", message: "no rack found (expected a you: line with your tiles)" }];
  const r = await E.send(positionCmd(t));
  if (!r.ok) return [400, { error: "INVALID_SBG", message: r.error }];
  if (r.action !== "play") return [200, plainReply(r.action, r.action === "draw" ? "No legal play" : "No legal play, boneyard empty")];
  const bad = rejectedPlays(text);
  if (bad.has(playKey(r.tile, r.dir))) {
    // The board built from this prompt is wrong (the referee threw this play out). Without a board
    // there is nothing to search: name a play it has not thrown out yet, this tile first.
    const hiLo = (t) => (+t[0] >= +t[1] ? t[0] + t[1] : t[1] + t[0]);
    for (const tl of [hiLo(r.tile), ...t.rack.map(hiLo).filter((x) => x !== hiLo(r.tile))])
      for (const d of ["L", "R", "U", "D"])
        if (!bad.has(playKey(tl, d))) {
          return [200, playReply(tl[0], tl[1], d, `${tl[0]}-${tl[1]} to ${DIRWORD[d]} (board unknown after a rejected play)`)];
        }
  }
  const dir = DIRWORD[r.dir] ? r.dir : "R";
  let a, b;
  if (dir === "C") [a, b] = [Math.max(+r.tile[0], +r.tile[1]), Math.min(+r.tile[0], +r.tile[1])];
  else {
    const other = +r.tile[0] === r.endPip ? +r.tile[1] : +r.tile[0];
    [a, b] = dir === "R" || dir === "U" ? [r.endPip, other] : [other, r.endPip];
  }
  return [200, playReply(a, b, dir, `${a}-${b} to ${DIRWORD[dir]}${r.points ? `, scoring ${r.points}` : ""}`)];
}

// The written order of a non-double lead cannot be trusted. The .sbg spec says the first pip is
// the left end ([6-4] ⥊, [4-6] ⥋), but BotArena writes our own leads high pip first with ⥊ while
// laying them the way our reply named them (2026-12-05: all six of our non-double leads against
// Bonecrusher Aggro; the next play only fitted the mirrored tile). So the lead is read from the
// plays that follow it: it is flipped when they only fit the other way round. The harpoons are
// rewritten to ↔, the glyph every sbcli build reads.
function leadOf(lines) {
  let start = 0;
  lines.forEach((l, i) => { if (/^\s*#/.test(l)) start = i + 1; });
  let lead = -1, a = 0, b = 0;
  const after = [];
  for (let i = start; i < lines.length; i++) {
    const l = lines[i];
    if (/draw\s*\[/i.test(l) || /misplay|expose/i.test(l)) continue;
    const m = /\[(\d)\D?(\d)\]\s*([↕↔⥊⥋◎○←→↑↓])/.exec(l);
    if (!m) continue;
    if (lead < 0) {
      if (ARROW[m[3]] !== "C" || m[1] === m[2]) return null;
      lead = i; a = +m[1]; b = +m[2];
    } else after.push([+m[1], +m[2], ARROW[m[3]]]);
  }
  return lead < 0 ? null : { lead, a, b, after };
}
const swapLead = (line) => line.replace(/\[(\d)(\D?)(\d)\]/, (_, p, q, r) => `[${r}${q}${p}]`);
function normalizeLead(text) {
  const lines = text.split("\n");
  const L = leadOf(lines);
  if (!L) return text;
  const fit = (left, right) => {
    const e = { L: left, R: right };
    let n = 0;
    for (const [x, y, d] of L.after) {
      if (!(d in e)) break;
      if (e[d] !== x && e[d] !== y) return n - 100;
      n++;
      if (x === y) break;  // a double here becomes the spinner; stop checking
      e[d] = e[d] === x ? y : x;
    }
    return n;
  };
  if (L.after.length && fit(L.b, L.a) > fit(L.a, L.b)) lines[L.lead] = swapLead(lines[L.lead]);
  lines[L.lead] = lines[L.lead].replace(/[⥊⥋]/, "↔");
  return lines.join("\n");
}
// The same transcript with a non-double lead mirrored, or null when there is none to mirror.
function mirroredLead(text) {
  const lines = text.split("\n");
  const L = leadOf(lines);
  if (!L) return null;
  lines[L.lead] = swapLead(lines[L.lead]);
  return lines.join("\n");
}

// Plays the referee has already thrown out on this turn ("you misplay [4-4] ←", each followed by
// a 10-point penalty): as "hi lo @ arm" keys. Sending one again only buys another penalty.
function rejectedPlays(text) {
  const lines = text.replace(/\r/g, "").split("\n");
  const bad = new Set();
  for (let i = lines.length - 1; i >= 0; i--) {
    const l = lines[i];
    if (!l.trim() || /\bpenalty\b/i.test(l)) continue;
    const m = /misplay\s*\[(\d)\D?(\d)\]\s*([↕↔⥊⥋◎○←→↑↓]|[LRUDC]\b)?/i.exec(l);
    if (!m || /^\s*(?:\d+\s+)?opp\b/i.test(l)) break;
    const d = m[3] ? (ARROW[m[3]] || m[3].toUpperCase()) : "C";
    bad.add((+m[1] >= +m[2] ? m[1] + m[2] : m[2] + m[1]) + "@" + d);
  }
  return bad;
}
const playKey = (tile, dir) => (+tile[0] >= +tile[1] ? tile[0] + tile[1] : tile[1] + tile[0]) + "@" + (dir || "C");

// Inside a request: play the transcript through on the engine and return where it stands, or null when
// it is not a game the strict reader accepts. If it does not fit the board, it is tried once more with
// the lead mirrored.
async function replaySbg(E, text) {
  const replay = async (t) => {
    const im = await E.send("import " + t.replace(/\r/g, "").replace(/\n/g, "\\n"));
    if (!im.ok) return null;
    let s = null;
    for (const c of im.log) {
      s = await E.send(c);
      if (!s.ok) return null;
    }
    return s;
  };
  const st = await replay(text);
  if (st) return st;
  const alt = mirroredLead(text);
  return alt ? replay(alt) : null;
}
function notMyTurn(st) {
  if (st.phase !== "play" && st.phase !== "bidding") return [409, { error: "NO_MOVE_EXPECTED", message: `the game is in phase ${st.phase}` }];
  if (st.toMove !== st.me) return [409, { error: "NOT_YOUR_TURN", message: `seat ${st.toMove} is to act; this transcript is from seat ${st.me}` }];
  return null;
}

// A turn prompt -> the engine's move for "you". Valid One Side .sbg is replayed in full (history
// and inference); anything the strict reader rejects goes through parseTurnPrompt instead.
function sbgMove(E, text, opts = {}) {
  text = normalizeLead(cleanTranscript(text));
  const header = text.split("\n").filter((l) => /^\s*#/.test(l)).pop() || "";
  const nonJockey = /The Post\s*\(opp\)/i.test(header);
  const bad = rejectedPlays(text);
  return E.exclusive(async () => {
    const st = await replaySbg(E, text);
    if (!st) return promptMove(E, text);
    const no = notMyTurn(st);
    if (no) return no;
    const a = await E.send(`analyze ${dets} ${nodes} ${++seq}`);
    if (!a.ok) return [500, { error: "ENGINE_ERROR", message: a.error }];
    let n = a.suggestion;
    let ev = null;
    if (!n && Array.isArray(a.moves) && a.moves.length) {
      const sign = st.me === 1 ? 1 : -1;  // analysis values are from Seat 1's side
      const best = a.moves.reduce((b, m) => (!b || sign * m.ev > sign * b.ev ? m : b), null);
      n = best.n;
      ev = sign * best.ev;
    }
    if (!n && st.legal && st.legal.length === 1) n = st.legal[0].n;
    if (!n) return [500, { error: "ENGINE_ERROR", message: "no move found" }];
    // Never repeat a play the referee has just thrown out: take the best one it has not seen.
    const isPlay = (x) => /^\d\d/.test(x);
    const keyOf = (x) => playKey(x.slice(0, 2), (x.split("@")[1] || "")[0]);
    if (bad.size && isPlay(n) && bad.has(keyOf(n))) {
      const sign = st.me === 1 ? 1 : -1;
      const ranked = (Array.isArray(a.moves) ? a.moves : []).filter((m) => isPlay(m.n) && !bad.has(keyOf(m.n))).sort((x, y) => sign * y.ev - sign * x.ev);
      const legal = (st.legal || []).filter((m) => isPlay(m.n) && !bad.has(keyOf(m.n)));
      if (ranked.length) { n = ranked[0].n; ev = sign * ranked[0].ev; }
      else if (legal.length) { n = legal[0].n; ev = null; }
    }
    const note = ev === null ? "" : a.unit === "equity" ? ` (${ev >= 0 ? "+" : ""}${ev.toFixed(1)} equity points)` : ` (expected ${ev >= 0 ? "+" : ""}${ev.toFixed(2)} chips this hand)`;
    if (opts.noRaise && nonJockey && st.phase === "bidding" && /^b\d+$/.test(n)) {
      if (st.bid && st.bid.current > 0) n = "a";      // the jockey has bid over us: let it lead
      else if (+n.slice(1) > 5) n = "b5";             // opening: 5 at most
    }
    // gwc: the engine's chance of winning the game after this action, in percent. Only when it plays
    // by equity (N+) and the number belongs to the action sent: a play it searched, or passing the
    // auction (the jockey then leads for nothing, which is one of the two lines a bid analysis prices).
    // A bid or an accept changes hands at a price the analysis does not report, so those go without.
    const byEquity = a.unit === "equity";
    if (n === "a") return [200, acceptReply(st.bid.current * 5, `${E.bot.name} accepts` + note)];
    if (/^b\d+$/.test(n)) {
      const points = +n.slice(1);  // the engine writes bids in points (b15 = 3 chips), not chips
      if (points === 0) {
        // Values in a bid analysis are from Seat 1's side; passing means the other seat leads.
        const theyLead = st.me === 1 ? a.seat2Leads : -a.seat1Leads;
        return [200, noBidReply(`${E.bot.name} passes` + note, byEquity && a.kind === "bid" ? theyLead : null)];
      }
      return [200, bidReply(points, `${E.bot.name} bids ${points}` + note)];
    }
    if (n[0] === "d") return [200, plainReply("draw", "No legal play")];
    if (n === "p") return [200, plainReply("pass", "No legal play, boneyard empty")];
    const tile = n.slice(0, 2), dir = (n.split("@")[1] || "")[0];
    const gw = byEquity ? ev : null;
    if (!dir) {
      // High pip first: how BotArena writes the lead ([6-4] ⥊).
      const hi = Math.max(+tile[0], +tile[1]), lo = Math.min(+tile[0], +tile[1]);
      return [200, playReply(hi, lo, "C", `Lead ${hi}-${lo}` + note, gw)];
    }
    const end = (st.layout.ends || []).find((e) => e.dir === dir);
    const [pa, pb] = laid(tile, dir, end ? end.pip : +tile[0]);
    const d = ARM[dir] ? dir : "R";
    return [200, playReply(pa, pb, d, `${pa}-${pb} to ${ARM[d]}` + note, gw)];
  });
}

// The pips of a tile as they lie on an arm (.sbg spec, section 5): right and up [matching-outward],
// left and down [outward-matching]. match is the pip of the end it is played on.
function laid(tile, dir, match) {
  const other = +tile[0] === match ? +tile[1] : +tile[0];
  return dir === "R" || dir === "U" ? [match, other] : [other, match];
}

// ---- /api/analyze: up to seven options for "you", best first by the chance of winning the game after each.
const ANALYZE_MAX = 7;
const pct2 = (x) => Math.round(Math.max(0, Math.min(100, x)) * 100) / 100;
// One option in the shape the arena's spec gives (AnalyzeMoveEntry).
function playEntry(tile, dir, match, gwc, pts, ends) {
  const hi = Math.max(+tile[0], +tile[1]), lo = Math.min(+tile[0], +tile[1]);
  const [a, b] = !dir || dir === "C" ? [hi, lo] : laid(tile, dir, match);
  const r = playReply(a, b, dir && dir !== "C" ? dir : "C");
  return { action: "play", moveText: r.moveText, move: r.move, tile: r.tile, arm: r.arm, scoredPoints: pts, newOpenEnds: ends, gwc: pct2(gwc) };
}
const otherEntry = (action, gwc) => ({ action, moveText: action, move: action, scoredPoints: 0, gwc: pct2(gwc) });

// What each bid is worth once the auction is over. prices: [points, I lead having paid it, they lead
// having paid it], in points of game win chance for me. Either side can raise or accept, so a bid is worth the
// least the other side can leave me with, and what I can answer to a raise counts too. The other side is taken
// to see the lead as I do: it knows its own tiles, so in a real auction it may stop sooner or go further.
function auction(prices, standing, maxMe, maxOpp) {
  const at = new Map(prices.map(([b, lead, cede]) => [b, { lead, cede }]));
  const top = Math.max(...at.keys()), mine = new Map(), theirs = new Map();  // value of my bid b / of their bid b standing
  for (let b = top; b >= 5; b -= 5) {
    let r = Infinity, m = -Infinity;
    for (let x = b + 5; x <= top; x += 5) {
      if (x <= maxOpp) r = Math.min(r, theirs.get(x));
      if (x <= maxMe) m = Math.max(m, mine.get(x));
    }
    mine.set(b, Math.min(at.get(b).lead, r));
    theirs.set(b, Math.max(at.get(b).cede, m));
  }
  const out = [{ points: null, v: at.get(standing) ? at.get(standing).cede : at.get(0).cede }];  // no bid, or accept
  for (let b = standing + 5; b <= Math.min(maxMe, top); b += 5) out.push({ points: b, v: mine.get(b) });
  return out;
}

async function analyzeSbg(E, text) {
  text = normalizeLead(cleanTranscript(text));
  const bad = rejectedPlays(text);
  return E.exclusive(async () => {
    const st = await replaySbg(E, text);
    if (!st) return analyzePrompt(E, text, bad);
    const no = notMyTurn(st);
    if (no) return no;
    const a = await E.send(`analyze ${dets} ${nodes} ${++seq} detail`);
    if (!a.ok) return [500, { error: "ENGINE_ERROR", message: a.error }];
    const sign = st.me === 1 ? 1 : -1;  // analysis values are from Seat 1's side
    if (a.kind === "bid") {
      if (!Array.isArray(a.prices)) return [501, { error: "ENGINE_TOO_OLD", message: "this sbcli does not report bids at their prices" }];
      const cur = st.bid.current * 5, list = auction(a.prices, cur, st.bid.maxMe * 5, st.bid.maxOpp * 5);
      // Bids that are worth the same come lowest first, the engine's own choice before the rest.
      const own = (x) => (x.points === null ? a.suggestion === "b0" || a.suggestion === "a" : a.suggestion === `b${x.points}`);
      list.forEach((x) => { x.gwc = Math.round(Math.max(0.01, Math.min(99.99, 50 + x.v)) * 100) / 100; });
      list.sort((x, y) => y.gwc - x.gwc || own(y) - own(x) || (x.points ?? 0) - (y.points ?? 0));
      return [200, list.slice(0, ANALYZE_MAX).map(({ points, gwc }) => {
        const text = points !== null ? `bid ${pts3(points / 5)}` : cur ? `accept ${pts3(cur / 5)}` : "no bid";
        return { action: points === null ? "pass" : "bid", moveText: text, move: text, bid: (points ?? 0) / 5, bidPoints: points ?? 0, scoredPoints: 0, gwc };
      })];
    }
    const list = (a.moves || []).map((m) => {
      // N+ ranks by the chance itself. N and N- play by chips, so theirs is the game chance of the same lines.
      const gwc = a.unit === "equity" ? 50 + sign * m.ev : 100 * m.game;
      if (m.n[0] === "d") return otherEntry("draw", gwc);
      if (m.n === "p") return otherEntry("pass", gwc);
      const tile = m.n.slice(0, 2), dir = (m.n.split("@")[1] || "")[0], end = (st.layout.ends || []).find((e) => e.dir === dir);
      return bad.has(playKey(tile, dir)) ? null : playEntry(tile, dir, end ? end.pip : +tile[0], gwc, m.pts, m.ends);
    }).filter(Boolean);
    return ranked(list);
  });
}
function ranked(list) {
  if (!list.length) return [409, { error: "NO_MOVE_EXPECTED", message: "no legal move here" }];
  return [200, list.sort((x, y) => y.gwc - x.gwc).slice(0, ANALYZE_MAX)];
}
// A prompt the strict reader does not accept (the arena's own probe is one: its rack is short and the lead
// is not in it): the board and rack it shows, searched with no history.
async function analyzePrompt(E, text, bad) {
  const t = parseTurnPrompt(text);
  if (t.bidding) return [422, { error: "INVALID_SBG", message: "the auction could not be read from this transcript" }];
  if (!t.rack.length) return [400, { error: "INVALID_SBG", message: "no rack found (expected a you: line with your tiles)" }];
  const r = await E.send(positionCmd(t) + " rank");
  if (!r.ok) return [400, { error: "INVALID_SBG", message: r.error }];
  if (!Array.isArray(r.moves)) return [501, { error: "ENGINE_TOO_OLD", message: "this sbcli does not rank a bare position" }];
  return ranked(r.moves.map((m) => {
    const gwc = r.unit === "equity" ? 50 + m.ev : 100 * m.game;  // from my side here
    if (m.action !== "play") return otherEntry(m.action, gwc);
    return bad.has(playKey(m.tile, m.dir)) ? null : playEntry(m.tile, m.dir, m.endPip, gwc, m.pts, m.ends);
  }).filter(Boolean));
}

async function move(E, body) {
  if (!body || typeof body !== "object") return [400, { error: "INVALID_REQUEST", message: "JSON body required" }];
  if (body.gameCategory && body.gameCategory !== "dominoes") return [422, { error: "INCOMPATIBLE_RULE_MISMATCH", message: `gameCategory ${body.gameCategory}` }];
  if (body.variant && body.variant !== VARIANT) return [422, { error: "INCOMPATIBLE_RULE_MISMATCH", message: `expected variant ${VARIANT}, got ${body.variant}` }];
  if (body.phase === "bidding" || body.phase === "bid") {
    // OBDP has no bidding fields yet, so there is nothing to search: decline.
    return [200, { bid: 0, move: null, comment: `OBDP defines no bidding request yet; ${E.bot.name} passes` }];
  }
  const hand = Array.isArray(body.hand) ? body.hand.map(tileCode) : [];
  if (!hand.length || hand.includes(null)) return [400, { error: "INVALID_REQUEST", message: 'hand must be tiles like "6-4"' }];
  const raw = Array.isArray(body.openEnds) ? body.openEnds : Array.isArray(body.currentBoardEnds) ? body.currentBoardEnds : [];
  const ends = raw.filter((e) => e !== null && e !== undefined);
  if (!ends.every((e) => Number.isInteger(e) && e >= 0 && e <= 6)) return [400, { error: "INVALID_REQUEST", message: "open ends must be pips 0-6" }];
  const target = +body.targetScore || 150;
  const mine = Math.max(1, Math.round((target - (+body.opponentScore || 0)) / 5));
  const theirs = Math.max(1, Math.round((target - (+body.myScore || 0)) / 5));
  const opp = +(body.opponentHandSize ?? body.oppHandSize ?? body.opponentTileCount ?? 0);
  let cmd = `position ${hand.join(" ")} ends ${ends.join(" ")} pools ${mine} ${theirs} search ${dets} ${nodes} ${++seq}`;
  if (opp > 0) cmd += ` opp ${opp}`;
  const r = await E.engine(cmd);
  if (!r.ok) return [400, { error: "INVALID_REQUEST", message: r.error }];
  if (r.action !== "play") return [200, { move: null, action: r.action, targetEnd: null, comment: r.action === "draw" ? "No legal play: draw from the boneyard" : "No legal play: pass" }];
  const tile = `${r.tile[0]}-${r.tile[1]}`;
  return [200, {
    move: tile,
    targetEnd: r.endPip < 0 ? null : r.endPip,
    comment: r.endPip < 0 ? `Lead ${tile}${r.points ? `, scoring ${r.points}` : ""}` : `${tile} on the ${r.endPip} end; open ends total ${r.countAfter}${r.points ? `, scoring ${r.points}` : ""}`,
  }];
}

const server = http.createServer((req, res) => {
  const t0 = Date.now();
  let body = "";
  req.on("data", (d) => { body += d; if (body.length > 65536) req.destroy(); });
  req.on("end", async () => {
    let status = 404, out = { error: "NOT_FOUND" }, parsed = null, wantText = false, botKey, variantName;
    try {
      // /nplus/api/move -> bot N+, rest "/api/move". No bot in the path: the default bot.
      const full = req.url.split("?")[0];
      const parts = full.split("/");
      let seg = "";
      try { seg = decodeURIComponent(parts[1] || "").toLowerCase(); } catch {}
      const named = Object.prototype.hasOwnProperty.call(SEGMENT, seg) ? SEGMENT[seg] : null;
      if (VARIANT_OF[seg]) variantName = seg;
      const E = named ? engines[named] : defaultEngine();
      const prefix = named ? "/" + parts[1] : "";
      const url = named ? "/" + parts.slice(2).join("/") : full;
      const isAnalyze = url === "/api/analyze" || url === "/analyze";
      botKey = E && (isAnalyze || url === "/api/move" || url === "/move" || url === "/api/health" || url === "/health" || url === "/") ? E.key : undefined;
      if (req.method === "OPTIONS") { status = 204; out = null; }
      else if (req.method === "GET" && !named && (url === "/api/bots" || url === "/bots")) { status = 200; out = { bots: botList() }; }
      else if (named && !E) { status = 404; out = { error: "BOT_NOT_STARTED", message: `${named} is not one of this server's bots (--bots)` }; }
      else if (!E.up && botKey) { status = 503; out = { error: "BOT_UNAVAILABLE", message: `${E.bot.name}: ${E.error}` }; }
      else if (req.method === "GET" && (url === "/api/health" || url === "/health" || url === "/")) { status = 200; out = health(E, prefix); }
      else if (isAnalyze) {
        if (req.method !== "POST") { status = 405; out = { error: "POST required" }; }
        else {
          try { parsed = JSON.parse(body || "null"); } catch { parsed = undefined; }
          const text = parsed === undefined ? body : parsed && typeof parsed === "object" ? parsed.sbg ?? parsed.prompt : null;
          if (parsed && typeof parsed === "object" && ((parsed.gameCategory && parsed.gameCategory !== "dominoes") || (parsed.variant && parsed.variant !== VARIANT)))
            [status, out] = [422, { error: "INCOMPATIBLE_RULE_MISMATCH", message: `this bot plays ${VARIANT}` }];
          else if (typeof text === "string" && text.trim()) [status, out] = await analyzeSbg(E, text);
          else [status, out] = [400, { error: "INVALID_REQUEST", message: 'send a One Side .sbg transcript, or JSON with it in "sbg"' }];
        }
      }
      else if (url === "/api/move" || url === "/move" || (url === "/" && req.method === "POST")) {
        if (req.method !== "POST") { status = 405; out = { error: "POST required" }; }
        else {
          const ct = String(req.headers["content-type"] || "");
          try { parsed = JSON.parse(body || "null"); } catch { parsed = undefined; }
          const sbgText = parsed === undefined ? body : parsed && typeof parsed === "object" ? (typeof parsed.sbg === "string" ? parsed.sbg : typeof parsed.prompt === "string" ? parsed.prompt : null) : null;
          if (sbgText && sbgText.trim()) {
            const accept = String(req.headers["accept"] || "");
            wantText = !/json/i.test(accept) && (parsed === undefined || ct.startsWith("text/"));
            [status, out] = await sbgMove(E, sbgText, VARIANT_OF[seg] || {});
            // BotArena reads the JSON "move" field for every action (seen 2026-11-10: a bid or accept
            // reply without it halted the duel with 'Cannot parse engine move from: ""').
            if (status === 200 && out && out.move === undefined && out.line) out.move = out.line;
            const mid = /^\s*\[MatchID\s+"([^"]*)"\]/im.exec(sbgText);
            if (status === 200 && out && mid && mid[1]) out.matchId = mid[1];
          } else if (parsed === undefined) {
            [status, out] = [400, { error: "INVALID_REQUEST", message: "send a One Side .sbg transcript (text/plain) or JSON" }];
          } else {
            [status, out] = await move(E, parsed);
          }
          if (status === 200) { out.timeMs = Date.now() - t0; E.latencies.push(out.timeMs); if (E.latencies.length > 50) E.latencies.shift(); }
        }
      }
    } catch (e) { status = 500; out = { error: "ENGINE_ERROR", message: String(e && e.message || e) }; }
    const textReply = wantText && status === 200 && out && out.line;
    res.writeHead(status, {
      "Content-Type": textReply ? "text/plain; charset=utf-8" : "application/json", "Access-Control-Allow-Origin": "*",
      "Access-Control-Allow-Methods": "GET, POST, OPTIONS", "Access-Control-Allow-Headers": "Content-Type, Accept, Authorization",
    });
    res.end(out === null ? "" : textReply ? (out.moveText || out.line) : JSON.stringify(out));
    const entry = { time: new Date().toISOString(), bot: botKey, ...(variantName ? { variant: variantName } : {}), method: req.method, url: req.url, from: req.headers["x-forwarded-for"] || req.socket.remoteAddress, ua: req.headers["user-agent"], type: req.headers["content-type"], accept: req.headers["accept"], sent: textReply ? "text" : "json", body: parsed ?? (body || undefined), status, reply: out, ms: Date.now() - t0 };
    fs.appendFile(logFile, JSON.stringify(entry) + "\n", () => {});
    console.log(`${entry.time} ${botKey ? "[" + botKey + "] " : ""}${req.method} ${req.url} -> ${status} ${Array.isArray(out) ? `${out.length} options, best ${out[0].moveText} ${out[0].gwc}%` : out && out.move !== undefined ? out.move ?? out.action : ""} (${entry.ms} ms)`);
  });
});
await Promise.all(Object.values(engines).map((E) => E.ready));
await new Promise((r) => setTimeout(r, 300));  // let the engines report their models
server.listen(port, "127.0.0.1", () => {
  console.log(`Flightline BotArena endpoint on http://127.0.0.1:${port} (${dets} x ${nodes}, ${perBot} engine program${perBot > 1 ? "s" : ""} per bot). Log: ${logFile}`);
  for (const b of botList())
    console.log(b.up ? `  ${b.name} v${b.version}${b.default ? " (also the bare /api paths)" : ""}: ${b.health}, ${b.move}   [${b.models}]` : `  ${b.name}: NOT RUNNING, ${b.error}`);
  if (!Object.values(engines).some((E) => E.up)) console.log("No bot is up. Is this the new sbcli.exe (it must know --bot)?");
  // Version 6 reads the opponent's plays, and for that it needs read.bin in the models folder.
  for (const E of Object.values(engines))
    if (E.up && E.key !== "N-" && +String(E.bot.version).split(".")[0] >= 6 && !/choice model/.test(E.modelsLine))
      console.log(`WARNING: ${E.bot.name} has no choice model (read.bin is not in the models folder), so it plays as version 5.`);
});
