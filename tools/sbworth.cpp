// sbworth: what is being jockey worth? Measured in games won, at several scores.
//
//   sbworth [--scores 30,20,10,5,3] [--chips 2] [--pairs 2000] [--threads N] [--dets 32]
//           [--nodes 20000] [--models DIR] [--bidding learned|calibrated] [--dir worth] [--seed 1]
//
// Both seats play the same engine. For each score s, two kinds of game pairs, each pair on
// the same deal sequence:
//   jockey pair  both pools s. Game A: seat 1 is jockey. Game B: seat 2 is jockey.
//                Seat 1's wins in A minus B = how much being jockey (vs the opponent being
//                jockey) raises your chance of winning the game.
//   chips pair   no jockey (highest double leads). Game A: seat 1 has s, seat 2 has s-k.
//                Game B: the reverse. Seat 1's wins in A minus B = what a k-chip lead is worth.
// Dividing the two turns the jockey's worth into chips: "being jockey is like being X chips up".
//
// Results: <dir>/results.csv and <dir>/REPORT.md (rewritten as it goes). Stop any time; run the
// same command again to resume.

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
#include <numeric>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "../src/search.h"

namespace fs = std::filesystem;
using namespace sb;
using Clock = std::chrono::steady_clock;

namespace {

struct GameResult {
    int winner = -1;
    int hands = 0;
    int first_leader = -1;  // who led the first hand
    int first_bid_paid = 0; // chips paid in the first hand's auction
};

// Plays a full game from a chosen start: pools, and a jockey seat (-1 = none, highest double leads).
GameResult play_from(uint64_t deal_seed, int pool0, int pool1, int jockey, const SearchParams* players, std::mt19937_64& rng) {
    std::mt19937_64 deal_rng(deal_seed);
    Game g;
    g.set_pools(pool0, pool1);
    if (jockey >= 0) g.set_jockey(jockey);
    g.next_hand(deal_rng);
    View v[2] = {View(0), View(1)};
    for (int q = 0; q < 2; ++q) {
        v[q].new_game();
        if (jockey >= 0) v[q].set_jockey(jockey);
        v[q].set_pools(pool0, pool1);
        v[q].start_hand(g.hand(q), g.to_move());
    }
    GameResult r;
    r.hands = 1;
    if (g.phase() == Phase::Play) r.first_leader = g.to_move();
    int guard = 0;
    while (g.phase() != Phase::GameOver && ++guard < 20000) {
        if (g.phase() == Phase::HandOver) {
            g.next_hand(deal_rng);
            ++r.hands;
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
        const bool bidding = g.phase() == Phase::Bidding;
        const int before[2] = {g.pool(0), g.pool(1)};
        g.apply(a);
        if (bidding && g.phase() == Phase::Play && r.hands == 1) {
            r.first_leader = g.to_move();
            r.first_bid_paid = before[r.first_leader] - g.pool(r.first_leader);
        }
        for (int k = 0; k < 2; ++k) v[k].observe(w, a, (k == w && a.kind == Action::Draw) ? g.last_drawn() : -1);
        if (g.phase() == Phase::HandOver || g.phase() == Phase::GameOver)
            for (int k = 0; k < 2; ++k) {
                if (v[k].phase() == Phase::Play || v[k].phase() == Phase::Bidding) v[k].end_hand(g.last_hand_end(), g.jockey());
                v[k].set_jockey(g.jockey());
                v[k].set_pools(g.pool(0), g.pool(1));
            }
    }
    r.winner = g.winner();
    return r;
}

struct Row {
    int score = 0, kind = 0, pair = 0;  // kind 0 = jockey pair, 1 = chips pair
    int a = 0, b = 0;                    // seat 1 won game A / game B
    int hands = 0;
    int jockey_led = 0;                  // jockey pairs: games where the jockey led the first hand (0-2)
    int jockey_paid = 0;                 // jockey pairs: chips the jockey paid in that auction (both games)
};

std::string fmt(const char* f, double x) {
    char b[64];
    std::snprintf(b, sizeof b, f, x);
    return b;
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
    std::vector<int> scores;
    {
        std::stringstream ss(get("scores", "30,20,10,5,3"));
        for (std::string t; std::getline(ss, t, ',');)
            if (!t.empty() && std::atoi(t.c_str()) >= 2) scores.push_back(std::atoi(t.c_str()));
    }
    const int chips = std::max(1, std::atoi(get("chips", "2").c_str()));
    const int pairs = std::atoi(get("pairs", "2000").c_str());
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::max(1, std::atoi(get("threads", std::to_string(std::max(1, hw - 1))).c_str()));
    const int dets = std::atoi(get("dets", "32").c_str());
    const long long nodes = std::atoll(get("nodes", "20000").c_str());
    const std::string models_dir = get("models", "");
    const std::string bidding = get("bidding", "learned");
    const std::string dir = get("dir", "worth");
    const uint64_t seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);
    if (scores.empty() || pairs < 1) {
        std::fprintf(stderr, "nothing to run\n");
        return 1;
    }

    const std::string models_line = models_dir.empty() ? "none (untrained)" : load_models_from(models_dir);
    fs::create_directories(dir);
    const std::string csv = dir + "/results.csv";
    const std::string settings = "chips " + std::to_string(chips) + ", " + std::to_string(dets) + "x" + std::to_string(nodes) +
                                 ", bidding " + bidding + ", models " + models_line + ", seed " + std::to_string(seed);

    std::vector<Row> rows;
    std::set<std::tuple<int, int, int>> done;
    {
        std::ifstream in(csv);
        std::string line;
        if (std::getline(in, line) && line != "# " + settings && !line.empty()) {
            std::fprintf(stderr, "%s holds results from different settings:\n  %s\nUse another --dir.\n", csv.c_str(), line.c_str());
            return 1;
        }
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#' || line[0] == 's') continue;
            Row r;
            if (std::sscanf(line.c_str(), "%d,%d,%d,%d,%d,%d,%d,%d", &r.score, &r.kind, &r.pair, &r.a, &r.b, &r.hands, &r.jockey_led,
                            &r.jockey_paid) != 8)
                continue;
            if (std::find(scores.begin(), scores.end(), r.score) == scores.end()) continue;
            if (!done.insert({r.score, r.kind, r.pair}).second) continue;
            rows.push_back(r);
        }
    }
    {
        std::ifstream test(csv);
        if (!test.good()) {
            std::ofstream out(csv);
            out << "# " << settings << "\nscore,kind,pair,seat1_won_a,seat1_won_b,hands,jockey_led,jockey_paid\n";
        }
    }

