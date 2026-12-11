// sbtable: builds the match equity table (MET) from hands played at every score.
//
//   sbtable [--hands 60000] [--bids 40000] [--exact 0] [--exact-min 150] [--rounds 2] [--dets 64] [--nodes 20000]
//           [--models DIR] [--bidding learned|calibrated] [--met FILE] [--base FILE] [--dir table2]
//           [--threads N] [--hours 0] [--seed 1]
//           [--exact-fill 1] [--exact-max-pool N] [--exact-max-other M] [--exact-scale 1]
//   sbtable --bootstrap 100 [--dir table2] [--base FILE]
//   sbtable --filter FILE[,FILE...] --out FILE [--min-pool N] [--nobody 1]
//   sbtable --resolve 1 --base FILE[,FILE...] [--met FILE] --dir DIR     (solve again, no hands played)
//   sbtable --cv 1 --base FILE[,FILE...]                                 (half the hands against the other half)
//           [--lead-classes 0] [--n0 X]                                  (the solver before 2026-11-14; a fixed n0)
//
// The first table (sbequity) took the hands of a 30-30 game and assumed chips change hands
// the same way at every score. Full-game rollouts showed that is wrong late in a game. This
// tool plays hands with the equity engine from start states spread over every score and
// solves the table by backward induction (pools only go down).
//
// A hand has two parts, handled separately because they depend on the pools differently:
//
// - Bidding (when somebody is jockey). Bids run up against what each side can afford, so
//   the result (who leads, what each side paid) depends on the exact pools. Bidding results
//   are only taken from hands at exactly that score (below 15 chips; above that, from up to
//   2 chips bigger). Besides full hands, the tool also plays the bidding alone (--bids) at
//   jockey states below 15 chips, which is cheap, so each of those states gets enough.
// - Play (after bidding, or a forced lead when nobody is jockey). Play is far less sensitive
//   to the exact pools, so a state uses play from hands that started at it or at slightly
//   bigger pools (1, 2, 3 or 5 chips bigger as pools grow; the window slides down near 30).
//   Every payment is recorded in order, so a hand is replayed from the target pools exactly:
//   whoever reaches 0 first loses.
//
// Values per pools a-b: V(jockey me), V(jockey opponent), V(nobody: forced lead), and the play
// values W(I lead), W(opponent leads) after bidding. V(jockey) averages W over the bidding
// results at exactly these pools; W and V(nobody) average replayed play. Hands where nobody
// pays loop back to the same pools, which is solved by iteration. Every hand is used from both
// players' sides.
//
// Real hands from every score: --exact N plays N full hands from exact start states, first
// bringing every score up to --exact-min hands (base rows count), the rest where the result is
// least certain. Each state's value blends the estimate from its own hands with the one borrowed
// from nearby scores; how much each counts is measured from the data (see Blend). Older notes:
// Late-game jockey states (smaller pool 8 or less) are sensitive: bidding there
// runs up to what each side can afford, and play after it depends on how the lead was won.
// --exact N plays N more full hands from exactly those states, more where the starting table
// is least certain of the result. Once a state has
// at least kMinExact hands that started at exactly its pools, its value is simply the average
// of those hands replayed (no borrowing from other pools at all).
// --base FILE adds the rows of an earlier round's hands.csv to every solve (not counted toward
// --hands/--bids/--exact), so a round can add exact hands without replaying everything else.
//
// Rounds: round k+1 plays with round k's table, so the table and the play it describes agree.
// Output: <dir>/round<k>/hands.csv and met.txt per round, then <dir>/met.txt (latest),
// <dir>/met_table.cpp (to build into the engine) and <dir>/REPORT.md.
// Stop any time; run the same command again to resume.
// --bootstrap N: resample the latest round's hands N times and write <dir>/BOOTSTRAP.md.
//
// Rebuilding after a change to the engine's bidding (table7): hands bid by the old engine must go.
// --base takes several files (comma-separated). --filter copies rows to a new file, keeping only
// those with both pools at --min-pool or more and, with --nobody 1, only hands with no jockey (no
// bidding in them). --exact-fill 1 plays exactly the hands needed to bring every score to
// --exact-min (nothing more); --exact-max-pool N limits that to scores where either pool is N or
// less, and --exact-max-other M to scores where neither pool is more than M (for a top-up of the
// close scores at 1 chip, e.g. --exact-max-pool 1 --exact-max-other 5: 1 chip against a big pool is
// nearly decided and needs no more hands). --exact-scale 1 asks for fewer hands at scores that are nearly decided: --exact-min times
// sqrt(v(1-v))/0.5 from the table being played with, never under half of --exact-min (a 5% score
// needs far fewer hands than a 50% one for the same accuracy). Pools only go down, so the low end is built first and replayed with its own table before
// the scores above it are played.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../src/met.h"
#include "../src/search.h"
#include "playtable.h"

namespace fs = std::filesystem;
using namespace sb;
using namespace sb::tools;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int P = kMetPool;
constexpr int kExactBidsBelow = 15;  // bidding results only from the exact pools below this



// Stored row, seat 0's side. kind 'h' = full hand, 'e' = full hand at a late-game jockey
// state (--exact; used exactly like 'h'), 'b' = bidding only.
struct Row {
    char kind = 'h';
    int pool0 = 30, pool1 = 30, jockey = -1;  // start; jockey seat, -1 nobody
    int bid_payer = -1, bid_cost = 0;         // chips paid for the lead (-1: nothing paid)
    int leader = -1;                          // who leads after bidding (seat); -1 if the game ended in bidding
    int next_jockey = -1;                     // after the hand ('h' only)
    int over = 0;                             // the game ended ('h': during the hand; 'b': in bidding)
    std::string pays;                         // play payments in order, "seat:chips ..." ('h' only)
};

// Bidding result from "me"'s side, at exact start pools.
struct Bid {
    int cost_me = 0, cost_opp = 0;
    int lead = 0;  // 0 I lead, 1 opponent leads
    int cls = 0;   // how the lead was won (lead_class)
};

// How the lead was won. The play that follows depends on it: a side that paid for the lead holds
// a hand worth paying for (at 1-1 a jockey leading free wins 91%, an opener who paid 3 to lead
// 99%). So play after bidding is kept apart by who leads AND by this class, and a bidding result
// is valued with play won the same way.
//   0 the jockey leads free (its bid was within its 3-chip credit)   1 the jockey leads and paid
//   2 the opener leads for 1 or 2 chips   3 for 3 or 4   4 for 5 or more
constexpr int kClasses = 5;
int lead_class(bool leader_is_jockey, int cost) {
    if (leader_is_jockey) return cost > 0 ? 1 : 0;
    return cost <= 2 ? 2 : cost <= 4 ? 3 : 4;
}
// It is used where play starts with a pool of 1 or 2 chips, where it matters and where there are
// samples enough: cross-validation on table7's hands (2026-11-14, --cv) cut the squared error of
// jockey states with a pool of 3 or less by 44% (1.08 to 0.81 points), and at every wider limit
// tried (3, 4, 6, all pools) the extra noise of splitting the samples cost more than it gained.
constexpr int kClassPool = 2;
// Play is borrowed from slightly bigger pools because it depends little on the exact pools. With 1
// chip that is false: any score against it ends the game, and a hand played with 2 chips at stake
// was played differently. Measured: the jockey at 1-1 wins 91.5% (1,686 of 1,843 hands over every
// table build; play there does not depend on the table), 91.3% in table7's own 195 hands, and
// 84.5% when its play is borrowed from 1 and 2 chips. So a pool of this or less takes play only
// from hands where that side had exactly as many chips; the other side's pool is borrowed as usual
// (4 chips against 1 and 5 against 1 are nearly the same hand).
constexpr int kExactPool = 1;
bool g_lead_classes = true;  // --lead-classes 0: the old way (play pooled over every way of winning the lead)
// With the classes in, the measured n0 for jockey states with a pool of 3 or less comes out at
// its ceiling (the borrowed estimate and the real hands share hands, so their difference looks
// like noise), yet the same cross-validation puts the best n0 there at 300 to 450, with or
// without classes. So it is held at this.
constexpr double kLowJockeyN0 = 300;
double g_n0_fixed = 0;  // --n0 X: this n0 in every band instead of the measured one (for --cv experiments)

// Play part from "me"'s side: pools when play starts, who leads, payments, how it ended.
struct Play {
    int a = 30, b = 30;
    int type = 0;  // 0 I lead (after bidding), 1 opponent leads (after bidding), 2 forced lead
    int cls = 0;   // how the lead was won (lead_class); 0 for a forced lead
    std::vector<std::pair<int8_t, int8_t>> pay;  // (0 me / 1 opp, chips)
    int nj = 2;    // jockey after (0 me, 1 opp, 2 nobody)
    bool over = false;
};

int rel(int seat_jockey, int me) { return seat_jockey < 0 ? 2 : seat_jockey == me ? 0 : 1; }

std::vector<Row> read_rows(const fs::path& f) {
    std::vector<Row> rows;
    std::ifstream in(f);
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#' || line[0] == 'k') continue;
        std::vector<std::string> v;
        std::stringstream ls(line);
        for (std::string x; std::getline(ls, x, ',');) v.push_back(x);
        if (v.size() == 9) v.push_back("");
        if (v.size() != 10 || v[0].empty()) continue;
        Row r;
        r.kind = v[0][0];
        r.pool0 = std::atoi(v[1].c_str());
        r.pool1 = std::atoi(v[2].c_str());
        r.jockey = std::atoi(v[3].c_str());
        r.bid_payer = std::atoi(v[4].c_str());
        r.bid_cost = std::atoi(v[5].c_str());
        r.leader = std::atoi(v[6].c_str());
        r.next_jockey = std::atoi(v[7].c_str());
        r.over = std::atoi(v[8].c_str());
        r.pays = v[9];
        if (r.pool0 < 1 || r.pool0 > P || r.pool1 < 1 || r.pool1 > P || (r.kind != 'h' && r.kind != 'b' && r.kind != 'e')) continue;
        rows.push_back(r);
    }
    return rows;
}

