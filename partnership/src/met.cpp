#include "met.h"

#include <cmath>

namespace pd {

void Met::build(const Rules& r, const std::vector<HandRec>& recs) {
  target = r.target;
  start = r.start;
  pS.assign(MAXPTS + 1, 0.0);
  pO.assign(MAXPTS + 1, 0.0);
  pT = 0;
  nrec = (int)recs.size();
  double w = recs.empty() ? 0 : 1.0 / recs.size();
  double sa = 0;
  for (HandRec h : recs) {
    int ps = h & 255, po = (h >> 8) & 255;
    bool blocked = h & (1 << 16);
    Outcome o;
    // team 0 = starting team, seat 0 = starter, seat 1 = other team
    if (!blocked) o = score_domino((h & (1 << 17)) ? 0 : 1, ps, po, r);
    else o = score_block(ps, po, 0, (h & (1 << 18)) ? 0 : 1, r);
    if (o.winner == 0) pS[o.points] += w;
    else if (o.winner == 1) pO[o.points] += w;
    else pT += w;
    sa += o.points * w;
  }
  mean_abs = sa;
  if (recs.empty()) {  // crude fallback
    pS[20] = 0.5; pO[20] = 0.5;
  }

  const int T = target;
  E.assign((size_t)T * T * 2, 0.5f);
  auto at = [&](int s0, int s1, int t) -> double {
    if (s0 >= T) return 1.0;
    if (s1 >= T) return 0.0;
    return E[((size_t)s0 * T + s1) * 2 + t];
  };
  for (int s0 = T - 1; s0 >= 0; s0--)
    for (int s1 = T - 1; s1 >= 0; s1--) {
      // E_t = c_t + a[t][0] E_0 + a[t][1] E_1  (zero-point outcomes stay at this score)
      double c[2] = {0, 0}, a[2][2] = {{0, 0}, {0, 0}};
      for (int t = 0; t < 2; t++) {
        for (int k = 0; k <= MAXPTS; k++) {
          for (int who = 0; who < 2; who++) {
            double p = who == 0 ? pS[k] : pO[k];
            if (p == 0) continue;
            int wt = who == 0 ? t : 1 - t;  // winning team
            int nt = start == StartRule::Winner ? wt : 1 - t;
            if (k == 0) { a[t][nt] += p; continue; }
            int n0 = s0 + (wt == 0 ? k : 0), n1 = s1 + (wt == 1 ? k : 0);
            c[t] += p * at(n0, n1, nt);
          }
        }
        a[t][1 - t] += pT;  // no winner: next player in rotation starts
      }
      // Solve (I - A) E = c
      double m00 = 1 - a[0][0], m01 = -a[0][1], m10 = -a[1][0], m11 = 1 - a[1][1];
      double det = m00 * m11 - m01 * m10;
      double e0 = 0.5, e1 = 0.5;
      if (std::fabs(det) > 1e-12) {
        e0 = (c[0] * m11 - m01 * c[1]) / det;
        e1 = (m00 * c[1] - m10 * c[0]) / det;
      }
      E[((size_t)s0 * T + s1) * 2 + 0] = (float)e0;
      E[((size_t)s0 * T + s1) * 2 + 1] = (float)e1;
    }
}

void Met::build_default(const Rules& r) { build(r, default_hand_records()); }

double Met::eq(int s0, int s1, int t) const {
  if (s0 >= target) return 1.0;
  if (s1 >= target) return 0.0;
  if (s0 < 0) s0 = 0;
  if (s1 < 0) s1 = 0;
  return E[((size_t)s0 * target + s1) * 2 + t];
}

}  // namespace pd
