# Round 2 models plus the choice model (read.bin)

`eval.bin`, `bid.bin` and `info.bin` are the round 2 models (the same files as `models/round2`). `read.bin` is new: the choice model, which says how likely a player is to make each of their legal plays from what that player can see. The engine uses it to read the opponent's tiles from their plays (`SearchParams::read_plays`, or `SB_READ=1` in the environment). Programs before 2026-12-16 ignore the file.

## read.bin, 2026-12-16

- Trained by `sbread train` on 4,037,933 rows (1.2 million play decisions with a choice) from 29,300 recorded games of version 5 against itself or a near twin: `duel-v5-v6post-paired` (all but 700 games), `duel-deals-64-256`, `duel-v5-v6post`.
- Network 235 -> 128 -> 48 -> 1, 6 epochs.
- Check on games it never saw (`sbread check`, 700 games of `duel-ceiling-bids`, 4,857 positions, 96 deals each). Chance put on a tile the opponent really holds:

| | flat guess | today (hard facts) | reading |
|---|---|---|---|
| all positions | 25.4% | 29.5% | 32.8% |
| 2 of their plays read | 27.7% | 31.7% | 34.3% |
| 3 to 4 read | 22.0% | 24.3% | 29.1% |
| 5 or more read | 14.5% | 16.1% | 24.2% |

Log loss per hidden tile falls 4.7% overall and 14.9% with 5 or more plays read. Strength 1.0 (the model taken at its word) scores best; 0.7 and 1.3 are both worse.

To retrain: `sbread plays FILES.sbg --out rows.bin`, then `sbread train rows.bin --out read.bin --h1 128 --h2 48 --epochs 6`.
