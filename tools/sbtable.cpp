// sbtable: builds the match equity table (MET) from hands played at every score.
//
//   sbtable [--hands 40000] [--rounds 2] [--dets 64] [--nodes 20000] [--models DIR]
//           [--bidding learned|calibrated] [--met FILE] [--dir table] [--threads N]
//           [--hours 0] [--seed 1]
//   sbtable --bootstrap 100 [--dir table]
//
// The first table (sbequity) took the hands of a 30-30 game and assumed chips change hands
// the same way at every score. Full-game rollouts showed that is wrong late in a game: leads
// and the jockey seat are worth more than it says. This tool instead:
//
// 1. Plays single hands with the equity engine from start states spread over every score
//    (both pools 1..30, jockey me / opponent / nobody), bidding included. Each hand records
//    the order of every payment (who paid how much), so it can be replayed from any pools:
//    whoever reaches 0 first loses, exactly as in the game.
// 2. Solves the table by backward induction. Pools only go down, so a state's value only
//    depends on states with fewer chips (and, through hands where nobody pays, on the same
//    pools with another jockey, which is solved by iteration). A state's hands are the ones
//    played from it or from slightly bigger pools (up to 1, 2, 3 or 5 chips bigger as pools
//    grow). Bigger, not smaller, so a hand that ended in a bust there would also have ended
//    in one here; near 30 the window slides down instead. Each hand is used from both
//    players' sides. Low-pool states get more hands: their outcomes are closer to all or
//    nothing, so they need more to reach the same precision.
// 3. Repeats: round 2 plays with the round 1 table, and so on, so the table and the play it
//    describes agree. The report shows how much the table moved each round.
//
// Output: <dir>/round<k>/hands.csv and met.txt per round, then <dir>/met.txt (latest),
// <dir>/met_table.cpp (to build into the engine) and <dir>/REPORT.md.
// Stop any time; run the same command again to resume.
// --bootstrap N: resample the latest round's hands N times and write <dir>/BOOTSTRAP.md.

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

// One hand from "me"'s side: start pools and jockey, payments in order, how it ended.
struct Hand {
    int a = 30, b = 30, j = 2;             // my pool, opponent's pool, jockey (0 me, 1 opp, 2 nobody)
    std::vector<std::pair<int8_t, int8_t>> pay;  // (payer: 0 me, 1 opp; chips)
    int nj = 2;                            // jockey after the hand (0 me, 1 opp, 2 nobody); unused if over
    bool over = false;                     // the game ended during the hand
};

// Raw row as stored: seat 0's side.
struct Row {
    int pool0 = 30, pool1 = 30, jockey = -1;  // seats; jockey -1 nobody
    std::string pays;                         // "0:2 1:1 ..." payer seat:chips
    int next_jockey = -1;
    int over = 0;
};

int rel(int seat_jockey, int me) { return seat_jockey < 0 ? 2 : seat_jockey == me ? 0 : 1; }

// Both sides of a stored hand.
void to_hands(const Row& r, Hand out[2]) {
    std::vector<std::pair<int, int>> ev;
    std::istringstream s(r.pays);
    for (std::string t; s >> t;) {
        int p, c;
        if (std::sscanf(t.c_str(), "%d:%d", &p, &c) == 2) ev.push_back({p, c});
    }
    for (int me = 0; me < 2; ++me) {
        Hand& h = out[me];
        h.a = me == 0 ? r.pool0 : r.pool1;
        h.b = me == 0 ? r.pool1 : r.pool0;
        h.j = rel(r.jockey, me);
        h.nj = rel(r.next_jockey, me);
        h.over = r.over != 0;
        h.pay.clear();
        for (auto [p, c] : ev) h.pay.push_back({static_cast<int8_t>(p == me ? 0 : 1), static_cast<int8_t>(c)});
    }
}

