# Spectacular Bid training

Updated 2026-10-16 20:50:12. Time used 48h 00m of 48h 00m, 34 cycles.

**In use now (training\promoted):** NNUE, learned bidding, info network 256-64 (weight 0.45)

| Model | Generations tried | Promoted | Last result |
|---|---|---|---|
| NNUE evaluation | 34 | 1 | gen 34: +0.00 (se 0.02) not promoted |
| Info-set network | 34 | 3 | gen 34 (w 0.55): -0.02 (se 0.02) not promoted |
| Bidding model | 34 | 2 | gen 34: -0.01 (se 0.14) not promoted |

Scores are the candidate's chips per hand (NNUE, info network) or final chip margin per game (bidding) against the current best. A model is promoted when it is ahead with one-sided 95% confidence.

Full history: `results.csv`. Running log: `log.txt`.
