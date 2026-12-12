// sbsweep: tests settings in full self-play games, scored by games won.
//
//   sbsweep [--param jockey_value] [--values 0,0.5,1,1.5,2,2.5,3,4] [--baseline 0]
//           [--pairs 1000] [--hours 0] [--threads N] [--dets 12] [--nodes 4000]
//           [--models DIR] [--bidding calibrated|learned] [--dir sweep] [--seed 1]
//
// For every value, the engine with that value plays the same engine with the baseline
// value. Each pair is two full games on the same deal sequence with seats swapped, and
// every value plays the same deal sequences, so values are compared on equal luck.
// Including the baseline in --values gives a control that should land near 50%.
//
// --param      jockey_value (chips credited for going out), win_value, bid_calibration, or
//              equity (1 = play and bid by game equity from the match equity table, 0 = chips;
//              e.g. --param equity --values 0,1 --baseline 0 tests equity against chips), or
//              open_on_parity (1 = open at 2 when the walk-away is even, 0 = always open at 1), or
//              solve_tiles (solve first: the most tiles in play for a sampled deal to be solved
//              outright before the deepening search; 0 = never, 27 = the default, 28 = leads and
//              bids too; e.g. --param solve_tiles --values 27,28 --baseline 0), or
//              bid_reuse (1 = later bids of an auction reuse the first one's searches, 0 = search again), or
//              chance_draws (the search does not know the order of the boneyard: a draw is a random
//              pick from the tiles left in it. 0 = it follows each sampled deal's order, 1 = random
//              in play decisions, 2 = in play and in the searches behind a bid), or
//              chance_width n (as chance_draws 1 with n tiles tried at the first draw on a line
//              instead of 6), chance_full n (n tiles tried at every draw)
// --equity     1: both sides play and bid by game equity (the setting under test on top of that)
// --cand-nodes nodes per sample for the tested value's side, if not the same as --nodes (a setting
//              that needs a bigger search can be given one, to tell the idea from its cost)
// --bidding    calibrated (default): bids come from the search, so jockey_value affects them.
//              learned: the trained bidding model, which ignores jockey_value in bidding.
// --models     folder with eval.bin / bid.bin / info.bin; omit for the untrained engine
// --met        match equity table file (from sbtable) for equity play and the table check
// --hours      stop after this long (0 = run until every value has --pairs pairs)
//
// Results: <dir>/results.csv (one line per pair) and <dir>/REPORT.md (rewritten as it goes).
// <dir>/hands.csv logs the start of every hand (pools, jockey, who won the game) so the
// report can check the match equity table's predictions against real outcomes.
// Stop any time; run the same command again to resume.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../src/met.h"
#include "../src/search.h"

namespace fs = std::filesystem;
using namespace sb;
using Clock = std::chrono::steady_clock;