void write_row(std::ostream& o, const Row& r) {
    o << r.kind << ',' << r.pool0 << ',' << r.pool1 << ',' << r.jockey << ',' << r.bid_payer << ',' << r.bid_cost << ',' << r.leader << ','
      << r.next_jockey << ',' << r.over << ',' << r.pays << '\n';
}

// How much bigger a source state's pool may be than the target's (play).
int reach(int pool) { return pool <= 4 ? 1 : pool <= 9 ? 2 : pool <= 16 ? 3 : 5; }
// Lowest source pool for a target pool: the target itself, except near 30 where the window
// slides down (never below 17, where a one-hand bust is rare) so it keeps its width.
int window_lo(int pool, int r) { return std::max(std::min(pool, P - r), std::min(pool, 17)); }
// Bidding window: exact below kExactBidsBelow, else up to 2 chips bigger.
int bid_reach(int a, int b) { return std::min(a, b) < kExactBidsBelow ? 0 : 2; }

// A whole hand from an exact jockey start, from "me"'s side: bid result, then play payments.
struct Full {
    int cost_me = 0, cost_opp = 0;
    std::vector<std::pair<int8_t, int8_t>> pay;
    int nj = 2;
    bool over = false;
};

struct Data {
    std::vector<Bid> bids[P + 1][P + 1][2];     // by exact start pools and jockey (0 me, 1 opp)
    std::vector<Full> full[P + 1][P + 1][3];    // whole hands by exact start pools and jockey (2 = nobody)
    std::vector<int> play_at[P + 1][P + 1][3];  // indexes into plays, by play start pools and type
    std::vector<Play> plays;
};

void add_row(const Row& r, Data& d) {
    std::vector<std::pair<int, int>> ev;
    std::istringstream s(r.pays);
    for (std::string t; s >> t;) {
        int p, c;
        if (std::sscanf(t.c_str(), "%d:%d", &p, &c) == 2) ev.push_back({p, c});
    }
    for (int me = 0; me < 2; ++me) {
        const int a = me == 0 ? r.pool0 : r.pool1, b = me == 0 ? r.pool1 : r.pool0;
        const int j = rel(r.jockey, me);
        int cme = 0, copp = 0;
        if (r.bid_payer >= 0) (r.bid_payer == me ? cme : copp) = r.bid_cost;
        if (j < 2) {
            Bid bd;
            bd.cost_me = cme;
            bd.cost_opp = copp;
            bd.lead = r.leader < 0 ? 0 : (r.leader == me ? 0 : 1);
            bd.cls = r.leader < 0 ? 0 : lead_class(r.leader == r.jockey, r.bid_payer == r.leader ? r.bid_cost : 0);
            d.bids[a][b][j].push_back(bd);
        }
        if (r.kind == 'b') continue;
        {
            Full f;
            f.cost_me = cme;
            f.cost_opp = copp;
            f.nj = rel(r.next_jockey, me);
            f.over = r.over != 0;
            for (auto [p, c] : ev) f.pay.push_back({static_cast<int8_t>(p == me ? 0 : 1), static_cast<int8_t>(c)});
            d.full[a][b][j].push_back(std::move(f));
        }
        // Play part (full hands that got past bidding).
        if (r.leader < 0) continue;
        Play pl;
        pl.a = a - cme;
        pl.b = b - copp;
        if (pl.a < 1 || pl.b < 1) continue;
        pl.type = j == 2 ? 2 : (r.leader == me ? 0 : 1);
        pl.cls = j == 2 ? 0 : lead_class(r.leader == r.jockey, r.bid_payer == r.leader ? r.bid_cost : 0);
        pl.nj = rel(r.next_jockey, me);
        pl.over = r.over != 0;
        for (auto [p, c] : ev) pl.pay.push_back({static_cast<int8_t>(p == me ? 0 : 1), static_cast<int8_t>(c)});
        d.play_at[pl.a][pl.b][pl.type].push_back(static_cast<int>(d.plays.size()));
        d.plays.push_back(std::move(pl));
    }
}

// Blending real hands with the estimate borrowed from nearby scores. Every state has two
// estimates: from hands played at exactly its pools (unbiased, noisy with few hands) and from
// bids at its pools plus play borrowed from nearby pools (steadier, but can be off, and off the
// same way at neighbouring scores, as at 10-10). The borrowed estimate's error at a state is
// estimated two ways and combined:
//   - its neighbourhood's error: real hands minus borrowed, averaged over the states within 2 chips
//     (thousands of hands, so little noise), and
//   - its own: real hands minus borrowed at this state alone (n hands).
// value = borrowed + (n x own error + n0 x neighbourhood error) / (n + n0). n0 = (spread of one
// hand's result)^2 / (spread of a state's own error around its neighbourhood's)^2, measured from
// the data in each band of scores (method of moments, net of noise). Real hands decide; the
// borrowed estimate fills in where they are few.
constexpr int kBands = 12;  // 6 bands of the smaller pool x (jockey, nobody)
int band_of(int a, int b, int j) {
    const int m = std::min(a, b);
    const int k = m <= 3 ? 0 : m <= 6 ? 1 : m <= 10 ? 2 : m <= 15 ? 3 : m <= 22 ? 4 : 5;
    return k * 2 + (j == 2 ? 1 : 0);
}
const char* band_name(int k) {
    static const char* n[] = {"1-3", "4-6", "7-10", "11-15", "16-22", "23-30"};
    return n[k / 2];
}

using Grid = std::array<double, (P + 1) * (P + 1) * 3>;
inline size_t gi(int a, int b, int j) { return (static_cast<size_t>(a) * (P + 1) + b) * 3 + j; }

struct Blend {
    double n0[kBands];
    Grid M{};  // neighbourhood error of the borrowed estimate (real minus borrowed)
    Blend() { std::fill(n0, n0 + kBands, 1e12); }  // default: borrowed estimate only
};

struct BandStats {
    double states = 0, hands = 0, correction = 0, tau = 0, sigma = 0, weight = 0;
};

struct Solved {
    MetTable t{};
    int min_play = 0, median_play = 0, min_bid = 0, median_bid = 0;
    int exact_states = 0, late_states = 0, min_exact = 0;  // states with real hands; fewest real hands
    BandStats band[kBands];
    double n0[kBands] = {};
    Grid R{}, N{}, VAR{};  // per state: real minus borrowed, real hands, one hand's variance
    Grid BV{}, EV{};       // per state: the borrowed estimate and the real-hands estimate of each V
    // Per pools, play after bidding: [0] I lead, [1] the opponent leads. WL / NW: however the lead
    // was won, and the samples behind it. WF / NF: the jockey leading free (class 0); -1 if none.
    Grid WL{}, NW{}, WF{}, NF{};
};

