# Flightline versions

A version is the engine code, the trained models and the match equity table together. Each one has a
git tag, and its Windows programs live in a folder of their own that is never overwritten. The three
bots (N-, N, N+) share the code, so they share the version number.

**Rule:** a new version plays the one before it, on the same deals with seats swapped and scored by
games won, before it builds a table or goes to the arena.

| Version | Tag | What it is | Table | Models | Windows programs |
|---|---|---|---|---|---|
| 1 | `v1` | The first engine with the trained networks and the match equity table: NNUE evaluation, learned bidding, info-set network, equity play (N+), the opener bids the minimum. Source as of 2026-12-05. | table6, compiled in | round 2 (`training2\promoted`) | `desktop\versions\v1`, built from the tag. The arena's `sbcli.exe` of 2026-11-10 is an earlier build of this code (before the opener-minimum rule of 11-11), not this version exactly. |
| 2 | `v2` | Version 1 with the post correction taking both pools (knots refitted on table9, constant scaled by smaller pool / bigger pool). | table6, compiled in | round 2 | `desktop\build-2026-12-11` (reports itself as v1.0) |
| 3 | `v3` | Version 2 with: same-answer speedups, solve first, play decisions that treat boneyard draws as random, and the BotArena move API v1.2 (server replies, GWC% and comment columns in the record reader). | table6, compiled in | round 2 | `desktop\versions\v3` |
| 4 | `v4` | Version 3 with table9 compiled in place of table6. No other change. | table9, compiled in | round 2 | `desktop\versions\v4` |
| 5 | `v5` | Version 4 with one rule: a play that wins the game on the board right now is taken, whatever the search says of the other plays. | table9, compiled in | round 2 | `desktop\versions\v5` |
| 6 | `v6` | Version 5 that reads the opponent's plays: a choice model says how likely each play was from each hand the opponent could hold, and the deals searched are drawn by that weight (plays since the opponent's last draw). Bids are version 5's: the post table by the score is in the code but off (`SB_POST=table`). | table9, compiled in | round 2 plus the choice model (`models\round2-read`). **Without `read.bin` in the models folder it plays as version 5.** | `desktop\versions\v6` |

## What is known about each step

- **1 to 2.** On 48,000 deals at twelve scores (table9, 2026-12-06) the old correction rated the post 3 to 5
  win % points too high when the pools are far apart; the new one is within 1.4 at every score measured
  (fitted and scored on the same deals, so expect a little worse).
  Not yet played against version 1.
- **2 to 3, speed.** Identical values, depths and node counts on 180 fixed positions (`sbbench`). The branch's own
  benchmark at 32 x 20000 had whole games at 3.50 to 1.06 s per hand by chips and 4.69 to 1.64 s by equity. On Weaver
  at 64 x 20000 the gain is smaller: about 1.4 times in full games (28 s a game for v3 against v4, 34 s for v2
  against v3), and the forced-post run was no faster than before (1.5 deals a second).
- **2 to 3, solve first and bid reuse.** A strength check showed no change in games won (README).
- **2 to 3, draws as random.** Against the engine that follows each sample's draw order: by equity 52.7% over
  3,148 games at 12 x 4000 and 54.2% over 1,580 games at 16 x 20000.
- **2 to 3, the duel at full strength** (64 x 20000, `desktop\duel-v2-v3`, stopped early on 2026-12-13): version 3 won
  971 of 1,880 games, 51.6% (95% range 49.8 to 53.6). Not settled.
- **3 to 4, the table.** Table9 (2026-11-17) adds real hands at the low scores and the shut-out fix of table8; it moves
  some late cells a long way (1 chip against 3 with me as jockey: 15.0% in table6, 33.9% in table9). The post correction
  of version 2 was fitted with table9, so version 4 is the first where the table and the correction belong together.
  The duel (`desktop\duel-v3-v4`, 10,000 games, 2026-12-13): version 4 won 4,971, 49.7% (95% range 48.9 to 50.5).
  **No difference in games won.**
- **4 to 5, the win on the table.** In the 1-1 rollout the jockey held a scoring first tile in 1,585,403 games and
  lost at least 39 of them. Replayed, the engine led another tile in 16% of tries on those deals: the search rated the
  slower lead an equally certain win (+50, a win in every sampled deal with every tile in view) and the tie went to
  the lower tile. With the rule, the same 39 deals: 532 of 532 led the scoring tile and won. Too rare to show in a duel.
  The cause behind it is not fixed: the search plans its own later moves as if it will see the hidden tiles.
- **5 to 6, reading the opponent's plays.** The duel was played by the test build (`desktop\versions\read-test`
  with `SB_READ=1` and `SB_POST=knots`, 10,000 games with pair seeds, 2026-12-16): 53.4% (95% range 52.6 to 54.1),
  +0.22 chips a hand, 1.08 to 1.11 times the time per play. Version 6 is that build with the two settings as
  defaults: the same moves on 1,226 decisions in 12 games (Linux, 2026-12-22); with `SB_READ=0`, or without
  `read.bin`, the same moves as version 5. Against HaviEngine reading won 82.3% where version 5 won 81.5%
  (10,000 games each), and with both sides playing a random tile one time in ten the reader still won 53.6%.
- **5 to 6, what was left out.** The post table by the score is the more accurate estimate (no score off by 3
  standard errors on 34,552 fresh deals, 12 of 91 before) but won nothing: 50.0% (49.5 to 50.4) on its own, and
  reading with the table beat version 5 by 52.7% where reading alone made 53.4%. Planning without the hidden
  tiles (`SB_PLAN`) showed no gain at equal time. Both stay in the code, off.
- **The table.** Tables up to table9 were built from hands played by versions before 3. The 1-1 cell was
  measured directly with version 2 on 2026-12-12: 91.31% over 2,000,000 games against table9's 91.25.

## Choosing a version in the app and the browser page

The engine panel has a version row next to the bot row (N-, N, N+). Every version in `versions.json` is built
from its tag into both the page and `SpectacularBid.exe` (`desktop/build_app.py`), with the round 2 networks.
Version 2 answers as "v1.0" if asked for its `id` (its tag predates the version number); the picker's label is right.

## Making a version

1. Change `kEngineVersion` in `src/session.h` and add a row here.
2. Tag the commit (`v4`, ...).
3. Build into a folder of its own: `OUT=desktop/versions/v4 desktop/build_windows.sh`.
3a. Add the version to `versions.json` (and make it the default if it should be), then `python3 desktop/build_app.py`
   so the page and the app offer it.
4. Play it against the version before it: set the two versions at the top of `desktop\Run-Version-Duel.bat`
   (it runs `arena/version_duel.mjs`). Write the result under "What is known about each step".
