# The choice model fitted to Bonecrusher

**PASSED: on games it was not trained on, the new model predicts Bonecrusher's plays better (log loss 0.7318 to 0.6744, change -0.0630 to -0.0515).**

Reading Bonecrusher's tiles, which is what the engine uses it for: better (log loss per hidden tile -0.0040, -0.9%). Chance put on a tile they hold: 31.0% to 31.1% with 2 to 4 plays read, 21.1% to 20.9% with 5 or more.

700 games, 350 deals, 13458 decisions by Bonecrusher. 5 folds, split by deal. Everything in the first table is on games the model scored was not trained on; the setting for each fold was chosen on the other folds. The range is 95%, from resampling whole deals.

| Lower is better | Decisions | Old model | New model | Change | 95% range |
|---|---|---|---|---|---|
| Log loss, Bonecrusher's plays (the gate) | 13458 | 0.7318 | 0.6744 | -0.0573 | -0.0630 to -0.0515 |
| Log loss, Flightline's plays in the same games | 14354 | 0.6824 | 0.7189 | +0.0364 | +0.0316 to +0.0413 |
| Log loss, Flightline against itself (final model) | 28872 | 0.5942 | 0.6399 | +0.0457 | +0.0414 to +0.0500 |
| Log loss per hidden tile, reading Bonecrusher (positions, 1 or more plays read) | 13173 | 0.4612 | 0.4571 | -0.0040 | -0.0046 to -0.0033 |

| Higher is better | Number | Old model | New model | Change | 95% range |
|---|---|---|---|---|---|
| First pick is the play made, Bonecrusher | 13458 | 69.5% | 74.0% | +4.5 | +3.9 to +5.1 |
| First pick is the play made, Flightline in the same games | 14354 | 74.3% | 72.7% | -1.6 | -2.2 to -1.1 |
| First pick is the play made, Flightline against itself (final model) | 28872 | 79.6% | 77.0% | -2.5 | -3.0 to -2.1 |
| Chance put on a tile Bonecrusher holds, 2 to 4 plays read (positions) | 7213 | 31.0% | 31.1% | +0.0 | -0.0 to +0.1 |
| The same, 5 or more plays read (positions) | 2049 | 21.1% | 20.9% | -0.1 | -0.4 to +0.1 |

## Settings

Best over all folds (used for the final model, trained on every game): learning rate 0.0003, 12 epochs, Bonecrusher only.
For the 5 folds the other folds chose: learning rate 0.0003, 12 epochs, Bonecrusher only; learning rate 0.0003, 6 epochs, Bonecrusher only.

| Setting | First pick | Log loss |
|---|---|---|
| learning rate 0.0003, 12 epochs, Bonecrusher only | 74.1% | 0.6732 |
| learning rate 0.0003, 6 epochs, Bonecrusher only | 73.7% | 0.6743 |
| learning rate 0.0001, 24 epochs, Bonecrusher only | 73.8% | 0.6759 |
| learning rate 0.0003, 24 epochs, Bonecrusher only | 74.0% | 0.6767 |
| learning rate 0.0001, 12 epochs, Bonecrusher only | 73.5% | 0.6783 |
| learning rate 0.0003, 3 epochs, Bonecrusher only | 73.4% | 0.6791 |

All 32 are in settings.csv. A best setting at the edge of what was tried means a wider search could still help.

## Made from

- Records: 2026-12-22-bonecrusher-experimental-vs-flightline-nplus-200g.sbg, bonecrusher-experimental-vs-flightline-n-duel-500g.sbg
- Started from: ..\models\round2-read
- Other rows: the first 600 games of duel-v5-v6post-paired\games.sbg, duel-deals-64-256\games.sbg, duel-v5-v6post\games.sbg
- Flightline against itself: the first 700 games of duel-ceiling-bids\games.sbg
- read.bin sha256 7ce91410cbb6db44. eval.bin, bid.bin and info.bin are copies of the ones it started from.