Solved solve(const std::vector<Row>& rows, const Blend& blend, int min_n = 40) {
    auto dp = std::make_unique<Data>();
    Data& d = *dp;
    for (const Row& r : rows) add_row(r, d);

    Solved out;
    MetTable& t = out.t;
    // Play values after bidding: [0] I lead, [1] the opponent leads, by how the lead was won.
    static thread_local float W[P + 1][P + 1][2][kClasses];
    std::vector<int> play_counts, bid_counts, exact_counts;
    std::vector<int> pick[3];
    std::vector<int> pickc[2][kClasses];  // play won the same way, from the normal window (or a little wider)
    const std::vector<int>* use[2][kClasses];
    std::vector<const Bid*> bpick[2];
    for (int s = 2; s <= 2 * P; ++s)
        for (int a = std::max(1, s - P); a <= std::min(P, s - 1); ++a) {
            const int b = s - a;
            // Play of type ty (won the way of class c; any way if c < 0) from the usual window, widened
            // by up to max_extra until it holds min_n samples. A pool of kExactPool or less borrows
            // nothing on its own side (see kExactPool); the other side's window is as usual.
            const auto own_reach = [](int pool) { return g_lead_classes && pool <= kExactPool ? 0 : reach(pool); };
            const auto gather = [&](std::vector<int>& got, int ty, int c, int max_extra) {
                for (int extra = 0; extra <= max_extra; ++extra) {
                    got.clear();
                    const int ra = own_reach(a) + extra, rb = own_reach(b) + extra;
                    for (int x = window_lo(a, ra); x <= std::min(P, window_lo(a, ra) + ra); ++x)
                        for (int y = window_lo(b, rb); y <= std::min(P, window_lo(b, rb) + rb); ++y)
                            for (int i : d.play_at[x][y][ty])
                                if (c < 0 || d.plays[i].cls == c) got.push_back(i);
                    if (static_cast<int>(got.size()) >= min_n) return true;
                }
                return false;
            };
            for (int ty = 0; ty < 3; ++ty) {
                gather(pick[ty], ty, -1, P);
                play_counts.push_back(static_cast<int>(pick[ty].size()));
            }
            // Play by how the lead was won, from the usual window, where a pool is kClassPool or less.
            for (int ty = 0; ty < 2; ++ty)
                for (int c = 0; c < kClasses; ++c) {
                    pickc[ty][c].clear();
                    if (g_lead_classes && std::min(a, b) <= kClassPool) gather(pickc[ty][c], ty, c, 0);
                    use[ty][c] = pickc[ty][c].empty() ? &pick[ty] : &pickc[ty][c];
                }
            for (int j = 0; j < 2; ++j) {
                bpick[j].clear();
                for (int extra = 0; extra <= P && static_cast<int>(bpick[j].size()) < min_n; ++extra) {
                    bpick[j].clear();
                    const int r = bid_reach(a, b) + extra;
                    // Below kExactBidsBelow: these pools, growing upward only if too few. Above: a window
                    // that slides down near 30 like the play window (bids there never reach a pool).
                    const bool exact = std::min(a, b) < kExactBidsBelow;
                    const int xa = exact ? a : std::max(kExactBidsBelow, std::min(a, P - r));
                    const int yb = exact ? b : std::max(kExactBidsBelow, std::min(b, P - r));
                    for (int x = xa; x <= std::min(P, xa + r); ++x)
                        for (int y = yb; y <= std::min(P, yb + r); ++y)
                            for (const Bid& bd : d.bids[x][y][j]) bpick[j].push_back(&bd);
                }
                bid_counts.push_back(static_cast<int>(bpick[j].size()));
            }
            // Value at the end of a play part; hands where nobody paid stay at these pools.
            const auto play_value = [&](const Play& h, const double* v) {
                int pa = a, pb = b;
                for (auto [payer, c] : h.pay) {
                    if (payer == 0) pa -= c;
                    else pb -= c;
                    if (pa <= 0 && pb <= 0) return 0.5;
                    if (pa <= 0) return 0.0;
                    if (pb <= 0) return 1.0;
                }
                // Survived here, but the source hand ended in a bust (only from a smaller source
                // pool at 17+ chips, so rare): the rest is unknown; nobody jockey after it.
                if (h.over) return static_cast<double>(t.p[pa][pb][2]);
                if (pa == a && pb == b) return v[h.nj];
                return static_cast<double>(t.p[pa][pb][h.nj]);
            };
            // Hands played from exactly these pools, and how much they count against the borrowed
            // estimate (see Blend).
            for (int j = 0; j < 3; ++j) {
                const int n = static_cast<int>(d.full[a][b][j].size());
                ++out.late_states;
                exact_counts.push_back(n);
                out.exact_states += n > 0;
            }
            const auto full_value = [&](const Full& f, const double* v) {
                int pa = a - f.cost_me, pb = b - f.cost_opp;
                if (pa <= 0) return 0.0;
                if (pb <= 0) return 1.0;
                for (auto [payer, c] : f.pay) {
                    if (payer == 0) pa -= c;
                    else pb -= c;
                    if (pa <= 0 && pb <= 0) return 0.5;
                    if (pa <= 0) return 0.0;
                    if (pb <= 0) return 1.0;
                }
                if (f.over) return static_cast<double>(t.p[pa][pb][2]);  // cannot happen at exact pools
                if (pa == a && pb == b) return v[f.nj];
                return static_cast<double>(t.p[pa][pb][f.nj]);
            };
            // Unknowns: v[0..2] = V(me jockey), V(opp jockey), V(nobody); w[0..1] = W(I lead), W(opp leads).
            // bv / ev: the borrowed and the exact estimate of each V, kept for the band statistics.
            double v[3] = {0.5, 0.5, 0.5}, bv[3] = {0.5, 0.5, 0.5}, ev[3] = {0.5, 0.5, 0.5};
            double w[2][kClasses], wp[2] = {0.5, 0.5};  // by class, and pooled (for the report only)
            for (auto& row : w) std::fill(row, row + kClasses, 0.5);
            for (int it = 0; it < 500; ++it) {
                double nw[2][kClasses], nv[3], diff = 0;
                for (int ty = 0; ty < 3; ++ty) {
                    double sum = 0;
                    for (int i : pick[ty]) sum += play_value(d.plays[i], v);
                    const double x = pick[ty].empty() ? 0.5 : sum / pick[ty].size();
                    if (ty < 2) wp[ty] = x;
                    else bv[2] = x;
                }
                for (int ty = 0; ty < 2; ++ty) {
                    // Each class's mean, then how much the classes really differ here (their spread
                    // beyond what the samples' noise explains). A class's value is its own mean pulled
                    // toward the mean of all of them by noise / (noise + real spread): where the way the
                    // lead was won matters (low pools, dear bids) the class decides; where it does not,
                    // the pooled play does, with all its samples.
                    double cn[kClasses] = {}, cm[kClasses] = {}, ss = 0, N = 0, tot = 0;
                    int used = 0;
                    for (int c = 0; c < kClasses; ++c) {
                        nw[ty][c] = wp[ty];
                        if (use[ty][c] == &pick[ty]) continue;
                        double sum = 0, sum2 = 0;
                        for (int i : *use[ty][c]) {
                            const double x = play_value(d.plays[i], v);
                            sum += x;
                            sum2 += x * x;
                        }
                        cn[c] = static_cast<double>(use[ty][c]->size());
                        cm[c] = sum / cn[c];
                        ss += sum2 - sum * cm[c];
                        N += cn[c];
                        tot += sum;
                        ++used;
                    }
                    if (used < 2 || N - used < 1) continue;
                    const double mean = tot / N, s2 = ss / (N - used);
                    double between = 0, n2 = 0;
                    for (int c = 0; c < kClasses; ++c) between += cn[c] * (cm[c] - mean) * (cm[c] - mean), n2 += cn[c] * cn[c];
                    const double tau2 = std::max(0.0, (between - (used - 1) * s2) / std::max(1e-9, N - n2 / N));
                    for (int c = 0; c < kClasses; ++c)
                        if (cn[c] > 0) {
                            const double k = tau2 > 0 ? tau2 / (tau2 + s2 / cn[c]) : 0.0;
                            nw[ty][c] = mean + k * (cm[c] - mean);
                        }
                }
                for (int j = 0; j < 2; ++j) {
                    double sum = 0;
                    for (const Bid* bd : bpick[j]) {
                        const int pa = a - bd->cost_me, pb = b - bd->cost_opp;
                        if (pa <= 0) sum += 0;
                        else if (pb <= 0) sum += 1;
                        else if (pa == a && pb == b) sum += nw[bd->lead][bd->cls];
                        else sum += W[pa][pb][bd->lead][bd->cls];
                    }
                    bv[j] = bpick[j].empty() ? 0.5 : sum / bpick[j].size();
                }
                for (int j = 0; j < 3; ++j) {
                    const auto& fs = d.full[a][b][j];
                    if (fs.empty()) {
                        nv[j] = std::clamp(bv[j] + blend.M[gi(a, b, j)], 0.0, 1.0);
                        continue;
                    }
                    double sum = 0;
                    for (const Full& f : fs) sum += full_value(f, v);
                    ev[j] = sum / fs.size();
                    const double n = static_cast<double>(fs.size()), n0 = blend.n0[band_of(a, b, j)];
                    nv[j] = std::clamp(bv[j] + (n * (ev[j] - bv[j]) + n0 * blend.M[gi(a, b, j)]) / (n + n0), 0.0, 1.0);
                }
                for (int k = 0; k < 3; ++k) diff = std::max(diff, std::abs(nv[k] - v[k]));
                for (int k = 0; k < 2; ++k)
                    for (int c = 0; c < kClasses; ++c) {
                        diff = std::max(diff, std::abs(nw[k][c] - w[k][c]));
                        w[k][c] = nw[k][c];
                    }
                std::copy(nv, nv + 3, v);
                if (diff < 1e-9) break;
            }
            for (int j = 0; j < 3; ++j) t.p[a][b][j] = static_cast<float>(v[j]);
            for (int k = 0; k < 2; ++k)
                for (int c = 0; c < kClasses; ++c) W[a][b][k][c] = static_cast<float>(w[k][c]);
            for (int j = 0; j < 3; ++j) {
                out.BV[gi(a, b, j)] = bv[j];
                out.EV[gi(a, b, j)] = d.full[a][b][j].empty() ? -1 : ev[j];
            }
            for (int k = 0; k < 2; ++k) {
                out.WL[gi(a, b, k)] = wp[k];
                out.NW[gi(a, b, k)] = static_cast<double>(pick[k].size());
                double sum = 0;
                int n = 0;
                for (int i : pick[k])
                    if (d.plays[i].cls == 0) sum += play_value(d.plays[i], v), ++n;
                out.WF[gi(a, b, k)] = n ? sum / n : -1;
                out.NF[gi(a, b, k)] = n;
            }
            // Per state: real minus borrowed, and the real hands' spread (for the blend weights).
            for (int j = 0; j < 3; ++j) {
                const auto& fs = d.full[a][b][j];
                const int n = static_cast<int>(fs.size());
                if (n < 2) continue;
                double m = 0, m2 = 0;
                for (const Full& f : fs) {
                    const double x = full_value(f, v);
                    m += x;
                    m2 += x * x;
                }
                m /= n;
                out.R[gi(a, b, j)] = ev[j] - bv[j];
                out.N[gi(a, b, j)] = n;
                out.VAR[gi(a, b, j)] = std::max(0.0, m2 / n - m * m) * n / (n - 1);
            }
        }
    std::sort(play_counts.begin(), play_counts.end());
    std::sort(bid_counts.begin(), bid_counts.end());
    out.min_play = play_counts.front();
    out.median_play = play_counts[play_counts.size() / 2];
    out.min_bid = bid_counts.front();
    out.median_bid = bid_counts[bid_counts.size() / 2];
    std::sort(exact_counts.begin(), exact_counts.end());
    out.min_exact = exact_counts.empty() ? 0 : exact_counts.front();
    return out;
}

