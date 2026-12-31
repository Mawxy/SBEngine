#include "search.h"

#include <algorithm>
#include <atomic>
#ifdef SB_THREADS
#include <thread>
#endif
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <string>
#include <map>
#include "fail.h"
#include "met.h"
#include "post_table.h"

namespace sb {

namespace {

constexpr int kInf = 100'000'000;
constexpr int kMaxPly = 128;
constexpr int8_t kSolvedDepth = 127;
// Solve first is not tried when the caller caps the depth below this (a depth in plays that no
// hand can outlast: 28 tiles), since a capped search is not asking for the end of the hand.
constexpr int kSolveDepth = 40;

uint64_t mix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Points a play would score (0 if the count is not a multiple of 5).
int play_points(const Layout& layout, const Action& m) {
    const int c = layout.count_after(m.tile, m.target);
    return (c > 0 && c % 5 == 0) ? c : 0;
}

// A move's target as the transposition table keeps it. The key treats arms as interchangeable
// (it sorts them), so an arm is remembered by what is on its end, not by its index: the same
// position reached another way can hold the same ends in a different arm order.
constexpr int kTTArm = 16;
int8_t tt_target_code(const Layout& l, int target) {
    if (target < 0 || target >= 4) return static_cast<int8_t>(target);  // none, spinner, lead
    const ArmEnd e = l.arm(target);
    return static_cast<int8_t>(kTTArm + e.pip * 2 + (e.dbl ? 1 : 0));
}
// Back to a target on this layout: the first arm with that end (as Layout::targets lists it), -1 if none.
int tt_target_index(const Layout& l, int code) {
    if (code < kTTArm) return code;
    for (int i = 0; i < l.arm_count(); ++i)
        if (kTTArm + l.arm(i).pip * 2 + (l.arm(i).dbl ? 1 : 0) == code) return i;
    return -1;
}

}  // namespace

SearchDefaults& search_defaults() {
    static SearchDefaults d = [] {
        SearchDefaults x;
        if (const char* s = std::getenv("SB_SOLVE")) {
            const std::string v = s;
            if (v == "off" || v == "0") x.solve_first_factor = 0;
            else if (const double k = std::atof(s); k > 0) x.solve_first_factor = k;
        }
        if (const char* s = std::getenv("SB_CHANCE")) {
            const std::string v = s;
            x.play_chance_draws = !(v == "off" || v == "0");
        }
        if (const char* s = std::getenv("SB_SOLVE_TILES"))
            if (const int t = std::atoi(s); t > 0) x.solve_first_tiles = std::min(t, kNumTiles);
        if (const char* s = std::getenv("SB_READ")) x.read_plays = std::max(0.0, std::atof(s));
        if (const char* s = std::getenv("SB_READ_POOL")) x.read_pool = std::max(1, std::atoi(s));
        if (const char* s = std::getenv("SB_POST")) x.post_by_score = std::string(s) == "table";
        if (const char* s = std::getenv("SB_PLAN")) x.plan_depth = std::max(0, std::atoi(s));
        if (const char* s = std::getenv("SB_PLAN_GROUP")) x.plan_group = std::max(1, std::atoi(s));
        if (const char* s = std::getenv("SB_PLAN_NODES")) x.plan_nodes = std::max(0ll, std::atoll(s));
        if (const char* s = std::getenv("SB_PLAN_MARGIN")) x.plan_margin = std::string(s) == "all" ? -1.0 : std::atof(s);
        return x;
    }();
    return d;
}

// Table memory is kept and handed from one Searcher to the next instead of being allocated and
// cleared for each (8 MB a time, several times per decision: for a late position that cost more
// than the search). A block is never cleared. Every Searcher has its own tag, mixed into each key
// it stores, so whatever an earlier Searcher left behind can never match: to the search the
// block is empty, exactly as a new one was.
namespace {
constexpr int kHintBits = 16;
struct TableBlock {
    int bits;
    void* mem;
};
std::atomic_flag g_blocks_lock = ATOMIC_FLAG_INIT;
std::vector<TableBlock>& free_blocks() {
    static std::vector<TableBlock>* v = new std::vector<TableBlock>;  // never destroyed: searchers may outlive statics
    return *v;
}
std::atomic<uint64_t> g_searchers{0};
}  // namespace

Searcher::Searcher(const SearchParams& p, int tt_bits)
    : p_(p), tt_bits_(tt_bits), tt_mask_((uint64_t{1} << tt_bits) - 1), move_stack_(kMaxPly) {
    void* mem = nullptr;
    while (g_blocks_lock.test_and_set(std::memory_order_acquire)) {
    }
    std::vector<TableBlock>& v = free_blocks();
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i].bits == tt_bits) {
            mem = v[i].mem;
            v[i] = v.back();
            v.pop_back();
            break;
        }
    g_blocks_lock.clear(std::memory_order_release);
    const size_t tt_bytes = sizeof(TTEntry) << tt_bits;
    if (!mem) mem = std::calloc(1, tt_bytes + (sizeof(uint64_t) << kHintBits));
    if (!mem) fail("out of memory for the search table");
    tt_ = static_cast<TTEntry*>(mem);
    hint_ = reinterpret_cast<uint64_t*>(static_cast<char*>(mem) + tt_bytes);
    tag_ = mix64(0x7AB1E5ull + 0x9E3779B97F4A7C15ull * ++g_searchers) | 1;  // never 0: an untouched entry's key
}

Searcher::~Searcher() {
    while (g_blocks_lock.test_and_set(std::memory_order_acquire)) {
    }
    free_blocks().push_back({tt_bits_, tt_});
    g_blocks_lock.clear(std::memory_order_release);
}

uint64_t Searcher::hash_with(const Game& g, uint64_t salt, bool pools) const {
    const Layout& l = g.layout();
    int arms[4];
    const int n = l.arm_count();
    for (int i = 0; i < n; ++i) arms[i] = l.arm(i).pip * 2 + (l.arm(i).dbl ? 1 : 0);
    for (int i = 1; i < n; ++i)  // tiny insertion sort: arms are interchangeable
        for (int j = i; j > 0 && arms[j - 1] > arms[j]; --j) std::swap(arms[j - 1], arms[j]);
    uint64_t canon = 0;
    for (int i = 0; i < n; ++i) canon |= static_cast<uint64_t>(arms[i]) << (4 * i);
    uint64_t k2 = canon | static_cast<uint64_t>(l.spinner_pip() + 1) << 16 | static_cast<uint64_t>(n) << 20 |
                  static_cast<uint64_t>(l.empty()) << 23 | static_cast<uint64_t>(g.to_move()) << 24 |
                  static_cast<uint64_t>(g.bone_pos()) << 25;
    if (pools) k2 |= static_cast<uint64_t>(g.pool(0)) << 32 | static_cast<uint64_t>(g.pool(1)) << 40;
    const uint64_t k1 = static_cast<uint64_t>(g.hand(0)) | static_cast<uint64_t>(g.hand(1)) << 32;
    // With a fixed draw order, the hands and the draw count pin down what is left in the
    // boneyard. With chance draws they don't (different tiles can be drawn and played), so
    // the boneyard's contents go into the key.
    if (p_.chance_draws) return mix64(k1 ^ mix64(k2 ^ salt ^ mix64(static_cast<uint64_t>(g.boneyard_mask()) + 0x51)));
    return mix64(k1 ^ mix64(k2 ^ salt));
}

namespace {
// Equity bidding searches a price only if paying it would leave the payer with fewer chips than this.
constexpr int kSearchPriceBelow = 13;
constexpr double kEqScale = 10000.0;  // equity search: search units per unit of edge (100 per equity point)
int eq_units(double edge) { return static_cast<int>(std::lround(edge * kEqScale)); }
}  // namespace

int Searcher::evaluate(const Game& g) const {
    int cc;  // centichips, side to move
    if (p_.eval.nn) {
        int idx[kNNMaxActive];
        const int n = nn_features(g, idx);
        cc = static_cast<int>(std::lround(nn_eval(*p_.eval.nn, idx, n) * 100.0f));
    } else {
        const int p = g.to_move(), o = 1 - p;
        const TileMask hp = g.hand(p), ho = g.hand(o);
        cc = p_.eval.pip_weight * (pip_total(ho) - pip_total(hp)) + p_.eval.tile_weight * (tile_count(ho) - tile_count(hp));
    }
    if (!p_.equity) return cc;
    // Equity search: the chips still to come move the pools; the next jockey is unknown.
    const int p = g.to_move();
    return eq_units(edge_from_chips(g.pool(p), g.pool(1 - p), cc / 100.0));
}

int Searcher::terminal(const Game& c, int p) const {
    if (p_.equity) return eq_units(game_edge_after(c, p));
    if (c.phase() == Phase::GameOver) {
        const int w = static_cast<int>(std::lround(p_.win_value * 100));
        return c.winner() == p ? w : -w;
    }
    if (c.last_hand_end() == HandEnd::Domino) {
        const int j = static_cast<int>(std::lround(p_.jockey_value * 100));
        return c.jockey() == p ? j : -j;
    }
    return 0;
}

void Searcher::order(const Game& g, Action* moves, int count, int tt_tile, int tt_target) const {
    if (count < 2) return;
    int keys[64];
    const int n = std::min(count, 64);
    for (int i = 0; i < n; ++i) {
        const Action& m = moves[i];
        int k = 0;
        if (m.kind == Action::Play) {
            if (m.tile == tt_tile && m.target == tt_target) k += 1'000'000;
            k += play_points(g.layout(), m) * 100 + tile_pips(m.tile);
        }
        keys[i] = k;
    }
    // Insertion sort, descending (move lists are short).
    for (int i = 1; i < n; ++i) {
        const Action m = moves[i];
        const int k = keys[i];
        int j = i - 1;
        while (j >= 0 && keys[j] < k) {
            moves[j + 1] = moves[j];
            keys[j + 1] = keys[j];
            --j;
        }
        moves[j + 1] = m;
        keys[j + 1] = k;
    }
}

