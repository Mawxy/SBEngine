# Match equity table from hands at every score

Settings: 64x20000, bidding learned, models trained NNUE, learned bidding, info-set network (weight 0.45), table table8/met.txt, seed 1, 0 hands, 0 bidding-only deals and the exact-score hands that bring every score with a pool of 1 or less and no pool over 5 to 2000 (fewer where the game is nearly decided, never under half) per round, plus 229523 rows from table7/round1/hands.csv,table7-work/old-high-nobody.csv,table7-work/low2/round1/hands.csv.

Each round plays hands (and extra bidding-only deals at jockey states under 15 chips) from start states spread over every score with the equity engine, then solves the table by backward induction. Bidding results come from the exact pools; play from the same or slightly bigger pools. Where play starts with a pool of 2 or less, it is kept apart by how the lead was won (a side that paid for the lead holds a hand worth paying for). Round k+1 plays with round k's table. Change is how far each cell moved from the table the round played with, in win % points.

Every state also has hands played from exactly its pools. Its value blends the two: the borrowed estimate plus (real-hands estimate - borrowed) x n / (n + n0), where n is its real hands and n0 is measured from the data (see below).

| round | hands | bidding-only | exact-score hands | play samples per state (fewest / median) | bidding samples per state (fewest / median) | states with real hands (fewest) | mean change | largest change |
|---|---|---|---|---|---|---|---|---|
| 1 | 0 | 0 | 16114 | 154 / 2520 | 75 / 150 | 2700 of 2700 (75) | 0.02 | 2.4 |

## Real hands vs the borrowed estimate

