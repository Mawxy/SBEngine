// Match equity: chance of winning the match from any score, built from a hand-outcome distribution.
#pragma once
#include <vector>

#include "core.h"

namespace pd {

// One self-play hand, relative to the team that led it.
// bits 0-7 pips left with the starting team, 8-15 pips left with the other team,
// 16 blocked, 17 (domino) the starting team went out, 18 (block) the starting team played the last tile.
using HandRec = uint32_t;
inline HandRec make_rec(int pipsS, int pipsO, bool blocked, bool starterOut, bool starterLast) {
  return (HandRec)(pipsS | (pipsO << 8) | (blocked ? 1 << 16 : 0) | (starterOut ? 1 << 17 : 0) | (starterLast ? 1 << 18 : 0));
}

struct Met {
  int target = 100;
  StartRule start = StartRule::Rotate;
  // P(starting team wins k points), P(other team wins k points), P(no winner)
  std::vector<double> pS, pO;
  double pT = 0;
  double mean_abs = 0;
  int nrec = 0;
  std::vector<float> E;  // [s0][s1][startTeam] -> P(team 0 wins the match)

  void build(const Rules& r, const std::vector<HandRec>& recs);
  void build_default(const Rules& r);  // from the embedded self-play data
  double eq(int s0, int s1, int startTeam) const;
};

const std::vector<HandRec>& default_hand_records();

}  // namespace pd