int Searcher::child_value(const Game& g, const Game& c, const Action& m, int depth, int alpha, int beta, int ply) {
    const int p = g.to_move(), o = 1 - p;
    // Chips: values are chips won from here on, so each step adds what it scored.
    // Equity: values are the game edge where the hand ends (absolute; pools are in the key).
    const int gain = p_.equity ? 0 : 100 * ((g.pool(o) - c.pool(o)) - (g.pool(p) - c.pool(p)));
    if (c.phase() != Phase::Play) return gain + terminal(c, p);
    // Draws and passes are forced and do not consume depth.
    const int d = m.kind == Action::Play ? depth - 1 : depth;
    if (c.to_move() == p) return gain + negamax(c, d, alpha - gain, beta - gain, ply + 1);
    return gain - negamax(c, d, gain - beta, gain - alpha, ply + 1);
}

int Searcher::negamax(const Game& g, int depth, int alpha, int beta, int ply) {
    ++nodes_;
    if (hard_limit_ > 0 && nodes_ > hard_limit_) {
        stop_ = true;
        return 0;
    }
    if (depth <= 0 || ply >= kMaxPly - 1) {
        hit_horizon_ = true;
        if (p_.leaf_hook) p_.leaf_hook(g);
        return evaluate(g);
    }

    const uint64_t key = hash(g);
    const uint64_t tag = key ^ tag_;
    TTEntry& e = tt_[key & tt_mask_];
    int tt_tile = -1, tt_target = -1;
    if (e.key == tag) {
        tt_tile = e.tile;
        tt_target = tt_target_index(g.layout(), e.target);
        if (e.depth >= depth) {
            const bool cut = e.bound == 1 || (e.bound == 2 && e.value >= beta) || (e.bound == 3 && e.value <= alpha);
            if (cut) {
                if (e.depth != kSolvedDepth) hit_horizon_ = true;
                return e.value;
            }
        }
    }

    Action* const moves = move_stack_[ply].data();
    const int n_moves = g.play_moves(moves);
    if (p_.chance_draws && n_moves == 1 && moves[0].kind == Action::Draw && g.boneyard_size() > 1 && chance_width() > 1) {
        const bool saved = hit_horizon_;
        hit_horizon_ = false;
        const int v = chance_value(g, depth, ply);
        if (stop_) return 0;
        const bool horizon = hit_horizon_;
        hit_horizon_ = saved || horizon;
        e.key = tag;
        e.value = v;
        e.depth = horizon ? static_cast<int8_t>(std::min(depth, 126)) : kSolvedDepth;
        e.bound = 1;
        e.tile = -1;
        e.target = -1;
        return v;
    }
    order(g, moves, n_moves, tt_tile, tt_target);

    const bool saved_horizon = hit_horizon_;
    hit_horizon_ = false;
    const int alpha0 = alpha;
    int best = -kInf;
    int8_t bt = -1, btg = -1;
    for (int mi = 0; mi < n_moves; ++mi) {
        const Action& m = moves[mi];
        Game c = g;
        c.apply(m);
        const int v = child_value(g, c, m, depth, alpha, beta, ply);
        if (stop_) return 0;
        if (v > best) {
            best = v;
            bt = m.tile;
            btg = m.target;
        }
        if (v > alpha) alpha = v;
        if (alpha >= beta) break;
    }
    const bool horizon = hit_horizon_;
    hit_horizon_ = saved_horizon || horizon;

    e.key = tag;
    e.value = best;
    e.depth = horizon ? static_cast<int8_t>(std::min(depth, 126)) : kSolvedDepth;
    e.bound = best <= alpha0 ? 3 : (best >= beta ? 2 : 1);
    e.tile = bt;
    e.target = tt_target_code(g.layout(), btg);
    return best;
}

int Searcher::chance_value(const Game& g, int depth, int ply) {
    int8_t tiles[kNumTiles];
    int n = 0;
    for (TileMask m = g.boneyard_mask(); m; m &= m - 1) tiles[n++] = static_cast<int8_t>(first_tile(m));
    const int width = chance_width();
    int k = n;
    if (n > width) {
        // A different, repeatable sample of the possible tiles at each position.
        uint64_t h = mix64(hash(g) ^ 0xC4A3CEull);
        for (int i = 0; i < width; ++i) {
            h = mix64(h + i);
            const int j = i + static_cast<int>(h % static_cast<uint64_t>(n - i));
            std::swap(tiles[i], tiles[j]);
        }
        k = width;
    }
    const Action draw = Action::draw();
    long long sum = 0;
    ++chance_depth_;
    for (int i = 0; i < k; ++i) {
        Game c = g;
        c.set_next_draw(tiles[i]);
        c.apply(draw);
        sum += child_value(g, c, draw, depth - 1, -kInf, kInf, ply);  // draws cost no depth there; this ply pays for it
        if (stop_) break;
    }
    --chance_depth_;
    if (stop_) return 0;
    return static_cast<int>(sum / k);
}

// ---------------------------------------------------------------- exact solver
//
// The hand searched to its end: no depth, no evaluation. Used by solve first (root_values).
//
// By chips the value of a position is the chips still to be won in this hand, and the pools
// matter only if somebody can run out before the hand ends. Most of the time nobody can, and
// the same tiles played in another order (other scores on the way, other pools now) lead to
// the same value. So the pools are not in this table's key. Instead every entry carries, for
// each side, the pools it is good for:
//   at least n chips   nobody ran out anywhere below, and the most that side paid on any line
//                      searched was n - 1: with n chips or more the search below is the same
//                      search, move for move
//   exactly n chips    that side ran out on some line below, so the result is this pool's alone
// By equity the value is the chance of winning the game where the hand ends, which depends on
// the pools everywhere, so there the pools stay in the key and every entry is good as it is.
//
// Three things keep the search small (each measured on sampled deals, 2026-12-11):
//   - only the first move at a position is searched with the full window; the others only have to
//     show they do not beat it, and one that does is searched again
//   - at the root every move needs its exact value (they are averaged over the deals), but the
//     moves usually land close together: each after the first starts with a window of one chip
//     (one equity point) either side of the best so far, widened if it misses
//   - moves that refuted a line before are tried earlier (history), and by equity a position
//     remembers the best move it had at other pools (hint_), where the table itself cannot help
namespace {
constexpr uint64_t kHintMask = (uint64_t{1} << kHintBits) - 1;  // hint_: the low bits pick the slot, the rest check it
constexpr int kRootWindow = 100;   // half-width of a root move's first window: 1 chip, or 1 equity point
constexpr int kHistoryWeight = 4;  // ordering: this much per earlier refutation, on top of points * 100 + pips
constexpr int kHistoryCap = 4000;
// Where a play goes, as a small code: the end it covers (14 kinds), the spinner slot, or the lead.
int place_code(const Layout& l, int target) {
    if (target >= 0 && target < 4) return l.arm(target).pip * 2 + (l.arm(target).dbl ? 1 : 0);
    return target == kTargetSpinner ? 14 : 15;
}
// One side's pool condition in a byte: 0x80 | pool for "exactly", else the least pool.
constexpr int kNeedExact = 0x80;
uint8_t need_byte(int lo, bool exact, int pool) {
    if (exact) return static_cast<uint8_t>(kNeedExact | std::min(pool, 127));  // a pool over 127 can never match: never reused
    return lo > 127 ? static_cast<uint8_t>(kNeedExact | 127) : static_cast<uint8_t>(lo);
}
bool need_ok(uint8_t b, int pool) { return (b & kNeedExact) ? pool == (b & 0x7f) && pool < 127 : pool >= b; }
}  // namespace

// A solve entry in the table's 16 bytes: depth and bound hold the two pool conditions, tile
// holds the bound (2 bits) and the best move's tile + 1, target the best move's end code.
struct Searcher::SolveEntry {
    static uint8_t need(const TTEntry& e, int side) { return static_cast<uint8_t>(side == 0 ? e.depth : e.bound); }
    static int bound(const TTEntry& e) { return e.tile & 3; }
    static int tile(const TTEntry& e) { return (e.tile >> 2) - 1; }
    static void set(TTEntry& e, uint64_t key, int value, int bound, int tile, int8_t target, uint8_t need0, uint8_t need1) {
        e.key = key;
        e.value = value;
        e.depth = static_cast<int8_t>(need0);
        e.bound = static_cast<int8_t>(need1);
        e.tile = static_cast<int8_t>(bound | (tile + 1) << 2);
        e.target = target;
    }
};

int Searcher::solve_child(const Game& g, const Game& c, const Action& m, int alpha, int beta, int ply) {
    const int p = g.to_move(), o = 1 - p;
    const int paid_p = g.pool(p) - c.pool(p), paid_o = g.pool(o) - c.pool(o);
    const int gain = p_.equity ? 0 : 100 * (paid_o - paid_p);
    if (c.phase() != Phase::Play) {
        // The hand is over. Whoever paid must have had more than it paid, unless paying ended the game.
        need_lo_[p] = paid_p + 1, need_lo_[o] = paid_o + 1;
        need_ex_[0] = need_ex_[1] = false;
        if (c.phase() == Phase::GameOver) need_ex_[c.pool(0) == 0 ? 0 : 1] = true;
        return gain + terminal(c, p);
    }
    const int v = c.to_move() == p ? gain + solve(c, alpha - gain, beta - gain, ply + 1)
                                   : gain - solve(c, gain - beta, gain - alpha, ply + 1);
    need_lo_[p] += paid_p, need_lo_[o] += paid_o;  // the child's conditions, in this position's pools
    return v;
}

