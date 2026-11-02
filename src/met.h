#pragma once
// Match equity table (MET): the chance of winning the GAME from the start of a hand,
// given both chip pools and who is jockey. Built by tools/sbequity.cpp from self-play
// hands (see REPORT.md it writes). Pools only go down in Spectacular Bid (chips you win
// go to a trophy pile that is never spent), so the table covers pools 1..30 per side.

#include <string>

namespace sb {

constexpr int kMetPool = 30;

// p[my pool][opponent pool][jockey]: jockey 0 = me, 1 = opponent, 2 = nobody (forced lead).
struct MetTable {
    float p[kMetPool + 1][kMetPool + 1][3];
};

// The table the engine uses (built-in, or loaded from met.txt by load_models_from).
const MetTable*& met_active();
const MetTable* met_builtin();  // null if none compiled in

// P(I win the game) at the start of a hand. Pools of 0 or less mean that side has lost.
double met_win(int my_pool, int opp_pool, int jockey_rel);

// The same with fractional pools (bilinear between whole chips). Used to turn a chip
// estimate into game equity at the search horizon.
double met_win_frac(double my_pool, double opp_pool, int jockey_rel);

// Game-equity edge for "me": (P(I win) - P(opponent wins)) / 2, so it runs from -0.5
// to +0.5 and is exactly zero-sum between the two seats even if the table is not
// perfectly symmetric. Equity search (SearchParams::equity) scores lines with this.
double met_edge(int my_pool, int opp_pool, int jockey_rel);
double met_edge_frac(double my_pool, double opp_pool, int jockey_rel);

bool met_load(MetTable& t, const std::string& path);
bool met_save(const MetTable& t, const std::string& path, const std::string& header);

}  // namespace sb
