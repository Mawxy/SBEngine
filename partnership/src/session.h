// Text command interface (like UCI for chess). Every front end talks to the engine through this.
// Seats are numbered 1-4 in commands and replies; Team 1 = Seats 1 & 3, Team 2 = Seats 2 & 4.
// Evaluations are reported from Team 1's side: + favors Team 1, - favors Team 2.
#pragma once
#include <string>
#include <vector>

#include "core.h"
#include "met.h"
#include "search.h"
#include "view.h"

namespace pd {

class Session {
 public:
  Session();
  std::string command(const std::string& line);  // one command in, one JSON reply out

  // used by tools
  Rules rules;
  SearchParams sp;
  Met met;

 private:
  enum Mode { NONE, MATCH, TABLE };
  Mode mode_ = NONE;
  int me_ = 0;
  int score_[2]{0, 0};
  int hand_no_ = 0;
  uint64_t seed_ = 1;
  Rng rng_{1};
  int starter_ = 0;
  bool force66_ = false;
  Mask deal_[NSEAT]{};
  Mask mine_ = 0;
  std::vector<Move> moves_;
  bool hand_over_ = false, match_over_ = false;
  bool awarded_ = false;  // table mode: result entered
  Outcome result_;
  int match_winner_ = -1;
  int next_starter_ = 0;
  struct HandSummary { int hand, winner, points, s0, s1; bool blocked; int domino; };
  std::vector<HandSummary> history_;

  Pos pos() const;            // MATCH: full position
  View view(int seat) const;  // MATCH: any seat; TABLE: me
  MatchCtx ctx() const { MatchCtx m; m.score[0] = score_[0]; m.score[1] = score_[1]; return m; }
  void deal_hand(int starter, bool force66);
  void after_move();
  void finish_match_hand();
  std::string state_json(const std::string& who);
  std::string err(const std::string& msg);
  std::string analysis_json(const Analysis& a, const View& v, bool played, Move pm);
  std::string cmd_play(const std::vector<std::string>& a);
  std::string cmd_bot(const std::vector<std::string>& a);
  std::string cmd_analyze(const std::vector<std::string>& a);
  std::string cmd_eval(const std::vector<std::string>& a);
  std::string cmd_table(const std::vector<std::string>& a);
  std::string cmd_award(const std::vector<std::string>& a);
  std::string cmd_params(const std::vector<std::string>& a);
};

}  // namespace pd
