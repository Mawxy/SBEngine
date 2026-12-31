# Partnership Dominoes engine: design and results

Rules and judgment calls are in `rules-spec.md`. This file covers how the engine finds the best move and what it measured.

## How it finds the best move

Same plan as the Spectacular Bid engine: Stockfish-style alpha-beta inside **Perfect Information Monte Carlo (PIMC)**.

1. **Sample.** Deal the 21 tiles the player cannot see to the other three seats, many times, each deal consistent with everything known: hand sizes, tiles already played, and every number a seat has knocked on.
2. **Solve each deal exactly.** With all four hands known, a hand is a two-sided zero-sum game (teams alternate every turn), so negamax applies. The solver uses:
   - alpha-beta with a transposition table and incremental Zobrist hashing (ends stored as an unordered pair, so mirror-image layouts share entries)
   - move ordering: table move, then doubles, then heavy tiles
   - forced passes and single legal moves cost no depth
   - a full solve to the end of the hand first; if a node cap is hit, iterative deepening with a rough static evaluation (team pips and tile counts). In practice the cap is never reached: a whole hand solves exactly in about 100,000-200,000 positions.
3. **Average.** Each legal move's value is averaged over the same set of deals, with a standard error, a chance to win or lose the hand, and a chance to win the match.

**Inference.** A knock proves the player holds none of either end's number, and since there is no drawing that stays true for the rest of the hand. Sampling is exact on these constraints: a deal is built tile by tile, and every step is checked with Hall's condition (for each set of seats, the tiles that can only go to those seats must fit their hand sizes), so sampling never fails and never needs rejection. The same check rejects impossible entries in table mode.

**Objective.**
- `points` (default): maximize expected hand points (+ for the mover's team).
- `equity`: maximize the chance of winning the match. Each hand result is mapped through the match equity table at the current score, so the engine takes risks when behind near the end and plays safe when ahead.

**Evaluation convention.** Everything the engine reports about a position is from **Team 1's side: + favors Team 1 (Seats 1 & 3), − favors Team 2**. The eval bar is blue for Team 1, red for Team 2. In Play mode the bar uses your own knowledge (it cannot see the other hands); in Watch mode it solves with every hand known.

## Match equity table

`pdtool gendata` played 5,019 hands with the engine in all four seats (8 sampled deals per decision, free lead), recording each hand's result relative to the team that led. `src/met.cpp` turns that into the chance of winning the match from any score, for any preset (scoring, tie rule, target, who starts next), solving the zero-point outcomes (tied blocks) exactly.

From those hands (Pagat rules):
- **The lead is worth a lot.** The leading team wins 60.1% of hands, the other team 38.3%, and 1.6% are tied blocks with no score.
- An average hand is worth 21.6 points to the winner (33.7 when winners score all tiles).
- At 0-0, the team leading the next hand wins the match 51.6% of the time.

Chance Team 1 wins the match, Team 1 to lead the next hand (Pagat, to 100):

| Team 1 \ Team 2 | 0 | 20 | 40 | 60 | 80 | 90 |
|---|---|---|---|---|---|---|
| 0 | 51.6% | 40.5% | 28.9% | 17.7% | 8.2% | 4.8% |
| 20 | 62.8% | 51.8% | 39.3% | 26.1% | 13.4% | 8.4% |
| 40 | 74.2% | 64.4% | 52.2% | 37.6% | 21.6% | 14.6% |
| 60 | 84.7% | 77.3% | 66.8% | 52.8% | 34.5% | 25.4% |
| 80 | 93.3% | 89.0% | 82.1% | 71.3% | 55.4% | 46.9% |
| 90 | 96.2% | 93.4% | 88.4% | 79.4% | 66.2% | 59.2% |

## Results

| Check | Result |
|---|---|
| Solver vs brute-force minimax (no pruning), 384 random mid-hand positions, both objectives, three rule sets | identical every time |
| Inference: 300 random games, every seat's view checked at every turn | true hands always allowed, every sample consistent, 0 errors |
| Blocked-hand test (both ends n, all n tiles out) vs referee | agrees on every hand |
| Engine vs greedy (heaviest tile, doubles first), 300 mirrored deal pairs, 16 deals per decision | **+8.88 points per hand** (se 0.71); 274 more hands won than lost |
| Engine vs random legal moves, 150 mirrored pairs | **+12.79 points per hand** (se 1.15) |
| Equity objective vs points objective, 150 full-match pairs (each deal sequence played twice, teams swapped) | no measurable difference: 107 pairs split; of the 43 decisive pairs equity won 19, points 24 (within noise). Default stays `points` |

Mirrored pairs: each deal is played twice with the teams swapped, so luck of the deal cancels.

Speed: about 15-22 million positions per second per core. A decision with 32 sampled deals takes roughly 0.1-0.7 s in the browser (one core) and less in the Windows app (all cores).

## Known limits

- **Strategy fusion** (the standard PIMC weakness): inside one sampled deal every player sees every hand, so the engine slightly overrates plays that only work if you know where the tiles are.
- **No soft inference yet.** Only knocks constrain the samples. A partner's opening lead, a player who declines to play a heavy double, or who keeps a suit open all carry information that strong players read. Weighting sampled deals by how likely each seat's past plays were (a policy model) is the biggest next gain, and the same work Spectacular Bid parked as opponent-move inference.
- **The match table is from engine self-play** at 8 sampled deals per decision, one rule set's play style, about 5,000 hands. More hands, or real game records, would tighten it.
- Not modeled: the winning team choosing which partner starts (Mexican/Colombian), and the variants listed in `rules-spec.md`.

## Next steps

1. Inference from plays (weighted sampling), measured by A/B on mirrored deals.
2. A bigger match equity run (20,000+ hands) on your PC with `pdtool gendata`, then `pdtool embed`.
3. Signal-aware partner play: once inference exists, the engine's own leads become signals its partner can read.