int Searcher::solve(const Game& g, int alpha, int beta, int ply) {
    ++nodes_;
    if (nodes_ > hard_limit_) {
        stop_ = true;
        return 0;
    }
    if (ply > max_ply_) max_ply_ = ply;
    if (ply >= kMaxPly - 1) {  // no legal hand is this long
        hit_horizon_ = true;
        stop_ = true;
        return 0;
    }
    Action* const moves = move_stack_[ply].data();
    const int n_moves = g.play_moves(moves);
    if (n_moves == 1) {  // forced (a draw, a pass, the only play): straight through, no table traffic
        Game c = g;
        c.apply(moves[0]);
        return solve_child(g, c, moves[0], alpha, beta, ply);
    }

    const uint64_t key = solve_hash(g);
    const uint64_t tag = key ^ tag_;
    TTEntry& e = tt_[key & tt_mask_];
    int tt_tile = -1, tt_target = -1;
    if (e.key == tag) {
        tt_tile = SolveEntry::tile(e);  // a move for ordering whatever the pools
        tt_target = tt_target_index(g.layout(), e.target);
        const uint8_t n0 = SolveEntry::need(e, 0), n1 = SolveEntry::need(e, 1);
        if (need_ok(n0, g.pool(0)) && need_ok(n1, g.pool(1))) {
            const int bound = SolveEntry::bound(e);
            if (bound == 1 || (bound == 2 && e.value >= beta) || (bound == 3 && e.value <= alpha)) {
                need_lo_[0] = n0 & 0x7f, need_lo_[1] = n1 & 0x7f;
                need_ex_[0] = (n0 & kNeedExact) != 0, need_ex_[1] = (n1 & kNeedExact) != 0;
                return e.value;
            }
        }
    }
    const int side = g.to_move();
    uint64_t hkey = 0;
    if (p_.equity) {  // the same position at other pools: its best move, to try first
        hkey = hash_with(g, solve_salt_, false);
        const uint64_t h = hint_[hkey & kHintMask];
        if (tt_tile < 0 && ((h ^ hkey ^ tag_) & ~kHintMask) == 0) {
            tt_tile = static_cast<int>(h >> 8 & 0xff) - 1;
            tt_target = tt_target_index(g.layout(), static_cast<int>(h & 0xff));
        }
    }
    {
        int keys[64];
        const int n = std::min(n_moves, 64);
        for (int i = 0; i < n; ++i) {
            const Action& m = moves[i];  // all plays: a draw or a pass is always the only move
            int k = play_points(g.layout(), m) * 100 + tile_pips(m.tile);
            if (m.tile == tt_tile && m.target == tt_target) k += 100'000'000;
            k += std::min(hist_[side][m.tile][place_code(g.layout(), m.target)], kHistoryCap) * kHistoryWeight;
            keys[i] = k;
        }
        for (int i = 1; i < n; ++i) {
            const Action m = moves[i];
            const int k = keys[i];
            int j = i - 1;
            while (j >= 0 && keys[j] < k) {
                moves[j + 1] = moves[j];
                keys[j + 1] = keys[j];
                --j;
            }
            moves[j + 1] = m;
            keys[j + 1] = k;
        }
    }

    const int alpha0 = alpha;
    int best = -kInf;
    int bt = -1;
    int8_t btg = -1;
    int lo[2] = {1, 1};
    bool ex[2] = {false, false};
    for (int mi = 0; mi < n_moves; ++mi) {
        const Action& m = moves[mi];
        Game c = g;
        c.apply(m);
        int v;
        if (mi > 0 && beta - alpha > 1) {
            // Later moves only have to show they do not beat the best so far; one that does is searched again in full.
            v = solve_child(g, c, m, alpha, alpha + 1, ply);
            if (stop_) return 0;
            lo[0] = std::max(lo[0], need_lo_[0]), lo[1] = std::max(lo[1], need_lo_[1]);
            ex[0] |= need_ex_[0], ex[1] |= need_ex_[1];
            if (v > alpha && v < beta) v = solve_child(g, c, m, v - 1, beta, ply);
        } else {
            v = solve_child(g, c, m, alpha, beta, ply);
        }
        if (stop_) return 0;
        lo[0] = std::max(lo[0], need_lo_[0]), lo[1] = std::max(lo[1], need_lo_[1]);
        ex[0] |= need_ex_[0], ex[1] |= need_ex_[1];
        if (v > best) {
            best = v;
            bt = m.tile;
            btg = m.target;
        }
        if (v > alpha) alpha = v;
        if (alpha >= beta) {
            ++hist_[side][m.tile][place_code(g.layout(), m.target)];
            break;
        }
    }
    need_lo_[0] = lo[0], need_lo_[1] = lo[1];
    need_ex_[0] = ex[0], need_ex_[1] = ex[1];
    if (hkey && best > alpha0)
        hint_[hkey & kHintMask] = ((hkey ^ tag_) & ~kHintMask) | static_cast<uint64_t>(bt + 1) << 8 |
                                  static_cast<uint8_t>(tt_target_code(g.layout(), btg));
    SolveEntry::set(e, tag, best, best <= alpha0 ? 3 : (best >= beta ? 2 : 1), bt, tt_target_code(g.layout(), btg),
                    need_byte(lo[0], ex[0], g.pool(0)), need_byte(lo[1], ex[1], g.pool(1)));
    return best;
}

void Searcher::solve_root(const Game& g, const std::vector<Action>& acts, std::vector<int>& values) {
    std::fill_n(&hist_[0][0][0], 2 * kNumTiles * 16, 0);
    for (size_t i = 0; i < acts.size() && !stop_; ++i) {
        Game c = g;
        c.apply(acts[i]);
        if (i == 0) {
            values[i] = solve_child(g, c, acts[i], -kInf, kInf, 0);
            continue;
        }
        // The other moves usually land near the best so far: a narrow window around it, widened on a miss.
        const int guess = *std::max_element(values.begin(), values.begin() + i);
        int lo = guess - kRootWindow, hi = guess + kRootWindow, w = kRootWindow;
        for (;;) {
            const int v = solve_child(g, c, acts[i], lo, hi, 0);
            if (stop_) break;
            if (v > lo && v < hi) {
                values[i] = v;
                break;
            }
            w *= 4;
            if (v <= lo) hi = v + 1, lo = w > 400000 ? -kInf : v - w;
            else lo = v - 1, hi = w > 400000 ? kInf : v + w;
        }
    }
}

void Searcher::root_values(const Game& g, const std::vector<Action>& acts, std::vector<int>& values) {
    salt_ = mix64(salt_ + 1);  // fresh TT generation for every position/determinization
    nodes_ = 0;
    stop_ = false;
    last_depth_ = 0;
    last_exact_ = false;
    solved_ = false;
    values.assign(acts.size(), 0);
    std::vector<int> cur(acts.size());

    // Solve first (see SearchParams::solve_first): one pass at a depth no hand can outlast.
    const int64_t cap = p_.solve_first >= 0
                            ? p_.solve_first
                            : static_cast<int64_t>(search_defaults().solve_first_factor * static_cast<double>(p_.nodes_per_det));
    const int max_tiles = p_.solve_first_tiles >= 0 ? p_.solve_first_tiles : search_defaults().solve_first_tiles;
    if (cap > 0 && !p_.chance_draws && !p_.leaf_hook && p_.max_depth >= kSolveDepth &&
        tile_count(g.hand(0)) + tile_count(g.hand(1)) + g.boneyard_size() <= max_tiles) {
        solve_salt_ = mix64(salt_ ^ 0x501FEull);  // its own table generation: nothing it stores is seen by the search below
        hard_limit_ = cap;
        hit_horizon_ = false;
        max_ply_ = 0;
        solve_root(g, acts, cur);
        if (!stop_ && !hit_horizon_) {
            values = cur;
            last_depth_ = max_ply_ + 1;  // moves on the longest line searched
            last_exact_ = true;
            total_nodes_ += nodes_;
            solved_ = true;
            return;
        }
        total_nodes_ += nodes_;
        wasted_nodes_ += nodes_;
        nodes_ = 0;
        stop_ = false;
    }

    for (int d = 1; d <= p_.max_depth; ++d) {
        hard_limit_ = d == 1 ? 0 : 4 * p_.nodes_per_det;  // depth 1 always completes
        hit_horizon_ = false;
        for (size_t i = 0; i < acts.size() && !stop_; ++i) {
            if (p_.chance_draws && acts[i].kind == Action::Draw && g.boneyard_size() > 1 && chance_width() > 1) {
                cur[i] = chance_value(g, d, 0);
                continue;
            }
            Game c = g;
            c.apply(acts[i]);
            cur[i] = child_value(g, c, acts[i], d, -kInf, kInf, 0);
        }
        if (stop_) break;  // keep the last completed depth
        values = cur;
        last_depth_ = d;
        if (!hit_horizon_) {
            last_exact_ = true;
            break;
        }
        if (nodes_ >= p_.nodes_per_det) break;
    }
    total_nodes_ += nodes_;
}

int8_t classify_hand_end(const Game& c, int p) {
    const int o = 1 - p;
    if (c.hand(p) == 0) return kOcOut;
    if (c.hand(o) == 0) return kOcOppOut;
    if (c.phase() == Phase::GameOver) return c.winner() == p ? kOcWinOther : kOcLossOther;
    const int mp = pip_total(c.hand(p)), op = pip_total(c.hand(o));
    return mp < op ? kOcWinOther : mp > op ? kOcLossOther : kOcTie;
}

double game_equity_after(const Game& c, int p) {
    if (c.phase() == Phase::GameOver) return c.winner() == p ? 1.0 : 0.0;
    const int o = 1 - p;
    const int j = c.jockey() == p ? 0 : c.jockey() == o ? 1 : 2;
    return met_win(c.pool(p), c.pool(o), j);
}

double game_edge_after(const Game& c, int p, int cost_p, int cost_o) {
    if (c.phase() == Phase::GameOver) return c.winner() == p ? 0.5 : -0.5;
    const int o = 1 - p;
    const int j = c.jockey() == p ? 0 : c.jockey() == o ? 1 : 2;
    return met_edge(c.pool(p) - cost_p, c.pool(o) - cost_o, j);
}

