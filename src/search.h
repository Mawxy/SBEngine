#pragma once
// Move search, Stockfish-style, adapted to hidden information.
//
// Stockfish searches one fully known position. Here the opponent's hand and the
// boneyard order are hidden, so the engine uses Perfect Information Monte Carlo
// (PIMC), the method behind strong bridge and skat engines:
//   1. Sample many determinizations (full deals consistent with the player's view
//      and inference).
//   2. In each one, run a Stockfish-style alpha-beta search: negamax, iterative
//      deepening, transposition table, move ordering (TT move, then scoring plays,
//      then heavy tiles), and a static evaluation at the horizon. Draws and passes
//      do not consume depth (like Stockfish's extensions for forced moves).
//   3. Average each root move's value across determinizations.
//
// Scores are in centichips (100 = 1 chip) and measure net chips won from this point
// to the end of the current hand, from the searching player's point of view.
// Known limitation of PIMC: inside one determinization the search "knows" the
// opponent's tiles and the draw order (strategy fusion). Averaging over many
// samples is the standard mitigation; information-set search can replace it later.

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

#include "models.h"

namespace sb {

// Process-wide defaults for solve first (SearchParams::solve_first), so every tool can be run
// with another setting without a new option in each: the environment variables
//   SB_SOLVE=off | <cap as a multiple of nodes_per_det>     (default 4)
//   SB_SOLVE_TILES=<most tiles in play for an attempt>      (default 27: every position after the
//                                                            lead; 28 also solves leads and bids)
// are read once, the first time a search asks.
//   SB_CHANCE=off                                           play decisions follow each sampled deal's
//                                                            draw order, as before 2026-12-12
//   SB_PLAN=<depth>                                         plan my later plays without the hidden tiles
//                                                            (SearchParams::plan_depth; default 0, off)
//   SB_PLAN_GROUP=<deals>, SB_PLAN_NODES=<nodes>, SB_PLAN_MARGIN=<points or "all">
//                                                            its other settings (SearchParams)
//   SB_POST=table                                           bids value the post from the table by the score
//                                                            (SearchParams::post_by_score). Off since version 6:
//                                                            the table is the more accurate estimate but was not
//                                                            shown to win. SB_POST=knots is the default by name.
//   SB_READ=<strength>, SB_READ_POOL=<times>               read the opponent's tiles from their plays
//                                                            (SearchParams::read_plays; default 1 since version 6,
//                                                            0 turns it off). It needs read.bin in the models folder:
//                                                            without the choice model the engine plays as version 5.
struct SearchDefaults {
    double read_plays = 1.0;
    int read_pool = 4;
    bool post_by_score = false;
    double solve_first_factor = 4.0;
    int solve_first_tiles = 27;
    bool play_chance_draws = true;
    int plan_depth = 0;
    int plan_group = 16;
    int64_t plan_nodes = 0;
    double plan_margin = 0.0;
};
SearchDefaults& search_defaults();

struct EvalParams {
    // Static evaluation at the search horizon, centichips, side-to-move view.
    // With a network (NNUE) it is used; otherwise the classic formula below.
    const NNWeights* nn = models().eval;
    int pip_weight = 8;     // classic: per pip of difference (opponent pips - my pips)
    int tile_weight = 40;   // classic: per tile of difference (opponent tiles - my tiles)
};

struct SearchParams {
    int determinizations = 64;
    int64_t nodes_per_det = 50'000;  // soft budget for iterative deepening
    int max_depth = 40;
    double jockey_value = 0.0;  // chips credited for dominoing (worth of the jockey seat)
    double win_value = 60.0;    // chips credited for winning the game mid-hand
    // Game equity instead of chips. Lines are scored by the chance of winning the GAME
    // when the hand ends (match equity table at the end pools and next jockey), and bids
    // by the equity of winning the lead at each price. Late in the game the price that the
    // decision turns on is searched with the pools as they are after paying it. jockey_value and win_value are not
    // used (the table already prices both). Values are then in equity points:
    // 100 * (P(I win) - P(opponent wins)) / 2, so +3.0 means about a 53% game.
    bool equity = false;
    // PIMC overrates the lead (each sampled deal is searched with every tile visible).
    // Self-play measured the real lead value at about 0.4x the raw estimate, so bid
    // decisions shrink the gap between "I lead" and "they lead" by this factor.
    double bid_calibration = 0.4;
    // The opening bid. False (default): the lowest bid, 1, then raises of 1. True: the rule of
    // 2026-11-10, open at 2 when the walk-away is even so that raises of 2 land on it exactly.
    // The long bid audit of 2026-11-11 (table6) had opening at 1 ahead by 1.0 point (se 0.3) over
    // 24,747 such decisions. Kept as a switch so the two can be played against each other.
    bool open_on_parity = false;
    // Within one auction, later bid decisions by the same side reuse the searches of its first
    // (the worth of the hand with and without the lead does not change as the bids go up). False:
    // every bid decision samples and searches again, as before 2026-12-11.
    bool reuse_bid_search = true;
    // Equity bids: what the post is worth is read from a table by the score (my pool, their pool)
    // fitted to forced-post hands (post_table.h), a + b x the search's own estimate. False: the
    // correction of versions 2 to 5, a and b by the smaller pool only. The table is closer where
    // the old one was off (it used 70.6 points at 1-1 against an actual 83.5, and too much at most
    // scores with both pools under 6), and it trusts the hand in front of it a little less.
    bool post_by_score = search_defaults().post_by_score;
    // Learned models (defaults: whatever the front end loaded; see models.h).
    const Mlp* bid_model = models().bid;    // replaces the calibrated PIMC lead value
    const Mlp* info_model = models().info;  // blended into root move values
    float info_weight = models().info_weight;
    EvalParams eval;
    // Solve first. Most positions past the first few plays of a hand can be searched to the end of
    // the hand, and going straight there costs about a third of the nodes that working up through
    // every depth does. So before the usual search each sampled deal gets one attempt at the full
    // hand, capped at this many nodes (0: never; -1: the default, set from nodes_per_det), and only
    // when few enough tiles are still in play for it to be likely (solve_first_tiles: tiles in the
    // two hands and the boneyard). If the attempt finishes, its values are the exact ones the
    // deepening search ends on. If it does not, the deepening search runs as if nothing had been
    // tried, node for node, so a deal that is not solved gets exactly the values it got before.
    int64_t solve_first = -1;
    int solve_first_tiles = -1;  // -1: the default (search_defaults())
    // Draws as chance events: a draw is a random pick from the tiles left in the boneyard,
    // so the search averages over them instead of following one sampled order (which lets
    // it plan around tiles nobody can know are coming). Each chance draw costs one ply.
    // Up to chance_max tiles are tried per draw (all of them when fewer remain).
    // Tiles tried at the first chance draw on a line, then fewer at each later one
    // (chance_max, then 3, then 2); past that a draw just takes the sampled next tile.
    // The determinizations average over those later draws instead.
    bool chance_draws = false;
    // The same for a player's own play decisions only (analyze_moves, and choose_action when it
    // is a play): bids are searched as before, on each sample's draw order. On by default since
    // 2026-12-12: it won 54 to 55% of full games against the engine without it (README; sbsweep
    // --param chance_draws). Such a search is not solved first: solve first plays one draw order out.
    bool play_chance_draws = search_defaults().play_chance_draws;
    int chance_max = 6;
    // Read the opponent's tiles from their plays (play decisions only; needs the choice model,
    // read.bin). Today every deal that fits the hard facts (tiles seen, draws, passes, forced leads)
    // is as likely as any other. With read_plays above 0, read_pool times as many deals are dealt,
    // each is given a weight: how likely the plays the opponent has made this hand (since their last
    // draw) would have been had they held that deal's tiles, by the choice model, to the power
    // read_plays (1: as the model says; less: trusted less). The deals to search are then drawn from
    // those in proportion to weight. Everything after that is as before. 0: off.
    const Mlp* read_model = models().read;
    double read_plays = search_defaults().read_plays;
    int read_pool = search_defaults().read_pool;
    // Plan without the hidden tiles (play decisions only). Each sampled deal is searched with every
    // tile in view, so the value of a play assumes that my later plays will each be the right one for
    // the deal I am really in, which I will not know at the table. With plan_depth 1 or more, a play
    // is valued like this instead: in every sampled deal the opponent makes their best reply; the
    // deals are then put together by what I would have seen (their draws, their play, my own draws);
    // and in each such group my next play has to be ONE play, the best for the group as a whole, not
    // the best for each deal. From there on each deal is searched as before. plan_depth is how many
    // of my later plays are held to this (2: the play after that one as well, and so on); 0 is the
    // search as it was.
    //   plan_group   a group with fewer deals than this is topped up with new deals that fit what I
    //                would have seen, so that its play is not chosen from a handful (a group of one
    //                would be no restriction at all).
    //   plan_nodes   node budget of each of those extra searches (0: nodes_per_det).
    //   plan_margin  the plays are taken best first by their usual value, which a held-back value
    //                can only fall below; a play whose usual value is more than this far under the
    //                best value found so far is not worked out (it is lowered by the average drop of
    //                those that were). Negative: every play is worked out.
    int plan_depth = search_defaults().plan_depth;
    int plan_group = search_defaults().plan_group;
    int64_t plan_nodes = search_defaults().plan_nodes;
    double plan_margin = search_defaults().plan_margin;
    bool chance_taper = true;  // false: chance_max tiles at every chance draw (exact expectimax when it covers them all)
    uint64_t seed = 1;
    // Training only (sbtrain): called with every position the search evaluates at its
    // horizon, i.e. exactly the positions where the NNUE decides a value. Null in play.
    void (*leaf_hook)(const Game&) = nullptr;
};

// How the hand ends, as probabilities from one player's side. Each sampled deal follows
// its search's best line to the end of the hand (transposition-table moves, then a
// greedy playout past the horizon) and records the result. These are probabilities
// under chip-maximizing play by both sides, with the same PIMC optimism as the chip
// values.
struct Outcome {
    double out = 0;         // I go out (domino)
    double win_other = 0;   // I win a blocked hand, or the opponent runs out of chips first
    double tie = 0;         // blocked hand with equal pips
    double loss_other = 0;  // mirror of win_other
    double opp_out = 0;     // the opponent goes out
    double game = 0.5;      // I win the GAME: each line's end state looked up in the match equity table (met.h)
    double win() const { return out + win_other; }
    double loss() const { return opp_out + loss_other; }
    Outcome flipped() const { return {opp_out, loss_other, tie, win_other, out, 1.0 - game}; }
};

// Outcome codes for one finished hand, from a player's side.
enum OutcomeCode : int8_t { kOcOut = 0, kOcWinOther, kOcTie, kOcLossOther, kOcOppOut };
// Classify a finished hand (phase HandOver or GameOver) for player p.
int8_t classify_hand_end(const Game& c, int p);
// P(player p wins the game) at a finished hand: 1/0 if the game is over, else the table.
double game_equity_after(const Game& c, int p);
// Equity edge for player p at a finished hand, (P(p wins) - P(other wins)) / 2 (met_edge).
// cost_p / cost_o are chips paid out of each pool before the hand (a bid), if any.
double game_edge_after(const Game& c, int p, int cost_p = 0, int cost_o = 0);
// Equity edge for player p from a chip estimate: p expects to net `chips` from the rest
// of the hand, starting from these pools, with these chances of being jockey next hand.
double edge_from_chips(int pool_p, int pool_o, double chips, double p_jockey = 0, double o_jockey = 0);
Outcome outcome_from_codes(const int8_t* codes, int n, int stride = 1, const float* game = nullptr);

struct MoveEval {
    Action action;
    double ev = 0;  // chips (equity points with SearchParams::equity)
    double se = 0;  // standard error across determinizations
    int n = 0;
    Outcome outcome;  // for the player making the move
};

struct SearchStats {
    int64_t nodes = 0;
    double avg_depth = 0;
    int exact = 0;       // determinizations solved to the end of the hand
    int fallbacks = 0;   // determinizations that could not honor inference
    int read_terms = 0;    // read_plays: plays of the opponent's that were read (0: nothing to read, deals as usual)
    double read_deals = 0; //   how many of the dealt deals still count after weighting (effective sample size)
    int plan_plays = 0;    // plan_depth: root plays worked out without the hidden tiles
    int plan_groups = 0;   //   groups of deals I could not tell apart after those plays
    int plan_searches = 0; //   extra searches it took
    double plan_drop = 0;  //   average fall in value of the plays worked out (chips or equity points)
};

// What a bid is worth at its price, in points of game win chance for me (-50 lost .. +50 won), whatever
// the bot bids by. For reporting only: nothing is decided with it.
struct BidPrice {
    int bid = 0;      // chips; 0 is nobody bidding
    double lead = 0;  // I lead, having paid for this bid
    double cede = 0;  // the opponent leads, having paid for it
};

struct BidEval {
    double ev_i_lead = 0;     // chips, rest of hand, if I lead
    double ev_opp_leads = 0;  // chips, rest of hand, if opponent leads
    double lead_value = 0;    // difference
    double raw_lead_value = 0;  // the search's own estimate of the difference, before calibration
    Outcome if_i_lead;        // hand outcome for me if I lead (my best lead)
    Outcome if_opp_leads;     // hand outcome for me if the opponent leads
    int walk_away = 0;        // highest bid worth reaching in a bidding war
    std::vector<BidPrice> prices;  // every bid either side could afford, from 0 up
    Action suggestion;        // my action now. As opener: the lowest bid (1), raised in steps while each raise is worth it
};

// Alpha-beta searcher over one perfect-information Game.
class Searcher {
public:
    explicit Searcher(const SearchParams& p, int tt_bits = 20);
    ~Searcher();
    Searcher(const Searcher&) = delete;
    Searcher& operator=(const Searcher&) = delete;

