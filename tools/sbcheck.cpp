// sbcheck: two checks of the equity engine that need no full head-to-head sweep.
//
//   sbcheck rollout  [--states 30-30-n,10-10-me,...] [--games 2000] [--engine equity|chips]
//                    [--dets 32] [--nodes 20000] [--models DIR] [--bidding learned|calibrated]
//                    [--dir check-rollout] [--threads N] [--hours 0] [--seed 1]
//   sbcheck disagree [--games 1000] [--rollouts 8] [--dets 32] [--nodes 20000]
//                    [--cont equity|chips] [--cont-dets D] [--cont-nodes N] [--models DIR]
//                    [--bidding learned|calibrated] [--dir check-disagree] [--threads N]
//                    [--hours 0] [--seed 1]
//
// rollout: does the match equity table give the right win chances? Plays full games from
//   chosen states (my pool - opponent's pool - jockey, jockey = me, opp or n for nobody) with
//   the same engine on both sides, and compares how often "me" wins with the table. Each
//   state's games come in pairs on the same deals with seats swapped.
//
// disagree: when do the chip engine and the equity engine choose differently, and which
//   choice is better? Plays games (equity engine against chip engine, seats alternating).
//   At every decision with more than one legal action, both engines choose. Where they
//   differ, each choice is played out to the end of the hand --rollouts times from the true
//   position (real opponent hand, boneyard reshuffled; both choices get the same reshuffles
//   and seeds) by the --cont engine on both sides, and scored by game equity at the end of
//   the hand (match equity table, or 1/0 if the game ended). Also reports the chips each
//   choice nets over the rest of the hand.
//
// Both modes write results.csv (resumable: run the same command again to continue) and
// REPORT.md in --dir. Stop any time.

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
#include <vector>

#include "../src/met.h"
#include "../src/search.h"

namespace fs = std::filesystem;
using namespace sb;
using Clock = std::chrono::steady_clock;