For each band of scores (by the smaller pool): the average correction real hands make to the borrowed estimate (from each state's neighbourhood), how far a state's own real hands still differ from its neighbourhood's beyond noise, how much one hand's result varies, the n0 that follows, and the share of a typical state's value its own hands decide. Win % points.

| smaller pool | jockey | states | real hands per state | correction | own difference | one hand varies by | n0 | own hands decide |
|---|---|---|---|---|---|---|---|---|
| 1-3 | someone | 342 | 216 | 0.3 | 0.0 | 17 | 300 | 42% |
| 1-3 | nobody | 171 | 255 | 0.2 | 0.7 | 20 | 803 | 24% |
| 4-6 | someone | 306 | 180 | 0.5 | 0.1 | 23 | 5000 | 3% |
| 4-6 | nobody | 153 | 188 | 0.2 | 0.0 | 23 | 5000 | 4% |
| 7-10 | someone | 352 | 150 | 0.5 | 0.0 | 24 | 5000 | 3% |
| 7-10 | nobody | 176 | 213 | 0.1 | 0.0 | 23 | 5000 | 4% |
| 11-15 | someone | 350 | 113 | 0.4 | 0.3 | 23 | 4740 | 2% |
| 11-15 | nobody | 175 | 231 | 0.2 | 0.0 | 22 | 5000 | 4% |
| 16-22 | someone | 322 | 133 | 0.4 | 0.5 | 23 | 1755 | 7% |
| 16-22 | nobody | 161 | 251 | 0.1 | 0.0 | 21 | 5000 | 5% |
| 23-30 | someone | 128 | 147 | 0.3 | 0.0 | 22 | 5000 | 3% |
| 23-30 | nobody | 64 | 281 | 0.1 | 0.0 | 21 | 5000 | 5% |

## Starting table vs new, at the rollout states

Starting: the table the first round played with. Win % for the side with the first pool.

| state | jockey | starting | new | new - starting |
|---|---|---|---|---|
| 30-30 | me | 55.1 | 55.1 | -0.0 |
| 30-30 | nobody | 50.0 | 50.0 | +0.0 |
| 20-20 | me | 54.7 | 54.7 | -0.0 |
| 20-20 | nobody | 50.0 | 50.0 | +0.0 |
| 10-10 | me | 55.9 | 55.9 | -0.0 |
| 10-10 | nobody | 50.0 | 50.0 | +0.0 |
| 5-5 | me | 62.6 | 62.6 | -0.0 |
| 5-5 | nobody | 50.0 | 50.0 | +0.0 |
| 3-3 | me | 68.4 | 68.7 | +0.3 |
| 3-3 | nobody | 50.0 | 50.0 | +0.0 |
| 25-15 | nobody | 83.5 | 83.5 | -0.0 |
| 20-10 | nobody | 86.6 | 86.6 | -0.0 |
| 15-5 | nobody | 92.7 | 92.7 | -0.0 |
| 10-5 | nobody | 80.8 | 80.8 | -0.0 |
| 15-10 | me | 79.1 | 79.1 | -0.0 |
| 10-15 | me | 32.0 | 32.1 | +0.0 |
| 5-10 | me | 23.2 | 23.3 | +0.0 |
| 2-2 | me | 79.3 | 79.6 | +0.2 |
| 1-3 | me | 35.3 | 33.9 | -1.4 |
| 3-1 | me | 99.1 | 98.1 | -1.0 |
| 1-3 | nobody | 24.7 | 25.6 | +0.9 |
| 2-4 | me | 24.7 | 25.1 | +0.4 |
| 4-2 | me | 91.3 | 91.4 | +0.1 |
| 1-1 | me | 92.3 | 91.3 | -1.0 |
| 2-1 | me | 95.4 | 95.2 | -0.2 |
| 1-2 | me | 64.7 | 66.2 | +1.4 |

## P(win the game), nobody jockey
Rows: my pool. Columns: opponent's pool.

|  | 30 | 25 | 20 | 15 | 10 | 5 | 3 | 1 |
|---|---|---|---|---|---|---|---|---|
| **30** | 50 | 66 | 80 | 91 | 98 | 100 | 100 | 100 |
| **25** | 34 | 50 | 67 | 84 | 94 | 99 | 100 | 100 |
| **20** | 20 | 33 | 50 | 70 | 87 | 98 | 99 | 100 |
| **15** | 9 | 16 | 30 | 50 | 73 | 93 | 97 | 100 |
| **10** | 2 | 6 | 13 | 27 | 50 | 81 | 92 | 97 |
| **5** | 0 | 1 | 2 | 7 | 19 | 50 | 71 | 91 |
| **3** | 0 | 0 | 1 | 3 | 8 | 29 | 50 | 74 |
| **1** | 0 | 0 | 0 | 0 | 3 | 9 | 26 | 50 |

## Value of being jockey

| Pools | Win % as jockey | nobody | opponent jockey | jockey worth (chips) |
|---|---|---|---|---|
| 30-30 | 55.1 | 50.0 | 44.9 | 1.7 |
| 20-20 | 54.7 | 50.0 | 45.3 | 1.1 |
| 15-15 | 54.6 | 50.0 | 45.4 | 1.0 |
| 10-10 | 55.9 | 50.0 | 44.1 | 1.0 |
| 7-7 | 60.2 | 50.0 | 39.8 | 1.4 |
| 6-6 | 62.4 | 50.0 | 37.6 | 1.4 |
| 5-5 | 62.6 | 50.0 | 37.4 | 1.2 |
| 4-4 | 61.6 | 50.0 | 38.4 | 1.1 |
| 3-3 | 68.7 | 50.0 | 31.3 | 1.4 |
| 2-2 | 79.6 | 50.0 | 20.4 | 1.0 |
| 1-1 | 91.3 | 50.0 | 8.7 | 0.0 |
| 1-3 | 33.9 | 25.6 | 1.9 | 0.6 |
| 3-1 | 98.1 | 74.4 | 66.1 | 0.0 |
| 2-4 | 25.1 | 25.1 | 8.6 | -0.0 |
| 4-2 | 91.4 | 74.9 | 74.9 | 1.0 |
| 20-10 | 91.0 | 86.6 | 84.2 | 1.6 |
| 10-20 | 15.8 | 13.4 | 9.0 | 1.1 |

## Chip check

One more chip can never lower your chance of winning. Cells where the table says it does by more than 1 point (more than about 2 is beyond noise and points to a problem in how the engine plays there):

| my pool | opponent's pool | jockey | win % with one chip fewer | win % | drop |
|---|---|---|---|---|---|
| 9 | 1 | nobody | 97.4 | 95.9 | 1.5 |
| 28 | 9 | me | 98.6 | 97.4 | 1.2 |
| 10 | 29 | opponent | 2.4 | 1.4 | 1.0 |

## Jockey check

Being jockey can never be worse than the opponent being jockey at the same score, and should not be worse than nobody being jockey. Cells where the table says it is, by more than 1 point (more than about 2 is beyond noise and points to a problem in how the engine bids there):

Against the opponent as jockey: 4 of 900 scores.

| my pool | opponent's pool | win % as jockey | win % with the opponent as jockey | short by |
|---|---|---|---|---|
| 28 | 9 | 97.4 | 98.6 | 1.2 |
| 9 | 28 | 1.4 | 2.6 | 1.2 |
| 9 | 30 | 1.7 | 2.7 | 1.0 |
| 30 | 9 | 97.3 | 98.3 | 1.0 |

Against nobody as jockey: 17 of 900 scores.

| my pool | opponent's pool | win % as jockey | win % with nobody as jockey | short by |
|---|---|---|---|---|
| 1 | 4 | 5.1 | 15.6 | 10.4 |
| 1 | 5 | 3.2 | 9.3 | 6.1 |
| 2 | 6 | 7.7 | 12.8 | 5.1 |
| 1 | 7 | 0.9 | 4.9 | 4.0 |
| 1 | 9 | 0.6 | 4.1 | 3.5 |
| 2 | 7 | 7.7 | 10.6 | 2.8 |
| 1 | 6 | 2.1 | 4.3 | 2.2 |
| 1 | 10 | 0.9 | 3.0 | 2.1 |
| 2 | 8 | 4.8 | 6.8 | 2.1 |
| 2 | 9 | 3.9 | 5.8 | 1.9 |
| 1 | 11 | 0.6 | 1.9 | 1.3 |
| 7 | 23 | 2.2 | 3.4 | 1.2 |
| 2 | 10 | 2.9 | 4.1 | 1.1 |
| 1 | 8 | 1.5 | 2.6 | 1.1 |
| 7 | 22 | 3.0 | 4.1 | 1.1 |

2 more.


## After the bidding: the jockey leading free

Win % at the same pools on the hands where the jockey led without paying (the opener passed, or stopped within the jockey's 3-chip credit), next to the table's value before the bidding. This is not what the lead is worth with any hand: on these hands the opener chose not to buy it, and it chooses by its hand. For the lead dealt both ways use `sbcheck post`. `states.csv` has these columns for every score.

| pools | I lead free | me jockey, before bidding | the opponent leads free | opponent jockey, before bidding | hands (I lead free) |
|---|---|---|---|---|---|
| 30-30 | 55.1 | 55.1 | 44.9 | 44.9 | 1472 |
| 25-25 | 55.7 | 54.3 | 44.3 | 45.7 | 1472 |
| 20-20 | 55.3 | 54.7 | 44.7 | 45.3 | 1232 |
| 15-15 | 57.2 | 54.6 | 42.8 | 45.4 | 523 |
| 12-12 | 58.3 | 56.3 | 41.7 | 43.7 | 662 |
| 10-10 | 60.0 | 55.9 | 40.0 | 44.1 | 730 |
| 8-8 | 61.5 | 58.1 | 38.5 | 41.9 | 811 |
| 6-6 | 62.1 | 62.4 | 37.9 | 37.6 | 1473 |
| 5-5 | 61.6 | 62.6 | 38.4 | 37.4 | 1802 |
| 4-4 | 61.3 | 61.6 | 38.7 | 38.4 | 942 |
| 3-3 | 65.7 | 68.7 | 34.3 | 31.3 | 892 |
| 2-2 | 77.8 | 79.6 | 22.2 | 20.4 | 1025 |
| 1-1 | 90.9 | 91.3 | 9.1 | 8.7 | 1069 |
| 20-10 | 89.5 | 91.0 | 82.6 | 84.2 | 211 |
| 10-20 | 17.4 | 15.8 | 10.5 | 9.0 | 105 |
| 15-10 | 79.7 | 79.1 | 64.3 | 67.9 | 610 |
| 10-15 | 35.7 | 32.1 | 20.3 | 20.9 | 343 |
| 10-5 | 87.0 | 87.1 | 70.2 | 76.7 | 1788 |
| 5-10 | 29.8 | 23.3 | 13.0 | 12.9 | 661 |
| 4-2 | 91.6 | 91.4 | 66.6 | 74.9 | 679 |
| 2-4 | 33.4 | 25.1 | 8.4 | 8.6 | 609 |
| 4-1 | 98.5 | 99.1 | 79.8 | 94.9 | 2000 |
| 1-4 | 20.2 | 5.1 | 1.5 | 0.9 | 346 |

To use it: pass `--met table9/met.txt` to sbcheck or sbsweep, or copy met.txt into the models folder (the app loads it from there).