namespace {

struct GameResult {
    int winner = -1;  // seat
    int margin = 0;   // seat 0 pool minus seat 1 pool at the end
    int hands = 0;
};

// The state at the start of one hand.
struct HandStart {
    int hand = 0;
    int pool[2] = {0, 0};
    int jockey = -1;  // seat, -1 = nobody (forced lead)
};

// One full game to 0 chips, bidding included. `log` (optional) gets every hand's start.
GameResult play_game(uint64_t deal_seed, const SearchParams* players, std::mt19937_64& rng,
                     std::vector<HandStart>* log = nullptr) {
    std::mt19937_64 deal_rng(deal_seed);
    Game g;
    g.new_game(deal_rng);
    View v[2] = {View(0), View(1)};
    for (int q = 0; q < 2; ++q) {
        v[q].new_game();
        v[q].start_hand(g.hand(q), g.to_move());
    }
    int hands = 1, guard = 0;
    if (log) log->push_back({1, {g.pool(0), g.pool(1)}, g.jockey()});
    while (g.phase() != Phase::GameOver && ++guard < 20000) {
        if (g.phase() == Phase::HandOver) {
            g.next_hand(deal_rng);
            ++hands;
            if (log) log->push_back({hands, {g.pool(0), g.pool(1)}, g.jockey()});
            for (int q = 0; q < 2; ++q) {
                v[q].set_jockey(g.jockey());
                v[q].set_pools(g.pool(0), g.pool(1));
                v[q].start_hand(g.hand(q), g.to_move());
            }
            continue;
        }
        const int w = g.to_move();
        SearchParams q = players[w];
        q.seed = rng();
        const Action a = choose_action(v[w], q);
        g.apply(a);
        for (int k = 0; k < 2; ++k) v[k].observe(w, a, (k == w && a.kind == Action::Draw) ? g.last_drawn() : -1);
        if (g.phase() == Phase::HandOver || g.phase() == Phase::GameOver)
            for (int k = 0; k < 2; ++k) {
                if (v[k].phase() == Phase::Play || v[k].phase() == Phase::Bidding) v[k].end_hand(g.last_hand_end(), g.jockey());
                v[k].set_jockey(g.jockey());
                v[k].set_pools(g.pool(0), g.pool(1));
            }
    }
    return {g.winner(), g.pool(0) - g.pool(1), hands};
}

struct Row {
    int value_idx = 0;
    int pair = 0;
    int cand_wins = 0;     // 0, 1 or 2
    int cand_margin = 0;   // candidate's pool minus baseline's, summed over both games
    int hands = 0;
};

// One logged hand start, with the game's winner.
struct HandRow {
    int value_idx = 0, pair = 0, game = 0;  // game 1: candidate is seat 0; game 2: seat 1
    HandStart h;
    int winner = -1;
};

struct Stats {
    int pairs = 0, wins = 0, hands = 0;
    double margin = 0, pair_score_sq = 0;
};

std::string fmt(const char* f, double x) {
    char b[64];
    std::snprintf(b, sizeof b, f, x);
    return b;
}

// Clustered mean of (outcome - prediction): hands of one game are correlated, so the
// standard error is computed over games, not hands.
struct Resid {
    std::map<int64_t, std::pair<double, int>> by_game;  // game key -> (sum of residuals, hands)
    double pred = 0, actual = 0;
    int n = 0;
    void add(int64_t game, double p, double y) {
        auto& c = by_game[game];
        c.first += y - p;
        ++c.second;
        pred += p;
        actual += y;
        ++n;
    }
    double diff() const { return n ? (actual - pred) / n : 0; }
    double se() const {
        if (n == 0) return 0;
        const double m = diff();
        double v = 0;
        for (auto& [k, c] : by_game) {
            const double d = c.first - m * c.second;
            v += d * d;
        }
        return std::sqrt(v) / n;
    }
};

// Calibration of the match equity table: predicted P(win the game) at the start of each
// hand against who actually won. Seen from the side the table favors.
std::string calibration_section(const std::vector<HandRow>& hands, int nvalues) {
    if (hands.empty()) return "";
    const double edges[] = {0.5, 0.55, 0.6, 0.7, 0.8, 0.9, 0.95, 1.0001};
    constexpr int kBins = 7;
    Resid bins[kBins], jock[3], stage[3], all;
    for (const HandRow& r : hands) {
        const int jr = r.h.jockey < 0 ? 2 : r.h.jockey == 0 ? 0 : 1;  // seat 0's view
        double p = met_win(r.h.pool[0], r.h.pool[1], jr);
        double y = r.winner == 0 ? 1 : 0;
        int jf = jr;  // jockey from the favored side's view
        if (p < 0.5) {
            p = 1 - p;
            y = 1 - y;
            jf = jr == 2 ? 2 : 1 - jr;
        }
        const int64_t key = (static_cast<int64_t>(r.value_idx) * 10'000'000 + r.pair) * 2 + r.game;
        int b = 0;
        while (b + 1 < kBins && p >= edges[b + 1]) ++b;
        bins[b].add(key, p, y);
        jock[jf].add(key, p, y);
        const int lo = std::min(r.h.pool[0], r.h.pool[1]);
        stage[lo >= 20 ? 0 : lo >= 10 ? 1 : 2].add(key, p, y);
        all.add(key, p, y);
    }
    const auto row = [](const std::string& label, const Resid& r) {
        if (r.n == 0) return "| " + label + " | 0 | | | | |\n";
        const double d = r.diff(), se = r.se();
        return "| " + label + " | " + std::to_string(r.n) + " | " + fmt("%.1f", 100 * r.pred / r.n) + " | " +
               fmt("%.1f", 100 * r.actual / r.n) + " | " + fmt("%+.1f", 100 * d) + " | " + fmt("%+.1f", 100 * (d - 1.96 * se)) +
               " to " + fmt("%+.1f", 100 * (d + 1.96 * se)) + " |\n";
    };
    const char* head = "hands | predicted win % | actual win % | actual - predicted | 95% range |\n|---|---|---|---|---|---|\n";
    std::ostringstream o;
    o << "\n## Match equity table check\n\n"
      << "At the start of every hand the table predicts each side's chance of winning the game. These tables compare that "
         "with who actually won, seen from the side the table favors. A 95% range that excludes 0 means the table "
         "misprices those states. Hands from the same game are correlated, so ranges are computed over games.\n\n";
    if (nvalues > 1) o << "All tested values are pooled.\n\n";
    o << "### By predicted chance\n\n| predicted | " << head;
    for (int b = 0; b < kBins; ++b)
        o << row(fmt("%.0f", 100 * edges[b]) + "-" + fmt("%.0f", std::min(100.0, 100 * edges[b + 1])) + "%", bins[b]);
    o << row("all", all);
    o << "\n### By jockey\n\n| jockey | " << head;
    o << row("favored side", jock[0]) << row("other side", jock[1]) << row("nobody (forced lead)", jock[2]);
    o << "\n### By stage (smaller pool)\n\n| smaller pool | " << head;
    o << row("20 or more", stage[0]) << row("10 to 19", stage[1]) << row("under 10", stage[2]);
    return o.str();
}

void set_param(SearchParams& p, const std::string& name, double x) {
    if (name == "jockey_value") p.jockey_value = x;
    else if (name == "win_value") p.win_value = x;
    else if (name == "bid_calibration") p.bid_calibration = x;
    else if (name == "equity") p.equity = x != 0;
    else if (name == "open_on_parity") p.open_on_parity = x != 0;
    else if (name == "solve_tiles") {  // 0: the deepening search alone, as before 2026-12-11
        if (x <= 0) p.solve_first = 0;
        else p.solve_first_tiles = static_cast<int>(x);
    } else if (name == "bid_reuse") p.reuse_bid_search = x != 0;
    else if (name == "chance_draws") {  // 0: off; 1: in play; 2: in play and in the bid searches
        p.play_chance_draws = x != 0;
        p.chance_draws = x >= 2;
    } else if (name == "chance_width") {  // 0: off; n: in play, n tiles tried at the first draw on a line
        p.play_chance_draws = x != 0;
        if (x > 0) p.chance_max = static_cast<int>(x);
    } else if (name == "chance_full") {  // 0: off; n: in play, n tiles tried at every draw (no taper)
        p.play_chance_draws = x != 0;
        if (x > 0) p.chance_max = static_cast<int>(x), p.chance_taper = false;
    }
    else {
        std::fprintf(stderr, "unknown --param %s (use jockey_value, win_value, bid_calibration, equity, open_on_parity, solve_tiles, bid_reuse, chance_draws, chance_width or chance_full)\n", name.c_str());
        std::exit(1);
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> a;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string k = argv[i];
        if (k.rfind("--", 0) == 0) k = k.substr(2);
        a[k] = argv[i + 1];
    }
    const auto get = [&](const char* k, const std::string& d) { return a.count(k) ? a[k] : d; };
    const std::string param = get("param", "jockey_value");
    std::vector<double> values;
    {
        std::stringstream ss(get("values", "0,0.5,1,1.5,2,2.5,3,4"));
        for (std::string t; std::getline(ss, t, ',');)
            if (!t.empty()) values.push_back(std::atof(t.c_str()));
    }
    const double baseline = std::atof(get("baseline", "0").c_str());
    const int pairs = std::atoi(get("pairs", "1000").c_str());
    const double hours = std::atof(get("hours", "0").c_str());
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::max(1, std::atoi(get("threads", std::to_string(std::max(1, hw - 1))).c_str()));
    const int dets = std::atoi(get("dets", "12").c_str());
    const long long nodes = std::atoll(get("nodes", "4000").c_str());
    const std::string models_dir = get("models", "");
    const std::string bidding = get("bidding", "calibrated");
    const bool base_equity = std::atoi(get("equity", "0").c_str()) != 0;
    const long long cand_nodes = std::atoll(get("cand-nodes", "0").c_str());
    const std::string dir = get("dir", "sweep");
    const uint64_t seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);
    if (values.empty() || pairs < 1) {
        std::fprintf(stderr, "nothing to run\n");
        return 1;
    }