namespace {

std::string fmt(const char* f, double x) {
    char b[64];
    std::snprintf(b, sizeof b, f, x);
    return b;
}

uint64_t mix(uint64_t x) {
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

Action decide(const Table& t, const SearchParams& base, uint64_t seed) {
    SearchParams p = base;
    p.seed = seed;
    return choose_action(t.v[t.g.to_move()], p);
}

SearchParams make_params(int dets, long long nodes, bool equity, bool learned) {
    SearchParams p;
    p.determinizations = dets;
    p.nodes_per_det = nodes;
    p.equity = equity;
    if (!learned) p.bid_model = nullptr;
    return p;
}

// Writes the settings line on a new results file; refuses a file from other settings.
bool open_results(const std::string& csv, const std::string& settings, const std::string& header) {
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

// ---------------------------------------------------------------- rollout

struct State {
    std::string name;
    int me = 30, opp = 30, jockey = 2;  // jockey: 0 me, 1 opponent, 2 nobody
};

bool parse_state(const std::string& s, State& out) {
    int a, b;
    char j[16];
    if (std::sscanf(s.c_str(), "%d-%d-%15s", &a, &b, j) != 3 || a < 1 || b < 1 || a > 30 || b > 30) return false;
    const std::string js = j;
    out.name = s;
    out.me = a;
    out.opp = b;
    out.jockey = js == "me" ? 0 : js == "opp" ? 1 : js == "n" ? 2 : -1;
    return out.jockey >= 0;
}

int run_rollout(std::map<std::string, std::string>& a) {
    const auto get = [&](const char* k, const std::string& d) { return a.count(k) ? a[k] : d; };
    std::vector<State> states;
    {
        std::stringstream ss(get("states",
                                 "30-30-me,30-30-n,20-20-me,20-20-n,10-10-me,10-10-n,5-5-me,5-5-n,3-3-me,3-3-n,"
                                 "25-15-n,20-10-n,15-5-n,10-5-n,15-10-me,10-15-me,5-10-me"));
        for (std::string t; std::getline(ss, t, ',');) {
            if (t.empty()) continue;
            State s;
            if (!parse_state(t, s)) {
                std::fprintf(stderr, "bad state %s (use my pool-their pool-jockey, jockey me, opp or n: 10-12-me)\n", t.c_str());
                return 1;
            }
            states.push_back(s);
        }
    }
    const int games = std::max(2, std::atoi(get("games", "2000").c_str())) / 2 * 2;
    const int pairs = games / 2;
    const bool equity = get("engine", "equity") != "chips";
    const int dets = std::atoi(get("dets", "32").c_str());
    const long long nodes = std::atoll(get("nodes", "20000").c_str());
    const bool learned = get("bidding", "learned") == "learned";
    const std::string models_dir = get("models", "");
    const std::string dir = get("dir", "check-rollout");
    const double hours = std::atof(get("hours", "0").c_str());
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::max(1, std::atoi(get("threads", std::to_string(std::max(1, hw - 1))).c_str()));
    const uint64_t seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);

    const std::string models_line = models_dir.empty() ? "none (untrained)" : load_models_from(models_dir);
    fs::create_directories(dir);
    const std::string csv = dir + "/results.csv";
    const std::string settings = std::string("rollout, engine ") + (equity ? "equity" : "chips") + ", " + std::to_string(dets) + "x" +
                                 std::to_string(nodes) + ", bidding " + (learned ? "learned" : "calibrated") + ", models " +
                                 models_line + ", seed " + std::to_string(seed);
    if (!open_results(csv, settings, "state,pair,me_wins,hands")) return 1;

    // Per state: pairs done, wins for "me" (0..2 per pair), sum of squares of pair scores.
    struct St {
        int pairs = 0, wins = 0, hands = 0;
        double sq = 0;
    };
    std::map<std::string, St> st;
    std::set<std::pair<std::string, int>> done;
    {
        std::ifstream in(csv);
        for (std::string line; std::getline(in, line);) {
            if (line.empty() || line[0] == '#' || line[0] == 's') continue;
            std::stringstream ls(line);
            std::string name;
            std::getline(ls, name, ',');
            int pair = 0, w = 0, h = 0;
            if (std::sscanf(line.c_str() + name.size() + 1, "%d,%d,%d", &pair, &w, &h) != 3) continue;
            if (!done.insert({name, pair}).second) continue;
            St& s = st[name];
            ++s.pairs;
            s.wins += w;
            s.hands += h;
            s.sq += (w / 2.0) * (w / 2.0);
        }
    }

    std::mutex mu;
    std::ofstream out(csv, std::ios::app);
    const auto t0 = Clock::now();
    const auto deadline = hours > 0 ? t0 + std::chrono::seconds(static_cast<long long>(hours * 3600)) : Clock::time_point::max();
    const long long total = static_cast<long long>(states.size()) * pairs;
    std::atomic<long long> next{0};
    int new_rows = 0;
    const char* jn[] = {"me", "opponent", "nobody"};

    const auto report = [&](bool fin) {
        std::ostringstream o;
        o << "# Match equity table: rollouts\n\n"
          << "Full games played from each state with the " << (equity ? "equity" : "chip") << " engine on both sides ("
          << dets << " samples x " << nodes << " nodes, bidding " << (learned ? "learned" : "calibrated") << ", models: " << models_line
          << "). Games come in pairs on the same deals with seats swapped. \"Actual\" is how often the side with the first pool "
             "won; \"table\" is what the match equity table says. A 95% range that excludes the table means the table misprices "
             "that state for this engine.\n\n"
          << "| state (me-opp) | jockey | games | actual win % | 95% range | table win % | actual - table | hands per game |\n"
          << "|---|---|---|---|---|---|---|---|\n";
        long long done_pairs = 0;
        for (const State& s : states) {
            const St& x = st[s.name];
            done_pairs += x.pairs;
            const double table = 100 * met_win(s.me, s.opp, s.jockey);
            if (x.pairs == 0) {
                o << "| " << s.me << "-" << s.opp << " | " << jn[s.jockey] << " | 0 | | | " << fmt("%.1f", table) << " | | |\n";
                continue;
            }
            const double m = x.wins / (2.0 * x.pairs);
            const double se = std::sqrt(std::max(0.0, x.sq / x.pairs - m * m) / x.pairs);
            o << "| " << s.me << "-" << s.opp << " | " << jn[s.jockey] << " | " << 2 * x.pairs << " | " << fmt("%.1f", 100 * m) << " | "
              << fmt("%.1f", 100 * (m - 1.96 * se)) << " to " << fmt("%.1f", 100 * (m + 1.96 * se)) << " | " << fmt("%.1f", table)
              << " | " << fmt("%+.1f", 100 * m - table) << " | " << fmt("%.1f", x.hands / (2.0 * x.pairs)) << " |\n";
        }
        const double el = std::chrono::duration<double>(Clock::now() - t0).count();
        o << "\n" << done_pairs << " of " << total << " pairs done. " << (fin ? "Finished" : "Running") << ", " << fmt("%.1f", el / 3600)
          << " h this session.\n";
        std::ofstream(dir + "/REPORT.md") << o.str();
        std::printf("\n%s", o.str().c_str());
        std::fflush(stdout);
    };

    std::printf("sbcheck rollout: %zu states, %d games each, %s engine, %d threads, %d x %lld\nmodels: %s\nFolder: %s\n",
                states.size(), games, equity ? "equity" : "chip", threads, dets, nodes, models_line.c_str(), dir.c_str());
    std::fflush(stdout);
    const SearchParams P = make_params(dets, nodes, equity, learned);
    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t)
        ts.emplace_back([&, t] {
            std::mt19937_64 rng(seed * 1000003 + static_cast<uint64_t>(t) * 7919 + 29);
            for (;;) {
                if (Clock::now() >= deadline) return;
                const long long k = next++;
                if (k >= total) return;
                // Interleave states so every state fills in evenly.
                const State& s = states[static_cast<size_t>(k % static_cast<long long>(states.size()))];
                const int pair = static_cast<int>(k / static_cast<long long>(states.size()));
                {
                    std::lock_guard<std::mutex> lk(mu);
                    if (done.count({s.name, pair})) continue;
                }
                const uint64_t deal_seed = mix(seed * 0x51ED27ull + std::hash<std::string>{}(s.name) * 31 + static_cast<uint64_t>(pair));
                int wins = 0, hands = 0;
                for (int swap = 0; swap < 2; ++swap) {
                    // swap 0: "me" is seat 0; swap 1: "me" is seat 1.
                    const int me = swap;
                    const int jseat = s.jockey == 2 ? -1 : s.jockey == 0 ? me : 1 - me;
                    std::mt19937_64 deal_rng(deal_seed);
                    Table tb;
                    tb.start(deal_rng, me == 0 ? s.me : s.opp, me == 0 ? s.opp : s.me, jseat);
                    int h = 1;
                    for (int guard = 0; guard < 20000 && tb.g.phase() != Phase::GameOver; ++guard) {
                        if (tb.g.phase() == Phase::HandOver) {
                            tb.next_hand(deal_rng);
                            ++h;
                            continue;
                        }
                        tb.act(decide(tb, P, rng()));
                    }
                    wins += tb.g.winner() == me;
                    hands += h;
                }
                std::lock_guard<std::mutex> lk(mu);
                done.insert({s.name, pair});
                St& x = st[s.name];
                ++x.pairs;
                x.wins += wins;
                x.hands += hands;
                x.sq += (wins / 2.0) * (wins / 2.0);
                out << s.name << ',' << pair << ',' << wins << ',' << hands << '\n';
                out.flush();
                if (++new_rows % std::max<int>(50, static_cast<int>(states.size()) * 5) == 0) report(false);
            }
        });
    for (auto& th : ts) th.join();
    report(true);
    return 0;
}

// ---------------------------------------------------------------- disagree

struct Disagreement {
    int game = 0, hand = 0;
    bool bid = false;
    int pool_me = 0, pool_opp = 0, jockey = 2;  // mover's view; jockey 0 mover, 1 opponent, 2 nobody
    std::string eq_action, chip_action;
    double eq_edge = 0, chip_edge = 0;    // equity points, mean over rollouts
    double eq_chips = 0, chip_chips = 0;  // chips netted over the rest of the hand
};

struct GameCount {
    int game = 0, play = 0, bid = 0, play_dis = 0, bid_dis = 0;
};

int run_disagree(std::map<std::string, std::string>& a) {
    const auto get = [&](const char* k, const std::string& d) { return a.count(k) ? a[k] : d; };
    const int games = std::max(1, std::atoi(get("games", "1000").c_str()));
    const int K = std::max(1, std::atoi(get("rollouts", "8").c_str()));
    const int dets = std::atoi(get("dets", "32").c_str());
    const long long nodes = std::atoll(get("nodes", "20000").c_str());
    const bool cont_equity = get("cont", "equity") != "chips";
    const int cdets = std::atoi(get("cont-dets", std::to_string(dets)).c_str());
    const long long cnodes = std::atoll(get("cont-nodes", std::to_string(nodes)).c_str());
    const bool learned = get("bidding", "learned") == "learned";
    const std::string models_dir = get("models", "");
    const std::string dir = get("dir", "check-disagree");
    const double hours = std::atof(get("hours", "0").c_str());
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::max(1, std::atoi(get("threads", std::to_string(std::max(1, hw - 1))).c_str()));
    const uint64_t seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);