// From one solve's per-state errors: the neighbourhood errors and the blend weights for the next.
Blend next_blend(const Solved& s, BandStats* stats) {
    Blend b;
    struct Acc {
        double states = 0, hands = 0, corr = 0, d2 = 0, noise = 0, var = 0;
    } acc[kBands];
    for (int a = 1; a <= P; ++a)
        for (int bb = 1; bb <= P; ++bb)
            for (int j = 0; j < 3; ++j) {
                // Neighbourhood: same jockey state, within 2 chips each way, this state left out.
                double sn = 0, sr = 0, sv = 0;
                for (int x = std::max(1, a - 2); x <= std::min(P, a + 2); ++x)
                    for (int y = std::max(1, bb - 2); y <= std::min(P, bb + 2); ++y) {
                        if (x == a && y == bb) continue;
                        const double n = s.N[gi(x, y, j)];
                        if (n < 2) continue;
                        sn += n;
                        sr += n * s.R[gi(x, y, j)];
                        sv += n * s.VAR[gi(x, y, j)];
                    }
                const double m = sn > 0 ? sr / sn : 0, m_noise = sn > 0 ? sv / (sn * sn) : 0;
                b.M[gi(a, bb, j)] = m;
                const double n = s.N[gi(a, bb, j)];
                if (n < 20) continue;
                Acc& q = acc[band_of(a, bb, j)];
                const double d = s.R[gi(a, bb, j)] - m;
                ++q.states;
                q.hands += n;
                q.corr += std::abs(m);
                q.d2 += d * d;
                q.noise += s.VAR[gi(a, bb, j)] / n + m_noise;
                q.var += s.VAR[gi(a, bb, j)];
            }
    for (int k = 0; k < kBands; ++k) {
        const Acc& q = acc[k];
        BandStats& st = stats[k];
        st = BandStats{};
        if (q.states < 5) {
            b.n0[k] = 100;
            continue;
        }
        const double tau2 = std::max(0.0, (q.d2 - q.noise) / q.states), sig2 = q.var / q.states;
        b.n0[k] = std::clamp(tau2 > 1e-8 ? sig2 / tau2 : 5000.0, 5.0, 5000.0);
        st.states = q.states;
        st.hands = q.hands;
        st.correction = q.corr / q.states;
        st.tau = std::sqrt(tau2);
        st.sigma = std::sqrt(sig2);
        st.weight = q.hands / q.states / (q.hands / q.states + b.n0[k]);
    }
    return b;
}

// Solve with the borrowed estimate alone, measure its errors against real hands, blend, and
// measure again from the blended solve before the final one.
Solved solve_blended(const std::vector<Row>& rows) {
    BandStats stats[kBands];
    Solved s = solve(rows, Blend{});
    for (int pass = 0; pass < 2; ++pass) {
        Blend b = next_blend(s, stats);
        if (g_lead_classes) b.n0[0] = std::min(b.n0[0], kLowJockeyN0);
        if (g_n0_fixed > 0) std::fill(b.n0, b.n0 + kBands, g_n0_fixed);
        for (int k = 0; k < kBands; ++k)
            if (stats[k].states > 0) stats[k].weight = stats[k].hands / stats[k].states / (stats[k].hands / stats[k].states + b.n0[k]);
        s = solve(rows, b);
        std::copy(b.n0, b.n0 + kBands, s.n0);
    }
    std::copy(stats, stats + kBands, s.band);
    return s;
}

// Start states for full hands, weighted so every state's play window gets about as many
// hands; low pools get more (their outcomes are closer to all or nothing).
struct Sampler {
    std::vector<std::tuple<int, int, int>> states;  // pool0, pool1, jockey seat
    std::discrete_distribution<int> dist;
    std::vector<std::tuple<int, int, int>> bid_states;  // jockey states below kExactBidsBelow (one per mirrored pair)
    // Every start state once, mirrored pairs counted once: (a, b, seat 0 jockey) also stands for
    // (b, a, seat 1 jockey), and (a <= b, nobody) for (b, a, nobody).
    std::vector<std::tuple<int, int, int>> exact_states;
    std::discrete_distribution<int> exact_dist;
    int entry_of(int p0, int p1, int jockey) const {
        if (jockey == 1) std::swap(p0, p1);
        if (jockey < 0 && p0 > p1) std::swap(p0, p1);
        for (size_t i = 0; i < exact_states.size(); ++i) {
            const auto& [a, b, j] = exact_states[i];
            if (a == p0 && b == p1 && (j < 0) == (jockey < 0)) return static_cast<int>(i);
        }
        return -1;
    }
    // Beyond each state's minimum, hands go where the result is least certain (Neyman allocation):
    // a state the starting table puts near 50% gets the most, a near-certain one fewer.
    void weight_exact(const MetTable* t) {
        std::vector<double> w;
        for (auto& [a, b, j] : exact_states) {
            const double v = t ? t->p[a][b][j < 0 ? 2 : 0] : 0.5;
            w.push_back(std::max(0.15, std::sqrt(std::max(0.0, v * (1 - v))) / 0.5));
        }
        exact_dist = std::discrete_distribution<int>(w.begin(), w.end());
    }
    Sampler() {
        std::vector<double> w;
        for (int a = 1; a <= P; ++a)
            for (int b = 1; b <= P; ++b)
                for (int j = -1; j <= 1; ++j) {
                    states.push_back({a, b, j});
                    w.push_back((std::min(a, b) <= 10 ? 2.5 : 1.0) / ((reach(a) + 1) * (reach(b) + 1)));
                    // (a, b, seat 0 jockey) mirrors (b, a, seat 1 jockey): list each pair once.
                    if (j == 0 || (j == -1 && a <= b)) exact_states.push_back({a, b, j});
                    if (j == 0 && std::min(a, b) < kExactBidsBelow) {
                        bid_states.push_back({a, b, 0});
                        bid_states.push_back({a, b, 1});
                    }
                }
        dist = std::discrete_distribution<int>(w.begin(), w.end());
    }
};

// Plays from (pool0, pool1, jockey seat): the whole hand, or only the bidding.
Row play(char kind, int pool0, int pool1, int jockey, const SearchParams& sp, std::mt19937_64& rng) {
    std::mt19937_64 deal_rng(rng());
    Table tb;
    tb.start(deal_rng, pool0, pool1, jockey);
    Row r;
    r.kind = kind;
    r.pool0 = pool0;
    r.pool1 = pool1;
    r.jockey = jockey;
    for (int guard = 0; guard < 200 && tb.g.phase() == Phase::Bidding; ++guard) {
        const int q0 = tb.g.pool(0), q1 = tb.g.pool(1);
        tb.act(decide(tb, sp, rng()));
        if (q0 != tb.g.pool(0)) r.bid_payer = 0, r.bid_cost = q0 - tb.g.pool(0);
        if (q1 != tb.g.pool(1)) r.bid_payer = 1, r.bid_cost = q1 - tb.g.pool(1);
    }
    if (tb.g.phase() == Phase::GameOver) {
        r.over = 1;
        r.leader = -1;
        return r;
    }
    r.leader = tb.g.to_move();
    if (kind == 'b') return r;
    std::string pays;
    for (int guard = 0; guard < 2000 && tb.in_hand(); ++guard) {
        const int q0 = tb.g.pool(0), q1 = tb.g.pool(1);
        tb.act(decide(tb, sp, rng()));
        for (int s = 0; s < 2; ++s) {
            const int dch = (s == 0 ? q0 - tb.g.pool(0) : q1 - tb.g.pool(1));
            if (dch > 0) pays += (pays.empty() ? "" : " ") + std::to_string(s) + ":" + std::to_string(dch);
        }
    }
    r.pays = pays;
    r.over = tb.g.phase() == Phase::GameOver ? 1 : 0;
    r.next_jockey = r.over ? -1 : tb.g.jockey();
    return r;
}

double mean_abs_diff(const MetTable& x, const MetTable& y, double* max_d) {
    double s = 0, m = 0;
    int n = 0;
    for (int a = 1; a <= P; ++a)
        for (int b = 1; b <= P; ++b)
            for (int j = 0; j < 3; ++j) {
                const double dd = std::abs(x.p[a][b][j] - y.p[a][b][j]);
                s += dd;
                m = std::max(m, dd);
                ++n;
            }
    if (max_d) *max_d = 100 * m;
    return 100 * s / n;
}

void write_cpp(const MetTable& t, const fs::path& f, const std::string& header) {
    std::ofstream c(f);
    c << "// Generated by tools/sbtable.cpp from " << header << ". Do not edit.\n"
      << "#include \"met.h\"\nnamespace sb {\nnamespace {\nconst MetTable kTable = {{\n";
    for (int a = 0; a <= P; ++a) {
        c << "{";
        for (int b = 0; b <= P; ++b) {
            c << "{";
            for (int j = 0; j < 3; ++j) c << fmt("%.5f", t.p[a][b][j]) << (j < 2 ? "f," : "f");
            c << "}" << (b < P ? "," : "");
        }
        c << "}" << (a < P ? ",\n" : "\n");
    }
    c << "}};\n}  // namespace\nconst MetTable* met_builtin() { return &kTable; }\n}  // namespace sb\n";
}