    std::string models_line = models_dir.empty() ? "none (untrained)" : load_models_from(models_dir);
    if (a.count("met")) {  // --met FILE: a match equity table from sbtable
        static MetTable met_t;
        if (!met_load(met_t, a["met"])) {
            std::fprintf(stderr, "could not read match equity table %s\n", a["met"].c_str());
            return 1;
        }
        met_active() = &met_t;
        models_line += ", table " + a["met"];
    }
    fs::create_directories(dir);
    const std::string csv = dir + "/results.csv";

    // Resume: skip pairs already recorded with the same settings.
    std::vector<Row> rows;
    std::set<std::pair<int, int>> done;
    const std::string settings = param + " baseline " + fmt("%g", baseline) + ", " + std::to_string(dets) + "x" +
                                 std::to_string(nodes) + ", bidding " + bidding + ", models " + models_line + ", seed " +
                                 std::to_string(seed) + (base_equity ? ", equity" : "") +
                                 (cand_nodes > 0 ? ", tested side " + std::to_string(cand_nodes) + " nodes" : "");
    {
        std::ifstream in(csv);
        std::string line;
        if (std::getline(in, line) && line != "# " + settings) {
            if (!line.empty()) {
                std::fprintf(stderr, "%s holds results from different settings:\n  %s\nUse another --dir.\n", csv.c_str(), line.c_str());
                return 1;
            }
        }
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#' || line[0] == 'v') continue;
            double val;
            Row r;
            if (std::sscanf(line.c_str(), "%lf,%d,%d,%d,%d", &val, &r.pair, &r.cand_wins, &r.cand_margin, &r.hands) != 5) continue;
            r.value_idx = -1;
            for (size_t i = 0; i < values.size(); ++i)
                if (std::fabs(values[i] - val) < 1e-9) r.value_idx = static_cast<int>(i);
            if (r.value_idx < 0 || !done.insert({r.value_idx, r.pair}).second) continue;
            rows.push_back(r);
        }
    }
    {
        std::ifstream test(csv);
        if (!test.good()) {
            std::ofstream out(csv);
            out << "# " << settings << "\nvalue,pair,cand_wins,cand_margin,hands\n";
        }
    }
    // Hand log (resume: keep rows of finished pairs, once each).
    const std::string hands_csv = dir + "/hands.csv";
    std::vector<HandRow> hand_rows;
    {
        std::ifstream in(hands_csv);
        std::set<std::tuple<int, int, int, int>> seen;
        for (std::string line; std::getline(in, line);) {
            if (line.empty() || line[0] == 'v') continue;
            double val;
            HandRow r;
            if (std::sscanf(line.c_str(), "%lf,%d,%d,%d,%d,%d,%d,%d", &val, &r.pair, &r.game, &r.h.hand, &r.h.pool[0], &r.h.pool[1],
                            &r.h.jockey, &r.winner) != 8)
                continue;
            r.value_idx = -1;
            for (size_t i = 0; i < values.size(); ++i)
                if (std::fabs(values[i] - val) < 1e-9) r.value_idx = static_cast<int>(i);
            if (r.value_idx < 0 || !done.count({r.value_idx, r.pair})) continue;
            if (!seen.insert({r.value_idx, r.pair, r.game, r.h.hand}).second) continue;
            hand_rows.push_back(r);
        }
        if (!std::ifstream(hands_csv).good()) std::ofstream(hands_csv) << "value,pair,game,hand,pool1,pool2,jockey,winner\n";
    }

    std::mutex mu;
    std::ofstream out(csv, std::ios::app);
    std::ofstream hout(hands_csv, std::ios::app);
    const auto t0 = Clock::now();
    const auto deadline = hours > 0 ? t0 + std::chrono::seconds(static_cast<long long>(hours * 3600)) : Clock::time_point::max();
    const long long total = static_cast<long long>(values.size()) * pairs;
    std::atomic<long long> next{0};
    std::atomic<int> new_rows{0};

    const auto write_report = [&](bool final_report) {
        std::vector<Stats> st(values.size());
        for (const Row& r : rows) {
            Stats& s = st[r.value_idx];
            ++s.pairs;
            s.wins += r.cand_wins;
            s.hands += r.hands;
            s.margin += r.cand_margin;
            const double x = r.cand_wins / 2.0;
            s.pair_score_sq += x * x;
        }
        std::ostringstream o;
        o << "# Sweep: " << param << "\n\n";
        o << "Each value plays the baseline (" << param << " = " << fmt("%g", baseline) << ") in pairs of full games, same deals, seats swapped.\n\n";
        o << "Settings: " << dets << " samples x " << nodes << " nodes per decision" << (cand_nodes > 0 ? " (tested side " + std::to_string(cand_nodes) + ")" : "")
          << (base_equity ? ", both sides by equity" : "") << ", bidding " << bidding << ", models: " << models_line
          << ", " << threads << " threads.\n\n";
        o << "| " << param << " | games | win % | 95% range | chips per game vs baseline | hands per game |\n|---|---|---|---|---|---|\n";
        for (size_t i = 0; i < values.size(); ++i) {
            const Stats& s = st[i];
            if (s.pairs == 0) {
                o << "| " << fmt("%g", values[i]) << " | 0 | | | | |\n";
                continue;
            }
            const double mean = s.wins / (2.0 * s.pairs);
            const double var = std::max(0.0, s.pair_score_sq / s.pairs - mean * mean);
            const double se = std::sqrt(var / s.pairs);
            o << "| " << fmt("%g", values[i]) << (std::fabs(values[i] - baseline) < 1e-9 ? " (control)" : "") << " | " << 2 * s.pairs
              << " | " << fmt("%.1f", 100 * mean) << " | " << fmt("%.1f", 100 * (mean - 1.96 * se)) << " to "
              << fmt("%.1f", 100 * (mean + 1.96 * se)) << " | " << fmt("%+.2f", s.margin / (2.0 * s.pairs)) << " | "
              << fmt("%.1f", s.hands / (2.0 * s.pairs)) << " |\n";
        }
        const double el = std::chrono::duration<double>(Clock::now() - t0).count();
        o << "\nWin % is the tested value's share of games won. A 95% range entirely above 50 means it beats the baseline.\n";
        o << calibration_section(hand_rows, static_cast<int>(values.size()));
        o << "\n" << rows.size() << " of " << total << " pairs done. " << (final_report ? "Finished" : "Running") << ", "
          << fmt("%.1f", el / 3600) << " h this session.\n";
        std::ofstream rep(dir + "/REPORT.md");
        rep << o.str();
        std::printf("\n%s", o.str().c_str());
        std::fflush(stdout);
    };

    std::printf("sbsweep: %s over {", param.c_str());
    for (size_t i = 0; i < values.size(); ++i) std::printf("%s%g", i ? ", " : "", values[i]);
    std::printf("} vs %g, %d pairs each, %d threads, %d x %lld, bidding %s\nmodels: %s\n%zu pairs already done. Folder: %s\n",
                baseline, pairs, threads, dets, nodes, bidding.c_str(), models_line.c_str(), rows.size(), dir.c_str());
    std::fflush(stdout);

    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t)
        ts.emplace_back([&, t] {
            std::mt19937_64 rng(seed * 1000003 + static_cast<uint64_t>(t) * 7919 + 17);
            for (;;) {
                if (Clock::now() >= deadline) return;
                const long long k = next++;
                if (k >= total) return;
                const int vi = static_cast<int>(k % static_cast<long long>(values.size()));
                const int pair = static_cast<int>(k / static_cast<long long>(values.size()));
                {
                    std::lock_guard<std::mutex> lk(mu);
                    if (done.count({vi, pair})) continue;
                }
                SearchParams cand, base;
                for (SearchParams* p : {&cand, &base}) {
                    p->determinizations = dets;
                    p->nodes_per_det = nodes;
                    if (bidding != "learned") p->bid_model = nullptr;
                    p->equity = base_equity;
                }
                if (cand_nodes > 0) cand.nodes_per_det = cand_nodes;
                set_param(cand, param, values[vi]);
                set_param(base, param, baseline);
                const uint64_t deal_seed = seed * 0x9E3779B97F4A7C15ULL + static_cast<uint64_t>(pair) * 2654435761ULL + 1;
                const SearchParams g1[2] = {cand, base}, g2[2] = {base, cand};
                std::vector<HandStart> log1, log2;
                const GameResult r1 = play_game(deal_seed, g1, rng, &log1);
                const GameResult r2 = play_game(deal_seed, g2, rng, &log2);
                Row row;
                row.value_idx = vi;
                row.pair = pair;
                row.cand_wins = (r1.winner == 0) + (r2.winner == 1);
                row.cand_margin = r1.margin - r2.margin;
                row.hands = r1.hands + r2.hands;
                std::lock_guard<std::mutex> lk(mu);
                // Hands first: on resume they only count once the pair's result line exists.
                for (int gi = 0; gi < 2; ++gi)
                    for (const HandStart& h : gi == 0 ? log1 : log2) {
                        const int win = gi == 0 ? r1.winner : r2.winner;
                        hand_rows.push_back({vi, pair, gi + 1, h, win});
                        hout << fmt("%g", values[vi]) << ',' << pair << ',' << gi + 1 << ',' << h.hand << ',' << h.pool[0] << ','
                             << h.pool[1] << ',' << h.jockey << ',' << win << '\n';
                    }
                hout.flush();
                rows.push_back(row);
                done.insert({vi, pair});
                out << fmt("%g", values[vi]) << ',' << pair << ',' << row.cand_wins << ',' << row.cand_margin << ',' << row.hands << '\n';
                out.flush();
                if (++new_rows % std::max<int>(50, static_cast<int>(values.size()) * 10) == 0) write_report(false);
            }
        });
    for (auto& th : ts) th.join();
    write_report(true);
}