    // Values (centichips, for the player to move in g) of every action in `acts`,
    // by iterative deepening until solved or the node budget is spent.
    void root_values(const Game& g, const std::vector<Action>& acts, std::vector<int>& values);

    // After root_values on a position: follow this search's best line from `after`
    // (a child of that position) to the end of the hand and classify it for player p.
    // Uses the transposition table's moves where it has them, then greedy play.
    // `end` (optional) receives the finished hand's state.
    // Plays the best line to the end of the hand. `pays` (optional) gets every payment on the
    // way, in order: (seat that paid, chips).
    int8_t follow_line(Game after, int p, float* game = nullptr, Game* end = nullptr,
                       std::vector<std::pair<int8_t, int8_t>>* pays = nullptr);

    // Centichips player p gained on the way from `from` to `to` (0 by equity, where values are
    // not measured from a starting point), and the value to p of a finished hand: what a line's
    // value is made of besides the search of where it stops.
    int path_gain(const Game& from, const Game& to, int p) const {
        return p_.equity ? 0 : 100 * ((from.pool(1 - p) - to.pool(1 - p)) - (from.pool(p) - to.pool(p)));
    }
    int end_value(const Game& end, int p) const { return terminal(end, p); }

    int64_t nodes() const { return total_nodes_; }
    // Of those, nodes spent on solve-first attempts that did not finish.
    int64_t wasted_nodes() const { return wasted_nodes_; }
    int last_depth() const { return last_depth_; }
    bool last_exact() const { return last_exact_; }

private:
    struct TTEntry {
        uint64_t key;    // the position's key mixed with the searcher's tag; 0 in an entry never written
        int32_t value;
        int8_t depth;
        int8_t bound;    // 1 exact, 2 lower, 3 upper
        int8_t tile;
        int8_t target;   // best move's target as an end code (tt_target_code in search.cpp), not an arm index
    };