// Chips the opponent would have to lose to match being jockey, at pools a-b.
double jockey_chips(const MetTable& t, int a, int b) {
    const double target = t.p[a][b][0];
    for (int dd = 1; dd < b; ++dd) {
        const double lo = t.p[a][b - dd + 1][2], hi = t.p[a][b - dd][2];
        if (target <= hi) return dd - 1 + (target - lo) / std::max(1e-9, hi - lo);
    }
    return b - 1;
}

struct RoundInfo {
    int hands = 0, bids = 0, exact = 0, min_play = 0, median_play = 0, min_bid = 0, median_bid = 0;
    int exact_states = 0, late_states = 0, min_exact = 0;
    double change_mean = -1, change_max = -1;  // vs the table the round played with
    MetTable t{};
    BandStats band[kBands];
    double n0[kBands] = {};
    Grid WF{}, NF{};  // the jockey leading free, per pools (see Solved)
};

// Per state: the value, what it was made from, and the play values after bidding.
void write_states(const fs::path& f, const Solved& sv) {
    std::ofstream o(f);
    o << "my_pool,opp_pool,jockey,value,borrowed,real,real_hands,i_lead,opp_leads,i_lead_n,opp_leads_n,i_lead_free,opp_leads_free,"
         "i_lead_free_n,opp_leads_free_n\n";
    for (int x = 1; x <= P; ++x)
        for (int y = 1; y <= P; ++y)
            for (int j = 0; j < 3; ++j) {
                o << x << ',' << y << ',' << j << ',' << fmt("%.5f", sv.t.p[x][y][j]) << ',' << fmt("%.5f", sv.BV[gi(x, y, j)]) << ','
                  << fmt("%.5f", sv.EV[gi(x, y, j)]) << ',' << fmt("%.0f", sv.N[gi(x, y, j)]);
                for (const Grid* g : {&sv.WL, &sv.NW, &sv.WF, &sv.NF})
                    for (int k = 0; k < 2; ++k) o << ',' << fmt(g == &sv.WL || g == &sv.WF ? "%.5f" : "%.0f", (*g)[gi(x, y, k)]);
                o << '\n';
            }
}

void write_report(const fs::path& dir, const MetTable& first, const std::vector<RoundInfo>& rounds, const std::string& settings) {
    std::ofstream o(dir / "REPORT.md");
    o << "# Match equity table from hands at every score\n\n" << "Settings: " << settings << ".\n\n"
      << "Each round plays hands (and extra bidding-only deals at jockey states under " << kExactBidsBelow
      << " chips) from start states spread over every score with the equity engine, then solves the table by backward "
         "induction. Bidding results come from the exact pools; play from the same or slightly bigger pools. Where play starts "
         "with a pool of " << kClassPool << " or less, it is kept apart by how the lead was won (a side that paid for the lead holds a hand "
         "worth paying for). Round k+1 plays with round k's table. Change is how far each cell moved from the table the round "
         "played with, in win % points.\n\n"
      << "Every state also has hands played from exactly its pools. Its value blends the two: the borrowed estimate plus "
         "(real-hands estimate - borrowed) x n / (n + n0), where n is its real hands and n0 is measured from the data (see "
         "below).\n\n"
      << "| round | hands | bidding-only | exact-score hands | play samples per state (fewest / median) | bidding samples per state "
         "(fewest / median) | states with real hands (fewest) | mean change | largest change |\n"
         "|---|---|---|---|---|---|---|---|---|\n";
    for (size_t k = 0; k < rounds.size(); ++k) {
        const RoundInfo& r = rounds[k];
        o << "| " << k + 1 << " | " << r.hands << " | " << r.bids << " | " << r.exact << " | " << r.min_play << " / " << r.median_play
          << " | " << r.min_bid << " / " << r.median_bid << " | " << r.exact_states << " of " << r.late_states << " (" << r.min_exact << ") | " << (r.change_mean < 0 ? std::string("") : fmt("%.2f", r.change_mean)) << " | "
          << (r.change_max < 0 ? std::string("") : fmt("%.1f", r.change_max)) << " |\n";
    }
    if (rounds.empty()) return;
    const MetTable& t = rounds.back().t;
    {
        const RoundInfo& r = rounds.back();
        o << "\n## Real hands vs the borrowed estimate\n\n"
          << "For each band of scores (by the smaller pool): the average correction real hands make to the borrowed estimate "
             "(from each state's neighbourhood), how far a state's own real hands still differ from its neighbourhood's beyond "
             "noise, how much one hand's result varies, the n0 that follows, and the share of a typical state's value its own "
             "hands decide. Win % points.\n\n"
          << "| smaller pool | jockey | states | real hands per state | correction | own difference | one hand varies by | n0 | own "
             "hands decide |\n|---|---|---|---|---|---|---|---|---|\n";
        for (int k = 0; k < kBands; ++k) {
            const BandStats& b = r.band[k];
            o << "| " << band_name(k) << " | " << (k % 2 ? "nobody" : "someone") << " | " << static_cast<long long>(b.states) << " | "
              << (b.states ? fmt("%.0f", b.hands / b.states) : std::string("")) << " | " << fmt("%.1f", 100 * b.correction) << " | "
              << fmt("%.1f", 100 * b.tau) << " | " << fmt("%.0f", 100 * b.sigma) << " | " << fmt("%.0f", r.n0[k]) << " | "
              << (b.states ? fmt("%.0f%%", 100 * b.weight) : std::string("")) << " |\n";
        }
    }
    o << "\n## Starting table vs new, at the rollout states\n\nStarting: the table the first round played with. Win % for the "
         "side with the first pool.\n\n| state | jockey | starting | new | new - starting |\n|---|---|---|---|---|\n";
    const char* jn[] = {"me", "opponent", "nobody"};
    const int st[][3] = {{30, 30, 0}, {30, 30, 2}, {20, 20, 0}, {20, 20, 2}, {10, 10, 0}, {10, 10, 2}, {5, 5, 0}, {5, 5, 2}, {3, 3, 0},
                         {3, 3, 2},   {25, 15, 2}, {20, 10, 2}, {15, 5, 2},  {10, 5, 2},  {15, 10, 0}, {10, 15, 0}, {5, 10, 0},
                         {2, 2, 0},   {1, 3, 0},   {3, 1, 0},   {1, 3, 2},   {2, 4, 0},   {4, 2, 0},   {1, 1, 0},   {2, 1, 0},   {1, 2, 0}};
    for (auto& s : st) {
        const double ov = 100 * first.p[s[0]][s[1]][s[2]], nv = 100 * t.p[s[0]][s[1]][s[2]];
        o << "| " << s[0] << "-" << s[1] << " | " << jn[s[2]] << " | " << fmt("%.1f", ov) << " | " << fmt("%.1f", nv) << " | "
          << fmt("%+.1f", nv - ov) << " |\n";
    }
    o << "\n## P(win the game), nobody jockey\nRows: my pool. Columns: opponent's pool.\n\n|  |";
    const int cols[] = {30, 25, 20, 15, 10, 5, 3, 1};
    for (int b : cols) o << " " << b << " |";
    o << "\n|---|";
    for (int i = 0; i < 8; ++i) o << "---|";
    o << "\n";
    for (int a : cols) {
        o << "| **" << a << "** |";
        for (int b : cols) o << " " << fmt("%.0f", 100 * t.p[a][b][2]) << " |";
        o << "\n";
    }
    o << "\n## Value of being jockey\n\n| Pools | Win % as jockey | nobody | opponent jockey | jockey worth (chips) |\n"
         "|---|---|---|---|---|\n";
    for (auto [a, b] : std::vector<std::pair<int, int>>{{30, 30}, {20, 20}, {15, 15}, {10, 10}, {7, 7}, {6, 6}, {5, 5}, {4, 4}, {3, 3},
                                                        {2, 2}, {1, 1}, {1, 3}, {3, 1}, {2, 4}, {4, 2}, {20, 10}, {10, 20}})
        o << "| " << a << "-" << b << " | " << fmt("%.1f", 100 * t.p[a][b][0]) << " | " << fmt("%.1f", 100 * t.p[a][b][2]) << " | "
          << fmt("%.1f", 100 * t.p[a][b][1]) << " | " << fmt("%.1f", jockey_chips(t, a, b)) << " |\n";
    // More chips can never be worse: list every cell where one more chip of mine lowers my chance.
    {
        std::vector<std::tuple<double, int, int, int>> bad;
        for (int j = 0; j < 3; ++j)
            for (int a = 1; a < P; ++a)
                for (int b = 1; b <= P; ++b) {
                    const double d = 100.0 * (t.p[a][b][j] - t.p[a + 1][b][j]);
                    if (d > 1.0) bad.push_back({d, a, b, j});
                }
        std::sort(bad.rbegin(), bad.rend());
        o << "\n## Chip check\n\nOne more chip can never lower your chance of winning. Cells where the table says it does by more "
             "than 1 point (more than about 2 is beyond noise and points to a problem in how the engine plays there):\n\n";
        if (bad.empty()) o << "None.\n";
        else {
            o << "| my pool | opponent's pool | jockey | win % with one chip fewer | win % | drop |\n|---|---|---|---|---|---|\n";
            for (size_t i = 0; i < bad.size() && i < 20; ++i) {
                const auto [d, a, b, j] = bad[i];
                o << "| " << a + 1 << " | " << b << " | " << jn[j] << " | " << fmt("%.1f", 100 * t.p[a][b][j]) << " | "
                  << fmt("%.1f", 100 * t.p[a + 1][b][j]) << " | " << fmt("%.1f", d) << " |\n";
            }
            if (bad.size() > 20) o << "\n" << bad.size() - 20 << " more.\n";
        }
    }
    // Being jockey can never be worse than the opponent being jockey at the same score, and should not be
    // worse than nobody being jockey (the jockey bids with a 3-chip credit and can take a free lead).
    {
        struct JBad {
            double d;
            int a, b;
            double me, other;
        };
        std::vector<JBad> vs_opp, vs_nobody;
        for (int a = 1; a <= P; ++a)
            for (int b = 1; b <= P; ++b) {
                const double me = 100.0 * t.p[a][b][0], opp = 100.0 * t.p[a][b][1], nb = 100.0 * t.p[a][b][2];
                if (opp - me > 1.0) vs_opp.push_back({opp - me, a, b, me, opp});
                if (nb - me > 1.0) vs_nobody.push_back({nb - me, a, b, me, nb});
            }
        const auto by_d = [](const JBad& x, const JBad& y) { return x.d > y.d; };
        std::sort(vs_opp.begin(), vs_opp.end(), by_d);
        std::sort(vs_nobody.begin(), vs_nobody.end(), by_d);
        o << "\n## Jockey check\n\nBeing jockey can never be worse than the opponent being jockey at the same score, and should not be "
             "worse than nobody being jockey. Cells where the table says it is, by more than 1 point (more than about 2 is beyond "
             "noise and points to a problem in how the engine bids there):\n\n";
        const auto list = [&](const std::vector<JBad>& v, const char* other) {
            if (v.empty()) {
                o << "Against " << other << ": none.\n\n";
                return;
            }
            o << "Against " << other << ": " << v.size() << " of " << P * P << " scores.\n\n| my pool | opponent's pool | win % as jockey | win % with "
              << other << " | short by |\n|---|---|---|---|---|\n";
            for (size_t i = 0; i < v.size() && i < 15; ++i)
                o << "| " << v[i].a << " | " << v[i].b << " | " << fmt("%.1f", v[i].me) << " | " << fmt("%.1f", v[i].other) << " | "
                  << fmt("%.1f", v[i].d) << " |\n";
            if (v.size() > 15) o << "\n" << v.size() - 15 << " more.\n";
            o << "\n";
        };
        list(vs_opp, "the opponent as jockey");
        list(vs_nobody, "nobody as jockey");
    }
    // After the bidding, on the hands where the jockey led without paying. Descriptive only: who leads
    // is settled by bids made on the hands, so this is not what the lead is worth with any hand
    // (the opener can always pass, and on these hands it chose to). sbcheck post deals each hand both ways.
    {
        const RoundInfo& r = rounds.back();
        o << "\n## After the bidding: the jockey leading free\n\nWin % at the same pools on the hands where the jockey led without "
             "paying (the opener passed, or stopped within the jockey's 3-chip credit), next to the table's value before the "
             "bidding. This is not what the lead is worth with any hand: on these hands the opener chose not to buy it, and it "
             "chooses by its hand. For the lead dealt both ways use `sbcheck post`. `states.csv` has these columns for every "
             "score.\n\n"
          << "| pools | I lead free | me jockey, before bidding | the opponent leads free | opponent jockey, before bidding | hands "
             "(I lead free) |\n|---|---|---|---|---|---|\n";
        for (auto [a, b] : std::vector<std::pair<int, int>>{{30, 30}, {25, 25}, {20, 20}, {15, 15}, {12, 12}, {10, 10}, {8, 8}, {6, 6},
                                                            {5, 5}, {4, 4}, {3, 3}, {2, 2}, {1, 1}, {20, 10}, {10, 20}, {15, 10},
                                                            {10, 15}, {10, 5}, {5, 10}, {4, 2}, {2, 4}, {4, 1}, {1, 4}}) {
            const double f0 = r.WF[gi(a, b, 0)], f1 = r.WF[gi(a, b, 1)];
            o << "| " << a << "-" << b << " | " << (f0 < 0 ? std::string("") : fmt("%.1f", 100 * f0)) << " | " << fmt("%.1f", 100 * t.p[a][b][0])
              << " | " << (f1 < 0 ? std::string("") : fmt("%.1f", 100 * f1)) << " | " << fmt("%.1f", 100 * t.p[a][b][1]) << " | "
              << fmt("%.0f", r.NF[gi(a, b, 0)]) << " |\n";
        }
    }
    o << "\nTo use it: pass `--met " << (dir / "met.txt").string()
      << "` to sbcheck or sbsweep, or copy met.txt into the models folder (the app loads it from there).\n";
}

