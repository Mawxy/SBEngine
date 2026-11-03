#pragma once
// Shared by the self-play tools (sbcheck, sbtable): a referee game with both players'
// views kept in step, engine settings, resumable result files, and --met loading.

#include <cstdio>
#include <fstream>
#include <map>
#include <numeric>
#include <random>
#include <string>

#include "../src/met.h"
#include "../src/search.h"

namespace sb {
namespace tools {

inline std::string fmt(const char* f, double x) {
    char b[64];
    std::snprintf(b, sizeof b, f, x);
    return b;
}

inline uint64_t mix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

// Referee game plus both players' views, kept in step.
struct Table {
    Game g;
    View v[2] = {View(0), View(1)};

    void start_views() {
        for (int q = 0; q < 2; ++q) {
            v[q].set_jockey(g.jockey());
            v[q].set_pools(g.pool(0), g.pool(1));
            v[q].start_hand(g.hand(q), g.to_move());
        }
    }
    // New game, optionally from given pools and jockey (seat, -1 nobody).
    void start(std::mt19937_64& deal_rng, int pool0 = 30, int pool1 = 30, int jockey = -1) {
        g = Game();
        for (int q = 0; q < 2; ++q) v[q].new_game();
        if (pool0 == 30 && pool1 == 30 && jockey < 0) {
            g.new_game(deal_rng);
        } else {
            g.set_pools(pool0, pool1);
            g.set_jockey(jockey);
            std::array<int8_t, kNumTiles> order;
            std::iota(order.begin(), order.end(), int8_t{0});
            portable_shuffle(order.data(), kNumTiles, deal_rng);
            g.deal(order);
        }
        start_views();
    }
    bool in_hand() const { return g.phase() == Phase::Play || g.phase() == Phase::Bidding; }
    void act(const Action& a) {
        const int w = g.to_move();
        g.apply(a);
        for (int k = 0; k < 2; ++k) v[k].observe(w, a, (k == w && a.kind == Action::Draw) ? g.last_drawn() : -1);
        if (!in_hand())
            for (int k = 0; k < 2; ++k) {
                if (v[k].phase() == Phase::Play || v[k].phase() == Phase::Bidding) v[k].end_hand(g.last_hand_end(), g.jockey());
                v[k].set_jockey(g.jockey());
                v[k].set_pools(g.pool(0), g.pool(1));
            }
    }
    void next_hand(std::mt19937_64& deal_rng) {
        g.next_hand(deal_rng);
        start_views();
    }
};

inline Action decide(const Table& t, const SearchParams& base, uint64_t seed) {
    SearchParams p = base;
    p.seed = seed;
    return choose_action(t.v[t.g.to_move()], p);
}

inline SearchParams make_params(int dets, long long nodes, bool equity, bool learned) {
    SearchParams p;
    p.determinizations = dets;
    p.nodes_per_det = nodes;
    p.equity = equity;
    if (!learned) p.bid_model = nullptr;
    return p;
}

// Writes the settings line on a new results file; refuses a file from other settings.
inline bool open_results(const std::string& csv, const std::string& settings, const std::string& header) {
    std::ifstream in(csv);
    std::string line;
    if (std::getline(in, line)) {
        if (line != "# " + settings) {
            std::fprintf(stderr, "%s holds results from different settings:\n  %s\nUse another --dir.\n", csv.c_str(), line.c_str());
            return false;
        }
        return true;
    }
    std::ofstream(csv) << "# " << settings << "\n" << header << "\n";
    return true;
}

// --met FILE: play and judge with this match equity table instead of the built-in one
// (or the met.txt in --models). Returns a note for the settings line, empty if not given.
inline std::string load_met_arg(std::map<std::string, std::string>& a) {
    if (!a.count("met")) return "";
    static MetTable t;
    if (!met_load(t, a["met"])) {
        std::fprintf(stderr, "could not read match equity table %s\n", a["met"].c_str());
        std::exit(1);
    }
    met_active() = &t;
    return ", table " + a["met"];
}

}  // namespace tools
}  // namespace sb