    int negamax(const Game& g, int depth, int alpha, int beta, int ply);
    // The exact solver (solve first): the hand searched to its end, no depth, no evaluation.
    void solve_root(const Game& g, const std::vector<Action>& acts, std::vector<int>& values);
    int solve(const Game& g, int alpha, int beta, int ply);
    int solve_child(const Game& g, const Game& c, const Action& m, int alpha, int beta, int ply);
    // Value of a forced draw for the player to move, averaged over the tiles it could be.
    int chance_value(const Game& g, int depth, int ply);
    int chance_width() const {
        if (!p_.chance_taper) return p_.chance_max;
        const int w = chance_depth_ == 0 ? p_.chance_max : chance_depth_ == 1 ? 3 : chance_depth_ == 2 ? 2 : 1;
        return std::min(w, p_.chance_max);
    }
    int child_value(const Game& g, const Game& c, const Action& m, int depth, int alpha, int beta, int ply);
    int terminal(const Game& c, int p) const;
    int evaluate(const Game& g) const;
    uint64_t hash_with(const Game& g, uint64_t salt, bool pools) const;
    uint64_t hash(const Game& g) const { return hash_with(g, salt_, true); }
    // The solver's key: its own table generation, and by chips no pools (see the solver in search.cpp).
    uint64_t solve_hash(const Game& g) const { return hash_with(g, solve_salt_, p_.equity); }
    struct SolveEntry;
    void order(const Game& g, Action* moves, int count, int tt_tile, int tt_target) const;