    std::mutex mu;
    std::ofstream out(csv, std::ios::app);
    const auto t0 = Clock::now();
    const long long per_round = static_cast<long long>(scores.size()) * 2;
    const long long total = per_round * pairs;
    std::atomic<long long> next{0};
    std::atomic<int> new_rows{0};

    const auto write_report = [&](bool final_report) {
        struct S {
            int n = 0;
            double sum = 0, sq = 0;
            int hands = 0, led = 0, paid = 0;
        };
        std::map<std::pair<int, int>, S> st;
        for (const Row& r : rows) {
            S& s = st[{r.score, r.kind}];
            const double d = r.a - r.b;
            ++s.n;
            s.sum += d;
            s.sq += d * d;
            s.hands += r.hands;
            s.led += r.jockey_led;
            s.paid += r.jockey_paid;
        }
        std::ostringstream o;
        o << "# What is being jockey worth?\n\n";
        o << "Same engine on both sides. Every pair of games uses the same deals, so only the jockey seat (or the chip lead) differs.\n\n";
        o << "Settings: " << dets << " samples x " << nodes << " nodes per decision, bidding " << bidding << ", models: " << models_line
          << ", " << threads << " threads.\n\n";
        o << "| score | jockey's chance to win | jockey edge (win points) | win points per chip | jockey worth in chips | jockey led the hand | jockey paid for the lead | pairs |\n"
             "|---|---|---|---|---|---|---|---|\n";
        for (int s : scores) {
            const S& J = st[{s, 0}];
            const S& C = st[{s, 1}];
            if (J.n == 0 || C.n == 0) {
                o << "| " << s << "-" << s << " | | | | | | | " << J.n << " / " << C.n << " |\n";
                continue;
            }
            const double mj = J.sum / J.n, sej = std::sqrt(std::max(0.0, J.sq / J.n - mj * mj) / J.n);
            const double mc = C.sum / C.n, sec = std::sqrt(std::max(0.0, C.sq / C.n - mc * mc) / C.n);
            const int k = std::min(chips, s - 1);
            const double per_chip = mc / (2.0 * k);  // win probability per chip of lead
            // Jockey: P(win) = 0.5 + mj/2. A c-chip lead: P(win) = 0.5 + c * per_chip. Equal when c = mj / (2 per_chip).
            std::string worth = "-";
            if (per_chip > 1e-6) {
                const double x = mj / (2 * per_chip);
                const double se = (k / mc) * std::sqrt(sej * sej + (mj * sec / mc) * (mj * sec / mc));
                worth = fmt("%.1f", x) + " (" + fmt("%.1f", x - 1.96 * se) + " to " + fmt("%.1f", x + 1.96 * se) + ")";
            }
            o << "| " << s << "-" << s << " | " << fmt("%.1f", 100 * (0.5 + mj / 2)) << "% (" << fmt("%.1f", 100 * (0.5 + (mj - 1.96 * sej) / 2))
              << " to " << fmt("%.1f", 100 * (0.5 + (mj + 1.96 * sej) / 2)) << ") | " << fmt("%+.1f", 100 * mj) << " | "
              << fmt("%.2f", 100 * per_chip) << " | " << worth << " | " << fmt("%.0f", 100.0 * J.led / (2.0 * J.n)) << "% | "
              << fmt("%.2f", J.paid / (2.0 * J.n)) << " | " << J.n << " / " << C.n << " |\n";
        }
        const double el = std::chrono::duration<double>(Clock::now() - t0).count();
        o << "\n- **Jockey's chance to win:** starting a hand at that score as jockey, vs 50% if nobody had the edge (95% range in brackets).\n";
        o << "- **Jockey edge:** being jockey minus the opponent being jockey, in percentage points of winning the game.\n";
        o << "- **Win points per chip:** how much one extra chip raises your chance of winning at that score (from " << chips
          << "-chip leads, no jockey).\n";
        o << "- **Jockey worth in chips:** being jockey is like being this many chips ahead.\n";
        o << "- **Jockey led / paid:** how often the jockey won that hand's auction, and what it paid on average.\n";
        o << "\n" << rows.size() << " of " << total << " pairs done. " << (final_report ? "Finished" : "Running") << ", "
          << fmt("%.1f", el / 3600) << " h this session.\n";
        std::ofstream rep(dir + "/REPORT.md");
        rep << o.str();
        std::printf("\n%s", o.str().c_str());
        std::fflush(stdout);
    };