std::vector<Row> read_rows(const fs::path& f) {
    std::vector<Row> rows;
    std::ifstream in(f);
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#' || line[0] == 'p') continue;
        std::vector<std::string> f;
        std::stringstream ls(line);
        for (std::string x; std::getline(ls, x, ',');) f.push_back(x);
        if (f.size() == 5) f.push_back("");  // a hand where nobody paid
        if (f.size() != 6) continue;
        Row r;
        r.pool0 = std::atoi(f[0].c_str());
        r.pool1 = std::atoi(f[1].c_str());
        r.jockey = std::atoi(f[2].c_str());
        r.next_jockey = std::atoi(f[3].c_str());
        r.over = std::atoi(f[4].c_str());
        r.pays = f[5];
        if (r.pool0 < 1 || r.pool0 > P || r.pool1 < 1 || r.pool1 > P) continue;
        rows.push_back(r);
    }
    return rows;
}

// How much bigger a source state's pool may be than the target's.
int reach(int pool) { return pool <= 4 ? 1 : pool <= 9 ? 2 : pool <= 16 ? 3 : 5; }
// Lowest source pool for a target pool: the target itself, except near 30 where the window
// slides down (never below 17, where a one-hand bust is rare) so it keeps its width.
int window_lo(int pool, int r) { return std::max(std::min(pool, P - r), std::min(pool, 17)); }

struct Solved {
    MetTable t{};
    int min_hands = 0, median_hands = 0;
};

Solved solve(const std::vector<Row>& rows, int min_n = 40) {
    // Hands by start state, from both sides.
    std::vector<Hand> hands;
    hands.reserve(rows.size() * 2);
    for (const Row& r : rows) {
        Hand h[2];
        to_hands(r, h);
        hands.push_back(h[0]);
        hands.push_back(h[1]);
    }
    std::vector<int> by_state[P + 1][P + 1][3];
    for (size_t i = 0; i < hands.size(); ++i) by_state[hands[i].a][hands[i].b][hands[i].j].push_back(static_cast<int>(i));

    Solved out;
    MetTable& t = out.t;
    std::vector<int> counts;
    std::vector<int> pick[3];
    for (int s = 2; s <= 2 * P; ++s)
        for (int a = std::max(1, s - P); a <= std::min(P, s - 1); ++a) {
            const int b = s - a;
            for (int j = 0; j < 3; ++j) {
                pick[j].clear();
                for (int extra = 0; extra <= P && static_cast<int>(pick[j].size()) < min_n; ++extra) {
                    pick[j].clear();
                    const int ra = reach(a) + extra, rb = reach(b) + extra;
                    for (int x = window_lo(a, ra); x <= std::min(P, window_lo(a, ra) + ra); ++x)
                        for (int y = window_lo(b, rb); y <= std::min(P, window_lo(b, rb) + rb); ++y)
                            for (int i : by_state[x][y][j]) pick[j].push_back(i);
                }
                counts.push_back(static_cast<int>(pick[j].size()));
            }
            // Fixed point over the three jockey states (hands where nobody pays only change the jockey).
            double e[3] = {0.5, 0.5, 0.5};
            for (int it = 0; it < 500; ++it) {
                double ne[3], diff = 0;
                for (int j = 0; j < 3; ++j) {
                    double v = 0;
                    for (int i : pick[j]) {
                        const Hand& h = hands[i];
                        int pa = a, pb = b;
                        double val = -1;
                        for (auto [payer, c] : h.pay) {
                            if (payer == 0) pa -= c;
                            else pb -= c;
                            if (pa <= 0 && pb <= 0) { val = 0.5; break; }
                            if (pa <= 0) { val = 0; break; }
                            if (pb <= 0) { val = 1; break; }
                        }
                        if (val < 0) {
                            // Survived the hand here, but the source hand ended in a bust (only possible
                            // from a smaller source pool, at 17+ chips, so rare): the rest of that hand is
                            // unknown; score the state after its payments with nobody jockey.
                            if (h.over) val = t.p[pa][pb][2];
                            else if (pa == a && pb == b) val = e[h.nj];
                            else val = t.p[pa][pb][h.nj];
                        }
                        v += val;
                    }
                    ne[j] = pick[j].empty() ? 0.5 : v / pick[j].size();
                    diff = std::max(diff, std::abs(ne[j] - e[j]));
                }
                std::copy(ne, ne + 3, e);
                if (diff < 1e-9) break;
            }
            for (int j = 0; j < 3; ++j) t.p[a][b][j] = static_cast<float>(e[j]);
        }
    std::sort(counts.begin(), counts.end());
    out.min_hands = counts.empty() ? 0 : counts.front();
    out.median_hands = counts.empty() ? 0 : counts[counts.size() / 2];
    return out;
}