double edge_from_chips(int pool_p, int pool_o, double chips, double pj, double oj) {
    const double a = pool_p - std::max(0.0, -chips), b = pool_o - std::max(0.0, chips);
    const double none = std::max(0.0, 1.0 - pj - oj);
    double e = none * met_edge_frac(a, b, 2);
    if (pj > 0) e += pj * met_edge_frac(a, b, 0);
    if (oj > 0) e += oj * met_edge_frac(a, b, 1);
    return e;
}

Outcome outcome_from_codes(const int8_t* codes, int n, int stride, const float* game) {
    double cnt[5] = {0, 0, 0, 0, 0}, g = 0;
    for (int i = 0; i < n; ++i) {
        ++cnt[codes[static_cast<size_t>(i) * stride]];
        if (game) g += game[static_cast<size_t>(i) * stride];
    }
    Outcome o;
    if (n <= 0) return o;
    if (game) o.game = g / n;
    o.out = cnt[kOcOut] / n;
    o.win_other = cnt[kOcWinOther] / n;
    o.tie = cnt[kOcTie] / n;
    o.loss_other = cnt[kOcLossOther] / n;
    o.opp_out = cnt[kOcOppOut] / n;
    return o;
}

int8_t Searcher::follow_line(Game c, int p, float* game, Game* end, std::vector<std::pair<int8_t, int8_t>>* pays) {
    std::vector<Action> moves;
    moves.reserve(32);
    for (int guard = 0; guard < 256 && c.phase() == Phase::Play; ++guard) {
        c.legal_actions(moves);
        Action pick = moves[0];
        if (moves.size() > 1) {
            const uint64_t key = solved_ ? solve_hash(c) : hash(c);
            const TTEntry& e = tt_[key & tt_mask_];
            bool found = false;
            const bool hit = e.key == (key ^ tag_);
            const int tt_target = hit ? tt_target_index(c.layout(), e.target) : -1;
            const int tt_tile = !hit ? -1 : solved_ ? SolveEntry::tile(e) : e.tile;
            if (tt_tile >= 0)
                for (const Action& m : moves)
                    if (m.kind == Action::Play && m.tile == tt_tile && m.target == tt_target) {
                        pick = m;
                        found = true;
                        break;
                    }
            if (!found) {  // past the horizon: greedy (score now, else shed the heaviest tile)
                order(c, moves.data(), static_cast<int>(moves.size()), -1, -1);
                pick = moves[0];
            }
        }
        const int q0 = c.pool(0), q1 = c.pool(1);
        c.apply(pick);
        if (pays) {
            if (c.pool(0) < q0) pays->push_back({int8_t{0}, static_cast<int8_t>(q0 - c.pool(0))});
            if (c.pool(1) < q1) pays->push_back({int8_t{1}, static_cast<int8_t>(q1 - c.pool(1))});
        }
    }
    if (game) *game = static_cast<float>(game_equity_after(c, p));
    if (end) *end = c;
    return classify_hand_end(c, p);
}

namespace {

// Runs f(d, searcher) for every determinization d. With SB_THREADS (native desktop
// build) the determinizations are spread over all cores, one Searcher per thread.
// Each determinization has its own RNG stream, so results do not depend on threading.
struct DetResult {
    int depth = 0;
    bool exact = false;
    bool fallback = false;
};

template <class F>
SearchStats run_dets(const SearchParams& p, F&& f) {
    const int D = p.determinizations;
    std::vector<DetResult> res(D);
    std::atomic<int64_t> nodes{0};
    auto worker = [&](std::atomic<int>& next) {
        Searcher s(p, 19);
        for (;;) {
            const int d = next++;
            if (d >= D) break;
            f(d, s, res[d]);
            res[d].depth = s.last_depth();
            res[d].exact = s.last_exact();
        }
        nodes += s.nodes();
    };
    std::atomic<int> next{0};
#ifdef SB_THREADS
    const int nt = std::max(1, std::min<int>(static_cast<int>(std::thread::hardware_concurrency()), D));
    if (nt > 1) {
        std::vector<std::thread> ts;
        for (int t = 0; t < nt; ++t) ts.emplace_back(worker, std::ref(next));
        for (auto& t : ts) t.join();
    } else {
        worker(next);
    }
#else
    worker(next);
#endif
    SearchStats st;
    double depth_sum = 0;
    for (const auto& r : res) {
        depth_sum += r.depth;
        st.exact += r.exact ? 1 : 0;
        st.fallbacks += r.fallback ? 1 : 0;
    }
    st.nodes = nodes;
    st.avg_depth = D ? depth_sum / D : 0;
    return st;
}

std::mt19937_64 det_rng(const SearchParams& p, int d) { return std::mt19937_64(mix64(p.seed * 0x100000001B3ull + static_cast<uint64_t>(d))); }

}  // namespace

// True when this play scores enough on the board to end the game in my favour right now, whatever
// the hidden tiles are. (A win that needs the count of the opponent's remaining tiles is not one.)

// ---- Planning without the hidden tiles (SearchParams::plan_depth) ----
namespace {
// Where one sampled deal stands when I next have a choice after a play of mine (or when the hand
// ended first), and what I would have seen on the way.
struct PlanNode {
    Game g;
    View v{0};
    std::string seen;   // the opponent's draws, passes and plays, and my own forced draws
    int value = 0;      // centi: gained on the way, plus the finished hand's value if it ended
    bool ended = false;
    bool keep = false;  // the view and the deal fell out of step: this deal keeps its usual value
};

uint64_t plan_hash(const std::string& s, uint64_t h) {
    for (const char c : s) h = (h ^ static_cast<uint8_t>(c)) * 0x100000001B3ull;
    return mix64(h);
}

template <class F>
void plan_jobs(const SearchParams& p, size_t count, SearchStats& st, F&& f) {
    if (count == 0) return;
    SearchParams q = p;
    q.determinizations = static_cast<int>(count);
    if (p.plan_nodes > 0) q.nodes_per_det = p.plan_nodes;
    const SearchStats s = run_dets(q, [&](int j, Searcher& sr, DetResult&) { f(static_cast<size_t>(j), sr); });
    st.nodes += s.nodes;
}

// val[w][i] comes in as the usual value (centi, for me, from here on) of my action i in deal w,
// every deal searched with all tiles in view. Goes out with the plays worked out replaced by their
// value when my next `depth` plays have to be chosen without the hidden tiles.
void plan_refine(const View& v, const std::vector<Game>& worlds, const std::vector<Action>& acts,
                 std::vector<std::vector<int>>& val, const SearchParams& p, int depth, uint64_t seed, SearchStats& st,
                 bool top) {
    const size_t W = worlds.size(), n = acts.size();
    if (depth <= 0 || n < 2 || W == 0) return;
    const int me = v.me();
    std::vector<int64_t> usual(n, 0);
    for (size_t w = 0; w < W; ++w)
        for (size_t i = 0; i < n; ++i) usual[i] += val[w][i];
    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return usual[a] > usual[b]; });
    const double unit = 100.0;  // search units per chip, and per equity point
    const int64_t margin = p.plan_margin < 0 ? -1 : static_cast<int64_t>(std::llround(p.plan_margin * unit * static_cast<double>(W)));

    std::vector<char> done(n, 0);
    int64_t best = std::numeric_limits<int64_t>::min();
    int64_t drop_sum = 0;
    int worked = 0;
    std::vector<PlanNode> nodes(W);
    std::vector<int> fresh(W);
    for (const size_t i : order) {
        if (margin >= 0 && best != std::numeric_limits<int64_t>::min() && usual[i] < best - margin) break;
        // Every deal: my play, then on to my next choice. Forced steps are just made; where the
        // opponent has a choice they make their best reply in that deal, as the search has them do.
        plan_jobs(p, W, st, [&](size_t w, Searcher& s) {
            PlanNode& nd = nodes[w];
            nd.seen.clear();
            Game c = worlds[w];
            View vw = v;
            bool live = true, keep = false;
            std::vector<Action> moves;
            std::vector<int> vals;
            auto step = [&](const Action& m) {
                const int who = c.to_move();
                c.apply(m);
                if (c.phase() != Phase::Play) {
                    live = false;
                    return;
                }
                vw.observe(who, m, who == me && m.kind == Action::Draw ? c.last_drawn() : -1);
                nd.seen.push_back(static_cast<char>((who == me ? 'a' : 'A') + m.kind));
                if (m.kind == Action::Play) {
                    nd.seen.push_back(static_cast<char>('0' + m.tile));
                    nd.seen.push_back(static_cast<char>('0' + m.target));
                } else if (m.kind == Action::Draw && who == me) {
                    nd.seen.push_back(static_cast<char>('0' + c.last_drawn()));
                }
                if (vw.phase() != Phase::Play || vw.to_move() != c.to_move()) keep = true;
            };
            step(acts[i]);
            while (live && !keep) {
                c.legal_actions(moves);
                if (moves.empty()) {
                    keep = true;
                    break;
                }
                if (c.to_move() == me) {
                    if (moves.size() >= 2) break;
                    step(moves[0]);
                } else if (moves.size() == 1) {
                    step(moves[0]);
                } else {
                    s.root_values(c, moves, vals);
                    size_t b = 0;
                    for (size_t k = 1; k < moves.size(); ++k)
                        if (vals[k] > vals[b]) b = k;
                    step(moves[b]);
                }
            }
            nd.keep = keep;
            nd.ended = !live;
            nd.value = s.path_gain(worlds[w], c, me) + (live ? 0 : s.end_value(c, me));
            nd.g = c;
            nd.v = vw;
        });
        st.plan_searches += static_cast<int>(W);

        std::map<std::string, std::vector<size_t>> groups;
        for (size_t w = 0; w < W; ++w) {
            if (nodes[w].keep) fresh[w] = val[w][i];
            else if (nodes[w].ended) fresh[w] = nodes[w].value;
            else groups[nodes[w].seen].push_back(w);
        }
        for (const auto& [seen, members] : groups) {
            const View& gv = nodes[members[0]].v;
            const std::vector<Action> gacts = nodes[members[0]].g.legal_actions();
            std::vector<Game> gw;
            for (const size_t w : members) gw.push_back(nodes[w].g);
            // Too few deals to choose a play for all the deals that would look like this: add more.
            const uint64_t gseed = plan_hash(seen, mix64(seed + 0x9E3779B97F4A7C15ull * (i + 1)));
            for (int j = 0, tries = 0; static_cast<int>(gw.size()) < p.plan_group && tries < 4 * p.plan_group; ++j, ++tries) {
                std::mt19937_64 rng(mix64(gseed + static_cast<uint64_t>(j)));
                Game g = gv.determinize(rng);
                if (g.phase() == Phase::Play && g.to_move() == me && g.legal_actions() == gacts) gw.push_back(std::move(g));
            }
            std::vector<std::vector<int>> gval(gw.size());
            std::vector<char> bad(gw.size(), 0);
            plan_jobs(p, gw.size(), st, [&](size_t u, Searcher& s) {
                if (u < members.size() && gw[u].legal_actions() != gacts) {
                    bad[u] = 1;  // cannot happen for deals with the same history; never trust it blindly
                    gval[u].assign(gacts.size(), 0);
                    return;
                }
                s.root_values(gw[u], gacts, gval[u]);
            });
            st.plan_searches += static_cast<int>(gw.size());
            ++st.plan_groups;
            if (depth > 1) plan_refine(gv, gw, gacts, gval, p, depth - 1, gseed, st, false);
            std::vector<int64_t> sum(gacts.size(), 0);
            for (size_t u = 0; u < gw.size(); ++u)
                if (!bad[u])
                    for (size_t b = 0; b < gacts.size(); ++b) sum[b] += gval[u][b];
            const size_t pick = static_cast<size_t>(std::max_element(sum.begin(), sum.end()) - sum.begin());
            for (size_t u = 0; u < members.size(); ++u) {
                const size_t w = members[u];
                fresh[w] = bad[u] ? val[w][i] : nodes[w].value + gval[u][pick];
            }
        }
        int64_t now = 0;
        for (size_t w = 0; w < W; ++w) {
            val[w][i] = fresh[w];
            now += fresh[w];
        }
        done[i] = 1;
        ++worked;
        drop_sum += usual[i] - now;
        best = std::max(best, now);
    }
    // The plays not worked out: lowered by what the others lost on average.
    const int drop = worked ? static_cast<int>(std::max<int64_t>(0, drop_sum) / (static_cast<int64_t>(worked) * static_cast<int64_t>(W))) : 0;
    for (size_t i = 0; i < n; ++i)
        if (!done[i])
            for (size_t w = 0; w < W; ++w) val[w][i] -= drop;
    if (top) {
        st.plan_plays = worked;
        st.plan_drop = worked ? static_cast<double>(drop_sum) / (static_cast<double>(worked) * static_cast<double>(W) * unit) : 0;
    }
}
}  // namespace

