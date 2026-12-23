// Fits the choice model (read.bin, how a player picks their plays) to one opponent, and says whether
// the fit is real before anything long is run on it.
//
//   node arena/train_reader.mjs --sbread PATH --player NAME --records A.sbg,B.sbg --base DIR --out DIR
//                               [--mix DUEL.sbg,DUEL.sbg] [--mix-games 600] [--own DUEL.sbg --own-games 700]
//                               [--dir train-reader] [--folds 5] [--workers N] [--guard DIR,DIR] [--quick 1]
//
// --records  games of that opponent (both hands shown). --base: the models folder to start from.
// --out      the new models folder (written only if the gate is passed).
// --mix      records of other players: the settings are tried without them and with them as half the rows.
// --own      a record of our own games that no model was trained on (its first --own-games games), to show
//            what is given up elsewhere.
// --guard    result folders played with the new model. If they hold games and the inputs here have
//            changed, this stops: one folder must not hold games of two models.
//
// 1. The deals (seeds) are split into folds. The two games of a pair share their deal, so a deal is
//    never on both sides of a split.
// 2. Every setting (learning rate, epochs, mix) is trained from the base model on four folds and
//    scored on the fifth.
// 3. The gate: on games not trained on, is the log loss of the opponent's plays clearly lower than
//    the base model's? The setting used for a fold is the one that did best on the OTHER folds, so
//    trying many settings does not flatter the result. Ranges come from resampling whole deals.
// 4. If it passes, the best setting is trained on every game and written to --out.
//
// Exit code: 0 passed, 3 not passed (no model written), 1 something went wrong.
// Output: <dir>/REPORT.md, <dir>/gate.json, <dir>/settings.csv. Finished work with the same inputs is not repeated.

import fs from "fs";
import os from "os";
import path from "path";
import crypto from "crypto";
import { spawn } from "child_process";

const args = {};
for (let i = 2; i < process.argv.length; i++) {
  const k = process.argv[i].replace(/^--/, "");
  const v = process.argv[i + 1];
  if (v === undefined || v.startsWith("--")) args[k] = "1"; else { args[k] = v; i++; }
}
const list = (s) => (s || "").split(",").filter(Boolean);
const cfg = {
  sbread: args.sbread, player: args.player, records: list(args.records), base: args.base, out: args.out,
  mix: list(args.mix), mixGames: +(args["mix-games"] ?? 600), own: args.own || "", ownGames: +(args["own-games"] ?? 700),
  dir: args.dir ?? "train-reader", folds: +(args.folds ?? 5), workers: +(args.workers ?? Math.max(1, os.cpus().length - 1)),
  guard: list(args.guard), quick: !!args.quick,
};
const stop = (msg) => { console.error("\n" + msg); process.exit(1); };
for (const k of ["sbread", "player", "base", "out"]) if (!cfg[k]) stop(`--${k} is required`);
if (!cfg.records.length) stop("--records is required");
const baseModel = path.join(cfg.base, "read.bin"), outModel = path.join(cfg.out, "read.bin");
for (const f of [cfg.sbread, baseModel, ...cfg.records, ...cfg.mix, ...(cfg.own ? [cfg.own] : [])]) if (!fs.existsSync(f)) stop(`not found: ${f}`);
if (path.resolve(cfg.base) === path.resolve(cfg.out)) stop("--out must not be the --base folder");

const LRS = cfg.quick ? [1e-4] : [1e-5, 3e-5, 1e-4, 3e-4];
const EPOCHS = cfg.quick ? [6] : [3, 6, 12, 24];
const SHARES = cfg.mix.length ? [0, 0.5] : [0];
const settings = SHARES.flatMap((mix) => LRS.flatMap((lr) => EPOCHS.map((epochs) => ({ mix, lr, epochs }))));
const nameOf = (s) => `learning rate ${s.lr}, ${s.epochs} epochs, ${s.mix ? `half ${cfg.player}, half other rows` : `${cfg.player} only`}`;
const idOf = (s) => `lr${s.lr}-e${s.epochs}-m${s.mix}`;