int bootstrap(const fs::path& dir, int samples, int threads, const std::vector<Row>& base) {
    int k = 0;
    while (fs::exists(dir / ("round" + std::to_string(k + 1)) / "met.txt")) ++k;
    if (k == 0) {
        std::printf("no finished round in %s\n", dir.string().c_str());
        return 1;
    }
    std::vector<Row> rows = read_rows(dir / ("round" + std::to_string(k)) / "hands.csv");
    rows.insert(rows.end(), base.begin(), base.end());
    std::vector<double> sum(sizeof(MetTable) / sizeof(float), 0.0), sumsq(sum.size(), 0.0);
    std::mutex mu;
    std::atomic<int> next{0};
    std::printf("bootstrap: %d resamples of round %d's %zu rows\n", samples, k, rows.size());
    std::fflush(stdout);
    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t)
        ts.emplace_back([&] {
            for (;;) {
                const int s = next++;
                if (s >= samples) return;
                std::mt19937_64 rng(0xB0075ull * 1000003ull + static_cast<uint64_t>(s));
                std::uniform_int_distribution<size_t> pick(0, rows.size() - 1);
                std::vector<Row> rs(rows.size());
                for (auto& r : rs) r = rows[pick(rng)];
                const Solved sv = solve_blended(rs);
                const float* f = &sv.t.p[0][0][0];
                std::lock_guard<std::mutex> lk(mu);
                for (size_t i = 0; i < sum.size(); ++i) {
                    sum[i] += f[i];
                    sumsq[i] += static_cast<double>(f[i]) * f[i];
                }
                if ((s + 1) % 10 == 0) {
                    std::printf("%d / %d\n", s + 1, samples);
                    std::fflush(stdout);
                }
            }
        });
    for (auto& th : ts) th.join();
    const auto sd = [&](int a, int b, int j) {
        const size_t i = (static_cast<size_t>(a) * (P + 1) + b) * 3 + j;
        const double m = sum[i] / samples;
        return 100.0 * std::sqrt(std::max(0.0, sumsq[i] / samples - m * m));
    };
    std::vector<std::tuple<double, int, int, int>> all;
    for (int a = 1; a <= P; ++a)
        for (int b = 1; b <= P; ++b)
            for (int j = 0; j < 3; ++j) all.push_back({sd(a, b, j), a, b, j});
    std::sort(all.begin(), all.end());
    const char* jn[] = {"me jockey", "opponent jockey", "nobody"};
    std::ofstream o(dir / "BOOTSTRAP.md");
    o << "# New match equity table: sampling noise\n\nRound " << k << "'s " << rows.size() << " rows, resampled " << samples
      << " times. One standard deviation per cell, in win % points.\n\nAll cells: median "
      << fmt("%.2f", std::get<0>(all[all.size() / 2])) << ", 90th percentile " << fmt("%.2f", std::get<0>(all[all.size() * 9 / 10]))
      << ", largest " << fmt("%.2f", std::get<0>(all.back())) << " (" << std::get<1>(all.back()) << "-" << std::get<2>(all.back())
      << ", " << jn[std::get<3>(all.back())] << ").\n\n| state | me jockey | nobody |\n|---|---|---|\n";
    for (auto [a, b] : std::vector<std::pair<int, int>>{{30, 30}, {20, 20}, {10, 10}, {5, 5}, {3, 3}, {1, 1}, {20, 10}, {15, 5}, {5, 15}})
        o << "| " << a << "-" << b << " | " << fmt("%.2f", sd(a, b, 0)) << " | " << fmt("%.2f", sd(a, b, 2)) << " |\n";
    std::printf("wrote %s\n", (dir / "BOOTSTRAP.md").string().c_str());
    return 0;
}

int filter_rows(const std::string& in_list, const std::string& out_file, int min_pool, bool only_nobody) {
    if (out_file.empty()) {
        std::fprintf(stderr, "--filter needs --out FILE\n");
        return 1;
    }
    // Written under another name first, so a run that is cut off never leaves half a file behind.
    const std::string tmp = out_file + ".part";
    std::ofstream o(tmp, std::ios::trunc);
    o << "# rows from " << in_list << " with both pools at " << min_pool << " or more" << (only_nobody ? ", no jockey" : "") << "\n"
      << "kind,pool1,pool2,jockey,bid_payer,bid_cost,leader,next_jockey,game_over,payments\n";
    long long in = 0, kept = 0;
    std::stringstream ss(in_list);
    for (std::string f; std::getline(ss, f, ',');) {
        const std::vector<Row> rows = read_rows(f);
        if (rows.empty()) {
            std::fprintf(stderr, "no rows in %s\n", f.c_str());
            return 1;
        }
        for (const Row& r : rows) {
            ++in;
            if (std::min(r.pool0, r.pool1) < min_pool || (only_nobody && r.jockey >= 0)) continue;
            write_row(o, r);
            ++kept;
        }
    }
    o.close();
    if (!o.good()) {
        std::fprintf(stderr, "could not write %s\n", tmp.c_str());
        return 1;
    }
    std::error_code ec;
    fs::rename(tmp, out_file, ec);
    if (ec) {
        std::fprintf(stderr, "could not rename %s to %s\n", tmp.c_str(), out_file.c_str());
        return 1;
    }
    std::printf("filter: kept %lld of %lld rows -> %s\n", kept, in, out_file.c_str());
    return 0;
}

}  // namespace