double read_log_likelihood(const View& v, TileMask opp_hand, const Mlp& model, int* terms) {
    const auto& seen = v.seen();
    double ll = 0;
    TileMask h = opp_hand;
    std::vector<Action> cand;
    for (size_t k = seen.size(); k-- > 0;) {
        h |= tile_bit(seen[k].action.tile);  // before each play they also held the tile they then played
        const View saw = seen[k].saw.with_hand(h);
        cand = saw.legal_actions();
        if (cand.size() < 2) continue;
        double chosen = -1, sum = 0;
        for (const Action& a : cand) {
            int idx[128];
            const int n = choice_features(saw, a, idx);
            const double s = std::min(1.0, std::max(0.01, static_cast<double>(model.eval(idx, n))));
            sum += s;
            if (a == seen[k].action) chosen = s;
        }
        if (chosen < 0) continue;  // not a play that hand could make on that table: leave it to the hard facts
        ll += std::log(chosen / sum);
        if (terms) ++*terms;
    }
    return ll;
}

namespace {
// The deals a play decision searches. Without reading: deal d from its own stream, as always.
// With reading: read_pool times as many are dealt (the first of them the same deals as without),
// weighted by how well each explains the opponent's plays, and the ones to search are drawn from
// them in proportion (systematic resampling: a deal with weight share s is taken about s x D times).
void deal_for_play(const View& v, const SearchParams& p, std::vector<Game>& worlds, std::vector<char>& fallback, SearchStats* st) {
    const int D = p.determinizations;
    worlds.resize(D, Game(v.rules()));
    fallback.assign(D, 0);
    const bool read = p.read_plays > 0 && p.read_model && p.read_model->in == kChoiceInputs && !v.seen().empty() && p.read_pool >= 1;
    if (!read) {
        for (int d = 0; d < D; ++d) {
            std::mt19937_64 rng = det_rng(p, d);
            bool ok = true;
            worlds[d] = v.determinize(rng, &ok);
            fallback[d] = !ok;
        }
        return;
    }
    const int K = D * p.read_pool;
    std::vector<Game> pool(K, Game(v.rules()));
    std::vector<char> pool_fb(K, 0);
    std::vector<double> w(K);
    int terms = 0;
    double top = -1e300;
    for (int j = 0; j < K; ++j) {
        std::mt19937_64 rng = det_rng(p, j);
        bool ok = true;
        pool[j] = v.determinize(rng, &ok);
        pool_fb[j] = !ok;
        int t = 0;
        w[j] = p.read_plays * read_log_likelihood(v, pool[j].hand(v.opp()), *p.read_model, &t);
        terms = std::max(terms, t);
        top = std::max(top, w[j]);
    }
    double sum = 0, sq = 0;
    for (double& x : w) {
        x = std::exp(x - top);
        sum += x;
        sq += x * x;
    }
    if (st) {
        st->read_terms = terms;
        st->read_deals = sum * sum / sq;
    }
    std::mt19937_64 rng(mix64(p.seed * 0x9E3779B97F4A7C15ull + 0x4EADull));
    const double step = sum / D;
    double at = step * (static_cast<double>(rng() >> 11) / 9007199254740992.0), acc = 0;
    int j = 0;
    for (int d = 0; d < D; ++d, at += step) {
        while (j < K - 1 && acc + w[j] <= at) acc += w[j++];
        worlds[d] = pool[j];
        fallback[d] = pool_fb[j];
    }
}
}  // namespace

static bool wins_now(const View& v, const Action& a) {
    if (a.kind != Action::Play) return false;
    View after = v;
    after.observe(v.me(), a);
    return after.phase() == Phase::GameOver && after.winner() == v.me();
}

std::vector<MoveEval> analyze_moves(const View& v, const SearchParams& p_in, SearchStats* stats) {
    if (v.phase() != Phase::Play || v.to_move() != v.me()) fail("analyze_moves: not my move");
    SearchParams p = p_in;
    if (p.play_chance_draws) p.chance_draws = true;
    const std::vector<Action> root = v.legal_actions();
    const size_t n = root.size();
    const int D = p.determinizations;
    std::vector<std::vector<int>> per(D);
    std::vector<int8_t> oc(static_cast<size_t>(D) * n);  // [d * n + i]
    std::vector<float> ge(static_cast<size_t>(D) * n);
    const int me = v.me();
    const bool plan = p.plan_depth > 0 && n >= 2;
    std::vector<Game> worlds;
    std::vector<char> fell_back;
    SearchStats read_st;
    deal_for_play(v, p, worlds, fell_back, &read_st);

    SearchStats st = run_dets(p, [&](int d, Searcher& s, DetResult& r) {
        const Game& g = worlds[d];
        r.fallback = fell_back[d] != 0;
        const std::vector<Action> acts = g.legal_actions();
        if (acts != root) fail("analyze_moves: determinization changed my legal moves");
        s.root_values(g, acts, per[d]);
        for (size_t i = 0; i < n; ++i) {
            Game c = g;
            c.apply(acts[i]);
            oc[d * n + i] = s.follow_line(c, me, &ge[d * n + i]);
        }
    });
    st.read_terms = read_st.read_terms;
    st.read_deals = read_st.read_deals;
    if (plan) plan_refine(v, worlds, root, per, p, p.plan_depth, mix64(p.seed ^ 0x91A2ull), st, true);

    std::vector<MoveEval> out(n);
    for (size_t i = 0; i < n; ++i) {
        double sum = 0, sumsq = 0;
        for (int d = 0; d < D; ++d) {
            const double x = per[d][i] / 100.0;
            sum += x;
            sumsq += x * x;
        }
        const double mean = sum / D;
        const double var = std::max(0.0, sumsq / D - mean * mean);
        out[i] = MoveEval{root[i], mean, std::sqrt(var / D), D, outcome_from_codes(oc.data() + i, D, static_cast<int>(n), ge.data() + i)};
    }
    // Information-set network: judge each play from what I can actually see, and blend
    // it with the PIMC value (which searches as if every tile were visible).
    if (p.info_model && p.info_weight > 0) {
        const int opp = v.opp();
        for (auto& m : out) {
            if (m.action.kind != Action::Play) continue;
            View after = v;
            after.observe(me, m.action);
            if (after.phase() != Phase::Play) continue;  // hand over: the search value is exact
            const double gain = (v.pool(opp) - after.pool(opp)) - (v.pool(me) - after.pool(me));
            int idx[kInfoInputs];
            const int n = info_features(after, idx);
            // Equity search: the network's chips move the pools from here; the search's own
            // lines say how often each side ends up jockey.
            const double info = p.equity ? 100.0 * edge_from_chips(after.pool(me), after.pool(opp), p.info_model->eval(idx, n),
                                                                   m.outcome.out, m.outcome.opp_out)
                                         : gain + p.info_model->eval(idx, n);
            m.ev = (1 - p.info_weight) * m.ev + p.info_weight * info;
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const MoveEval& a, const MoveEval& b) { return a.ev > b.ev; });
    // A play that wins the game now goes first, whatever the search says of the others. The search
    // plays out each sampled deal with every tile in view, so it can rate a slower line as just as
    // certain a win when that win depends on tiles I will not be able to see at the table. Found in
    // the 1-1 rollout of 2026-12-12: holding [1-1] [4-1] [5-0] it valued all three leads at +50, led
    // [1-1] (first in tile order) and lost most of those games; [4-1] and [5-0] win on the spot.
    std::stable_partition(out.begin(), out.end(), [&](const MoveEval& m) { return wins_now(v, m.action); });
    if (stats) *stats = st;
    return out;
}

