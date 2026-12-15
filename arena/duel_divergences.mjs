// First disagreements in a version duel: where the two versions, in the same seat with the same tiles
// and the same history, chose differently, and how the two branches came out.
//
//   node arena/duel_divergences.mjs desktop/duel-v5-v6post-paired [more duel folders]
//
// A duel plays every deal twice with the seats swapped. The two games of a pair run move for move the
// same until one version, in some seat, does something the other version did not do in that seat.
// That first difference is the one decision of the pair where the two versions are compared like for
// like. Only meaningful for duels run with --pair-seeds: without it the two games of a pair search
// with different seeds, and most first differences are sampling noise, not the versions disagreeing.
// Writes DIVERGENCES.md and divergences.csv (one line per pair) in the folder.
import fs from "fs";
import path from "path";

function* games(file) {
  const text = fs.readFileSync(file, "utf8").replace(/\r\n/g, "\n");
  for (const block of text.split("\n===\n")) {
    const tag = Object.fromEntries([...block.matchAll(/^\[(\w+) "([^"]*)"\]/gm)].map((m) => [m[1], m[2]]));
    if (!tag.Round) continue;
    const ev = [];  // every bid, draw, pass and play in order
    let hand = 0, seat = 0, pts = [0, 0], move = 0;
    for (const line of block.split("\n")) {
      let m;
      if ((m = /^# Hand (\d+)/.exec(line))) { hand = +m[1]; move = 0; continue; }
      if ((m = /^score: P1 (\d+), P2 (\d+)/.exec(line))) { pts = [+m[1], +m[2]]; continue; }
      if (/^P[12]( holds)?:/.test(line) || /^P[12] scores/.test(line) || !line.trim() || line[0] === "[") continue;
      m = /^\s*(\d\d )?\s*(P[12])?\s*(.*)$/.exec(line);
      if (m[2]) seat = +m[2][1];
      if (m[1]) move = +m[1];
      const body = m[3];
      let b;
      if ((b = /^(bid \d+|accept)/.exec(body))) ev.push({ hand, seat, kind: "bid", text: b[1], pts, move: 0 });
      else if (body.startsWith("draw")) ev.push({ hand, seat, kind: "draw", text: body.split("  ")[0].trim(), pts, move });
      else if (body.startsWith("pass")) ev.push({ hand, seat, kind: "pass", text: "pass", pts, move });
      else if ((b = /^(\[\d-\d\])\s*(\S)?/.exec(body))) ev.push({ hand, seat, kind: "play", text: b[1] + (b[2] || ""), pts, move });
    }
    yield { round: +tag.Round, tag, ev };
  }
}

function analyse(folder) {
  const G = new Map();
  for (const g of games(path.join(folder, "games.sbg"))) G.set(g.round, g);
  const rows = [];
  let B = "B", A = "A";
  for (const r of [...G.keys()].sort((x, y) => x - y)) {
    if (r % 2 === 0 || !G.has(r + 1)) continue;
    const g1 = G.get(r), g2 = G.get(r + 1);  // the newer version (B) has seat 1 in the first game of a pair
    B = g1.tag.P1; A = g1.tag.P2;
    const won = (g, name) => (g.tag.Result === "1-0") === (g.tag.P1 === name);
    const bWins = won(g1, B) + won(g2, B);
    const same = (x, y) => x.hand === y.hand && x.seat === y.seat && x.kind === y.kind && x.text === y.text;
    let k = 0;
    while (k < g1.ev.length && k < g2.ev.length && same(g1.ev[k], g2.ev[k])) k++;
    if (k >= g1.ev.length || k >= g2.ev.length) { rows.push({ pair: (r + 1) / 2, kind: "none", bWins }); continue; }
    let x = g1.ev[k], y = g2.ev[k];
    // An opening of "no bid" leaves no line in the record: the other game's bid then stands against the jockey's lead.
    let xt = x.text, yt = y.text, kind, seat;
    if (x.kind === "bid" || y.kind === "bid") {
      kind = "bid";
      seat = x.kind === "bid" ? x.seat : y.seat;
      if (x.kind !== "bid") xt = "no bid";
      if (y.kind !== "bid") yt = "no bid";
    } else {
      seat = x.seat;
      kind = x.move === 1 && !g1.ev.slice(0, k).some((e) => e.hand === x.hand && e.kind !== "bid") ? "lead" : "play";
    }
    const pools = [30 - x.pts[1] / 5, 30 - x.pts[0] / 5];  // [seat 1, seat 2] before this hand
    const [bChoice, aChoice] = seat === 1 ? [xt, yt] : [yt, xt];
    const seatWon = (g) => (g.tag.Result === "1-0") === (seat === 1);
    const [gb, ga] = seat === 1 ? [g1, g2] : [g2, g1];  // the game where B sat in that seat, and the one where A did
    const amount = (t) => (t === "accept" || t === "no bid" ? -1 : +t.slice(4));
    rows.push({ pair: (r + 1) / 2, kind, hand: x.hand, seat, move: x.move, mine: pools[seat - 1], theirs: pools[2 - seat], bChoice, aChoice,
                withB: +seatWon(gb), withA: +seatWon(ga), bWins,
                lean: kind !== "bid" ? "" : amount(bChoice) > amount(aChoice) ? "higher" : "lower" });
  }
  return { rows, A, B };
}

function report(folder) {
  const { rows, A, B } = analyse(folder);
  const n = rows.length;
  if (!n) { console.log(`${folder}: no finished pairs`); return; }
  fs.writeFileSync(path.join(folder, "divergences.csv"),
    "pair,kind,hand,seat,move,pool_of_that_seat,pool_of_other_seat,b_choice,a_choice,seat_won_with_b_choice,seat_won_with_a_choice,b_wins_in_pair\n" +
    rows.map((d) => [d.pair, d.kind, d.hand ?? "", d.seat ?? "", d.move ?? "", d.mine ?? "", d.theirs ?? "", d.bChoice ?? "", d.aChoice ?? "", d.withB ?? "", d.withA ?? "", d.bWins].join(",")).join("\n") + "\n");
  const pairSeeds = fs.existsSync(path.join(folder, "games.csv")) && fs.readFileSync(path.join(folder, "games.csv"), "utf8").split("\n")[0].includes("pair seeds");
  const line = (name, sel) => {
    if (!sel.length) return null;
    const m = sel.reduce((a, d) => a + d.bWins, 0) / (2 * sel.length);
    const se = Math.sqrt(sel.reduce((a, d) => a + (d.bWins / 2 - m) ** 2, 0) / sel.length / sel.length);
    const net = sel.reduce((a, d) => a + d.bWins - 1, 0);
    return `| ${name} | ${sel.length} | ${(100 * sel.length / n).toFixed(1)}% | ${(100 * m).toFixed(1)}% | ${(100 * (m - 1.96 * se)).toFixed(1)} to ${(100 * (m + 1.96 * se)).toFixed(1)} | ${net > 0 ? "+" : ""}${net} |`;
  };
  const of = (f) => rows.filter(f);
  const dv = of((d) => d.kind !== "none");
  const band = (d) => Math.min(d.mine, d.theirs);
  const head = `| | pairs | share | ${B} wins | 95% range | ${B} ahead by (games) |\n|---|---|---|---|---|---|`;
  const out = [
    `# Where ${B} and ${A} first disagreed`,
    "",
    pairSeeds ? "Both games of a pair used the same search seeds, so each first difference is the two versions disagreeing."
              : "**This duel was not run with --pair-seeds.** The two games of a pair searched with different seeds, so most first differences here are sampling noise and not the versions disagreeing.",
    "",
    `${n} pairs. A pair with no difference is the same game twice with the seats swapped: one win each, whatever the tiles did.`,
    "",
    head,
    line("all pairs", rows),
    line("no difference at all", of((d) => d.kind === "none")),
    line("pairs with a difference", dv),
    line("first difference: a bid", of((d) => d.kind === "bid")),
    line(`... ${B} bid higher`, of((d) => d.lean === "higher")),
    line(`... ${B} bid lower`, of((d) => d.lean === "lower")),
    line("first difference: the lead", of((d) => d.kind === "lead")),
    line("first difference: a later play", of((d) => d.kind === "play")),
    "",
    "By the smaller pool when they disagreed:",
    "",
    head,
    line("5 chips or fewer", dv.filter((d) => band(d) <= 5)),
    line("6 to 15", dv.filter((d) => band(d) > 5 && band(d) <= 15)),
    line("16 or more", dv.filter((d) => band(d) > 15)),
    "",
    "The win rates count both games of each pair. Every disagreement is in divergences.csv with both choices, the pools, and who won each branch.",
    "",
  ].filter((l) => l !== null);
  fs.writeFileSync(path.join(folder, "DIVERGENCES.md"), out.join("\n"));
  console.log(out.join("\n"));
}

for (const folder of process.argv.slice(2)) report(folder.replace(/[\\/]$/, ""));