    const std::string models_line = models_dir.empty() ? "none (untrained)" : load_models_from(models_dir);
    fs::create_directories(dir);
    const std::string csv = dir + "/results.csv", gcsv = dir + "/games.csv";
    const std::string settings = "disagree, " + std::to_string(dets) + "x" + std::to_string(nodes) + ", " + std::to_string(K) +
                                 " rollouts by the " + (cont_equity ? "equity" : "chip") + " engine at " + std::to_string(cdets) + "x" +
                                 std::to_string(cnodes) + ", bidding " + (learned ? "learned" : "calibrated") + ", models " +
                                 models_line + ", seed " + std::to_string(seed);
    if (!open_results(csv, settings,
                      "game,hand,phase,pool_me,pool_opp,jockey,eq_action,chip_action,eq_edge,chip_edge,eq_chips,chip_chips") ||
        !open_results(gcsv, settings, "game,play_decisions,bid_decisions,play_disagree,bid_disagree"))
        return 1;

    // Resume: a game counts once its games.csv line exists; its disagreement rows are kept.
    std::map<int, GameCount> gdone;
    std::vector<Disagreement> rows;
    {
        std::ifstream in(gcsv);
        for (std::string line; std::getline(in, line);) {
            GameCount c;
            if (line.empty() || line[0] == '#' || line[0] == 'g') continue;
            if (std::sscanf(line.c_str(), "%d,%d,%d,%d,%d", &c.game, &c.play, &c.bid, &c.play_dis, &c.bid_dis) == 5) gdone[c.game] = c;
        }
        std::ifstream rin(csv);
        std::set<std::pair<int, std::string>> seen;
        for (std::string line; std::getline(rin, line);) {
            if (line.empty() || line[0] == '#' || line[0] == 'g') continue;
            std::vector<std::string> f;
            std::stringstream ls(line);
            for (std::string x; std::getline(ls, x, ',');) f.push_back(x);
            if (f.size() != 12) continue;
            Disagreement d;
            d.game = std::atoi(f[0].c_str());
            if (!gdone.count(d.game) || !seen.insert({d.game, line}).second) continue;
            d.hand = std::atoi(f[1].c_str());
            d.bid = f[2] == "bid";
            d.pool_me = std::atoi(f[3].c_str());
            d.pool_opp = std::atoi(f[4].c_str());
            d.jockey = std::atoi(f[5].c_str());
            d.eq_action = f[6];
            d.chip_action = f[7];
            d.eq_edge = std::atof(f[8].c_str());
            d.chip_edge = std::atof(f[9].c_str());
            d.eq_chips = std::atof(f[10].c_str());
            d.chip_chips = std::atof(f[11].c_str());
            rows.push_back(d);
        }
    }