namespace {
// Equity points the post is actually worth, given the search's raw estimate, at pools of lo (the
// smaller) and hi chips. Knots by the smaller pool from `sbcheck post`; straight lines between them.
// The constant a is what every hand gets on top of the slope. It was measured at level pools and is
// scaled by lo / hi: when the pools are far apart the post moves the game little, the raw estimate
// already says so, and the full constant would put points back that are not there (2026-12-06, table9:
// 6.9 used against 1.6 actual at 10-30). A negative constant is left alone.
double post_calibration(int lo, int hi, double raw) {
    struct Knot {
        int pool;
        double a, b;
    };
    static const Knot k[] = {{2, -1.9, 0.81}, {3, 0.7, 0.63}, {5, 1.6, 0.54}, {10, 5.3, 0.46}, {20, 2.1, 0.57}, {30, 3.0, 0.48}};
    constexpr int n = sizeof k / sizeof k[0];
    double a = k[n - 1].a, b = k[n - 1].b;
    if (lo <= k[0].pool) {
        a = k[0].a, b = k[0].b;
    } else {
        for (int i = 1; i < n; ++i)
            if (lo <= k[i].pool) {
                const double t = static_cast<double>(lo - k[i - 1].pool) / (k[i].pool - k[i - 1].pool);
                a = k[i - 1].a + t * (k[i].a - k[i - 1].a);
                b = k[i - 1].b + t * (k[i].b - k[i - 1].b);
                break;
            }
    }
    if (a > 0 && hi > lo && lo > 0) a *= static_cast<double>(lo) / hi;
    return a + b * raw;
}

// The same by the whole score: a and b for (my pool, their pool) from post_table.h, straight lines
// between the grid's pools in both directions. Fitted 2026-12-15 to 193,727 forced-post deals played
// by version 4 at 91 scores (equity/fit_post_table.py). On deals held out of the fit its squared error
// is lower than the knots' by 11.3 (se 0.6), and by 38 (se 2.3) where both pools are 6 or less. The
// two players of one score have their own lines: the short stack's estimate and the big stack's do
// not stand to the truth in the same way.
double post_by_score(int mine, int theirs, double raw) {
    struct At {
        int i;
        double t;
    };
    const auto at = [](int pool) {
        const int x = std::clamp(pool, kPostPools[0], kPostPools[kPostGrid - 1]);
        for (int i = 1; i < kPostGrid; ++i)
            if (x <= kPostPools[i]) return At{i - 1, static_cast<double>(x - kPostPools[i - 1]) / (kPostPools[i] - kPostPools[i - 1])};
        return At{kPostGrid - 2, 1.0};
    };
    const At m = at(mine), o = at(theirs);
    const auto mix = [&](const double (&T)[kPostGrid][kPostGrid]) {
        return (1 - m.t) * ((1 - o.t) * T[m.i][o.i] + o.t * T[m.i][o.i + 1]) + m.t * ((1 - o.t) * T[m.i + 1][o.i] + o.t * T[m.i + 1][o.i + 1]);
    };
    return mix(kPostA) + mix(kPostB) * raw;
}
}  // namespace

namespace {
// Everything analyze_bid searches, kept for the rest of the auction. What a hand is worth with and
// without the lead does not depend on the bids made so far, and an auction that goes up a chip at
// a time asks the same side again at every step (often four or five times). Later calls in the
// same auction reuse the first call's searches and only redo the arithmetic of the decision.
struct BidSearch {
    // What the searches depend on: the hand as this side sees it, and the search settings.
    struct Key {
        uint64_t hand_serial = 0;
        int me = -1, jockey = -1, pool0 = 0, pool1 = 0;
        TileMask hand = 0;
        int dets = 0, max_depth = 0, solve_tiles = 0, pip_weight = 0, tile_weight = 0, chance_max = 0;
        int64_t nodes = 0, solve_first = 0;
        double jockey_value = 0, win_value = 0;
        bool equity = false, chance_draws = false, chance_taper = false;
        const void* nn = nullptr;
        const void* met = nullptr;
        const void* hook = nullptr;
        bool operator==(const Key&) const = default;
    };
    bool valid = false;
    Key key;
    uint64_t seed = 0;  // the seed its deals were sampled with
    int bid_at = 0;     // the standing bid when it was searched
    std::vector<std::vector<int>> mine;
    std::vector<std::vector<int8_t>> mine_oc;
    std::vector<std::vector<float>> mine_ge;
    std::vector<double> theirs;
    std::vector<int8_t> theirs_oc;
    std::vector<float> theirs_ge;
    std::vector<std::vector<Game>> mine_end;
    std::vector<Game> theirs_end;
    std::map<int, double> win_memo, concede_memo;
    SearchStats st;
};
}  // namespace