const sha = (f) => crypto.createHash("sha256").update(fs.readFileSync(f)).digest("hex");
const fingerprint = crypto.createHash("sha256").update(JSON.stringify({
  v: 1, sbread: sha(cfg.sbread), base: sha(baseModel), records: cfg.records.map(sha), mix: cfg.mix.map(sha), own: cfg.own ? sha(cfg.own) : "",
  player: cfg.player, mixGames: cfg.mixGames, ownGames: cfg.ownGames, folds: cfg.folds, settings,
})).digest("hex");
const gateFile = path.join(cfg.dir, "gate.json");
const say = (g) => {
  console.log(`\n${g.headline}\n${g.tiles}\nReport: ${path.join(cfg.dir, "REPORT.md")}`);
  process.exit(g.passed ? 0 : 3);
};
if (fs.existsSync(gateFile)) {
  const g = JSON.parse(fs.readFileSync(gateFile, "utf8"));
  if (g.fingerprint === fingerprint && (!g.passed || (fs.existsSync(outModel) && sha(outModel) === g.model))) {
    console.log("Training was already done with these records and settings.");
    say(g);
  }
}
// Something changed, or nothing was finished: a new model is coming.
for (const d of cfg.guard) if (fs.existsSync(path.join(d, "games.csv"))) stop(`${d} already holds games played with an earlier model, and the training inputs have changed since.\nRename or delete ${d} first, then run this again.`);

