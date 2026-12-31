# Partnership Dominoes engine

An engine for four-player Partnership Dominoes (Latin dominoes, double-six, all tiles dealt), built the same way as the Spectacular Bid engine: C++20 core, Stockfish-style alpha-beta inside Perfect Information Monte Carlo, one command protocol, a browser page with the engine compiled to WebAssembly, and a Windows app that runs the native multithreaded engine.

- Rules and every judgment call: [`docs/rules-spec.md`](docs/rules-spec.md)
- How the engine works and measured results: [`docs/engine-design.md`](docs/engine-design.md)
- Command protocol: [`docs/protocol.md`](docs/protocol.md)

## Use it

| | Browser | Windows app |
|---|---|---|
| Play: you and an engine partner against two engines | yes | yes |
| Watch four engines play | yes | yes |
| At the table: enter your hand and the plays of a real game, get the best move | yes | yes |
| Eval bar (+ favors Team 1, blue; − favors Team 2, red), toggle | yes | yes |
| Engine | WebAssembly in the page | native, all cores |

- **Browser:** open `gui/partnership-dominoes.html` (works offline) or the published link.
- **Windows:** run `desktop/PartnershipDominoes.exe`. It opens the page in an Edge app window and runs every search natively. It quits by itself about 30 seconds after the window closes. Nothing to install.
- **Command line:** `desktop/pdcli.exe` (or `pdcli` on Linux): one command per line, one JSON reply per line.
- **Batch tools:** `pdtool vs greedy 400 16 400000 8` (strength on mirrored deals), `pdtool ab ...` (equity vs points objective over full matches), `pdtool gendata ...` and `pdtool embed ...` (rebuild the match equity data), `pdtool met pagat` (print the equity table).

## Code

- `src/core.*` tiles, rules and presets, moves, hand outcome and scoring
- `src/view.*` one player's knowledge, pass inference, exact feasibility (Hall's condition), sampling deals of the hidden tiles
- `src/search.*` alpha-beta solver (transposition table, incremental hashing, exact to the end of the hand), PIMC analysis, position evaluation
- `src/met.*`, `src/met_data.cpp` match equity table from self-play hand outcomes
- `src/session.*` the text command interface; `src/json.h` JSON writer
- `tests/test_main.cpp` rules, scoring variants, inference invariants over random games, solver against brute-force minimax, full matches through the session
- `tools/pdcli.cpp`, `tools/pdtool.cpp` command line and batch tools
- `wasm/` WebAssembly entry points and build script; `gui/` the page (`index.template.html`) and `build.py`, which embeds the engine
- `desktop/` the Windows app (local server + Edge app window), page embedding, build script, built `.exe` files

## Build

Native (Visual Studio, MinGW or Linux):

```
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release
```

`desktop/page_html.cpp` must exist first: run `python desktop/embed_page.py` after changing the page.

Browser page (clang 18 + the wasi-sdk 22 sysroot; see the script header), then the Windows programs (`pip install ziglang==0.13.0`):

```
wasm/build_wasm.sh && python3 gui/build.py
desktop/build_windows.sh
```