    std::mutex mu;
    std::ofstream out(csv, std::ios::app), gout(gcsv, std::ios::app);
    const auto t0 = Clock::now();
    const auto deadline = hours > 0 ? t0 + std::chrono::seconds(static_cast<long long>(hours * 3600)) : Clock::time_point::max();
    std::atomic<int> next{0};

    const auto report = [&](bool fin) {
        long long play = 0, bid = 0, pdis = 0, bdis = 0;
        for (auto& [g, c] : gdone) {
            play += c.play;
            bid += c.bid;
            pdis += c.play_dis;
            bdis += c.bid_dis;
        }
        const double ng = std::max<size_t>(1, gdone.size());
        // Gain = equity choice minus chip choice; clustered by game.
        struct Agg {
            int n = 0;
            double edge = 0, chips = 0;
            std::map<int, std::pair<double, int>> by_game;
            void add(const Disagreement& d) {
                const double x = d.eq_edge - d.chip_edge;
                ++n;
                edge += x;
                chips += d.eq_chips - d.chip_chips;
                auto& c = by_game[d.game];
                c.first += x;
                ++c.second;
            }
            double mean() const { return n ? edge / n : 0; }
            double se() const {
                if (!n) return 0;
                double v = 0;
                for (auto& [g, c] : by_game) {
                    const double r = c.first - mean() * c.second;
                    v += r * r;
                }
                return std::sqrt(v) / n;
            }
        } all, pl, bd, stage[3];
        for (const Disagreement& d : rows) {
            all.add(d);
            (d.bid ? bd : pl).add(d);
            const int lo = std::min(d.pool_me, d.pool_opp);
            stage[lo >= 20 ? 0 : lo >= 10 ? 1 : 2].add(d);
        }
        const auto line = [&](const std::string& label, const Agg& x) {
            if (!x.n) return "| " + label + " | 0 | | | | |\n";
            const double m = x.mean(), se = x.se();
            return "| " + label + " | " + std::to_string(x.n) + " | " + fmt("%+.2f", m) + " | " + fmt("%+.2f", m - 1.96 * se) + " to " +
                   fmt("%+.2f", m + 1.96 * se) + " | " + fmt("%+.2f", x.chips / x.n) + " | " + fmt("%.2f", x.n / ng) + " |\n";
        };
        std::ostringstream o;
        o << "# Equity vs chips: where they disagree\n\n"
          << "Games: equity engine against chip engine (" << dets << " samples x " << nodes << " nodes, bidding "
          << (learned ? "learned" : "calibrated") << ", models: " << models_line << "). At every decision with a choice, both engines "
          << "decide. Where they differ, each choice is played to the end of the hand " << K << " times from the true position "
          << "(real opponent hand, boneyard reshuffled, same reshuffles for both choices) by the "
          << (cont_equity ? "equity" : "chip") << " engine at " << cdets << " x " << cnodes << ", and scored by game equity at the end "
          << "of the hand.\n\n"
          << "**Gain** is the equity choice's game equity minus the chip choice's, in win % points (+1.00 = one more game won in "
             "100). Positive means the equity engine's choice was better. **Chips** is the same difference in chips netted over the "
             "rest of the hand. The hand-end score uses the match equity table, so this check is only as good as the table.\n\n";
        o << "## How often they disagree\n\n| | decisions with a choice | disagreements | rate | per game |\n|---|---|---|---|---|\n"
          << "| play | " << play << " | " << pdis << " | " << fmt("%.1f", 100.0 * pdis / std::max<long long>(1, play)) << "% | "
          << fmt("%.2f", pdis / ng) << " |\n"
          << "| bidding | " << bid << " | " << bdis << " | " << fmt("%.1f", 100.0 * bdis / std::max<long long>(1, bid)) << "% | "
          << fmt("%.2f", bdis / ng) << " |\n\n";
        o << "## Gain per disagreement\n\n| | disagreements | gain (win % points) | 95% range | chips | per game |\n"
          << "|---|---|---|---|---|---|\n"
          << line("all", all) << line("play", pl) << line("bidding", bd) << line("smaller pool 20+", stage[0])
          << line("smaller pool 10-19", stage[1]) << line("smaller pool under 10", stage[2]);
        const double per_game = all.n ? all.mean() * all.n / ng : 0, se_game = all.n ? all.se() * all.n / ng : 0;
        o << "\n**Per game:** about " << fmt("%+.2f", per_game) << " win % points (95% range " << fmt("%+.2f", per_game - 1.96 * se_game)
          << " to " << fmt("%+.2f", per_game + 1.96 * se_game)
          << "): gain per disagreement times disagreements per game. A rough guide to what equity's choices are worth over a "
             "game; it ignores how one choice changes the later ones.\n";
        const double el = std::chrono::duration<double>(Clock::now() - t0).count();
        o << "\n" << gdone.size() << " of " << games << " games done. " << (fin ? "Finished" : "Running") << ", " << fmt("%.1f", el / 3600)
          << " h this session.\n";
        std::ofstream(dir + "/REPORT.md") << o.str();
        std::printf("\n%s", o.str().c_str());
        std::fflush(stdout);
    };