    SearchParams p_;
    TTEntry* tt_ = nullptr;      // a block from the shared store (search.cpp), given back when this searcher goes
    uint64_t* hint_ = nullptr;   // solve, by equity: best move of a position whatever the pools (same block)
    int tt_bits_;
    uint64_t tt_mask_;
    uint64_t tag_ = 0;           // mixed into every key stored: what earlier searchers left in the block never matches
    uint64_t salt_ = 0;
    uint64_t solve_salt_ = 0;
    bool solved_ = false;    // the last root_values was answered by the solver (follow_line reads its entries)
    int need_lo_[2] = {1, 1};  // solve: the pool conditions of the subtree just searched (see search.cpp)
    bool need_ex_[2] = {false, false};
    int chance_depth_ = 0;  // chance draws above the current node
    int64_t nodes_ = 0;
    int64_t total_nodes_ = 0;
    int64_t wasted_nodes_ = 0;
    int max_ply_ = 0;  // deepest node of the current solve
    int hist_[2][kNumTiles][16] = {};  // solve: how often each play (side, tile, end it goes on) has refuted a line
    int64_t hard_limit_ = 0;
    bool stop_ = false;
    bool hit_horizon_ = false;
    int last_depth_ = 0;
    bool last_exact_ = false;
    std::vector<std::array<Action, Game::kMaxPlayMoves>> move_stack_;
};

// How likely the opponent's plays of this hand (v.seen()) were if they hold `opp_hand` now: the log
// of the chance the choice model gives them, play by play. `terms` (optional) counts the plays that
// had an alternative under that hand.
double read_log_likelihood(const View& v, TileMask opp_hand, const Mlp& model, int* terms = nullptr);

// Rank my legal moves (my turn, play phase). Sorted best first.
std::vector<MoveEval> analyze_moves(const View& v, const SearchParams& p, SearchStats* stats = nullptr);

// Value of the lead in a bidding phase and a suggested bid action.
// (Later calls in the same auction reuse the first call's searches: SearchParams::reuse_bid_search.)
BidEval analyze_bid(const View& v, const SearchParams& p, SearchStats* stats = nullptr);

// Position evaluation in chips (rest of the hand, my point of view), whoever is
// to move. Play phase only.
double evaluate_position(const View& v, const SearchParams& p, SearchStats* stats = nullptr, Outcome* outcome = nullptr);

// Spectator evaluation of a fully known deal (both hands visible, boneyard order
// sampled), in chips from Seat 1's side. Play phase: the position value. Bidding:
// the value if Seat 1 leads and if Seat 2 leads.
// `outcome` is from Seat 1's side.
double evaluate_spectator(const Game& g, const SearchParams& p, SearchStats* stats = nullptr, Outcome* outcome = nullptr);
void evaluate_spectator_bid(const Game& g, const SearchParams& p, double& seat1_leads, double& seat2_leads,
                            SearchStats* stats = nullptr, Outcome* seat1_leads_outcome = nullptr,
                            Outcome* seat2_leads_outcome = nullptr);
// Spectator move ranking (both hands visible, boneyard order sampled) for the player to
// move: values and outcomes from that player's side, best first. Play phase only.
std::vector<MoveEval> analyze_moves_spectator(const Game& g, const SearchParams& p, SearchStats* stats = nullptr);

// Engine decision for whatever phase the view is in (my turn).
Action choose_action(const View& v, const SearchParams& p);

}  // namespace sb
