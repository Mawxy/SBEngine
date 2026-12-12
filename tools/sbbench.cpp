// Speed and sameness benchmark.
//
//   sbbench [--models dir] [--positions N] [--dets D] [--nodes N] [--seed S] [--mode play|bid|spec|all]
//           [--equity 0|1|both] [--list]
//
// Builds a fixed set of positions from seeded hands (the same ones on every build), runs the
// engine's analysis on each, and prints for every part: nodes searched, seconds, nodes per
// second and a fingerprint of every number the analysis returned (move order, values, standard
// errors, outcome odds, bid suggestion). Two builds that print the same fingerprints gave the
// same answers on every position, so a change meant only to make the search faster can be
// checked for exactly that. One thread; the positions do not depend on the search.
//
//   --list   also prints one line per position (its fingerprint and node count), to find
//            where two builds part ways.
//
//   sbbench --mode games [--games N] [--dets D] [--nodes N] [--equity 0|1|both] [--models dir] [--seed S]
//
// Whole games, the engine on both sides, bidding included: the time a self-play tool spends. Prints
// games, hands and decisions played and the processor time per hand, split into bids and plays.
// (Two builds that decide differently anywhere play different games from there on, so compare the
// time per hand and per decision, not the totals.)
//
//   --solve-first N, --solve-tiles T   SearchParams::solve_first and solve_first_tiles
//   --no-bid-reuse                     SearchParams::reuse_bid_search = false
//   --chance 0|1                       SearchParams::play_chance_draws (draws random in play decisions)

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <string>
#include <vector>

#include "../src/models.h"
#include "../src/search.h"
#include "playtable.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <ctime>
#endif

using namespace sb;

namespace {

struct Fp {
    uint64_t h = 0xcbf29ce484222325ull;
    void bytes(const void* p, size_t n) {
        const unsigned char* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001b3ull;
    }
    void d(double x) {
        if (x == 0) x = 0;  // -0 and +0 are the same answer
        bytes(&x, sizeof x);
    }
    void i(long long x) { bytes(&x, sizeof x); }
    void outcome(const Outcome& o) {
        d(o.out), d(o.win_other), d(o.tie), d(o.loss_other), d(o.opp_out), d(o.game);
    }
    void action(const Action& a) { i(a.kind), i(a.tile), i(a.target), i(a.bid); }
};

// The cheap player used only to reach positions: most points now, then the heaviest tile,
// with a random move now and then so the positions are not all one style.
Action walk_move(const Game& g, std::mt19937_64& rng) {
    const std::vector<Action> acts = g.legal_actions();
    if (acts.size() == 1) return acts[0];
    if (rng() % 4 == 0) return acts[rng() % acts.size()];
    Action best = acts[0];
    int best_key = -1;
    for (const Action& a : acts) {
        Layout l = g.layout();
        l.play(a.tile, a.target);
        const int c = l.count();
        const int key = ((c > 0 && c % 5 == 0) ? c : 0) * 100 + tile_pips(a.tile);
        if (key > best_key) best_key = key, best = a;
    }
    return best;
}

struct PlayPos {
    View view{0};
    Game game;
};

std::array<int8_t, kNumTiles> deal_order(std::mt19937_64& rng) {
    std::array<int8_t, kNumTiles> o;
    std::iota(o.begin(), o.end(), int8_t{0});
    portable_shuffle(o.data(), kNumTiles, rng);
    return o;
}

// One position per hand, taken at the k-th real decision (more than one legal move), k spread
// over the hand, from the mover's view. Pools vary so equity play late in the game is covered.
std::vector<PlayPos> play_positions(int n, uint64_t seed) {
    std::vector<PlayPos> out;
    std::mt19937_64 rng(seed * 7919 + 17);
    static const int pools[][2] = {{30, 30}, {30, 30}, {22, 27}, {14, 9}, {6, 11}, {3, 4}, {30, 12}, {2, 2}};
    for (int h = 0; static_cast<int>(out.size()) < n && h < 50 * n + 100; ++h) {
        const auto order = deal_order(rng);
        const int* pl = pools[h % 8];
        const int want = static_cast<int>(rng() % 9);  // which decision of the hand to keep
        Game g;
        g.set_pools(pl[0], pl[1]);
        g.deal(order);
        View view[2] = {View(0), View(1)};
        for (int q = 0; q < 2; ++q) {
            view[q].new_game();
            view[q].set_pools(pl[0], pl[1]);
            view[q].start_hand(g.hand(q), g.to_move());
        }
        int seen = 0;
        while (g.phase() == Phase::Play) {
            const int who = g.to_move();
            if (g.legal_actions().size() > 1 && seen++ == want) {
                out.push_back({view[who], g});
                break;
            }
            const Action a = walk_move(g, rng);
            g.apply(a);
            for (int q = 0; q < 2; ++q) view[q].observe(who, a, (q == who && a.kind == Action::Draw) ? g.last_drawn() : -1);
        }
    }
    return out;
}

struct BidPos {
    View view{0};
};

// Opening bids and answers to a standing bid, both seats, at several scores.
std::vector<BidPos> bid_positions(int n, uint64_t seed) {
    std::vector<BidPos> out;
    std::mt19937_64 rng(seed * 104729 + 5);
    static const int pools[][2] = {{30, 30}, {20, 26}, {12, 12}, {9, 15}, {5, 4}, {3, 1}, {2, 2}, {30, 8}};
    for (int h = 0; h < n; ++h) {
        const auto order = deal_order(rng);
        const int* pl = pools[h % 8];
        const int jockey = static_cast<int>(rng() % 2);
        Game g;
        g.set_pools(pl[0], pl[1]);
        g.set_jockey(jockey);
        g.deal(order);
        View view[2] = {View(0), View(1)};
        for (int q = 0; q < 2; ++q) {
            view[q].new_game();
            view[q].set_pools(pl[0], pl[1]);
            view[q].set_jockey(jockey);
            view[q].start_hand(g.hand(q), g.to_move());
        }
        if (h % 3 != 0) {  // a standing bid for the jockey to answer
            const int opener = g.to_move();
            const int b = 1 + static_cast<int>(rng() % 3);
            if (b <= g.max_bid(opener) && g.bid_cost(opener, b) < g.pool(opener)) {
                const Action a = Action::make_bid(b);
                g.apply(a);
                for (int q = 0; q < 2; ++q) view[q].observe(opener, a);
            }
        }
        out.push_back({view[g.to_move()]});
    }
    return out;
}

// Processor time this program has used (user + system), so a busy machine does not blur the comparison.
double now() {
#ifdef _WIN32
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    const auto t = [](const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32 | f.dwLowDateTime) * 1e-7; };
    return t(k) + t(u);
#else
    return static_cast<double>(std::clock()) / CLOCKS_PER_SEC;
#endif
}

