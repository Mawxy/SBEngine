#include "search.h"

#include <algorithm>
#include <atomic>
#ifdef SB_THREADS
#include <thread>
#endif
#include <cmath>
#include <functional>
#include <map>
#include "fail.h"
#include "met.h"

namespace sb {

namespace {

constexpr int kInf = 100'000'000;
constexpr int kMaxPly = 128;
constexpr int8_t kSolvedDepth = 127;

uint64_t mix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Points a play would score (0 if the count is not a multiple of 5).
int play_points(const Layout& layout, const Action& m) {
    Layout l = layout;
    l.play(m.tile, m.target);
    const int c = l.count();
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

Searcher::Searcher(const SearchParams& p, int tt_bits)
    : p_(p), tt_(size_t{1} << tt_bits), tt_mask_((uint64_t{1} << tt_bits) - 1), move_stack_(kMaxPly) {
    for (auto& v : move_stack_) v.reserve(32);
}

uint64_t Searcher::hash(const Game& g) const {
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
                  static_cast<uint64_t>(g.bone_pos()) << 25 | static_cast<uint64_t>(g.pool(0)) << 32 |
                  static_cast<uint64_t>(g.pool(1)) << 40;
    const uint64_t k1 = static_cast<uint64_t>(g.hand(0)) | static_cast<uint64_t>(g.hand(1)) << 32;
    // With a fixed draw order, the hands and the draw count pin down what is left in the
    // boneyard. With chance draws they don't (different tiles can be drawn and played), so
    // the boneyard's contents go into the key.
    if (p_.chance_draws) return mix64(k1 ^ mix64(k2 ^ salt_ ^ mix64(static_cast<uint64_t>(g.boneyard_mask()) + 0x51)));
    return mix64(k1 ^ mix64(k2 ^ salt_));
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

void Searcher::order(const Game& g, std::vector<Action>& moves, int tt_tile, int tt_target) const {
    if (moves.size() < 2) return;
    int keys[64];
    const int n = static_cast<int>(std::min<size_t>(moves.size(), 64));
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
    TTEntry& e = tt_[key & tt_mask_];
    int tt_tile = -1, tt_target = -1;
    if (e.key == key) {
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

    std::vector<Action>& moves = move_stack_[ply];
    g.legal_actions(moves);
    if (p_.chance_draws && moves.size() == 1 && moves[0].kind == Action::Draw && g.boneyard_size() > 1 && chance_width() > 1) {
        const bool saved = hit_horizon_;
        hit_horizon_ = false;
        const int v = chance_value(g, depth, ply);
        if (stop_) return 0;
        const bool horizon = hit_horizon_;
        hit_horizon_ = saved || horizon;
        e.key = key;
        e.value = v;
        e.depth = horizon ? static_cast<int8_t>(std::min(depth, 126)) : kSolvedDepth;
        e.bound = 1;
        e.tile = -1;
        e.target = -1;
        return v;
    }
    order(g, moves, tt_tile, tt_target);

    const bool saved_horizon = hit_horizon_;
    hit_horizon_ = false;
    const int alpha0 = alpha;
    int best = -kInf;
    int8_t bt = -1, btg = -1;
    for (const Action& m : moves) {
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

    e.key = key;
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

void Searcher::root_values(const Game& g, const std::vector<Action>& acts, std::vector<int>& values) {
    salt_ = mix64(salt_ + 1);  // fresh TT generation for every position/determinization
    nodes_ = 0;
    stop_ = false;
    last_depth_ = 0;
    last_exact_ = false;
    values.assign(acts.size(), 0);
    std::vector<int> cur(acts.size());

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
            const uint64_t key = hash(c);
            const TTEntry& e = tt_[key & tt_mask_];
            bool found = false;
            const int tt_target = e.key == key ? tt_target_index(c.layout(), e.target) : -1;
            if (e.key == key && e.tile >= 0)
                for (const Action& m : moves)
                    if (m.kind == Action::Play && m.tile == e.tile && m.target == tt_target) {
                        pick = m;
                        found = true;
                        break;
                    }
            if (!found) {  // past the horizon: greedy (score now, else shed the heaviest tile)
                order(c, moves, -1, -1);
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

std::vector<MoveEval> analyze_moves(const View& v, const SearchParams& p, SearchStats* stats) {
    if (v.phase() != Phase::Play || v.to_move() != v.me()) fail("analyze_moves: not my move");
    const std::vector<Action> root = v.legal_actions();
    const size_t n = root.size();
    const int D = p.determinizations;
    std::vector<std::vector<int>> per(D);
    std::vector<int8_t> oc(static_cast<size_t>(D) * n);  // [d * n + i]
    std::vector<float> ge(static_cast<size_t>(D) * n);
    const int me = v.me();

    SearchStats st = run_dets(p, [&](int d, Searcher& s, DetResult& r) {
        std::mt19937_64 rng = det_rng(p, d);
        bool ok = true;
        const Game g = v.determinize(rng, &ok);
        r.fallback = !ok;
        const std::vector<Action> acts = g.legal_actions();
        if (acts != root) fail("analyze_moves: determinization changed my legal moves");
        s.root_values(g, acts, per[d]);
        for (size_t i = 0; i < n; ++i) {
            Game c = g;
            c.apply(acts[i]);
            oc[d * n + i] = s.follow_line(c, me, &ge[d * n + i]);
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
}  // namespace

BidEval analyze_bid(const View& v, const SearchParams& p, SearchStats* stats) {
    if (v.phase() != Phase::Bidding) fail("analyze_bid: not bidding");
    const int me = v.me(), opp = v.opp();
    const int D = p.determinizations;
    std::vector<std::vector<int>> mine(D);
    std::vector<std::vector<int8_t>> mine_oc(D);
    std::vector<std::vector<float>> mine_ge(D);
    std::vector<double> theirs(D);
    std::vector<int8_t> theirs_oc(D);
    std::vector<float> theirs_ge(D);
    // Equity bidding: where each sampled hand ends (pools, next jockey) when nothing is paid.
    std::vector<std::vector<Game>> mine_end(p.equity ? D : 0);
    std::vector<Game> theirs_end(p.equity ? D : 0);
    SearchStats st = run_dets(p, [&](int d, Searcher& s, DetResult&) {
        std::mt19937_64 rng = det_rng(p, d);
        const Game g = v.determinize(rng);
        Game a = g;
        a.force_leader(me);
        const std::vector<Action> leads = a.legal_actions();
        s.root_values(a, leads, mine[d]);
        mine_oc[d].resize(leads.size());
        mine_ge[d].resize(leads.size());
        if (p.equity) mine_end[d].resize(leads.size());
        for (size_t i = 0; i < leads.size(); ++i) {
            Game c = a;
            c.apply(leads[i]);
            mine_oc[d][i] = s.follow_line(c, me, &mine_ge[d][i], p.equity ? &mine_end[d][i] : nullptr);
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
        theirs_oc[d] = s.follow_line(c, me, &theirs_ge[d], p.equity ? &theirs_end[d] : nullptr);
    });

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
    std::map<int, double> win_memo, concede_memo;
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
        const double target =
            post_calibration(std::min(v.pool(me), v.pool(opp)), std::max(v.pool(me), v.pool(opp)), gap0);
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
    return analyze_moves(v, p).front().action;
}

}  // namespace sb