// --cv 1: how far is a table solved from half the hands from the other half's real results? Rows
// are split in two by position; each half is solved alone and scored against the other half's
// full hands, replayed from their exact pools with the solved table for what follows. Per band:
// the table's error beyond the noise of the held-out hands (win % points, weighted by hands).
// This measures a solver setting on all 2,700 states without playing anything.
int cross_validate(const std::vector<Row>& rows) {
    double se[kBands] = {}, noise[kBands] = {}, hands[kBands] = {};
    for (int fold = 0; fold < 2; ++fold) {
        std::vector<Row> train, test;
        for (size_t i = 0; i < rows.size(); ++i) (static_cast<int>(i % 2) == fold ? train : test).push_back(rows[i]);
        const Solved sv = solve_blended(train);
        const MetTable& t = sv.t;
        auto dp = std::make_unique<Data>();
        for (const Row& r : test) add_row(r, *dp);
        for (int a = 1; a <= P; ++a)
            for (int b = 1; b <= P; ++b)
                for (int j = 0; j < 3; ++j) {
                    const auto& fs = dp->full[a][b][j];
                    const int n = static_cast<int>(fs.size());
                    if (n < 2) continue;
                    double m = 0, m2 = 0;
                    for (const Full& f : fs) {
                        int pa = a - f.cost_me, pb = b - f.cost_opp;
                        double x = -1;
                        if (pa <= 0) x = 0;
                        else if (pb <= 0) x = 1;
                        for (size_t q = 0; x < 0 && q < f.pay.size(); ++q) {
                            if (f.pay[q].first == 0) pa -= f.pay[q].second;
                            else pb -= f.pay[q].second;
                            if (pa <= 0 && pb <= 0) x = 0.5;
                            else if (pa <= 0) x = 0;
                            else if (pb <= 0) x = 1;
                        }
                        if (x < 0) x = f.over ? t.p[pa][pb][2] : t.p[pa][pb][f.nj];
                        m += x;
                        m2 += x * x;
                    }
                    m /= n;
                    const double var = std::max(0.0, m2 / n - m * m) * n / (n - 1);
                    const int k = band_of(a, b, j);
                    se[k] += n * (m - t.p[a][b][j]) * (m - t.p[a][b][j]);
                    noise[k] += var;
                    hands[k] += n;
                }
    }
    std::printf("band      jockey   hands    error beyond noise (points)   raw rms\n");
    double tse = 0, tn = 0, th = 0;
    for (int k = 0; k < kBands; ++k) {
        std::printf("%-9s %-8s %7.0f  %6.2f                        %6.2f\n", band_name(k), k % 2 ? "nobody" : "someone", hands[k],
                    100 * std::sqrt(std::max(0.0, se[k] - noise[k]) / hands[k]), 100 * std::sqrt(se[k] / hands[k]));
        if (k % 2 == 0) tse += se[k], tn += noise[k], th += hands[k];
    }
    std::printf("someone, all bands: excess squared error per hand %.3f (x1e-4), i.e. %.2f points\n", 1e4 * (tse - tn) / th,
                100 * std::sqrt(std::max(0.0, tse - tn) / th));
    for (int k = 0; k < kBands; ++k) std::printf("%.4f ", 1e4 * (se[k] - noise[k]) / hands[k]);
    std::printf("\n");
    return 0;
}

// --resolve 1: solve again from rows already played (--base), without playing anything. For a
// change to the solver: same hands, new table. --met names the table to compare with.
int resolve(const fs::path& dir, const std::vector<Row>& rows, const std::string& base_file, const std::string& models_line) {
    if (rows.empty()) {
        std::fprintf(stderr, "--resolve needs --base FILE[,FILE...]\n");
        return 1;
    }
    static MetTable start_t{};
    if (const MetTable* m = met_active()) start_t = *m;
    const Solved sv = solve_blended(rows);
    RoundInfo ri;
    for (const Row& r : rows) (r.kind == 'h' ? ri.hands : r.kind == 'b' ? ri.bids : ri.exact)++;
    ri.min_play = sv.min_play;
    ri.median_play = sv.median_play;
    ri.min_bid = sv.min_bid;
    ri.median_bid = sv.median_bid;
    ri.exact_states = sv.exact_states;
    ri.late_states = sv.late_states;
    ri.min_exact = sv.min_exact;
    std::copy(sv.band, sv.band + kBands, ri.band);
    std::copy(sv.n0, sv.n0 + kBands, ri.n0);
    ri.change_mean = mean_abs_diff(sv.t, start_t, &ri.change_max);
    ri.t = sv.t;
    ri.WF = sv.WF;
    ri.NF = sv.NF;
    const std::string header = "solved again from " + std::to_string(rows.size()) + " rows of " + base_file;
    met_save(sv.t, (dir / "met.txt").string(), header);
    write_cpp(sv.t, dir / "met_table.cpp", header);
    write_report(dir, start_t, {ri}, "solved again (no hands played) from " + std::to_string(rows.size()) + " rows of " + base_file +
                                         (models_line.empty() ? "" : "; compared with" + models_line.substr(models_line.find(", table") == std::string::npos ? 0 : models_line.find(", table") + 7)));
    write_states(dir / "states.csv", sv);
    std::printf("solved again: table moved %.2f points on average from the --met table, %.1f at most\n", ri.change_mean, ri.change_max);
    return 0;
}