const tmp = path.join(cfg.dir, "work", fingerprint.slice(0, 12));
fs.mkdirSync(tmp, { recursive: true });
// A result file that is there is whole (it gets its name last), so a run that was stopped carries on.
const once = async (file, make) => { if (fs.existsSync(file)) return; await make(file + ".tmp"); fs.renameSync(file + ".tmp", file); };
const run = (a) => new Promise((res, rej) => {
  const p = spawn(cfg.sbread, a, { stdio: ["ignore", "pipe", "pipe"] });
  let out = "", err = "";
  p.stdout.on("data", (d) => { out += d; });
  p.stderr.on("data", (d) => { err += d; });
  p.on("error", (e) => rej(new Error(`cannot start ${cfg.sbread}: ${e.message}`)));
  p.on("exit", (code) => (code === 0 ? res(out) : rej(new Error(`sbread ${a.join(" ")}\nstopped with code ${code}\n${out.slice(-500)}${err.slice(-500)}`))));
});
async function pool(jobs, label) {
  let next = 0, done = 0, shown = 0;
  const t0 = Date.now();
  await Promise.all(Array.from({ length: Math.min(cfg.workers, jobs.length) }, async () => {
    while (next < jobs.length) {
      await jobs[next++]();
      done++;
      if (Date.now() - shown > 15000 || done === jobs.length) { shown = Date.now(); console.log(`  ${label}: ${done} of ${jobs.length} (${((Date.now() - t0) / 1000).toFixed(0)} s)`); }
    }
  }));
}
function rng32(a) { return () => { a = (a + 0x6D2B79F5) | 0; let t = Math.imul(a ^ (a >>> 15), 1 | a); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }
const readCsv = (f) => {
  const [h, ...ls] = fs.readFileSync(f, "utf8").split(/\r?\n/).filter(Boolean);
  const names = h.split(",");
  return ls.map((l) => Object.fromEntries(l.split(",").map((x, i) => [names[i], names[i] === "deal" ? x : +x])));
};

try { await main(); } catch (e) { stop(String(e && e.message || e)); }

async function main() {
  // ---- the games, by deal
  const games = [];
  for (const f of cfg.records)
    for (const g of fs.readFileSync(f, "utf8").replace(/\r\n/g, "\n").split("\n===\n")) {
      if (!g.includes("[Round")) continue;
      const seed = /\[Round "[^"]*Seed (\d+)/.exec(g);
      if (!seed) stop(`${f}: a game without a seed in its [Round] line; its deal cannot be kept on one side of the split.`);
      if (!["P1", "P2"].some((p) => (new RegExp(`\\[${p} "([^"]*)"`).exec(g) || ["", ""])[1].includes(cfg.player))) continue;
      games.push({ seed: seed[1], text: g.trim() });
    }
  const texts = new Set(games.map((g) => g.text));
  if (texts.size !== games.length) stop(`${games.length - texts.size} games are in the records twice. Give each record once.`);
  const seeds = [...new Set(games.map((g) => g.seed))].sort((a, b) => a - b);
  if (seeds.length < cfg.folds * 4) stop(`only ${seeds.length} deals with ${cfg.player}: too few to split`);
  const r = rng32(20261223);
  for (let i = seeds.length - 1; i > 0; i--) { const j = Math.floor(r() * (i + 1)); [seeds[i], seeds[j]] = [seeds[j], seeds[i]]; }
  const foldOf = new Map(seeds.map((s, i) => [s, i % cfg.folds]));
  const K = [...Array(cfg.folds).keys()];
  const sbgOf = (k) => path.join(tmp, `fold${k}.sbg`), rowsOf = (k) => path.join(tmp, `fold${k}.rows`);
  for (const k of K) fs.writeFileSync(sbgOf(k), games.filter((g) => foldOf.get(g.seed) === k).map((g) => g.text + "\n").join("\n===\n\n"));
  console.log(`${games.length} games with ${cfg.player}, ${seeds.length} deals, ${cfg.folds} folds. ${settings.length} settings to try.`);

  // ---- rows
  const said = [];
  await pool(K.map((k) => async () => { said[k] = await run(["plays", sbgOf(k), "--player", cfg.player, "--out", rowsOf(k)]); }), "reading the records");
  const unusable = said.reduce((a, s) => a + +(/(\d+) records not usable/.exec(s) || [0, 0])[1], 0);
  if (unusable > games.length / 100) stop(`${unusable} of ${games.length} games could not be replayed to the end. Training on what is left would be on the wrong data.`);
  const mixRows = path.join(tmp, "mix.rows");
  if (cfg.mix.length) {
    await pool(cfg.mix.map((f, i) => () => run(["plays", f, "--games", String(cfg.mixGames), "--out", path.join(tmp, `mix${i}.rows`)])), "reading the other games");
    fs.writeFileSync(mixRows, Buffer.concat(cfg.mix.map((_, i) => fs.readFileSync(path.join(tmp, `mix${i}.rows`)))));
  }
  const train = (s, rows, file) => once(file, (out) => run(["train", ...rows, "--from", baseModel, "--out", out, "--lr", String(s.lr), "--epochs", String(s.epochs), "--holdout", "0", "--threads", "1", ...(s.mix ? ["--mix", mixRows, "--mix-share", String(s.mix)] : [])]));
  const score = async (models, file, player, tag, extra = []) => { const csv = path.join(tmp, `score-${tag}.csv`); await run(["score", file, "--models", models, ...(player ? ["--player", player] : []), "--csv", csv, ...extra]); return readCsv(csv); };

  // ---- every setting on every fold
  const base = [];
  await pool(K.map((k) => async () => { base[k] = await score(cfg.base, sbgOf(k), cfg.player, `base-${k}`); }), "the current model");
  const cvDir = (s, k) => path.join(tmp, "cv", idOf(s), String(k));
  const cv = settings.map(() => []);
  await pool(settings.flatMap((s, i) => K.map((k) => async () => {
    fs.mkdirSync(cvDir(s, k), { recursive: true });
    await train(s, K.filter((x) => x !== k).map(rowsOf), path.join(cvDir(s, k), "read.bin"));
    cv[i][k] = await score(cvDir(s, k), sbgOf(k), cfg.player, `${idOf(s)}-${k}`);
  })), "training and scoring");
  const total = (parts) => { let n = 0, f = 0, l = 0; for (const x of parts.flat()) n += x.decisions, f += x.first_pick, l += x.log_loss; return { n, first: f / n, loss: l / n }; };
  const bestOn = (folds) => settings.map((_, i) => i).reduce((b, i) => (total(folds.map((k) => cv[i][k])).loss < total(folds.map((k) => cv[b][k])).loss ? i : b));
  const pick = bestOn(K);
  const pickFor = K.map((k) => bestOn(K.filter((x) => x !== k)));
  fs.writeFileSync(path.join(cfg.dir, "settings.csv"), "learning_rate,epochs,mix_share,first_pick,log_loss\n" + settings.map((s, i) => { const t = total(cv[i]); return `${s.lr},${s.epochs},${s.mix},${t.first.toFixed(5)},${t.loss.toFixed(5)}`; }).join("\n") + "\n");
  const modelFor = (k) => cvDir(settings[pickFor[k]], k);

  // ---- old against new on games not trained on, ranges over whole deals
  // rows: [{deal, w, a, b}] with sums (a old, b new) over w items; returns means and the range of b - a.
  const R = cfg.quick ? 1000 : 4000;
  const compare = (rows) => {
    const by = new Map();
    for (const x of rows) { const q = by.get(x.deal) || [0, 0, 0]; q[0] += x.w; q[1] += x.a; q[2] += x.b; by.set(x.deal, q); }
    const d = [...by.values()], u = rng32(7), diffs = [];
    const sum = (v) => v.reduce((s, q) => [s[0] + q[0], s[1] + q[1], s[2] + q[2]], [0, 0, 0]);
    const [w, a, b] = sum(d);
    for (let i = 0; i < R; i++) {
      let W = 0, A = 0, B = 0;
      for (let j = 0; j < d.length; j++) { const q = d[Math.floor(u() * d.length)]; W += q[0]; A += q[1]; B += q[2]; }
      if (W) diffs.push((B - A) / W);
    }
    diffs.sort((x, y) => x - y);
    return { n: w, old: a / w, new: b / w, diff: (b - a) / w, lo: diffs[Math.floor(diffs.length * 0.025)], hi: diffs[Math.min(diffs.length - 1, Math.floor(diffs.length * 0.975))] };
  };
  const pair = (A, B, f) => A.map((x, i) => { const y = B[i]; if (!y || y.game !== x.game || y.decisions !== x.decisions) throw new Error("the two models were scored on different decisions"); return { deal: x.deal, w: x.decisions, a: x[f], b: y[f] }; });
  const res = {};
  const mine = K.flatMap((k) => pair(base[k], cv[pickFor[k]][k], "log_loss"));
  res.loss = compare(mine);
  res.first = compare(K.flatMap((k) => pair(base[k], cv[pickFor[k]][k], "first_pick")));

  // The same games' other player (us), and our own games that no model was trained on.
  const ours = "Flightline", oldF = [], newF = [];
  await pool(K.flatMap((k) => [async () => { oldF[k] = await score(cfg.base, sbgOf(k), ours, `us-base-${k}`); }, async () => { newF[k] = await score(modelFor(k), sbgOf(k), ours, `us-new-${k}`); }]), `${ours}'s plays`);
  res.oursLoss = compare(K.flatMap((k) => pair(oldF[k], newF[k], "log_loss")));
  res.oursFirst = compare(K.flatMap((k) => pair(oldF[k], newF[k], "first_pick")));

  // Reading: chance put on a tile the opponent really holds, from our seat.
  const oldC = [], newC = [], every = cfg.quick ? "6" : "1";
  const check = async (models, k, tag) => { const csv = path.join(tmp, `check-${tag}-${k}.csv`); await once(csv, (out) => run(["check", sbgOf(k), "--models", models, "--player", cfg.player, "--every", every, "--csv", out])); return readCsv(csv); };
  await pool(K.flatMap((k) => [async () => { oldC[k] = await check(cfg.base, k, "base"); }, async () => { newC[k] = await check(modelFor(k), k, "new"); }]), "reading their tiles");
  const tilesFor = (lo, hi, f) => compare(K.flatMap((k) => oldC[k].map((x, i) => { const y = newC[k][i]; if (!y || Math.abs(y.today - x.today) > 1e-6) throw new Error("the two models were checked on different positions"); return { deal: x.deal, w: 1, a: x[f], b: y[f], nr: x.plays_read }; }).filter((x) => x.nr >= lo && x.nr <= hi)));
  res.tiles24 = tilesFor(2, 4, "reading"); res.tiles5 = tilesFor(5, 99, "reading"); res.tilesLoss = tilesFor(1, 99, "loss_reading");

  // ---- the gate, and the final model
  const passed = res.loss.hi < 0;
  let model = "";
  if (passed) {
    const final = path.join(tmp, "final");
    fs.mkdirSync(final, { recursive: true });
    await train(settings[pick], K.map(rowsOf), path.join(final, "read.bin"));
    if (cfg.own) {
      const extra = ["--games", String(cfg.ownGames)];
      const A = await score(cfg.base, cfg.own, "", "own-base", extra), B = await score(final, cfg.own, "", "own-new", extra);
      // Rounds 2k+1 and 2k+2 of a duel are the same deal.
      const byPair = (rows) => rows.map((x) => ({ ...x, deal: String(Math.floor((+x.deal - 1) / 2)) }));
      res.ownLoss = compare(pair(byPair(A), byPair(B), "log_loss")); res.ownFirst = compare(pair(byPair(A), byPair(B), "first_pick"));
    }
    fs.mkdirSync(cfg.out, { recursive: true });
    for (const f of ["eval.bin", "bid.bin", "info.bin"]) if (fs.existsSync(path.join(cfg.base, f))) fs.copyFileSync(path.join(cfg.base, f), path.join(cfg.out, f));
    fs.copyFileSync(path.join(final, "read.bin"), outModel);
    model = sha(outModel);
  }

  // ---- report
  const p1 = (x) => (100 * x).toFixed(1) + "%", s1 = (x) => (x >= 0 ? "+" : "") + (100 * x).toFixed(1), l3 = (x) => x.toFixed(4), s4 = (x) => (x >= 0 ? "+" : "") + x.toFixed(4);
  const lossRow = (t, x) => `| ${t} | ${x.n} | ${l3(x.old)} | ${l3(x.new)} | ${s4(x.diff)} | ${s4(x.lo)} to ${s4(x.hi)} |`;
  const pctRow = (t, x) => `| ${t} | ${x.n} | ${p1(x.old)} | ${p1(x.new)} | ${s1(x.diff)} | ${s1(x.lo)} to ${s1(x.hi)} |`;
  const headline = passed
    ? `PASSED: on games it was not trained on, the new model predicts ${cfg.player}'s plays better (log loss ${l3(res.loss.old)} to ${l3(res.loss.new)}, change ${s4(res.loss.lo)} to ${s4(res.loss.hi)}).`
    : `NOT PASSED: on games it was not trained on, the new model is not clearly better at predicting ${cfg.player}'s plays (log loss ${l3(res.loss.old)} to ${l3(res.loss.new)}, change ${s4(res.loss.lo)} to ${s4(res.loss.hi)}). No model was written, and the long runs should not be played.`;
  // Predicting the plays is the means; knowing the tiles is what the engine uses.
  const t = res.tilesLoss, tilesWord = t.hi < 0 ? "better" : t.lo > 0 ? "worse" : "no different, as far as this shows";
  const tiles = `Reading ${cfg.player}'s tiles, which is what the engine uses it for: ${tilesWord} (log loss per hidden tile ${s4(t.diff)}, ${(100 * t.diff / t.old).toFixed(1)}%). Chance put on a tile they hold: ${p1(res.tiles24.old)} to ${p1(res.tiles24.new)} with 2 to 4 plays read, ${p1(res.tiles5.old)} to ${p1(res.tiles5.new)} with 5 or more.`;
  const top = settings.map((s, i) => ({ s, t: total(cv[i]) })).sort((a, b) => a.t.loss - b.t.loss);
  const lines = [
    `# The choice model fitted to ${cfg.player}`, "", `**${headline}**`, "", tiles, "",
    `${games.length} games, ${seeds.length} deals, ${res.loss.n} decisions by ${cfg.player}. ${cfg.folds} folds, split by deal. Everything in the first table is on games the model scored was not trained on; the setting for each fold was chosen on the other folds. The range is 95%, from resampling whole deals.`, "",
    "| Lower is better | Decisions | Old model | New model | Change | 95% range |", "|---|---|---|---|---|---|",
    lossRow(`Log loss, ${cfg.player}'s plays (the gate)`, res.loss), lossRow(`Log loss, ${ours}'s plays in the same games`, res.oursLoss),
    ...(res.ownLoss ? [lossRow(`Log loss, ${ours} against itself (final model)`, res.ownLoss)] : []),
    lossRow(`Log loss per hidden tile, reading ${cfg.player} (positions, 1 or more plays read)`, res.tilesLoss), "",
    "| Higher is better | Number | Old model | New model | Change | 95% range |", "|---|---|---|---|---|---|",
    pctRow(`First pick is the play made, ${cfg.player}`, res.first), pctRow(`First pick is the play made, ${ours} in the same games`, res.oursFirst),
    ...(res.ownFirst ? [pctRow(`First pick is the play made, ${ours} against itself (final model)`, res.ownFirst)] : []),
    pctRow(`Chance put on a tile ${cfg.player} holds, 2 to 4 plays read (positions)`, res.tiles24), pctRow(`The same, 5 or more plays read (positions)`, res.tiles5), "",
    "## Settings", "", `Best over all folds${passed ? " (used for the final model, trained on every game)" : ""}: ${nameOf(settings[pick])}.`, `For the five folds the other folds chose: ${[...new Set(pickFor)].map((i) => nameOf(settings[i])).join("; ")}.`.replace("five", String(cfg.folds)), "",
    "| Setting | First pick | Log loss |", "|---|---|---|", ...top.slice(0, 6).map((x) => `| ${nameOf(x.s)} | ${p1(x.t.first)} | ${l3(x.t.loss)} |`), "",
    `All ${settings.length} are in settings.csv. A best setting at the edge of what was tried means a wider search could still help.`, "",
    "## Made from", "", `- Records: ${cfg.records.map((f) => path.basename(f)).join(", ")}`, `- Started from: ${cfg.base}`, ...(cfg.mix.length ? [`- Other rows: the first ${cfg.mixGames} games of ${cfg.mix.join(", ")}`] : []),
    ...(cfg.own ? [`- ${ours} against itself: the first ${cfg.ownGames} games of ${cfg.own}`] : []), ...(passed ? [`- read.bin sha256 ${model.slice(0, 16)}. eval.bin, bid.bin and info.bin are copies of the ones it started from.`] : []), "",
  ];
  fs.writeFileSync(path.join(cfg.dir, "REPORT.md"), lines.join("\n"));
  if (passed) fs.writeFileSync(path.join(cfg.out, "REPORT.md"), lines.join("\n"));
  const g = { fingerprint, passed, headline, tiles, model, setting: settings[pick], results: res };
  fs.writeFileSync(gateFile + ".tmp", JSON.stringify(g, null, 1));
  fs.renameSync(gateFile + ".tmp", gateFile);
  say(g);
}