struct Part {
    const char* name;
    int positions = 0;
    int64_t nodes = 0;
    double secs = 0;
    Fp fp;
};

void report(const Part& p) {
    std::printf("%-12s %4d positions  %12lld nodes  %8.2f s  %8.0f knodes/s  fingerprint %016llx\n", p.name, p.positions,
                static_cast<long long>(p.nodes), p.secs, p.secs > 0 ? p.nodes / p.secs / 1000 : 0.0,
                static_cast<unsigned long long>(p.fp.h));
    std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
    std::string models_dir, mode = "all", eq = "both";
    int positions = 40, dets = 32;
    long long nodes = 20000;
    uint64_t seed = 1;
    bool list = false;
    long long solve_first = -1;
    int solve_tiles = -1;
    int games = 2;
    bool bid_reuse = true;
    int chance = -1;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--models") models_dir = next();
        else if (a == "--positions") positions = std::atoi(next());
        else if (a == "--dets") dets = std::atoi(next());
        else if (a == "--nodes") nodes = std::atoll(next());
        else if (a == "--seed") seed = std::strtoull(next(), nullptr, 10);
        else if (a == "--mode") mode = next();
        else if (a == "--equity") eq = next();
        else if (a == "--list") list = true;
        else if (a == "--games") games = std::atoi(next());
        else if (a == "--no-bid-reuse") bid_reuse = false;
        else if (a == "--chance") chance = std::atoi(next());
        else if (a == "--solve-first") solve_first = std::atoll(next());
        else if (a == "--solve-tiles") solve_tiles = std::atoi(next());
        else {
            std::printf("unknown option %s\n", a.c_str());
            return 1;
        }
    }
    if (!models_dir.empty()) std::printf("models: %s\n", load_models_from(models_dir).c_str());
    if (mode == "games") {
        for (int equity = 0; equity < 2; ++equity) {
            if ((eq == "0" && equity) || (eq == "1" && !equity)) continue;
            SearchParams p;
            p.determinizations = dets;
            p.nodes_per_det = nodes;
            p.equity = equity != 0;
            p.solve_first = solve_first;        // SBBENCH-NEW
            p.solve_first_tiles = solve_tiles;  // SBBENCH-NEW
            p.reuse_bid_search = bid_reuse;     // SBBENCH-NEW
            if (chance >= 0) p.play_chance_draws = chance != 0;  // SBBENCH-NEW
            std::mt19937_64 deal(seed * 31 + 7), dec(seed * 131 + 3);
            tools::Table t;
            Fp fp;
            int hands = 0, bids = 0, plays = 0;
            double bid_secs = 0, play_secs = 0;
            for (int g = 0; g < games; ++g) {
                t.start(deal);
                for (;;) {
                    ++hands;
                    while (t.in_hand()) {
                        const bool bidding = t.g.phase() == Phase::Bidding;
                        const bool choice = bidding || t.g.legal_actions().size() > 1;
                        const double t0 = now();
                        const Action a = tools::decide(t, p, dec());
                        (bidding ? bid_secs : play_secs) += now() - t0;
                        if (choice) ++(bidding ? bids : plays);
                        fp.action(a);
                        t.act(a);
                    }
                    if (t.g.phase() == Phase::GameOver) break;
                    t.next_hand(deal);
                }
            }
            std::printf("games %s  %d games, %d hands, %d bid decisions, %d play decisions, %d samples x %lld nodes\n",
                        equity ? "equity" : "chips", games, hands, bids, plays, dets, nodes);
            std::printf("  %.2f s per hand  (bids %.2f, plays %.2f)   %.1f ms per bid decision, %.1f ms per play decision   total %.1f s   fingerprint %016llx\n",
                        (bid_secs + play_secs) / hands, bid_secs / hands, play_secs / hands, 1000 * bid_secs / std::max(1, bids),
                        1000 * play_secs / std::max(1, plays), bid_secs + play_secs, static_cast<unsigned long long>(fp.h));
            std::fflush(stdout);
        }
        return 0;
    }
    std::printf("%d positions, %d samples x %lld nodes, seed %llu\n", positions, dets, nodes, static_cast<unsigned long long>(seed));

    const std::vector<PlayPos> pp = play_positions(positions, seed);
    const std::vector<BidPos> bp = bid_positions(positions, seed);
    Part total{"total"};

    for (int equity = 0; equity < 2; ++equity) {
        if ((eq == "0" && equity) || (eq == "1" && !equity)) continue;
        SearchParams p;
        p.determinizations = dets;
        p.nodes_per_det = nodes;
        p.equity = equity != 0;
        p.seed = seed;
        p.solve_first = solve_first;        // SBBENCH-NEW
        p.solve_first_tiles = solve_tiles;  // SBBENCH-NEW

        if (mode == "all" || mode == "play") {
            Part part{equity ? "play equity" : "play chips"};
            for (size_t k = 0; k < pp.size(); ++k) {
                SearchStats st;
                const double t0 = now();
                const std::vector<MoveEval> ev = analyze_moves(pp[k].view, p, &st);
                part.secs += now() - t0;
                Fp f;
                for (const MoveEval& m : ev) f.action(m.action), f.d(m.ev), f.d(m.se), f.outcome(m.outcome);
                f.i(st.nodes), f.i(st.exact);
                if (list) std::printf("  play%d %3zu  %016llx  %lld nodes  depth %.1f  exact %d\n", equity, k,
                                      static_cast<unsigned long long>(f.h), static_cast<long long>(st.nodes), st.avg_depth, st.exact);
                part.fp.i(static_cast<long long>(f.h));
                part.nodes += st.nodes;
                ++part.positions;
            }
            report(part);
            total.nodes += part.nodes, total.secs += part.secs, total.positions += part.positions, total.fp.i(static_cast<long long>(part.fp.h));
        }
        if (mode == "all" || mode == "bid") {
            Part part{equity ? "bid equity" : "bid chips"};
            for (size_t k = 0; k < bp.size(); ++k) {
                SearchStats st;
                const double t0 = now();
                const BidEval b = analyze_bid(bp[k].view, p, &st);
                part.secs += now() - t0;
                Fp f;
                f.d(b.ev_i_lead), f.d(b.ev_opp_leads), f.d(b.lead_value), f.d(b.raw_lead_value), f.outcome(b.if_i_lead),
                    f.outcome(b.if_opp_leads), f.i(b.walk_away), f.action(b.suggestion), f.i(st.nodes), f.i(st.exact);
                if (list) std::printf("  bid%d  %3zu  %016llx  %lld nodes\n", equity, k, static_cast<unsigned long long>(f.h),
                                      static_cast<long long>(st.nodes));
                part.fp.i(static_cast<long long>(f.h));
                part.nodes += st.nodes;
                ++part.positions;
            }
            report(part);
            total.nodes += part.nodes, total.secs += part.secs, total.positions += part.positions, total.fp.i(static_cast<long long>(part.fp.h));
        }
        if (mode == "all" || mode == "spec") {
            // All tiles visible, draws as chance events (the app's full view and the review).
            Part part{equity ? "full equity" : "full chips"};
            SearchParams q = p;
            q.determinizations = std::max(1, dets / 4);
            const size_t n = std::max<size_t>(1, pp.size() / 4);
            for (size_t k = 0; k < n && k < pp.size(); ++k) {
                SearchStats st;
                const double t0 = now();
                const std::vector<MoveEval> ev = analyze_moves_spectator(pp[k].game, q, &st);
                part.secs += now() - t0;
                Fp f;
                for (const MoveEval& m : ev) f.action(m.action), f.d(m.ev), f.d(m.se), f.outcome(m.outcome);
                f.i(st.nodes), f.i(st.exact);
                if (list) std::printf("  full%d %3zu  %016llx  %lld nodes\n", equity, k, static_cast<unsigned long long>(f.h),
                                      static_cast<long long>(st.nodes));
                part.fp.i(static_cast<long long>(f.h));
                part.nodes += st.nodes;
                ++part.positions;
            }
            report(part);
            total.nodes += part.nodes, total.secs += part.secs, total.positions += part.positions, total.fp.i(static_cast<long long>(part.fp.h));
        }
    }
    report(total);
    return 0;
}
