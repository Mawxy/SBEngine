# Engine command protocol

Every front end (browser page, Windows app, `pdcli`) sends one text command and gets one JSON reply. Seats are 1-4 in turn order; Team 1 = Seats 1 & 3, Team 2 = Seats 2 & 4. Every evaluation the engine reports for a position is from **Team 1's side: + favors Team 1, - favors Team 2**. Move lists from `analyze` are from the side of the seat to move.

## Notation

- Tile: `3-5` (either order; `35`, `[3:5]` also read).
- Move: the tile, plus `L` or `R` only when it fits both ends with different results (`3-5L`). `pass` (or `knock`).

## Setup

| Command | Effect |
|---|---|
| `rules <pagat\|fid\|mexican\|colombian\|venezuelan>` | Choose a preset (see `rules-spec.md`). |
| `rule <key> <value>` | `target N`, `scoring losers\|all`, `first 66\|any`, `start rotate\|winner`, `tie none\|starter\|blocker`. |
| `params samples=N nodes=N threads=N objective=points\|equity seed=N` | Search settings. `samples` = sampled deals of the hidden tiles; `nodes` = cap per exact solve; `objective` = maximize hand points or match-win chance. |

## Match mode (the engine deals and referees)

| Command | Effect |
|---|---|
| `newmatch [seed]` | New match, deals hand 1. |
| `play <move>` | Move for the seat to move. |
| `bot` | The engine chooses and plays for the seat to move, using only that seat's knowledge. Reply includes its ranked moves. |
| `nexthand` | Deal the next hand once the hand is over. |
| `undo` | Take back the last move (also un-scores a finished hand). |

## Table mode (you enter a real game)

| Command | Effect |
|---|---|
| `table <me> <starter> <first66 0\|1> <7 tiles>` | Start a hand: your seat, who leads, whether the lead must be the 6-6, your tiles. |
| `play <move>` | Your move, or what the seat to move played. Impossible plays are refused (tile already out, in your hand, or in a number that seat knocked on). |
| `award <team 1\|2\|0> <points>` | Record the hand result as scored at the table. |
| `score <team1> <team2>` | Set the match score. |
| `undo` | Take back the last entry. |

## Questions

| Command | Reply |
|---|---|
| `state [all\|1-4]` | Table, chain (left to right), ends, counts, voids, legal moves, log, score, result. Hands are shown for the named seat (`all` = every seat; table mode always shows only yours). |
| `analyze` | Ranked moves for the seat to move from its own knowledge: `mean` expected hand points, `se`, `pwin`/`plose` hand, `match` win chance; `best`; `eval` in Team 1's view. |
| `eval [all\|1-4]` | Value of the current position from a seat's knowledge (whoever is to move). `all` solves with every hand known. |
| `met <s1> <s2> <startTeam 1\|2>` | Chance Team 1 wins the match from that score with that team leading the next hand. |
| `help` | Command list. |

## Example

```
> newmatch 7
> bot
{"ok":true,"seat":1,"forced":true,...,"played":"6-6"}
> analyze
{"ok":true,"seat":2,"moves":[{"move":"3-6","mean":2.47,"se":4.02,"pwin":0.500,"plose":0.500,"match":0.52},...],"best":"3-6","eval":{"points":-2.47,...}}
```