    std::printf("sbcheck disagree: %d games, %d rollouts per choice by the %s engine at %d x %lld, %d threads, decisions at %d x %lld\n"
                "models: %s\n%zu games already done. Folder: %s\n",
                games, K, cont_equity ? "equity" : "chip", cdets, cnodes, threads, dets, nodes, models_line.c_str(), gdone.size(),
                dir.c_str());
    std::fflush(stdout);
    const SearchParams EQ = make_params(dets, nodes, true, learned), CH = make_params(dets, nodes, false, learned);
    const SearchParams CONT = make_params(cdets, cnodes, cont_equity, learned);
    int finished = 0;

    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t)
        ts.emplace_back([&] {
            for (;;) {
                if (Clock::now() >= deadline) return;
                const int gi = next++;
                if (gi >= games) return;
                {
                    std::lock_guard<std::mutex> lk(mu);
                    if (gdone.count(gi)) continue;
                }
                std::mt19937_64 rng(mix(seed * 0xD15A6ull + static_cast<uint64_t>(gi)));
                std::mt19937_64 deal_rng(mix(seed * 0xDEA1ull + static_cast<uint64_t>(gi)));
                const int eq_seat = gi % 2;  // seats alternate between games
                Table tb;
                tb.start(deal_rng);
                GameCount gc;
                gc.game = gi;
                std::vector<Disagreement> found;
                int hand = 1;
                for (int guard = 0; guard < 20000 && tb.g.phase() != Phase::GameOver; ++guard) {
                    if (Clock::now() >= deadline) return;  // unfinished games are not recorded
                    if (tb.g.phase() == Phase::HandOver) {
                        tb.next_hand(deal_rng);
                        ++hand;
                        continue;
                    }
                    const int w = tb.g.to_move();
                    const bool bid = tb.g.phase() == Phase::Bidding;
                    const uint64_t s = rng();
                    if (tb.g.legal_actions().size() < 2) {
                        tb.act(tb.g.legal_actions().front());
                        continue;
                    }
                    const Action ae = decide(tb, EQ, s), ac = decide(tb, CH, s);
                    (bid ? gc.bid : gc.play)++;
                    if (!(ae == ac)) {
                        (bid ? gc.bid_dis : gc.play_dis)++;
                        Disagreement d;
                        d.game = gi;
                        d.hand = hand;
                        d.bid = bid;
                        d.pool_me = tb.g.pool(w);
                        d.pool_opp = tb.g.pool(1 - w);
                        d.jockey = tb.g.jockey() < 0 ? 2 : tb.g.jockey() == w ? 0 : 1;
                        d.eq_action = to_string(ae);
                        d.chip_action = to_string(ac);
                        double edge[2] = {0, 0}, chips[2] = {0, 0};
                        for (int k = 0; k < K; ++k) {
                            const uint64_t rs = rng();
                            for (int c = 0; c < 2; ++c) {
                                std::mt19937_64 r2(rs);
                                Table t2 = tb;
                                t2.g.shuffle_boneyard(r2);
                                t2.act(c == 0 ? ae : ac);
                                for (int g2 = 0; g2 < 2000 && t2.in_hand(); ++g2) t2.act(decide(t2, CONT, r2()));
                                edge[c] += 100.0 * game_edge_after(t2.g, w);
                                chips[c] += (tb.g.pool(1 - w) - t2.g.pool(1 - w)) - (tb.g.pool(w) - t2.g.pool(w));
                            }
                        }
                        d.eq_edge = edge[0] / K;
                        d.chip_edge = edge[1] / K;
                        d.eq_chips = chips[0] / K;
                        d.chip_chips = chips[1] / K;
                        found.push_back(d);
                    }
                    tb.act(w == eq_seat ? ae : ac);
                }
                std::lock_guard<std::mutex> lk(mu);
                for (const Disagreement& d : found) {
                    rows.push_back(d);
                    out << d.game << ',' << d.hand << ',' << (d.bid ? "bid" : "play") << ',' << d.pool_me << ',' << d.pool_opp << ','
                        << d.jockey << ',' << d.eq_action << ',' << d.chip_action << ',' << fmt("%.4f", d.eq_edge) << ','
                        << fmt("%.4f", d.chip_edge) << ',' << fmt("%.4f", d.eq_chips) << ',' << fmt("%.4f", d.chip_chips) << '\n';
                }
                out.flush();
                gdone[gi] = gc;
                gout << gc.game << ',' << gc.play << ',' << gc.bid << ',' << gc.play_dis << ',' << gc.bid_dis << '\n';
                gout.flush();
                if (++finished % 10 == 0) report(false);
            }
        });
    for (auto& th : ts) th.join();
    report(true);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || (std::string(argv[1]) != "rollout" && std::string(argv[1]) != "disagree")) {
        std::fprintf(stderr, "usage: sbcheck rollout|disagree [--option value ...] (see the top of tools/sbcheck.cpp)\n");
        return 1;
    }
    std::map<std::string, std::string> a;
    for (int i = 2; i + 1 < argc; i += 2) {
        std::string k = argv[i];
        if (k.rfind("--", 0) == 0) k = k.substr(2);
        a[k] = argv[i + 1];
    }
    return std::string(argv[1]) == "rollout" ? run_rollout(a) : run_disagree(a);
}
