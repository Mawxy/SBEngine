#!/usr/bin/env python3
"""What the post is worth, by the score: fits src/post_table.h from forced-post hands.

    python3 equity/fit_post_table.py desktop/post-data-v4/results.csv src/post_table.h

The input is the results.csv of `sbcheck post` (every deal played twice, once with each player
holding the post for nothing; before each deal both engines write down the search's raw estimate
of the post's worth). For every score on the grid, as (my pool, their pool), the best straight
line  actual worth = a + b x raw estimate  is fitted. The slope is pulled a little toward 0.7 x
the slope of the old correction (knots by the smaller pool), which steadies the cells where the
raw estimate hardly varies. The engine reads the table in post_by_score (search.cpp), with
straight-line interpolation between grid pools.

Also prints how much closer the table gets than the estimates in the file, cross-validated
(a fifth of the deals held out in turn).
"""
import csv
import sys
import numpy as np

GRID = [1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 20, 25, 30]
OLD_KNOTS = [(2, .81), (3, .63), (5, .54), (10, .46), (20, .57), (30, .48)]
TAU, PULL = 0.1, 0.7


def old_slope(lo):
    if lo <= OLD_KNOTS[0][0]:
        return OLD_KNOTS[0][1]
    for (p0, b0), (p1, b1) in zip(OLD_KNOTS, OLD_KNOTS[1:]):
        if lo <= p1:
            return b0 + (lo - p0) / (p1 - p0) * (b1 - b0)
    return OLD_KNOTS[-1][1]


def main():
    src, out = sys.argv[1], sys.argv[2]
    rows = [r for r in csv.reader(l for l in open(src) if not l.startswith('#'))]
    ix = {n: i for i, n in enumerate(rows[0])}
    rows = [r for r in rows[1:] if len(r) == len(ix)]
    col = lambda n, f=float: np.array([f(r[ix[n]]) for r in rows])
    deal, p1, p2 = col('deal', int), col('pool1', int), col('pool2', int)
    worth = col('edge1_if_1_posts') - col('edge1_if_2_posts')  # the same number for both players
    y = np.concatenate([worth, worth])
    raw = np.concatenate([col('est1_raw'), col('est2_raw')])
    used = np.concatenate([col('est1_used'), col('est2_used')])
    me, op, d2 = np.concatenate([p1, p2]), np.concatenate([p2, p1]), np.concatenate([deal, deal])
    scores = sorted(set(zip(me.tolist(), op.tolist())))
    missing = [(a, b) for a in GRID for b in GRID if (a, b) not in scores]
    if missing:
        sys.exit(f'the file has no hands at {len(missing)} grid scores, e.g. {missing[:5]}')

    def fit(train):
        A, B = np.zeros((len(GRID),) * 2), np.zeros((len(GRID),) * 2)
        for i, a in enumerate(GRID):
            for j, b in enumerate(GRID):
                t = train & (me == a) & (op == b)
                R, W = raw[t].mean(), y[t].mean()
                var = ((raw[t] - R) ** 2).sum()
                prior = PULL * old_slope(min(a, b))
                beta = prior
                if var > 1e-6:
                    s = ((raw[t] - R) * (y[t] - W)).sum() / var
                    se2 = max((y[t] - W - s * (raw[t] - R)).var() / var, 1e-12)
                    beta = (s / se2 + prior / TAU ** 2) / (1 / se2 + 1 / TAU ** 2)
                A[i, j], B[i, j] = W - beta * R, beta
        return A, B

    gi = {g: i for i, g in enumerate(GRID)}
    I, J = np.array([gi[a] for a in me]), np.array([gi[b] for b in op])
    fold = (d2 // len(set(zip(np.minimum(me, op).tolist(), np.maximum(me, op).tolist())))) % 5
    pred = np.zeros(len(y))
    for k in range(5):
        A, B = fit(fold != k)
        te = fold == k
        pred[te] = A[I[te], J[te]] + B[I[te], J[te]] * raw[te]
    gain = (used - y) ** 2 - (pred - y) ** 2
    blocks = np.array([gain[d2 % 200 == b].mean() for b in range(200)])
    low = (me <= 6) & (op <= 6)
    low_blocks = np.array([gain[(d2 % 200 == b) & low].mean() for b in range(200)])
    print(f'{len(rows)} deals. Squared error, held-out deals, the file\'s estimates minus the table\'s: '
          f'{blocks.mean():.2f} (se {blocks.std() / 200 ** .5:.2f}); both pools 6 or less: '
          f'{low_blocks.mean():.2f} (se {low_blocks.std() / 200 ** .5:.2f}). Above 0: the table is closer.')

    A, B = fit(np.ones(len(y), bool))
    with open(out, 'w', newline='\n') as f:
        f.write('#pragma once\n')
        f.write('// What the post is worth, by the score. Written by equity/fit_post_table.py: do not edit by hand.\n')
        f.write(f'// From {len(rows)} forced-post deals ({src.replace(chr(92), "/")}).\n')
        f.write('// worth (equity points) = kPostA[i][j] + kPostB[i][j] x the search\'s raw estimate,\n')
        f.write('// i: my pool, j: their pool, as places on kPostPools. See post_by_score in search.cpp.\n\n')
        f.write('namespace sb {\n\n')
        f.write(f'inline constexpr int kPostGrid = {len(GRID)};\n')
        f.write('inline constexpr int kPostPools[kPostGrid] = {' + ', '.join(map(str, GRID)) + '};\n')
        for name, T, fmt in (('kPostA', A, '{:.2f}'), ('kPostB', B, '{:.3f}')):
            f.write(f'inline constexpr double {name}[kPostGrid][kPostGrid] = {{\n')
            for row in T:
                f.write('    {' + ', '.join(fmt.format(x) for x in row) + '},\n')
            f.write('};\n')
        f.write('\n}  // namespace sb\n')
    print('wrote', out)


if __name__ == '__main__':
    main()
