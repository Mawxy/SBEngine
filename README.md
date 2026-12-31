# Spectacular Bid Engine

A Stockfish-style engine for **Spectacular Bid**, a two-player All Fives dominoes game with bidding for the lead (rulebook by Christopher and Nora Haviland). It suggests the best move and gives an evaluation at any point in a game. It comes with a browser GUI, a Windows app, play against the engine, bot vs bot against HaviEngine, and a self-training pipeline.

Written in C++20. How to write moves and games: [docs/NOTATION.md](docs/NOTATION.md).

## Rules the engine plays
These settle points the printed rules leave open.
- Each player starts with 30 chips (1 chip = 5 points). Scores and bids are paid from your own pool, and chips you win go to a trophy pile that is never spent. You lose the moment your pool reaches 0, even mid-hand.
- Every placement scores when the open ends add up to a multiple of 5, the lead included. The first double is the only spinner.
- **Domino:** the player who goes out wins the opponent's leftover pips, rounded to the nearest 5, and becomes the **jockey**.
- **Blocked hand:** the lower pip count wins the opponent's total pips, rounded to the nearest 5. A tie scores nothing.
- The first hand, and any hand after a blocked hand, has no auction: the highest double leads.
- **Auction (after a domino):** the player who lost the hand opens with any bid, including 0, which passes and lets the jockey lead for free. Each raise is at least 1 chip, up to what you can afford. The jockey has a 3-chip credit and pays only the amount above 3. The high bidder pays the opponent and leads any tile.
- Still unconfirmed with the authors: the domino payout rounds to the nearest 5, and if a first hand has no doubles the heaviest tile leads.

## How it finds the best move
The search takes after Stockfish, adapted for hidden tiles. Stockfish searches one fully known position. In Spectacular Bid the opponent's hand and the boneyard order are hidden, so the engine uses **Perfect Information Monte Carlo (PIMC)**, the approach used by strong bridge and skat engines:

1. **Sample.** Deal out many versions of the hidden tiles that are consistent with everything the player has seen and inferred.
2. **Search each one, Stockfish-style.** Negamax alpha-beta with:
   - iterative deepening
   - a transposition table (solved subtrees are reused at any depth)
   - move ordering: transposition-table move, then scoring plays, then heavy tiles
   - an evaluation at the horizon (a trained NNUE network if one is loaded, otherwise pip and tile-count difference)
   - draws and passes that cost no depth, like Stockfish's extensions for forced moves
3. **Average.** Each move's value is averaged across samples, with a standard error. If a trained information-set network is loaded, it is blended in to correct for PIMC seeing every tile within a sample.

**Evaluation:** net chips from now to the end of the current hand. Everything the engine reports is from **Seat 1's side: + favors Seat 1, - favors Seat 2**, the way chess engines report from White's side.

**Inference about the opponent:**
- Drawing or passing proves the opponent held nothing matching the open ends at that moment.
- A forced lead (first hand, or after a block) caps which tiles the opponent can hold.
- Every sample honors these constraints. Self-play checks that inference never rules out a tile the opponent actually holds.

**Bidding:** `analyze_bid` estimates the hand's value if I lead and if the opponent leads, then computes a walk-away bid: the highest bid where winning the lead still beats conceding at the previous bid, counting each side's cost (jockey credit included). A trained bidding model replaces the raw lead estimate when loaded.

**Hand outcome:** along with chips, every move and position gets P(go out), P(win the hand) and P(opponent goes out). Each sample follows its search's best line to the end of the hand (transposition-table moves, then greedy play past the horizon) and records how the hand ended; averaging over samples gives the probabilities. They assume chip-maximizing play and share PIMC's optimism. In a 300-game self-play check (about 8,500 positions) the mover's-view numbers were well calibrated in the middle and a little overconfident at the extremes (predicted 7% happened 13% of the time, predicted 91% happened 86%).

**Game odds:** chips only matter for winning the game, so every move and position also gets P(win the game). Pools only go down (chips won go to a trophy pile that is never spent), so the game is a walk from 30-30 toward 0. `tools/sbequity.cpp` plays self-play hands at 30-30, records what each seat paid and who ends up jockey, and solves the whole game by dynamic programming into a **match equity table**: P(win) from the start of a hand for every pair of pools and jockey state (`src/met.h`, built in as `src/met_table.cpp`). Each search sample's line ends in a pool state, and the table turns that into a game win chance; averaging over samples gives the move's game odds. A `met.txt` in the models folder replaces the built-in table. For now the engine still *chooses* moves by chips; game odds are reported, not yet played for.