BidEval analyze_bid(const View& v, const SearchParams& p_in, SearchStats* stats) {
    if (v.phase() != Phase::Bidding) fail("analyze_bid: not bidding");
    const int me = v.me(), opp = v.opp();
    const int D = p_in.determinizations;
    // One kept search per seat and thread (a game's two sides are usually played from one thread).
    static thread_local BidSearch kept[2];
    BidSearch fresh;
    BidSearch& bs = p_in.reuse_bid_search ? kept[me] : fresh;
    const BidSearch::Key key{v.hand_serial(), me, v.jockey(), v.pool(0), v.pool(1), v.my_hand(), D, p_in.max_depth,
                             p_in.solve_first_tiles, p_in.eval.pip_weight, p_in.eval.tile_weight, p_in.chance_max,
                             p_in.nodes_per_det, p_in.solve_first, p_in.jockey_value, p_in.win_value, p_in.equity,
                             p_in.chance_draws, p_in.chance_taper, p_in.eval.nn, met_active(),
                             reinterpret_cast<const void*>(p_in.leaf_hook)};
    // Reused only later in the same auction (a higher bid is standing), or when asked again with the
    // same seed. The same position analyzed again with a new seed gets new deals, as it always did.
    const bool reuse = bs.valid && bs.key == key && (v.current_bid() > bs.bid_at || bs.seed == p_in.seed);
    if (!reuse) {
        bs = BidSearch{};
        bs.key = key;
        bs.seed = p_in.seed;
        bs.bid_at = v.current_bid();
        bs.mine.resize(D), bs.mine_oc.resize(D), bs.mine_ge.resize(D);
        bs.theirs.resize(D), bs.theirs_oc.resize(D), bs.theirs_ge.resize(D);
        // Where each sampled hand ends (pools, next jockey) when nothing is paid: what equity bidding
        // decides with, and what every bot's prices are reported from.
        bs.mine_end.resize(D), bs.theirs_end.resize(D);
    }
    SearchParams p = p_in;
    p.seed = bs.seed;  // searches added later in the auction (a price searched) sample the same deals
    auto& mine = bs.mine;
    auto& mine_oc = bs.mine_oc;
    auto& mine_ge = bs.mine_ge;
    auto& theirs = bs.theirs;
    auto& theirs_oc = bs.theirs_oc;
    auto& theirs_ge = bs.theirs_ge;
    auto& mine_end = bs.mine_end;
    auto& theirs_end = bs.theirs_end;
    auto& win_memo = bs.win_memo;
    auto& concede_memo = bs.concede_memo;
    SearchStats& st = bs.st;
    if (!reuse) st = run_dets(p, [&](int d, Searcher& s, DetResult&) {
        std::mt19937_64 rng = det_rng(p, d);
        const Game g = v.determinize(rng);
        Game a = g;
        a.force_leader(me);
        const std::vector<Action> leads = a.legal_actions();
        s.root_values(a, leads, mine[d]);
        mine_oc[d].resize(leads.size());
        mine_ge[d].resize(leads.size());
        mine_end[d].resize(leads.size());
        for (size_t i = 0; i < leads.size(); ++i) {
            Game c = a;
            c.apply(leads[i]);
            mine_oc[d][i] = s.follow_line(c, me, &mine_ge[d][i], &mine_end[d][i]);
        }
        std::vector<int> vals;
        Game b = g;
        b.force_leader(opp);
        const std::vector<Action> theirs_acts = b.legal_actions();
        s.root_values(b, theirs_acts, vals);
        const size_t bi = std::max_element(vals.begin(), vals.end()) - vals.begin();
        theirs[d] = -vals[bi] / 100.0;
        Game c = b;
        c.apply(theirs_acts[bi]);
        theirs_oc[d] = s.follow_line(c, me, &theirs_ge[d], &theirs_end[d]);
    });
    bs.valid = true;

    BidEval r;
    // My lead: I pick one tile without seeing the hidden tiles, so average each lead over
    // the deals first, then take the best (taking the best per deal would overrate the lead).
    const size_t n = mine[0].size();
    double best = -1e9;
    size_t best_i = 0;
    for (size_t i = 0; i < n; ++i) {
        double sum = 0;
        for (int d = 0; d < D; ++d) sum += mine[d][i];
        if (sum / D / 100.0 > best) {
            best = sum / D / 100.0;
            best_i = i;
        }
    }
    r.ev_i_lead = best;
    for (int d = 0; d < D; ++d) r.ev_opp_leads += theirs[d] / D;
    {
        std::vector<int8_t> codes(D);
        std::vector<float> ge(D);
        for (int d = 0; d < D; ++d) {
            codes[d] = mine_oc[d][best_i];
            ge[d] = mine_ge[d][best_i];
        }
        r.if_i_lead = outcome_from_codes(codes.data(), D, 1, ge.data());
        r.if_opp_leads = outcome_from_codes(theirs_oc.data(), D, 1, theirs_ge.data());
    }
    // Paying a bid that empties your pool loses the game on the spot.
    const auto busts = [&](int who, int b) {
        const int c = v.bid_cost(who, b);
        return c > 0 && c >= v.pool(who);
    };
    // Value to me of winning the lead at bid b, and of conceding it at bid b
    // (in chips: rest of the hand minus/plus the price; in equity: each sampled hand's end
    // state with the price paid out of the payer's pool).
    std::function<double(int)> win_at, concede_at;
    // Equity: the same two values with every price that matters searched (see below). The
    // decision actually made is judged with these; win_at / concede_at are the quick estimate.
    std::function<double(int)> win_x, concede_x;
    // Equity bidding: what a price does to the hand is searched, not assumed. A price comes out of
    // the payer's pool before the hand, and with fewer chips the hand is played differently (a
    // side that is nearly out must score first, or must stop the other side scoring once). So
    // every price gets its own search of each sampled deal with the pools as they are after paying:
    //   searched_win(c)      I lead having paid c chips: my best lead by its average over the deals
    //   searched_concede(c)  the opponent leads having paid c chips: its best lead in each deal
    // Both in equity points for me, where each line ends: the same measure as at no cost, so the
    // post calibration below still applies.
    // A search per price is dear (bidding is already most of the engine's time), so it is spent
    // only where it can change something: on the one comparison the decision turns on (raise
    // or accept, open or pass), and only when the payer would be left with fewer than
    // kSearchPriceBelow chips. With more than that the hand cannot run the payer out, the best
    // lines are the same, and taking the price off the pools where the unpaid line ends is
    // accurate. The walk-away (reported, and with open_on_parity used to pick 1 or 2 as the
    // opening bid) is that quick estimate.
    // (Until 2026-11-10 a price was applied by replaying the payments of the line searched at the
    // unpaid pools. Late in the game that is the wrong line: at 3 chips against 1 nearly every
    // line wins for the 3, so the search had no reason to prefer the one that scores first, and
    // "they pay 2 and lead" looked survivable to a jockey on its last chip. It accepted two bids
    // in three that it could have topped for free, and lost 98% of those games.)
    const auto searched_win = [&](int c) -> double {
        if (c >= v.pool(me)) return -50.0;  // paying it ends the game
        if (const auto it = win_memo.find(c); it != win_memo.end()) return it->second;
        std::vector<std::vector<int>> val(D);
        std::vector<std::vector<float>> edge(D);
        run_dets(p, [&](int d, Searcher& s, DetResult&) {
            std::mt19937_64 rng = det_rng(p, d);
            Game a = v.determinize(rng);
            const int pm = v.pool(me) - c, po = v.pool(opp);
            a.set_pools(me == 0 ? pm : po, me == 0 ? po : pm);
            a.force_leader(me);
            const std::vector<Action> leads = a.legal_actions();
            s.root_values(a, leads, val[d]);
            edge[d].resize(leads.size());
            for (size_t i = 0; i < leads.size(); ++i) {
                Game x = a;
                x.apply(leads[i]);
                Game end;
                s.follow_line(x, me, nullptr, &end);
                edge[d][i] = static_cast<float>(game_edge_after(end, me));
            }
        });
        size_t bi = 0;
        double best_sum = -1e18;
        for (size_t i = 0; i < val[0].size(); ++i) {
            double sum = 0;
            for (int d = 0; d < D; ++d) sum += val[d][i];
            if (sum > best_sum) best_sum = sum, bi = i;
        }
        double e = 0;
        for (int d = 0; d < D; ++d) e += edge[d][bi];
        return win_memo[c] = 100.0 * e / D;
    };
    const auto searched_concede = [&](int c) -> double {
        if (c >= v.pool(opp)) return 50.0;  // paying it ends the game
        if (const auto it = concede_memo.find(c); it != concede_memo.end()) return it->second;
        std::vector<float> edge(D);
        run_dets(p, [&](int d, Searcher& s, DetResult&) {
            std::mt19937_64 rng = det_rng(p, d);
            Game b = v.determinize(rng);
            const int pm = v.pool(me), po = v.pool(opp) - c;
            b.set_pools(me == 0 ? pm : po, me == 0 ? po : pm);
            b.force_leader(opp);
            const std::vector<Action> acts = b.legal_actions();
            std::vector<int> vals;
            s.root_values(b, acts, vals);
            Game x = b;
            x.apply(acts[std::max_element(vals.begin(), vals.end()) - vals.begin()]);
            Game end;
            s.follow_line(x, me, nullptr, &end);
            edge[d] = static_cast<float>(game_edge_after(end, me));
        });
        double e = 0;
        for (int d = 0; d < D; ++d) e += edge[d];
        return concede_memo[c] = 100.0 * e / D;
    };
    if (!p.equity) {
        r.raw_lead_value = r.ev_i_lead - r.ev_opp_leads;
        const double mid = (r.ev_i_lead + r.ev_opp_leads) / 2;
        double half = (r.ev_i_lead - r.ev_opp_leads) / 2 * p.bid_calibration;
        if (p.bid_model) {
            // Learned from self-play: what leading with this hand actually wins.
            int idx[kBidInputs];
            const int n = bid_features(v.my_hand(), idx);
            half = p.bid_model->eval(idx, n) / 2.0;
        }
        r.ev_i_lead = mid + half;
        r.ev_opp_leads = mid - half;
        win_at = [&, lead = r.ev_i_lead](int b) { return lead - v.bid_cost(me, b); };
        concede_at = [&, lead = r.ev_opp_leads](int b) { return lead + v.bid_cost(opp, b); };
    } else {
        // Equity points (100 x edge). At no cost both values come from the searches above.
        {
            double w = 0, c = 0;
            for (int d = 0; d < D; ++d) {
                w += game_edge_after(mine_end[d][best_i], me);
                c += game_edge_after(theirs_end[d], me);
            }
            win_memo[0] = 100.0 * w / D;
            concede_memo[0] = 100.0 * c / D;
        }
        const double gap0 = win_memo[0] - concede_memo[0];
        r.raw_lead_value = gap0;
        // The search overrates the post (in every sampled deal both sides see all the tiles), and
        // by how much depends on the score. Measured by `sbcheck post` (2026-11-07, 50,000 deals at
        // 64 x 20000): each deal played with each side holding the post, against the search's own
        // estimate beforehand. The best straight line actual = a + b x estimate, by the smaller pool.
        // Measured again 2026-12-06 on table9 (48,000 deals at twelve scores, unequal ones included):
        // knots refitted, and the constant scaled by smaller pool / bigger pool.
        // (The learned chip model is not used here: chips times a local slope misjudges the post late
        // in the game, e.g. at 2-2 it gave 24 points against an actual 55.)
        // Since 2026-12-15 the line is read by the whole score (post_by_score); the knots are the switch's other side.
        const double target = p.post_by_score
                                  ? post_by_score(v.pool(me), v.pool(opp), gap0)
                                  : post_calibration(std::min(v.pool(me), v.pool(opp)), std::max(v.pool(me), v.pool(opp)), gap0);
        const double shift = (gap0 - target) / 2;
        // Quick: the price taken off the pools where the unpaid line ended.
        const auto quick_win = [&, best_i](int c) {
            double e = 0;
            for (int d = 0; d < D; ++d) e += game_edge_after(mine_end[d][best_i], me, c, 0);
            return 100.0 * e / D;
        };
        const auto quick_concede = [&](int c) {
            double e = 0;
            for (int d = 0; d < D; ++d) e += game_edge_after(theirs_end[d], me, 0, c);
            return 100.0 * e / D;
        };
        win_at = [&, quick_win, shift](int b) { return quick_win(v.bid_cost(me, b)) - shift; };
        concede_at = [&, quick_concede, shift](int b) { return quick_concede(v.bid_cost(opp, b)) + shift; };
        win_x = [&, quick_win, shift](int b) {
            const int c = v.bid_cost(me, b);
            return (c > 0 && v.pool(me) - c < kSearchPriceBelow ? searched_win(c) : quick_win(c)) - shift;
        };
        concede_x = [&, quick_concede, shift](int b) {
            const int c = v.bid_cost(opp, b);
            return (c > 0 && v.pool(opp) - c < kSearchPriceBelow ? searched_concede(c) : quick_concede(c)) + shift;
        };
        r.ev_i_lead = win_at(0);
        r.ev_opp_leads = concede_at(0);
    }
    r.lead_value = r.ev_i_lead - r.ev_opp_leads;

    // Highest bid b where winning at b is still at least as good as conceding at b-1.
    // Never bid an amount that would bust me, and never outbid a bid that would bust them.
    for (int b = 1; b <= v.max_bid(me); ++b) {
        if (busts(me, b) || (b > 1 && busts(opp, b - 1))) break;
        if (win_at(b) >= concede_at(b - 1)) r.walk_away = b;
        else break;
    }

    if (v.to_move() == me) {
        if (v.high_bidder() < 0) {
            // Open at the lowest bid and raise in steps instead of jumping to the walk-away: if the
            // other side stops early I pay less, and if it outbids me it pays the same. With an
            // even walk-away this stops one short of it (my bids are the odd ones), so the post
            // goes to a jockey that tops that bid: the price of never paying the full walk-away.
            // open_on_parity starts on the walk-away's parity instead (1 if odd, 2 if even).
            int open = r.walk_away <= 0 ? 0 : p.open_on_parity ? 2 - r.walk_away % 2 : 1;
            if (win_x) {
                // Equity: is that opening really better than letting the bid below it stand, with the
                // prices searched? (A bid of 2 is judged against 1 standing; 1 against passing.)
                const auto ok = [&](int b) { return b <= v.max_bid(me) && !busts(me, b) && win_x(b) >= concede_x(b - 1); };
                if (open == 0) open = ok(1) ? 1 : 0;
                else if (!ok(open)) open = open == 2 && ok(1) ? 1 : 0;
                // Keep the reported walk-away in step with the opening (not below it; on its parity
                // when that picked the opening).
                if (open == 0) r.walk_away = 0;
                else if (r.walk_away < open || (p.open_on_parity && (r.walk_away - open) % 2)) r.walk_away = open;
            }
            r.suggestion = Action::make_bid(open);
        } else if (busts(opp, v.current_bid())) {
            r.suggestion = Action::accept();  // accepting makes them pay their last chips: I win
        } else {
            const int next = v.current_bid() + 1;
            bool raise = next <= r.walk_away;
            if (win_x) {
                // Equity: the one comparison this turn is about, with the prices searched.
                raise = next <= v.max_bid(me) && !busts(me, next) && win_x(next) >= concede_x(v.current_bid());
                r.walk_away = raise ? std::max(r.walk_away, next) : std::min(r.walk_away, v.current_bid());
            }
            r.suggestion = raise ? Action::make_bid(next) : Action::accept();
        }
    }

    // For reporting: every bid at its price, by game win chance for all three bots. The same numbers
    // the equity bidder decides with (searched prices where it searched them, the quick ones elsewhere).
    {
        const auto lead_q = [&](int c) {
            if (const auto it = win_memo.find(c); p.equity && it != win_memo.end()) return it->second;
            double e = 0;
            for (int d = 0; d < D; ++d) e += game_edge_after(mine_end[d][best_i], me, c, 0);
            return 100.0 * e / D;
        };
        const auto cede_q = [&](int c) {
            if (const auto it = concede_memo.find(c); p.equity && it != concede_memo.end()) return it->second;
            double e = 0;
            for (int d = 0; d < D; ++d) e += game_edge_after(theirs_end[d], me, 0, c);
            return 100.0 * e / D;
        };
        const double gap = lead_q(0) - cede_q(0);
        const double held = p.post_by_score ? post_by_score(v.pool(me), v.pool(opp), gap)
                                            : post_calibration(std::min(v.pool(me), v.pool(opp)), std::max(v.pool(me), v.pool(opp)), gap);
        const double shift = (gap - held) / 2;
        const auto in = [](double x) { return std::clamp(x, -50.0, 50.0); };
        for (int b = 0; b <= std::max(v.max_bid(me), v.max_bid(opp)); ++b)
            r.prices.push_back({b, busts(me, b) ? -50.0 : in(lead_q(v.bid_cost(me, b)) - shift),
                                busts(opp, b) ? 50.0 : in(cede_q(v.bid_cost(opp, b)) + shift)});
    }
    if (stats) *stats = st;
    return r;
}