int main(int argc, char** argv) {
    std::map<std::string, std::string> a;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string k = argv[i];
        if (k.rfind("--", 0) == 0) k = k.substr(2);
        a[k] = argv[i + 1];
    }
    const auto get = [&](const char* k, const std::string& d) { return a.count(k) ? a[k] : d; };
    g_lead_classes = get("lead-classes", "1") != "0";
    g_n0_fixed = std::atof(get("n0", "0").c_str());
    if (a.count("filter"))
        return filter_rows(a["filter"], get("out", ""), std::max(1, std::atoi(get("min-pool", "1").c_str())), get("nobody", "0") == "1");
    const fs::path dir = get("dir", "table2");
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::max(1, std::atoi(get("threads", std::to_string(std::max(1, hw - 1))).c_str()));
    fs::create_directories(dir);

    const int target_h = std::max(0, std::atoi(get("hands", "60000").c_str()));
    const int target_b = std::max(0, std::atoi(get("bids", "40000").c_str()));
    const int target_e = std::max(0, std::atoi(get("exact", "0").c_str()));
    const int exact_min = std::max(0, std::atoi(get("exact-min", "150").c_str()));
    const bool exact_fill = get("exact-fill", "0") == "1";
    const int exact_max_pool = std::max(0, std::atoi(get("exact-max-pool", "0").c_str()));  // 0: every score
    const int exact_max_other = std::max(0, std::atoi(get("exact-max-other", "0").c_str()));  // 0: no limit on the bigger pool
    const bool exact_scale = get("exact-scale", "0") == "1";
    const int rounds = std::max(1, std::atoi(get("rounds", "2").c_str()));
    const int dets = std::atoi(get("dets", "64").c_str());
    const long long nodes = std::atoll(get("nodes", "20000").c_str());
    const bool learned = get("bidding", "learned") == "learned";
    const std::string models_dir = get("models", "");
    const std::string base_file = get("base", "");
    const double hours = std::atof(get("hours", "0").c_str());
    const uint64_t seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);
    const std::string models_line = (models_dir.empty() ? "none (untrained)" : load_models_from(models_dir)) + load_met_arg(a);
    std::vector<Row> base_rows;
    if (!base_file.empty()) {
        std::stringstream bs(base_file);
        for (std::string f; std::getline(bs, f, ',');) {
            const std::vector<Row> rs = read_rows(f);
            if (rs.empty()) {
                std::fprintf(stderr, "no rows in --base %s\n", f.c_str());
                return 1;
            }
            base_rows.insert(base_rows.end(), rs.begin(), rs.end());
        }
    }
    if (a.count("bootstrap")) return bootstrap(dir, std::max(2, std::atoi(a["bootstrap"].c_str())), threads, base_rows);
    if (get("cv", "0") == "1") return cross_validate(base_rows);
    if (get("resolve", "0") == "1") return resolve(dir, base_rows, base_file, models_line);
    const std::string settings = std::to_string(dets) + "x" + std::to_string(nodes) + ", bidding " + (learned ? "learned" : "calibrated") +
                                 ", models " + models_line + ", seed " + std::to_string(seed) + ", " + std::to_string(target_h) +
                                 " hands, " + std::to_string(target_b) + " bidding-only deals and " +
                                 (exact_fill ? "the exact-score hands that bring every score" +
                                                   (exact_max_pool ? " with a pool of " + std::to_string(exact_max_pool) + " or less" : std::string()) +
                                                   (exact_max_other ? " and no pool over " + std::to_string(exact_max_other) : std::string()) +
                                                   " to " + std::to_string(exact_min) + (exact_scale ? " (fewer where the game is nearly decided, never under half)" : "")
                                             : std::to_string(target_e) + " exact-score hands (at least " + std::to_string(exact_min) + " per score)") +
                                 " per round" +
                                 (base_file.empty() ? "" : ", plus " + std::to_string(base_rows.size()) + " rows from " + base_file);

    // The table the first round plays with (built-in, --models met.txt, or --met).
    static MetTable start_t{};
    if (const MetTable* m = met_active()) start_t = *m;
    static MetTable round_t[64];
    std::vector<RoundInfo> info;
    const auto t0 = Clock::now();
    const auto out_of_time = [&] { return hours > 0 && std::chrono::duration<double>(Clock::now() - t0).count() > hours * 3600; };
    std::printf("sbtable: %d rounds of %d hands + %d bidding-only deals + %d exact-score hands, %d threads, %d x %lld\nmodels: %s\n"
                "%sFolder: %s\n",
                rounds, target_h, target_b, target_e, threads, dets, nodes, models_line.c_str(),
                base_file.empty() ? "" : ("base: " + std::to_string(base_rows.size()) + " rows from " + base_file + "\n").c_str(),
                dir.string().c_str());
    std::fflush(stdout);
    const SearchParams sp = make_params(dets, nodes, true, learned);
    Sampler sampler;
    sampler.weight_exact(met_active());
    const auto count = [](const std::vector<Row>& rows, int& h, int& b, int& e) {
        h = b = e = 0;
        for (const Row& r : rows) (r.kind == 'h' ? h : r.kind == 'b' ? b : e)++;
    };

    for (int k = 1; k <= std::min(rounds, 63); ++k) {
        const fs::path rd = dir / ("round" + std::to_string(k));
        fs::create_directories(rd);
        const fs::path csv = rd / "hands.csv";
        if (!open_results(csv.string(), settings, "kind,pool1,pool2,jockey,bid_payer,bid_cost,leader,next_jockey,game_over,payments"))
            return 1;
        const MetTable& played_with = k == 1 ? start_t : round_t[k - 1];
        met_active() = &played_with;

        int have_h, have_b, have_e;
        count(read_rows(csv), have_h, have_b, have_e);
        // Exact-score hands: first bring every score up to exact_min hands (counting the base
        // rows and this round's), in a shuffled order; the rest go by Neyman allocation.
        // With --exact-fill that first part is the whole job.
        std::vector<int> queue;
        {
            std::vector<int> have(sampler.exact_states.size(), 0);
            const auto tally = [&](const std::vector<Row>& rs) {
                for (const Row& r : rs)
                    if (r.kind != 'b') {
                        const int i = sampler.entry_of(r.pool0, r.pool1, r.jockey);
                        if (i >= 0) ++have[static_cast<size_t>(i)];
                    }
            };
            tally(base_rows);
            tally(read_rows(csv));
            for (size_t i = 0; i < have.size(); ++i) {
                const auto& [qa, qb, qj] = sampler.exact_states[i];
                if (exact_max_pool > 0 && std::min(qa, qb) > exact_max_pool) continue;
                if (exact_max_other > 0 && std::max(qa, qb) > exact_max_other) continue;
                int need = exact_min;
                if (exact_scale) {
                    const double v = played_with.p[qa][qb][qj < 0 ? 2 : 0];
                    need = static_cast<int>(std::ceil(exact_min * std::clamp(std::sqrt(std::max(0.0, v * (1 - v))) / 0.5, 0.5, 1.0)));
                }
                for (int c = have[i]; c < need; ++c) queue.push_back(static_cast<int>(i));
            }
            std::mt19937_64 qr(mix(seed + static_cast<uint64_t>(k)));
            std::shuffle(queue.begin(), queue.end(), qr);
        }
        const int target_ek = exact_fill ? have_e + static_cast<int>(queue.size()) : target_e;
        if (have_h < target_h || have_b < target_b || have_e < target_ek) {
            std::printf("round %d: %d of %d hands, %d of %d bidding-only deals, %d of %d exact-score hands done\n", k, have_h, target_h,
                        have_b, target_b, have_e, target_ek);
            std::printf("round %d: %zu exact-score hands needed to bring every score to %d%s\n", k, queue.size(), exact_min,
                        exact_scale ? " (fewer where the game is nearly decided)" : "");
            std::fflush(stdout);
            std::ofstream out(csv, std::ios::app);
            std::mutex mu;
            int done[3] = {have_h, have_b, have_e};
            const int target[3] = {target_h, target_b, target_ek};
            const double cost[3] = {1.0, 0.3, 1.0};  // rough time per deal, for the estimate of time left
            int since = 0;
            std::atomic<long long> next_bid{have_b};
            std::atomic<long long> next_exact{0};
            const auto tr = Clock::now();
            const double work0 = cost[0] * (target_h - have_h) + cost[1] * (target_b - have_b) + cost[2] * (target_ek - have_e);
            std::vector<std::thread> ts;
            for (int t = 0; t < threads; ++t)
                ts.emplace_back([&, t] {
                    std::mt19937_64 rng(mix(seed * 1000003ull + static_cast<uint64_t>(k) * 7919ull +
                                            static_cast<uint64_t>(have_h + have_b + have_e) * 31 + t));
                    std::discrete_distribution<int> dist = sampler.dist;
                    for (;;) {
                        if (out_of_time()) return;
                        double left[3];
                        {
                            std::lock_guard<std::mutex> lk(mu);
                            for (int q = 0; q < 3; ++q) left[q] = std::max(0, target[q] - done[q]);
                        }
                        if (left[0] + left[1] + left[2] <= 0) return;
                        // Mix the kinds in proportion to what is left.
                        const int kind_i = std::discrete_distribution<int>({left[0], left[1], left[2]})(rng);
                        Row r;
                        if (kind_i == 1) {
                            // Cycle through the low-pool jockey states so each gets its share.
                            const auto& s = sampler.bid_states[static_cast<size_t>(next_bid++ % sampler.bid_states.size())];
                            r = play('b', std::get<0>(s), std::get<1>(s), std::get<2>(s), sp, rng);
                        } else if (kind_i == 2) {
                            const long long qi = next_exact++;
                            if (exact_fill && qi >= static_cast<long long>(queue.size())) {
                                // Every needed hand is already being played by another thread.
                                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                                continue;
                            }
                            std::discrete_distribution<int> ed = sampler.exact_dist;
                            const int ei = qi < static_cast<long long>(queue.size()) ? queue[static_cast<size_t>(qi)] : ed(rng);
                            const auto& s = sampler.exact_states[static_cast<size_t>(ei)];
                            r = play('e', std::get<0>(s), std::get<1>(s), std::get<2>(s), sp, rng);
                        } else {
                            const auto [p0, p1, j] = sampler.states[static_cast<size_t>(dist(rng))];
                            r = play('h', p0, p1, j, sp, rng);
                        }
                        std::lock_guard<std::mutex> lk(mu);
                        if (done[kind_i] >= target[kind_i]) continue;
                        write_row(out, r);
                        ++done[kind_i];
                        if (++since % 250 == 0) {
                            out.flush();
                            const double el = std::chrono::duration<double>(Clock::now() - tr).count();
                            const double work_left = cost[0] * (target[0] - done[0]) + cost[1] * (target[1] - done[1]) + cost[2] * (target[2] - done[2]);
                            const double frac = work0 > 0 ? 1 - work_left / work0 : 1;
                            std::printf("round %d: %d / %d hands, %d / %d bidding-only, %d / %d late-game (about %.1f h left in this round)\n", k,
                                        done[0], target[0], done[1], target[1], done[2], target[2], frac > 0 ? el * (1 - frac) / frac / 3600 : 0.0);
                            std::fflush(stdout);
                        }
                    }
                });
            for (auto& th : ts) th.join();
            out.close();
            count(read_rows(csv), have_h, have_b, have_e);
            if (have_h < target_h || have_b < target_b || have_e < target_ek) {
                std::printf("\nStopped in round %d. Run again to resume.\n", k);
                return 0;
            }
        }
        std::vector<Row> rows = read_rows(csv);
        rows.insert(rows.end(), base_rows.begin(), base_rows.end());
        const Solved sv = solve_blended(rows);
        round_t[k] = sv.t;
        RoundInfo ri;
        ri.hands = have_h;
        ri.bids = have_b;
        ri.exact = have_e;
        ri.min_play = sv.min_play;
        ri.median_play = sv.median_play;
        ri.min_bid = sv.min_bid;
        ri.median_bid = sv.median_bid;
        ri.exact_states = sv.exact_states;
        ri.late_states = sv.late_states;
        ri.min_exact = sv.min_exact;
        std::copy(sv.band, sv.band + kBands, ri.band);
        std::copy(sv.n0, sv.n0 + kBands, ri.n0);
        ri.change_mean = mean_abs_diff(sv.t, played_with, &ri.change_max);
        ri.t = sv.t;
        ri.WF = sv.WF;
        ri.NF = sv.NF;
        info.push_back(ri);
        const std::string header = std::to_string(have_h) + " hands, " + std::to_string(have_b) + " bidding-only deals and " +
                                   std::to_string(have_e) + " late-game hands" +
                                   (base_file.empty() ? "" : " plus " + std::to_string(base_rows.size()) + " base rows") + ", round " +
                                   std::to_string(k);
        met_save(sv.t, (rd / "met.txt").string(), header);
        met_save(sv.t, (dir / "met.txt").string(), header);
        write_cpp(sv.t, dir / "met_table.cpp", header);
        write_report(dir, start_t, info, settings);
        write_states(dir / "states.csv", sv);
        std::printf("round %d done: table moved %.2f points on average, %.1f at most\n", k, ri.change_mean, ri.change_max);
        std::fflush(stdout);
    }
    std::printf("\nFinished. Results: %s\n", (dir / "REPORT.md").string().c_str());
    return 0;
}
