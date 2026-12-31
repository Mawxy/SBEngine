// Perfect-information alpha-beta solver and Perfect Information Monte Carlo analysis.
#pragma once
#include <vector>

#include "core.h"
#include "met.h"
#include "view.h"

namespace pd {

enum class Objective : uint8_t { Points, Equity };

// Value of each hand result for team 0. v[winner + 1][points]; winner -1 = no winner.
struct ValueMap {
  float v[3][MAXPTS + 1];
};

struct MatchCtx {
  int score[2]{0, 0};
};

// Team 0 equity (0..1) of each hand result given the match score and who led this hand.
void build_equity_map(ValueMap& eq, const Rules& r, const Met& met, const MatchCtx& m, int starter);
void build_points_map(ValueMap& vm);
// For search: Points -> +/- points, Equity -> 2*equity-1 (zero-sum, team 0 view)
void build_value_map(ValueMap& vm, Objective obj, const Rules& r, const Met& met, const MatchCtx& m, int starter);

struct TTEntry {
  uint64_t key;
  float val;
  int8_t depth;
  uint8_t flag;  // 1 exact, 2 lower, 3 upper
  int8_t best;
  uint8_t pad;
};

class Solver {
 public:
  explicit Solver(int tt_bits = 20);
  void set(const Rules* r, const ValueMap* vm) { rules_ = r; vm_ = vm; }
  // Value for the team to move at p. exact=true if the hand was searched to the end.
  float solve(const Pos& p, long long node_limit, bool* exact);
  long long nodes = 0;

 private:
  float negamax(Pos& p, uint64_t k, int depth, float alpha, float beta);
  float terminal_value(const Pos& p, bool* term);
  float static_eval(const Pos& p);
  uint64_t key(const Pos& p) const;
  std::vector<TTEntry> tt_;
  uint64_t mask_;
  const Rules* rules_ = nullptr;
  const ValueMap* vm_ = nullptr;
  long long limit_ = 0;
  bool abort_ = false;
};

struct SearchParams {
  int samples = 48;
  long long nodes = 200000;  // per search (one root move in one sample)
  int threads = 1;
  Objective obj = Objective::Points;
  uint64_t seed = 1;
};

struct MoveStat {
  Move m;
  double mean = 0, se = 0;   // expected hand points for the mover's team (+ good)
  double pwin = 0, plose = 0;  // chance the mover's team wins / loses the hand
  double match = 0;          // chance the mover's team wins the match
  double value = 0;          // the objective that ranks moves (points, or match equity 0..1)
};

struct Analysis {
  int seat = 0;
  std::vector<MoveStat> moves;  // sorted best first
  int samples = 0;
  long long nodes = 0;
  double ms = 0;
  bool exact = true;
  bool forced = false;  // pass or single legal move: no search
};

// Rank the legal moves of the seat to move, from that seat's knowledge (v.me == v.turn).
Analysis analyze(const View& v, const Rules& r, const Met& met, const MatchCtx& mc, const SearchParams& sp);

// Value of the current position from `v.me`'s knowledge whoever is to move. Results for v.me's team.
struct PosEval {
  double mean = 0, se = 0, pwin = 0, plose = 0, match = 0;
  int samples = 0;
  long long nodes = 0;
  double ms = 0;
};
PosEval evaluate(const View& v, const Rules& r, const Met& met, const MatchCtx& mc, const SearchParams& sp);
// Perfect information (all hands known): exact value for team 0
PosEval evaluate_exact(const Pos& p, const Rules& r, const Met& met, const MatchCtx& mc, const SearchParams& sp);

double now_ms();

}  // namespace pd