**All tiles visible (omniscient read):** with both hands known (games the app deals, or table games where both hands and every draw's tile are entered), the engine also evaluates the position as if all tiles were face up. Draws stay random: the search treats a draw as a chance event and averages over the tiles left in the boneyard (all of them at the first draw on a line, fewer at later ones, with the sampled deals covering the rest). It never plans around which tile comes next.

**Known limitation:** inside one sample the search knows the opponent's tiles and the draw order (strategy fusion). Averaging over samples and the information-set network reduce this but don't remove it.

### Draws the search cannot foresee (2026-12-12)
In play decisions the search no longer knows the order of the boneyard. A draw is a random pick from the tiles left in it and the search averages over them (up to 6 at the first draw on a line, then 3, then 2), as the all-tiles-visible read already did. Before, each sampled deal came with a draw order and the search planned around tiles nobody could know were coming. The opponent's tiles are still visible inside a sample, and the searches behind a bid still follow the sampled order.

Full games against the engine that follows the sampled order, trained models, learned bidding, same deals with seats swapped:

| engine | search | setting | games | win % | 95% range |
|---|---|---|---|---|---|
| chips | 12 x 4000 | random draws in play | 8,082 | 54.5 | 53.5 to 55.4 |
| chips | 16 x 20000 | random draws in play | 1,942 | 55.2 | 53.2 to 57.2 |
| equity | 12 x 4000 | random draws in play | 3,148 | 52.7 | 51.1 to 54.2 |
| equity | 16 x 20000 | random draws in play | 1,580 | 54.2 | 52.0 to 56.3 |
| equity | 12 x 4000 | in play and in the searches behind a bid | 3,148 | 52.0 | 50.4 to 53.5 |
| chips | 12 x 4000 | control: sampled order, 5 times the nodes | 4,830 | 49.7 | 48.4 to 50.9 |

The gain is from what is searched, not from searching more: five times the nodes on the sampled order won nothing. Doing it in the bid searches as well was no better than in play alone, and the bid calibrations were fitted to the search as it is, so bids are unchanged.

It costs time. Averaging over draws rules out solve first (which plays one draw order out), and a play decision at 32 x 20000 takes about 200 ms instead of 44 by chips and 240 instead of 69 by equity; a hand takes 2.55 s and 3.26 s, still less than the 3.50 and 4.69 s it took before the speed work below.

On by default (`SearchParams::play_chance_draws`); `SB_CHANCE=off` in the environment restores the sampled order for every program. `sbsweep --param chance_draws` tests it (also `chance_width` and `chance_full` for how many tiles are tried), `sbbench --chance 0|1` times it. Not yet tested: 64 x 20000, other widths, and the information-set blend weight, which was tuned on the old values. The match equity table was also built from games played the old way.

### Speed (2026-12-11)
Measured with `sbbench` on a Ryzen 7 3800XT, one thread, trained models, 32 samples x 20000 nodes, processor time (the machine was busy, so wall time would mislead). The whole-game and play rows are with `SB_CHANCE=off`: with random draws (the default since 2026-12-12) play decisions are not solved first, and the bid rows are what still applies.

| | before | after | |
|---|---|---|---|
| Same search, same answers (180 fixed positions) | 85.3 s | 41.8 s | 2.0x |
| Whole games by chips, per hand | 3.50 s | 1.06 s | 3.3x |
| Whole games by equity, per hand | 4.69 s | 1.64 s | 2.9x |
| Bid decision (chips / equity) | 905 / 1174 ms | 268 / 340 ms | 3.4x |
| Play decision (chips / equity) | 126 / 146 ms | 43 / 70 ms | 2.9x / 2.1x |
| Sampled deals played out exactly, after the lead (equity, 20000 nodes) | 82% | 97% | |

What changed:

- **Same answers, less work.** Move lists without allocation, the count after a play without copying the layout, pip totals from a table, the network evaluated with SSE2 or AVX2 (chosen when the program starts; the sums are taken in the same order, so the results are the same to the last bit), and the search table's memory handed from one search to the next instead of 8 MB allocated and cleared each time. With solve first off (`SB_SOLVE=off`) every value, depth and node count is what it was before: `sbbench` prints a fingerprint of all of them, and it is unchanged.
- **Solve first.** Before the deepening search, each sampled deal gets one attempt at being played out to the end of the hand, capped at 4 times the node budget. The solver is a separate search built for that job: null-window search after the first move, narrow windows at the root, history ordering, and by chips a table that does not key on the pools (each entry records which pools it holds for), so the same tiles reached with other scores on the way count as the same position. After the lead the average decision costs about what it did (7,400 nodes per sample against 7,300) and 97% of the sampled deals are now exact instead of 82%; a full 28-tile deal takes it a median of about 60,000 nodes by equity and 30,000 by chips. When it finishes, the values are exact; when it does not, the deepening search runs exactly as it would have. On 2,600 decisions in each mode the two agreed on every deal both finished.
- **Bids searched once per auction.** What a hand is worth with and without the lead does not change as the bids go up, so later bid decisions in the same auction reuse the first one's searches (`SearchParams::reuse_bid_search`).

Solve first is on for every position after the lead when play follows the sampled draw order (`SB_CHANCE=off`). It is off for the 28-tile positions (bids and the lead) because `bid_calibration` and the post-search calibration were fitted to what the deepening search returns there; `SB_SOLVE_TILES=28` turns it on for those too, and `sbsweep --param solve_tiles` tests either against the old search in full games. `SB_SOLVE=<n>` sets the cap as a multiple of the node budget, `SB_SOLVE=off` restores the old search everywhere.

**Strength is unchanged, as far as an hour of games can tell.** Full games by chips against the old search, 12 samples x 4000 nodes, trained models, same deals with seats swapped:

| | games | win % | 95% range |
|---|---|---|---|
| Solve first after the lead (the default) | 3,280 | 49.1 | 47.6 to 50.6 |
| Solve first everywhere (`SB_SOLVE_TILES=28`) | 3,278 | 50.6 | 49.1 to 52.1 |
| Bid searches reused within an auction | 3,638 | 50.1 | 48.6 to 51.5 |

More exact deals did not win more games: the engine was already at what sampling perfect-information deals can give, so the gain is time. The equity engine and the 64 x 20000 setting were not tested this way.

## Ways to use it
| | Browser | Windows app |
|---|---|---|
| Analyze a game at the table (your seat, you enter moves) | yes | yes |
| Play against the engine (it deals, hides its tiles; hints optional) | yes | yes |
| Bot vs bot: Flightline vs HaviEngine, watch or run a series | yes | yes |
| Chess-style eval bar (toggle; sees both hands in bot games) | yes | yes |
| Replay a game move by move with the engine's grade of each decision | yes | yes |
| Choose the bot (N-, N, N+) and the version (1 to 5) | yes | yes |
| Engine | WebAssembly in the page, one thread | native, all cores |

- **Browser:** open `gui/spectacular-bid.html` (works offline).
- **On the web:** https://mawxy.github.io/SBEngine/ is the same page for anyone, and https://mawxy.github.io/SBEngine/partnership/ is the Latin Partnership engine's page (`partnership/gui/partnership-dominoes.html`). `site/build_site.py` puts the two together and adds a game chooser to each page's top bar; the pages themselves do not have it, because they are also the apps' pages. `.github/workflows/pages.yml` runs it on every push to `main` that changes either page (one-time setup: Settings > Pages > Source: GitHub Actions). Every search runs in the visitor's browser; there is no server.
- **Latin Partnership:** the engine for four-player Partnership Dominoes is a project of its own in `partnership/` (source, tests, tools, page, Windows app, docs), with its own `README.md` and `CMakeLists.txt`. Nothing in it is shared with the Spectacular Bid code.
- **The engine by itself, as a download:** `python desktop/package_engine.py` (needs `pip install ziglang==0.13.0`) builds `sbcli` from the newest version tag for Windows and Linux and writes `build/release/Flightline-<tag>-<platform>` archives: the program, the networks, `README.txt` (from `desktop/engine-package/`), the notation guides and a launcher. `--ref` picks another version, `--targets` the platforms (the macOS ones build but have not been run). On GitHub, Actions > **Engine release** > Run workflow with a tag does the same and attaches the archives to a release of that tag.
- **Windows:** run `SpectacularBid.exe`. It opens the GUI in an Edge app window and sends every search to the native engine. It closes about 20 seconds after you close the window. Nothing to install. The round 2 networks are built into the exe; if `training2\promoted` (or else `training\promoted`) next to the exe has models, those are used instead, and the picker's note says which.
- **Which Flightline:** the engine menu (top right) has the bot (N-, N, N+), the version and the strength. Every search (analysis, hints, the engine's own moves, replay grades, bot vs bot) is done by that bot at that version. Both the page and the app hold every version listed in `versions.json`, each built from its git tag; the choice is remembered. It starts on N+ at the newest version. With N+ the numbers are each player's chance of winning the game instead of chips, and the replay's grade lines are doubled (inaccuracy from 0.6 points, mistake from 1.6, blunder from 3.2).
- **Replay:** press **Replay** on the score sheet (or **Replay and grade** at game over), or open, drop or paste a saved `.sbg` on the start screen. Step with the buttons or arrow keys. At each decision the engine shows the mover's view (what that seat could see) and, for games the app dealt, the same numbers with every tile face up ("hindsight"). Moves are listed from the mover's side: their chance of winning, how much worse than the best move, and what the played move cost. **Grade the whole game** fills in every position and the evaluation graph, and marks inaccuracies, mistakes and blunders in the log.
- **Alternate lines:** in a replay, click a lit tile (or a move in the engine's list, or a bid) to try something else. The line branches off the game on the score sheet, lines can branch again, and stepping back returns to the game. **Play it out** has Flightline play both sides to the end of the hand. Lines are not saved in the `.sbg`, but the app keeps them.
- **Thinking:** two sliders set how many deals and how much time each decision gets, up to no limit. A decision is studied in batches with their own seeds and pooled, so raising a limit adds to what is there. Every number has its 95% error (±), and a gap inside its own error is "too close to call", not a mistake. Once the position on screen has reached its limit, the engine goes on to the next five decisions of the line (not with both limits off).
- **Saved analysis:** graded positions and the lines you tried are kept on the computer (the app window's own browser storage, shared by every build of the app) and come back when the same game is opened. They are filed under the bot, version, strength and a fingerprint of the networks, so another engine grades from scratch. The engine menu shows how many there are and clears them.
- **Bot vs bot series:** on the start screen, pick a game count and press Run series.
- **Batch bot vs bot, native engine (Node 18+):** build `sbcli`, then
  `node arena/run_native.mjs --sbcli build/sbcli --models <folder>/training/promoted --games 40`.
  Options: `--havi 5d092f9` (current HaviEngine, the default), `shipped` or `fixed` (old version); `--dets`, `--nodes`, `--havi-ms`, `--seed`; `--ours random` replaces our engine with a random mover as a harness check. Leave out `--models` for the untrained engine.
- **Batch bot vs bot, WebAssembly engine:** `node arena/run_arena.mjs 20 32 20000 1000 1 shipped` (games, our samples, our nodes, HaviEngine ms per move, seed, HaviEngine version).
- **Match equity table:** `sbequity --hands 30000 --threads 15 --dets 32 --nodes 20000 --dir equity` (resumable; `--build-only` rebuilds from `equity/hands.csv`). Writes `met.txt`, `met_table.cpp` and `REPORT.md`.
- **Command line:** `sbcli [models_folder] [--bot N-|N|N+] [--equity]` reads one command per line and answers in JSON, like UCI for chess. Main commands: `new <seat>` (analyze from your seat), `match <seat> [seed]` (play the engine), `arena [seed]` (bot vs bot), `move <move>`, `analyze [samples] [nodes]`, `review [samples] [nodes]` (grade the decision at this point, mover's view and full view), `peek` (both hands, app-dealt games), `botchoice`, `next`, `undo`, `state`, `record`, `equity on|off` (play and analyze by the chance of winning the game instead of chips; off by default, `--equity` turns it on at start). `id` names the bot. See `src/session.h`.
- **Three bots, one code base (the version history is in VERSIONS.md):** **Flightline N-** has no trained networks, **Flightline N** uses the trained networks and plays by chips, **Flightline N+** uses them and plays by game equity. Pick one with `--bot` (`sbcli`, `arena/obdp_server.mjs`, `arena/havi_series.mjs`) or `set BOT=` in `Run-OBDP-Server.bat` and `Run-Havi-Series.bat`. The server answers BotArena's three bot calls, each under the bot's own path: `GET /api/health`, `POST /api/move` and `POST /api/analyze` (up to seven plays or bids, best first by the chance of winning the game). Analyze needs an `sbcli` built on 2026-12-23 or later (`Run-OBDP-Server-v6-analyze.bat`).

## Build
**Native** (CMake: Visual Studio, MinGW, Linux). Builds the library, tests and command-line tools:

```
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release
```

The CMake build searches on one thread. For multithreaded search, compile with `-DSB_THREADS`, as the Windows app build does. Direct compile without CMake also works:
`g++ -std=c++20 -O2 -pthread -Isrc src/*.cpp tools/sbcli.cpp -o sbcli`

**Browser page and Windows app:** `python3 desktop/build_app.py` (needs clang and the WASI sysroot 24 with `WASI_SYSROOT` and `WASI_RESOURCE` set, see `wasm/build_wasm.sh`, and `pip install ziglang==0.13.0`). It builds every version in `versions.json` from its git tag, as WebAssembly for the page and natively for the app, and writes `gui/spectacular-bid.html`, `wasm/sbengine.wasm` (the working tree's engine, which the page uses to keep the game and read records) and `desktop/SpectacularBid.exe`. `--page-only` stops after the page, `--out <folder>` puts the exe elsewhere, `--target linux` builds the app for Linux. Compiled versions are kept in `build/`, so a rebuild after a GUI change takes about a minute.

How the app holds several versions: each tag's `src/` is compiled with `-Dsb=sb_<tag>`, which renames the engine's namespace, together with `tools/engine_entry.cpp`; the generated `tools/versions_gen.h` lists them for `tools/desktop.cpp`. `tests/app_versions_test.py` checks that every version and bot in the app answers exactly as a program built from that tag alone.

**Trainer and tools:** `desktop/build_windows.sh` (needs `pip install ziglang==0.13.0`) writes `desktop/sbtrain.exe` and the tools from the working tree (`OUT=<folder>` writes them elsewhere, `PYTHON=python` picks the interpreter), then runs `build_app.py` for the app. The exes and the generated headers in `tools/` are build output and are not in the repo.

**HaviEngine bundles** are built with esbuild from the HaviEngine repo's `src`, as an IIFE with global name `HaviEngine`. The current bundle exports `createSearch`, `buildDeterminizedStateV2`, `evaluateSPRT`, `DEFAULT_WEIGHTS`, `setMatchEquity`, `buildBaseline` and `deriveSecond`:

```
npx esbuild entry.js --bundle --format=iife --global-name=HaviEngine --alias:@=<HaviEngine>/src --platform=neutral --outfile=arena/havi-bundle-5d092f9.js
```

## Code
| Path | What it is |
|---|---|
| `src/tile.h` | Tile ids, masks, pip helpers, portable shuffle (same deals on every platform) |
| `src/layout.*` | Single-spinner layout, legal targets, All Fives count |
| `src/game.*` | Full referee state: dealing, lead, auction, play, scoring, hand and game end |
| `src/view.*` | One player's view, inference, sampling hidden tiles |
| `src/search.*` | Alpha-beta search, PIMC move analysis, bid analysis |
| `src/session.*` | Text command interface and notation parsing; every front end talks to the engine through it |
| `src/sbg.*` | `.sbg` game records: reader and line helpers (the writer is in `session.cpp`) |
| `src/nnue.*`, `src/nnue_weights.cpp` | NNUE network; no weights are compiled in, trained ones load from files |
| `src/mlp.*`, `src/models.*` | Small sparse network and trainer; bidding and info-set features; model loading |
| `tests/test_rules.cpp` | Rule scenarios, inference checks, search vs brute-force minimax, solver vs deepening search, fast paths vs plain ones, random self-play invariants |
| `tools/sbcli.cpp` | Command-line front end |
| `tools/desktop.cpp`, `tools/engine_entry.cpp` | Windows app (local server + Edge app window), and the entry file compiled once per Flightline version |
| `tools/sbtrain.cpp` | Unattended training: self-play data, training, head-to-head gates, resumable |
| `tools/selfplay.cpp` | Engine vs greedy baseline on mirrored deals; NNUE A/B |
| `tools/gendata.cpp`, `tools/train_nnue.cpp` | First NNUE experiment's data and training tools |
| `tools/bidstudy.cpp` | Bid values over random hands |
| `tools/sbsweep.cpp` | Tests a setting (such as `jockey_value`) in full self-play games, scored by games won |
| `tools/sbbench.cpp` | Speed benchmark on fixed positions and whole games, with a fingerprint of every answer to show two builds decide the same |
| `wasm/` | WebAssembly entry points and build script |
| `gui/` | Browser GUI template; `build.py` embeds the engine and HaviEngine into one page |
| `arena/` | HaviEngine bundles and adapters, batch runners |
| `desktop/` | Build scripts (`build_app.py` for the page and the app, `build_windows.sh` for the tools), training launchers, `TRAINING.md` |
| `docs/` | Notation guide, `.sbg` record format (`SBG_FORMAT.md`) |

## Training
`sbtrain` trains three models by self-play and keeps a new generation only if it beats the current best head to head:
- the NNUE evaluation used at the search horizon
- the information-set value network
- the bidding model

Launchers: `desktop/Start-Training.bat` (round 1 recipe, `training\`) and `desktop/Start-Training-Round2.bat` (round 2 recipe, `training2\`). Status: `Training-Status.bat` and `Training-Status-Round2.bat`. Full guide: `desktop/TRAINING.md`.

**Setting sweeps:** `desktop/Run-Jockey-Sweep.bat` runs `sbsweep`, which plays each `jockey_value` against the engine with 0 in full games on the same deals, seats swapped, and reports win % in `sweep-jockey\REPORT.md`. Copy `sbsweep.exe` and the `.bat` next to `SpectacularBid.exe`. Stop and resume any time.

**Round 1** (36 hours, 26 cycles): the NNUE was promoted 3 times, the information-set network 4 times (blend weight 0.55), and the bidding model 3 times. Nearly all of the NNUE gain came from generation 1 (+0.10 chips per hand). Later generations were within noise.

**Round 2** (horizon-position NNUE, larger 256-64 information-set network, cleaner self-play): no promotions in 8 cycles. Every candidate tied the round 1 models. The learned models appear to be at their ceiling with the current training signal.

## Results
- Search matches exact brute-force minimax on 300 random small positions.
- Engine vs a greedy baseline (most points now, then heaviest tile): **+2.05 chips per hand** (se 0.19) over 300 mirrored deal pairs.
- Zero inference errors across 5,800 engine decisions.
- The lead is worth about **1.9 chips** (se 0.4), measured by playing each deal twice with each seat leading. The raw PIMC estimate overrates it, so bid decisions shrink it by a factor of 0.4. Calibrated bidding beat raw bidding 115-85 in full games.
- Against HaviEngine (old version, 3a45a1c), 20 games each: **19-1** as shipped, **16-4** with its sign bug fixed.

## HaviEngine
HaviEngine is the Havilands' own bot. The current version (5d092f9, 2026-10-12) scores by match equity, bids by best mean equity, and searches its free lead. `arena/havi_adapter_v2.js` plays it the way its GameRoom does, using its baseline match equity table (its saved table lives on its server). The old version (3a45a1c) had a sign bug at `src/lib/mcts/engine.js:440` that made it lose to a random mover. The "fixed" option applies that one-line change. Board translation between the two engines was checked identical on 2,110 positions.

The `arena/havi-bundle*.js` files are the Havilands' code. Keep this repo private unless they agree otherwise.

## Status
- [x] Rules core, player view and inference
- [x] PIMC plus alpha-beta search, bid analysis
- [x] Notation and command interface
- [x] Browser GUI and Windows app
- [x] Play against the engine
- [x] Bot vs bot against HaviEngine (watch, series, batch)
- [x] Training pipeline; round 1 promoted models, round 2 found no further gain
- [x] Replay and review mode (step through a game or a `.sbg` record, grade each decision)
- [x] Hand outcome probabilities (go out, win the hand)
- [x] Match equity table and game win probability on every move and position
- [ ] Play and bid to maximize game win probability (then test in full games scored by wins)
- [x] Trained models in the browser version (round 2, with the bot and version choice)
- [x] Engine reads and writes `.sbg` records (docs/SBG_FORMAT.md)
- [ ] Engine reads position strings