namespace {
// Best root value of g for the player to move, and the outcome of its best line for player `side`.
double best_root(Searcher& s, const Game& g, int side, int8_t& code, float& game) {
    std::vector<int> vals;
    const std::vector<Action> acts = g.legal_actions();
    s.root_values(g, acts, vals);
    const size_t bi = std::max_element(vals.begin(), vals.end()) - vals.begin();
    Game c = g;
    c.apply(acts[bi]);
    code = s.follow_line(c, side, &game);
    return vals[bi] / 100.0;
}
}  // namespace

double evaluate_position(const View& v, const SearchParams& p, SearchStats* stats, Outcome* outcome) {
    if (v.phase() != Phase::Play) fail("evaluate_position: not in play");
    const int D = p.determinizations;
    std::vector<double> val(D);
    std::vector<int8_t> oc(D);
    std::vector<float> ge(D);
    SearchStats st = run_dets(p, [&](int d, Searcher& s, DetResult& r) {
        std::mt19937_64 rng = det_rng(p, d);
        bool ok = true;
        const Game g = v.determinize(rng, &ok);
        r.fallback = !ok;
        const double best = best_root(s, g, v.me(), oc[d], ge[d]);
        val[d] = g.to_move() == v.me() ? best : -best;
    });
    double sum = 0;
    for (double x : val) sum += x;
    if (stats) *stats = st;
    if (outcome) *outcome = outcome_from_codes(oc.data(), D, 1, ge.data());
    return sum / D;
}

double evaluate_spectator(const Game& game, const SearchParams& p0, SearchStats* stats, Outcome* outcome) {
    SearchParams p = p0;
    p.chance_draws = true;  // both hands known; draws stay random picks from what remains
    p.nodes_per_det = std::max<int64_t>(p0.nodes_per_det * 4, 60000);  // averaging over draws needs a bigger budget
    if (game.phase() != Phase::Play) fail("evaluate_spectator: not in play");
    const int D = p.determinizations;
    std::vector<double> val(D);
    std::vector<int8_t> oc(D);
    std::vector<float> ge(D);
    SearchStats st = run_dets(p, [&](int d, Searcher& s, DetResult&) {
        std::mt19937_64 rng = det_rng(p, d);
        Game g = game;
        g.shuffle_boneyard(rng);
        const double best = best_root(s, g, 0, oc[d], ge[d]);
        val[d] = g.to_move() == 0 ? best : -best;
    });
    double sum = 0;
    for (double x : val) sum += x;
    if (stats) *stats = st;
    if (outcome) *outcome = outcome_from_codes(oc.data(), D, 1, ge.data());
    return sum / D;
}

std::vector<MoveEval> analyze_moves_spectator(const Game& game, const SearchParams& p0, SearchStats* stats) {
    SearchParams p = p0;
    p.chance_draws = true;  // both hands known; draws stay random picks from what remains
    p.nodes_per_det = std::max<int64_t>(p0.nodes_per_det * 4, 60000);  // averaging over draws needs a bigger budget
    if (game.phase() != Phase::Play) fail("analyze_moves_spectator: not in play");
    const std::vector<Action> root = game.legal_actions();
    const size_t n = root.size();
    const int D = p.determinizations;
    const int mover = game.to_move();
    std::vector<std::vector<int>> per(D);
    std::vector<int8_t> oc(static_cast<size_t>(D) * n);
    std::vector<float> ge(static_cast<size_t>(D) * n);
    SearchStats st = run_dets(p, [&](int d, Searcher& s, DetResult&) {
        std::mt19937_64 rng = det_rng(p, d);
        Game g = game;
        g.shuffle_boneyard(rng);
        s.root_values(g, root, per[d]);
        for (size_t i = 0; i < n; ++i) {
            Game c = g;
            c.apply(root[i]);
            oc[d * n + i] = s.follow_line(c, mover, &ge[d * n + i]);
        }
    });
    std::vector<MoveEval> out(n);
    for (size_t i = 0; i < n; ++i) {
        double sum = 0, sumsq = 0;
        for (int d = 0; d < D; ++d) {
            const double x = per[d][i] / 100.0;
            sum += x;
            sumsq += x * x;
        }
        const double mean = sum / D;
        const double var = std::max(0.0, sumsq / D - mean * mean);
        out[i] = MoveEval{root[i], mean, std::sqrt(var / D), D, outcome_from_codes(oc.data() + i, D, static_cast<int>(n), ge.data() + i)};
    }
    std::stable_sort(out.begin(), out.end(), [](const MoveEval& a, const MoveEval& b) { return a.ev > b.ev; });
    if (stats) *stats = st;
    return out;
}

void evaluate_spectator_bid(const Game& game, const SearchParams& p0, double& seat1_leads, double& seat2_leads,
                            SearchStats* stats, Outcome* seat1_leads_outcome, Outcome* seat2_leads_outcome) {
    SearchParams p = p0;
    p.chance_draws = true;  // both hands known; draws stay random picks from what remains
    p.nodes_per_det = std::max<int64_t>(p0.nodes_per_det * 4, 60000);  // averaging over draws needs a bigger budget
    const int D = p.determinizations;
    std::vector<double> a(D), b(D);
    std::vector<int8_t> oa(D), ob(D);
    std::vector<float> ga(D), gb(D);
    SearchStats st = run_dets(p, [&](int d, Searcher& s, DetResult&) {
        std::mt19937_64 rng = det_rng(p, d);
        Game g = game;
        g.shuffle_boneyard(rng);
        for (int leader = 0; leader < 2; ++leader) {
            Game x = g;
            x.force_leader(leader);
            const double best = best_root(s, x, 0, (leader == 0 ? oa : ob)[d], (leader == 0 ? ga : gb)[d]);
            (leader == 0 ? a : b)[d] = leader == 0 ? best : -best;
        }
    });
    seat1_leads = seat2_leads = 0;
    for (int d = 0; d < D; ++d) {
        seat1_leads += a[d] / D;
        seat2_leads += b[d] / D;
    }
    if (seat1_leads_outcome) *seat1_leads_outcome = outcome_from_codes(oa.data(), D, 1, ga.data());
    if (seat2_leads_outcome) *seat2_leads_outcome = outcome_from_codes(ob.data(), D, 1, gb.data());
    if (stats) *stats = st;
}

Action choose_action(const View& v, const SearchParams& p) {
    if (v.phase() == Phase::Bidding) return analyze_bid(v, p).suggestion;
    const std::vector<Action> acts = v.legal_actions();
    if (acts.size() == 1) return acts[0];
    for (const Action& a : acts)
        if (wins_now(v, a)) return a;  // no search needed, and none can do better
    return analyze_moves(v, p).front().action;
}

}  // namespace sb