// Start states, weighted so every state's group of source states gets about as many hands.
struct Sampler {
    std::vector<std::tuple<int, int, int>> states;  // pool0, pool1, jockey seat
    std::discrete_distribution<int> dist;
    Sampler() {
        std::vector<double> w;
        for (int a = 1; a <= P; ++a)
            for (int b = 1; b <= P; ++b)
                for (int j = -1; j <= 1; ++j) {
                    states.push_back({a, b, j});
                    w.push_back((std::min(a, b) <= 10 ? 2.5 : 1.0) / ((reach(a) + 1) * (reach(b) + 1)));
                }
        dist = std::discrete_distribution<int>(w.begin(), w.end());
    }
};

// One hand from (pool0, pool1, jockey seat) to its end; payments in order.
Row play_hand(int pool0, int pool1, int jockey, const SearchParams& sp, std::mt19937_64& rng) {
    std::mt19937_64 deal_rng(rng());
    Table tb;
    tb.start(deal_rng, pool0, pool1, jockey);
    Row r;
    r.pool0 = pool0;
    r.pool1 = pool1;
    r.jockey = jockey;
    std::string pays;
    for (int guard = 0; guard < 2000 && tb.in_hand(); ++guard) {
        const int q0 = tb.g.pool(0), q1 = tb.g.pool(1);
        tb.act(decide(tb, sp, rng()));
        for (int s = 0; s < 2; ++s) {
            const int d = (s == 0 ? q0 - tb.g.pool(0) : q1 - tb.g.pool(1));
            if (d > 0) pays += (pays.empty() ? "" : " ") + std::to_string(s) + ":" + std::to_string(d);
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
                const double d = std::abs(x.p[a][b][j] - y.p[a][b][j]);
                s += d;
                m = std::max(m, d);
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
    for (int d = 1; d < b; ++d) {
        const double lo = t.p[a][b - d + 1][2], hi = t.p[a][b - d][2];
        if (target <= hi) return d - 1 + (target - lo) / std::max(1e-9, hi - lo);
    }
    return b - 1;
}

struct RoundInfo {
    int hands = 0, min_hands = 0, median_hands = 0;
    double change_mean = -1, change_max = -1;  // vs the table the round played with
    MetTable t{};
};

void write_report(const fs::path& dir, const MetTable& first, const std::vector<RoundInfo>& rounds, const std::string& settings) {
    std::ofstream o(dir / "REPORT.md");
    o << "# Match equity table from hands at every score\n\n" << "Settings: " << settings << ".\n\n"
      << "Each round plays single hands from start states spread over every score with the equity engine, then solves "
         "the table by backward induction. Round k+1 plays with round k's table. Change is how far each cell moved from "
         "the table the round played with, in win % points; small changes mean the table and the play agree.\n\n"
      << "| round | hands | fewest hands per state | median | mean change | largest change |\n|---|---|---|---|---|---|\n";
    for (size_t k = 0; k < rounds.size(); ++k) {
        const RoundInfo& r = rounds[k];
        o << "| " << k + 1 << " | " << r.hands << " | " << r.min_hands << " | " << r.median_hands << " | "
          << (r.change_mean < 0 ? std::string("") : fmt("%.2f", r.change_mean)) << " | "
          << (r.change_max < 0 ? std::string("") : fmt("%.1f", r.change_max)) << " |\n";
    }
    if (rounds.empty()) return;
    const MetTable& t = rounds.back().t;
    o << "\n## Old table vs new, at the rollout states\n\nOld: the table the first round played with. Win % for the side "
         "with the first pool.\n\n| state | jockey | old | new | new - old |\n|---|---|---|---|---|\n";
    const char* jn[] = {"me", "opponent", "nobody"};
    const int st[][3] = {{30, 30, 0}, {30, 30, 2}, {20, 20, 0}, {20, 20, 2}, {10, 10, 0}, {10, 10, 2}, {5, 5, 0}, {5, 5, 2}, {3, 3, 0},
                         {3, 3, 2},   {25, 15, 2}, {20, 10, 2}, {15, 5, 2},  {10, 5, 2},  {15, 10, 0}, {10, 15, 0}, {5, 10, 0}};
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
    for (auto [a, b] : std::vector<std::pair<int, int>>{{30, 30}, {20, 20}, {15, 15}, {10, 10}, {7, 7}, {5, 5}, {3, 3}, {20, 10}, {10, 20}})
        o << "| " << a << "-" << b << " | " << fmt("%.1f", 100 * t.p[a][b][0]) << " | " << fmt("%.1f", 100 * t.p[a][b][2]) << " | "
          << fmt("%.1f", 100 * t.p[a][b][1]) << " | " << fmt("%.1f", jockey_chips(t, a, b)) << " |\n";
    o << "\nTo use it: pass `--met " << (dir / "met.txt").string()
      << "` to sbcheck or sbsweep, or copy met.txt into the models folder (the app loads it from there).\n";
}

int bootstrap(const fs::path& dir, int samples, int threads) {
    int k = 0;
    while (fs::exists(dir / ("round" + std::to_string(k + 1)) / "met.txt")) ++k;
    if (k == 0) {
        std::printf("no finished round in %s\n", dir.string().c_str());
        return 1;
    }
    const std::vector<Row> rows = read_rows(dir / ("round" + std::to_string(k)) / "hands.csv");
    std::vector<double> sum(sizeof(MetTable) / sizeof(float), 0.0), sumsq(sum.size(), 0.0);
    std::mutex mu;
    std::atomic<int> next{0};
    std::printf("bootstrap: %d resamples of round %d's %zu hands\n", samples, k, rows.size());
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
                const Solved sv = solve(rs);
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
    o << "# New match equity table: sampling noise\n\nRound " << k << "'s " << rows.size() << " hands, resampled " << samples
      << " times. One standard deviation per cell, in win % points.\n\nAll cells: median "
      << fmt("%.2f", std::get<0>(all[all.size() / 2])) << ", 90th percentile " << fmt("%.2f", std::get<0>(all[all.size() * 9 / 10]))
      << ", largest " << fmt("%.2f", std::get<0>(all.back())) << " (" << std::get<1>(all.back()) << "-" << std::get<2>(all.back())
      << ", " << jn[std::get<3>(all.back())] << ").\n\n| state | me jockey | nobody |\n|---|---|---|\n";
    for (auto [a, b] : std::vector<std::pair<int, int>>{{30, 30}, {20, 20}, {10, 10}, {5, 5}, {3, 3}, {1, 1}, {20, 10}, {15, 5}, {5, 15}})
        o << "| " << a << "-" << b << " | " << fmt("%.2f", sd(a, b, 0)) << " | " << fmt("%.2f", sd(a, b, 2)) << " |\n";
    std::printf("wrote %s\n", (dir / "BOOTSTRAP.md").string().c_str());
    return 0;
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
    const fs::path dir = get("dir", "table");
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::max(1, std::atoi(get("threads", std::to_string(std::max(1, hw - 1))).c_str()));
    fs::create_directories(dir);
    if (a.count("bootstrap")) return bootstrap(dir, std::max(2, std::atoi(a["bootstrap"].c_str())), threads);

    const int target = std::max(100, std::atoi(get("hands", "40000").c_str()));
    const int rounds = std::max(1, std::atoi(get("rounds", "2").c_str()));
    const int dets = std::atoi(get("dets", "64").c_str());
    const long long nodes = std::atoll(get("nodes", "20000").c_str());
    const bool learned = get("bidding", "learned") == "learned";
    const std::string models_dir = get("models", "");
    const double hours = std::atof(get("hours", "0").c_str());
    const uint64_t seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);
    const std::string models_line = (models_dir.empty() ? "none (untrained)" : load_models_from(models_dir)) + load_met_arg(a);
    const std::string settings = std::to_string(dets) + "x" + std::to_string(nodes) + ", bidding " + (learned ? "learned" : "calibrated") +
                                 ", models " + models_line + ", seed " + std::to_string(seed) + ", " + std::to_string(target) +
                                 " hands per round";

    // The table the first round plays with (built-in, --models met.txt, or --met).
    static MetTable start_t{};
    if (const MetTable* m = met_active()) start_t = *m;
    static MetTable round_t[64];
    std::vector<RoundInfo> info;
    const auto t0 = Clock::now();
    const auto out_of_time = [&] { return hours > 0 && std::chrono::duration<double>(Clock::now() - t0).count() > hours * 3600; };
    std::printf("sbtable: %d rounds of %d hands, %d threads, %d x %lld\nmodels: %s\nFolder: %s\n", rounds, target, threads, dets, nodes,
                models_line.c_str(), dir.string().c_str());
    std::fflush(stdout);
    const SearchParams sp = make_params(dets, nodes, true, learned);
    const Sampler sampler;

    for (int k = 1; k <= std::min(rounds, 63); ++k) {
        const fs::path rd = dir / ("round" + std::to_string(k));
        fs::create_directories(rd);
        const fs::path csv = rd / "hands.csv";
        if (!open_results(csv.string(), settings, "pool1,pool2,jockey,next_jockey,game_over,payments")) return 1;
        const MetTable& played_with = k == 1 ? start_t : round_t[k - 1];
        met_active() = &played_with;

        int have = static_cast<int>(read_rows(csv).size());
        if (have < target) {
            std::printf("round %d: %d of %d hands done\n", k, have, target);
            std::fflush(stdout);
            std::ofstream out(csv, std::ios::app);
            std::mutex mu;
            std::atomic<int> done{have};
            const auto tr = Clock::now();
            std::vector<std::thread> ts;
            for (int t = 0; t < threads; ++t)
                ts.emplace_back([&, t] {
                    std::mt19937_64 rng(mix(seed * 1000003ull + static_cast<uint64_t>(k) * 7919ull + static_cast<uint64_t>(have) * 31 + t));
                    std::discrete_distribution<int> dist = sampler.dist;
                    while (done < target && !out_of_time()) {
                        const auto [p0, p1, j] = sampler.states[static_cast<size_t>(dist(rng))];
                        const Row r = play_hand(p0, p1, j, sp, rng);
                        std::lock_guard<std::mutex> lk(mu);
                        if (done >= target) break;
                        out << r.pool0 << ',' << r.pool1 << ',' << r.jockey << ',' << r.next_jockey << ',' << r.over << ',' << r.pays << '\n';
                        const int n = ++done;
                        if (n % 250 == 0) {
                            out.flush();
                            const double el = std::chrono::duration<double>(Clock::now() - tr).count();
                            const double rate = (n - have) / std::max(1.0, el) * 3600;
                            std::printf("round %d: %d / %d hands (%.0f per hour, about %.1f h left in this round)\n", k, n, target, rate,
                                        (target - n) / std::max(1.0, rate));
                            std::fflush(stdout);
                        }
                    }
                });
            for (auto& th : ts) th.join();
            out.close();
            have = static_cast<int>(read_rows(csv).size());
            if (have < target) {
                std::printf("\nStopped in round %d (%d of %d hands). Run again to resume.\n", k, have, target);
                return 0;
            }
        }
        const Solved sv = solve(read_rows(csv));
        round_t[k] = sv.t;
        RoundInfo ri;
        ri.hands = have;
        ri.min_hands = sv.min_hands;
        ri.median_hands = sv.median_hands;
        ri.change_mean = mean_abs_diff(sv.t, played_with, &ri.change_max);
        ri.t = sv.t;
        info.push_back(ri);
        const std::string header = std::to_string(have) + " hands at every score, round " + std::to_string(k);
        met_save(sv.t, (rd / "met.txt").string(), header);
        met_save(sv.t, (dir / "met.txt").string(), header);
        write_cpp(sv.t, dir / "met_table.cpp", header);
        write_report(dir, start_t, info, settings);
        std::printf("round %d done: table moved %.2f points on average, %.1f at most\n", k, ri.change_mean, ri.change_max);
        std::fflush(stdout);
    }
    std::printf("\nFinished. Results: %s\n", (dir / "REPORT.md").string().c_str());
    return 0;
}
