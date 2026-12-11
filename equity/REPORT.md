# Match equity table from hands at every score

Settings: 64x20000, bidding learned, models trained NNUE, learned bidding, info-set network (weight 0.45), table table5\met.txt, seed 1, 0 hands, 0 bidding-only deals and 200000 exact-score hands (at least 150 per score) per round, plus 250000 rows from table5\round1\hands.csv.

Each round plays hands (and extra bidding-only deals at jockey states under 15 chips) from start states spread over every score with the equity engine, then solves the table by backward induction. Bidding results come from the exact pools; play from the same or slightly bigger pools. Round k+1 plays with round k's table. Change is how far each cell moved from the table the round played with, in win % points.

Every state also has hands played from exactly its pools. Its value blends the two: the borrowed estimate plus (real-hands estimate - borrowed) x n / (n + n0), where n is its real hands and n0 is measured from the data (see below).

| round | hands | bidding-only | exact-score hands | play samples per state (fewest / median) | bidding samples per state (fewest / median) | states with real hands (fewest) | mean change | largest change |
|---|---|---|---|---|---|---|---|---|
| 1 | 0 | 0 | 200000 | 124 / 4594 | 230 / 437 | 2700 of 2700 (158) | 0.55 | 3.4 |

## Real hands vs the borrowed estimate

For each band of scores (by the smaller pool): the average correction real hands make to the borrowed estimate (from each state's neighbourhood), how far a state's own real hands still differ from its neighbourhood's beyond noise, how much one hand's result varies, the n0 that follows, and the share of a typical state's value its own hands decide. Win % points.

| smaller pool | jockey | states | real hands per state | correction | own difference | one hand varies by | n0 | own hands decide |
|---|---|---|---|---|---|---|---|---|
| 1-3 | someone | 342 | 373 | 0.6 | 1.0 | 16 | 254 | 60% |
| 1-3 | nobody | 171 | 190 | 0.1 | 0.0 | 20 | 5000 | 4% |
| 4-6 | someone | 306 | 509 | 0.4 | 0.3 | 24 | 5000 | 9% |
| 4-6 | nobody | 153 | 200 | 0.2 | 0.0 | 23 | 5000 | 4% |
| 7-10 | someone | 352 | 422 | 0.4 | 0.0 | 25 | 5000 | 8% |
| 7-10 | nobody | 176 | 219 | 0.1 | 0.0 | 23 | 5000 | 4% |
| 11-15 | someone | 350 | 224 | 0.3 | 0.0 | 24 | 5000 | 4% |
| 11-15 | nobody | 175 | 231 | 0.2 | 0.0 | 22 | 5000 | 4% |
| 16-22 | someone | 322 | 240 | 0.4 | 0.3 | 23 | 5000 | 5% |
| 16-22 | nobody | 161 | 251 | 0.1 | 0.0 | 22 | 5000 | 5% |
| 23-30 | someone | 128 | 250 | 0.3 | 0.9 | 22 | 690 | 27% |
| 23-30 | nobody | 64 | 281 | 0.1 | 0.0 | 21 | 5000 | 5% |

## Starting table vs new, at the rollout states

Starting: the table the first round played with. Win % for the side with the first pool.

| state | jockey | starting | new | new - starting |
|---|---|---|---|---|
| 30-30 | me | 54.3 | 55.0 | +0.7 |
| 30-30 | nobody | 50.0 | 50.0 | +0.0 |
| 20-20 | me | 56.3 | 55.8 | -0.5 |
| 20-20 | nobody | 50.0 | 50.0 | +0.0 |
| 10-10 | me | 61.1 | 59.2 | -2.0 |
| 10-10 | nobody | 50.0 | 50.0 | +0.0 |
| 5-5 | me | 62.3 | 62.5 | +0.2 |
| 5-5 | nobody | 50.0 | 50.0 | +0.0 |
| 3-3 | me | 68.1 | 67.3 | -0.8 |
| 3-3 | nobody | 50.0 | 50.0 | +0.0 |
| 25-15 | nobody | 84.1 | 83.1 | -1.0 |
| 20-10 | nobody | 86.4 | 86.1 | -0.2 |
| 15-5 | nobody | 93.4 | 93.4 | -0.1 |
| 10-5 | nobody | 82.1 | 81.7 | -0.5 |
| 15-10 | me | 77.7 | 79.1 | +1.4 |
| 10-15 | me | 34.1 | 32.6 | -1.6 |
| 5-10 | me | 25.3 | 25.1 | -0.1 |

## P(win the game), nobody jockey
Rows: my pool. Columns: opponent's pool.

|  | 30 | 25 | 20 | 15 | 10 | 5 | 3 | 1 |
|---|---|---|---|---|---|---|---|---|
| **30** | 50 | 65 | 80 | 91 | 97 | 100 | 100 | 100 |
| **25** | 35 | 50 | 67 | 83 | 94 | 99 | 100 | 100 |
| **20** | 20 | 33 | 50 | 70 | 86 | 97 | 99 | 100 |
| **15** | 9 | 17 | 30 | 50 | 73 | 93 | 98 | 100 |
| **10** | 3 | 6 | 14 | 27 | 50 | 82 | 93 | 98 |
| **5** | 0 | 1 | 3 | 7 | 18 | 50 | 71 | 91 |
| **3** | 0 | 0 | 1 | 2 | 7 | 29 | 50 | 73 |
| **1** | 0 | 0 | 0 | 0 | 2 | 9 | 27 | 50 |

## Value of being jockey

| Pools | Win % as jockey | nobody | opponent jockey | jockey worth (chips) |
|---|---|---|---|---|
| 30-30 | 55.0 | 50.0 | 45.0 | 1.7 |
| 20-20 | 55.8 | 50.0 | 44.2 | 1.5 |
| 15-15 | 57.1 | 50.0 | 42.9 | 1.6 |
| 10-10 | 59.2 | 50.0 | 40.8 | 1.5 |
| 7-7 | 62.2 | 50.0 | 37.8 | 1.5 |
| 6-6 | 62.4 | 50.0 | 37.6 | 1.3 |
| 5-5 | 62.5 | 50.0 | 37.5 | 1.1 |
| 4-4 | 65.6 | 50.0 | 34.4 | 1.4 |
| 3-3 | 67.3 | 50.0 | 32.7 | 1.2 |
| 2-2 | 74.2 | 50.0 | 25.8 | 1.0 |
| 20-10 | 92.2 | 86.1 | 83.3 | 2.2 |
| 10-20 | 16.7 | 13.9 | 7.8 | 1.3 |

## Chip check

One more chip can never lower your chance of winning. Cells where the table says it does by more than 1 point (more than about 2 is beyond noise and points to a problem in how the engine plays there):

| my pool | opponent's pool | jockey | win % with one chip fewer | win % | drop |
|---|---|---|---|---|---|
| 10 | 30 | opponent | 3.2 | 1.9 | 1.3 |
| 30 | 9 | me | 97.9 | 96.8 | 1.1 |
| 11 | 30 | opponent | 1.9 | 0.8 | 1.1 |

To use it: pass `--met table6\met.txt` to sbcheck or sbsweep, or copy met.txt into the models folder (the app loads it from there).