    std::printf("sbworth: scores {");
    for (size_t i = 0; i < scores.size(); ++i) std::printf("%s%d", i ? ", " : "", scores[i]);
    std::printf("}, %d-chip leads, %d pairs of each kind, %d threads, %d x %lld, bidding %s\nmodels: %s\n%zu pairs already done. Folder: %s\n",
                chips, pairs, threads, dets, nodes, bidding.c_str(), models_line.c_str(), rows.size(), dir.c_str());
    std::fflush(stdout);

    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t)
        ts.emplace_back([&, t] {
            std::mt19937_64 rng(seed * 1000003 + static_cast<uint64_t>(t) * 7919 + 29);
            for (;;) {
                const long long k = next++;
                if (k >= total) return;
                const int idx = static_cast<int>(k % per_round);
                const int pair = static_cast<int>(k / per_round);
                const int s = scores[idx / 2], kind = idx % 2;
                {
                    std::lock_guard<std::mutex> lk(mu);
                    if (done.count({s, kind, pair})) continue;
                }
                SearchParams p;
                p.determinizations = dets;
                p.nodes_per_det = nodes;
                if (bidding != "learned") p.bid_model = nullptr;
                const SearchParams players[2] = {p, p};
                const uint64_t deal_seed = seed * 0x9E3779B97F4A7C15ULL + static_cast<uint64_t>(s) * 1000003ULL +
                                           static_cast<uint64_t>(pair) * 2654435761ULL + 7;
                Row row;
                row.score = s;
                row.kind = kind;
                row.pair = pair;
                if (kind == 0) {
                    const GameResult ga = play_from(deal_seed, s, s, 0, players, rng);
                    const GameResult gb = play_from(deal_seed, s, s, 1, players, rng);
                    row.a = ga.winner == 0;
                    row.b = gb.winner == 0;
                    row.hands = ga.hands + gb.hands;
                    row.jockey_led = (ga.first_leader == 0) + (gb.first_leader == 1);
                    row.jockey_paid = (ga.first_leader == 0 ? ga.first_bid_paid : 0) + (gb.first_leader == 1 ? gb.first_bid_paid : 0);
                } else {
                    const int c = std::min(chips, s - 1);
                    const GameResult ga = play_from(deal_seed, s, s - c, -1, players, rng);
                    const GameResult gb = play_from(deal_seed, s - c, s, -1, players, rng);
                    row.a = ga.winner == 0;
                    row.b = gb.winner == 0;
                    row.hands = ga.hands + gb.hands;
                }
                std::lock_guard<std::mutex> lk(mu);
                rows.push_back(row);
                done.insert({s, kind, pair});
                out << row.score << ',' << row.kind << ',' << row.pair << ',' << row.a << ',' << row.b << ',' << row.hands << ','
                    << row.jockey_led << ',' << row.jockey_paid << '\n';
                out.flush();
                if (++new_rows % 100 == 0) write_report(false);
            }
        });
    for (auto& th : ts) th.join();
    write_report(true);
}
