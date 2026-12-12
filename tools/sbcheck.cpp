// sbcheck: two checks of the equity engine that need no full head-to-head sweep.
//
//   sbcheck rollout  [--states 30-30-n,10-10-me,...] [--games 2000] [--engine equity|chips]
//                    [--dets 32] [--nodes 20000] [--models DIR] [--bidding learned|calibrated]
//                    [--dir check-rollout] [--threads N] [--hours 0] [--seed 1] [--met FILE]
//   sbcheck disagree [--games 1000] [--rollouts 8] [--dets 32] [--nodes 20000]
//                    [--cont equity|chips] [--cont-dets D] [--cont-nodes N] [--models DIR]
//                    [--bidding learned|calibrated] [--dir check-disagree] [--threads N]
//                    [--hours 0] [--seed 1] [--met FILE]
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
//   sbcheck post     [--deals 50000] [--pools 30-30,10-10,5-5,3-3,2-2] [--engine equity|chips] [--dets 64]
//                    [--nodes 20000] [--models DIR] [--met FILE] [--dir check-post] [--threads N]
//                    [--hours 0] [--seed 1]
//
// post: what is holding the post (leading the hand) worth, and for which hands? Plays every
//   deal twice, once with each player holding the post (the other passes, so nothing is paid),
//   same tiles and boneyard both times, the same engine on both sides. Reports the swing in
//   chips for the hand and in game equity at its end (which counts who is jockey next), overall
//   and by the hand's doubles, best post tile, longest suit and total pips (at the first score).
//   Before each deal both players' engines also estimate the post's worth; comparing that with
//   what it was actually worth gives the right bidding correction at each score.
//   results.csv keeps both hands of every deal for later fitting.
//
//   sbcheck bids     [--deals 30] [--pools 1,2,3,4,5,6,8,10,12] [--big 20,30] [--engine equity|chips]
//                    [--dets 32] [--nodes 20000] [--cont-dets 8] [--cont-nodes 3000] [--models DIR]
//                    [--met FILE] [--dir check-bids] [--threads N] [--seed 1] [--resume 1]
//
// bids: the bid audit. Does the engine ever make a bid that an alternative clearly beats? Run it
//   before any table build or sweep: a few minutes, because it only looks late in the game, where
//   a price is a large share of a pool and games end in a hand or two. For every pair of pools
//   from --pools, and each of those against each pool in --big, with either side as jockey, it
//   deals --deals hands and lets the engine bid at full strength (--dets x --nodes). At every
//   bidding decision it also tries the nearest other actions (accept instead of raising, raise
//   instead of accepting, open lower, open higher, pass) and plays each one out to the END OF
//   THE GAME, same deal and same later deals. The play-outs use a quicker engine on both sides
//   (--cont-dets x --cont-nodes): they only have to be the same for both actions. It knows
//   nothing about how the engine values a bid, so it catches a blunder whatever its cause. The
//   report says PASS or FAIL and lists the worst cases. Every run starts from nothing, so the
//   result always belongs to the build that ran it (--resume 1 carries on a stopped run).
//
// --met FILE uses that match equity table (from sbtable) for play and for the comparison.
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
#include <tuple>
#include <vector>

#include "../src/met.h"
#include "../src/search.h"
#include "playtable.h"

namespace fs = std::filesystem;
using namespace sb;
using Clock = std::chrono::steady_clock;
using namespace sb::tools;

namespace {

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

    const std::string models_line = (models_dir.empty() ? "none (untrained)" : load_models_from(models_dir)) + load_met_arg(a);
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
            const char* f = x.pairs >= 10000 ? "%.2f" : "%.1f";  // long runs are read to the hundredth
            const char* fd = x.pairs >= 10000 ? "%+.2f" : "%+.1f";
            o << "| " << s.me << "-" << s.opp << " | " << jn[s.jockey] << " | " << 2 * x.pairs << " | " << fmt(f, 100 * m) << " | "
              << fmt(f, 100 * (m - 1.96 * se)) << " to " << fmt(f, 100 * (m + 1.96 * se)) << " | " << fmt(f, table)
              << " | " << fmt(fd, 100 * m - table) << " | " << fmt("%.1f", x.hands / (2.0 * x.pairs)) << " |\n";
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

    const std::string models_line = (models_dir.empty() ? "none (untrained)" : load_models_from(models_dir)) + load_met_arg(a);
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


// ---------------------------------------------------------------- post

// What a hand's features are, for grouping.
struct HandFeat {
    int doubles = 0, best_post = 0, longest = 0, pips = 0;
};

HandFeat features(TileMask m) {
    HandFeat f;
    for (int t = 0; t < kNumTiles; ++t)
        if (m & tile_bit(t)) {
            f.doubles += is_double(t);
            f.pips += tile_pips(t);
            const int lead = is_double(t) ? 2 * tile_hi(t) : tile_pips(t);
            if (lead > 0 && lead % 5 == 0) f.best_post = std::max(f.best_post, lead);
        }
    for (int pip = 0; pip < kNumPips; ++pip) f.longest = std::max(f.longest, tile_count(m & kSuit[pip]));
    return f;
}

int run_post(std::map<std::string, std::string>& a) {
    const auto get = [&](const char* k, const std::string& d) { return a.count(k) ? a[k] : d; };
    const int deals = std::max(1, std::atoi(get("deals", "50000").c_str()));
    std::vector<std::pair<int, int>> pools;
    {
        std::stringstream ss(get("pools", "30-30,10-10,5-5,3-3,2-2"));
        for (std::string t; std::getline(ss, t, ',');) {
            int x, y;
            if (std::sscanf(t.c_str(), "%d-%d", &x, &y) == 2 && x >= 1 && y >= 1 && x <= 30 && y <= 30) pools.push_back({x, y});
        }
        if (pools.empty()) {
            std::fprintf(stderr, "bad --pools (use 30-30,10-10,...)\n");
            return 1;
        }
    }
    const int np = static_cast<int>(pools.size());
    const bool equity = get("engine", "equity") != "chips";
    const int dets = std::atoi(get("dets", "64").c_str());
    const long long nodes = std::atoll(get("nodes", "20000").c_str());
    const bool learned = get("bidding", "learned") == "learned";
    const std::string models_dir = get("models", "");
    const std::string dir = get("dir", "check-post");
    const double hours = std::atof(get("hours", "0").c_str());
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::max(1, std::atoi(get("threads", std::to_string(std::max(1, hw - 1))).c_str()));
    const uint64_t seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);
    const std::string models_line = (models_dir.empty() ? "none (untrained)" : load_models_from(models_dir)) + load_met_arg(a);
    fs::create_directories(dir);
    const std::string csv = dir + "/results.csv";
    std::string pools_s;
    for (auto [x, y] : pools) pools_s += (pools_s.empty() ? "" : ",") + std::to_string(x) + "-" + std::to_string(y);
    const std::string settings = "post, pools " + pools_s + ", engine " + (equity ? "equity" : "chips") + ", " + std::to_string(dets) + "x" +
                                 std::to_string(nodes) + ", bidding " + (learned ? "learned" : "calibrated") + ", models " + models_line +
                                 ", seed " + std::to_string(seed);
    if (!open_results(csv, settings,
                      "deal,pool1,pool2,hand1,hand2,net1_if_1_posts,net1_if_2_posts,out_if_1_posts,out_if_2_posts,edge1_if_1_posts,"
                      "edge1_if_2_posts,est1_raw,est2_raw,est1_used,est2_used"))
        return 1;

    struct Deal {
        int deal = 0, pool[2] = {30, 30};
        TileMask h[2] = {0, 0};
        int net[2] = {0, 0};      // seat 1's chips for the hand when seat s posts (s = 0, 1)
        int out[2] = {-1, -1};    // who went out (seat; -1 block, -2 game over) when seat s posts
        double edge[2] = {0, 0};  // seat 1's game equity at the end of the hand, 100 x edge
        double est_raw[2] = {0, 0}, est_used[2] = {0, 0};  // each seat's own estimate of the post, before the hand
    };
    std::vector<Deal> rows;
    std::set<int> done;
    {
        std::ifstream in(csv);
        for (std::string line; std::getline(in, line);) {
            if (line.empty() || line[0] == '#' || line[0] == 'd') continue;
            Deal d;
            unsigned h0, h1;
            if (std::sscanf(line.c_str(), "%d,%d,%d,%x,%x,%d,%d,%d,%d,%lf,%lf,%lf,%lf,%lf,%lf", &d.deal, &d.pool[0], &d.pool[1], &h0, &h1,
                            &d.net[0], &d.net[1], &d.out[0], &d.out[1], &d.edge[0], &d.edge[1], &d.est_raw[0], &d.est_raw[1],
                            &d.est_used[0], &d.est_used[1]) != 15)
                continue;
            d.h[0] = h0;
            d.h[1] = h1;
            if (done.insert(d.deal).second) rows.push_back(d);
        }
    }

    std::mutex mu;
    std::ofstream out(csv, std::ios::app);
    const auto t0 = Clock::now();
    const auto deadline = hours > 0 ? t0 + std::chrono::seconds(static_cast<long long>(hours * 3600)) : Clock::time_point::max();
    std::atomic<int> next{0};
    int fresh = 0;

    const auto report = [&](bool fin) {
        // Every deal counts for both hands. From each side: what I net when I hold the post, what
        // I net when the opponent does, and the swing between the two (the post's value to me
        // for this hand). In equity, the same at the end of the hand (this counts who is jockey
        // next). Equity is the measure that the bidding calibration is checked against.
        struct Agg {
            double n = 0, mine = 0, theirs = 0, sw = 0, sw2 = 0, eq = 0, eq2 = 0, out_mine = 0, out_theirs = 0;
            double raw = 0, used = 0, rr = 0, re = 0;  // estimates, for calibration: sums of raw, used, raw^2, raw*actual
            void add(double m, double t, double e, bool om, bool ot, double r, double u) {
                ++n;
                mine += m;
                theirs += t;
                sw += m - t;
                sw2 += (m - t) * (m - t);
                eq += e;
                eq2 += e * e;
                out_mine += om;
                out_theirs += ot;
                raw += r;
                used += u;
                rr += r * r;
                re += r * e;
            }
            std::string row(const std::string& label) const {
                if (n == 0) return "| " + label + " | 0 | | | | | | |\n";
                const double s = sw / n, se = std::sqrt(std::max(0.0, sw2 / n - s * s) / n);
                const double e = eq / n, ee = std::sqrt(std::max(0.0, eq2 / n - e * e) / n);
                return "| " + label + " | " + std::to_string(static_cast<long long>(n)) + " | " + fmt("%+.2f", mine / n) + " | " +
                       fmt("%+.2f", theirs / n) + " | **" + fmt("%.2f", s) + "** ± " + fmt("%.2f", 1.96 * se) + " | " + fmt("%.1f", e) +
                       " ± " + fmt("%.1f", 1.96 * ee) + " | " + fmt("%.0f%%", 100 * out_mine / n) + " / " +
                       fmt("%.0f%%", 100 * out_theirs / n) + " |\n";
            }
        };
        std::vector<Agg> by_pool(np), cal_bins(np * 6);
        Agg all, by_dbl[5], by_post[3], by_long[5], by_pips[4], combo[3][3];
        const double edges[] = {-1e9, 5, 10, 20, 30, 45, 1e9};
        for (const Deal& d : rows) {
            int pi = 0;
            while (pi < np && !(pools[pi].first == d.pool[0] && pools[pi].second == d.pool[1])) ++pi;
            if (pi == np) continue;
            for (int me = 0; me < 2; ++me) {
                const int sgn = me == 0 ? 1 : -1;
                const double mine = sgn * d.net[me], theirs = sgn * d.net[1 - me];
                const double e = sgn * (d.edge[me] - d.edge[1 - me]);
                const bool om = d.out[me] == me, ot = d.out[1 - me] == me;
                const double r = d.est_raw[me], u = d.est_used[me];
                by_pool[pi].add(mine, theirs, e, om, ot, r, u);
                int b = 0;
                while (b + 1 < 6 && r >= edges[b + 1]) ++b;
                cal_bins[pi * 6 + b].add(mine, theirs, e, om, ot, r, u);
                if (pi != 0) continue;  // hand features: the first pools only
                const HandFeat f = features(d.h[me]);
                all.add(mine, theirs, e, om, ot, r, u);
                by_dbl[std::min(f.doubles, 4)].add(mine, theirs, e, om, ot, r, u);
                by_post[f.best_post == 10 ? 2 : f.best_post == 5 ? 1 : 0].add(mine, theirs, e, om, ot, r, u);
                by_long[std::clamp(f.longest - 2, 0, 4)].add(mine, theirs, e, om, ot, r, u);
                by_pips[f.pips < 35 ? 0 : f.pips < 42 ? 1 : f.pips < 49 ? 2 : 3].add(mine, theirs, e, om, ot, r, u);
                combo[std::min(f.doubles, 2)][f.best_post == 10 ? 2 : f.best_post == 5 ? 1 : 0].add(mine, theirs, e, om, ot, r, u);
            }
        }
        const std::string head =
            "hands | I net when I post | I net when they post | **post worth (chips)** | post worth (win % points) | I go out: I post / they post "
            "|\n|---|---|---|---|---|---|---|\n";
        std::ostringstream o;
        o << "# What the post is worth\n\n"
          << "Each deal is played twice from the same score, once with each player holding the post (the other passes, so nothing is "
             "paid for it), by the "
          << (equity ? "equity" : "chip") << " engine on both sides (" << dets << " samples x " << nodes << " nodes, models: " << models_line
          << "). Same tiles and same boneyard both times. Every deal counts for both players' hands.\n\n"
          << "**Post worth** is what I net with the post minus what I net without it, for this hand only. In win % points it is the same "
             "difference in game equity at the end of the hand, so it also counts who is jockey next. Ranges are 95%.\n\n";
        o << "## Bidding calibration: the engine's estimate vs what the post was actually worth\n\n"
          << "Before the hand, each player's engine estimates the post's worth to it (in win % points). **Raw** is the search's own "
             "estimate; **used** is after the correction bidding applies now. The **right factor** is what raw should be multiplied by "
             "to match the actual value on average (least squares, through zero). The **fit** is the best straight line "
             "actual = a + b x raw: b below 1 means the raw estimate spreads hands too far apart, and a carries the part of the "
             "post's worth every hand gets at that score.\n\n"
          << "| score | hands | actual post worth (win % points) | raw estimate | used estimate | right factor | fit: a + b x raw |\n"
             "|---|---|---|---|---|---|---|\n";
        for (int pi = 0; pi < np; ++pi) {
            const Agg& x = by_pool[pi];
            const std::string sc = std::to_string(pools[pi].first) + "-" + std::to_string(pools[pi].second);
            if (!x.n) {
                o << "| " << sc << " | 0 | | | | | |\n";
                continue;
            }
            const double mr = x.raw / x.n, me = x.eq / x.n, var = x.rr / x.n - mr * mr, cov = x.re / x.n - mr * me;
            const double b = var > 1e-9 ? cov / var : 0, a0 = me - b * mr;
            const double e = x.eq / x.n, ee = std::sqrt(std::max(0.0, x.eq2 / x.n - e * e) / x.n);
            o << "| " << sc << " | " << static_cast<long long>(x.n) << " | " << fmt("%.1f", e) << " ± " << fmt("%.1f", 1.96 * ee) << " | "
              << fmt("%.1f", x.raw / x.n) << " | " << fmt("%.1f", x.used / x.n) << " | " << (x.rr > 0 ? fmt("%.2f", x.re / x.rr) : "") << " | "
              << fmt("%.1f", a0) << " + " << fmt("%.2f", b) << " x raw |\n";
        }
        o << "\n### By the raw estimate (actual worth when the engine expected this much)\n\n| score | under 5 | 5-10 | 10-20 | 20-30 | 30-45 | "
             "45+ |\n|---|---|---|---|---|---|---|\n";
        for (int pi = 0; pi < np; ++pi) {
            o << "| " << pools[pi].first << "-" << pools[pi].second << " |";
            for (int b = 0; b < 6; ++b) {
                const Agg& x = cal_bins[pi * 6 + b];
                o << " " << (x.n >= 20 ? fmt("%.0f", x.eq / x.n) + " vs " + fmt("%.0f", x.raw / x.n) + " (" + std::to_string(static_cast<long long>(x.n)) + ")" : std::string("")) << " |";
            }
            o << "\n";
        }
        o << "\nEach cell: actual vs raw estimate, in win % points (hands).\n";
        o << "\n## Hand features at " << pools[0].first << "-" << pools[0].second << "\n\n| | " << head << all.row("all");
        o << "\n### By doubles in my hand\n\n| doubles | " << head;
        for (int k = 0; k < 5; ++k) o << by_dbl[k].row(k < 4 ? std::to_string(k) : "4+");
        o << "\n### By my best post tile (what it scores on the post)\n\n| best post tile | " << head << by_post[2].row("10 ([5-5] or [6-4])")
          << by_post[1].row("5 ([5-0], [4-1] or [3-2])") << by_post[0].row("none");
        o << "\n### By my longest suit (tiles sharing one number)\n\n| longest suit | " << head;
        for (int k = 0; k < 5; ++k) o << by_long[k].row(k < 4 ? std::to_string(k + 2) : "6+");
        o << "\n### By total pips in my hand\n\n| pips | " << head << by_pips[0].row("under 35") << by_pips[1].row("35 to 41")
          << by_pips[2].row("42 to 48") << by_pips[3].row("49+");
        o << "\n### Doubles and best post tile together (post worth in chips, hands)\n\n| doubles | 10 | 5 | none |\n|---|---|---|---|\n";
        for (int dd = 0; dd < 3; ++dd) {
            o << "| " << (dd < 2 ? std::to_string(dd) : "2+") << " |";
            for (int pp = 2; pp >= 0; --pp) {
                const Agg& x = combo[dd][pp];
                o << " " << (x.n ? fmt("%.2f", x.sw / x.n) + " (" + std::to_string(static_cast<long long>(x.n)) + ")" : std::string("")) << " |";
            }
            o << "\n";
        }
        const double el = std::chrono::duration<double>(Clock::now() - t0).count();
        o << "\n" << rows.size() << " of " << deals << " deals done (" << 2 * rows.size() << " hands played). " << (fin ? "Finished" : "Running")
          << ", " << fmt("%.1f", el / 3600) << " h this session.\n";
        std::ofstream(dir + "/REPORT.md") << o.str();
        std::printf("\n%s", o.str().c_str());
        std::fflush(stdout);
    };

    std::printf("sbcheck post: %d deals over scores %s, %s engine, %d threads, %d x %lld\nmodels: %s\n%zu deals already done. Folder: %s\n", deals,
                pools_s.c_str(), equity ? "equity" : "chip", threads, dets, nodes, models_line.c_str(), rows.size(), dir.c_str());
    std::fflush(stdout);
    const SearchParams P = make_params(dets, nodes, equity, learned);
    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t)
        ts.emplace_back([&] {
            for (;;) {
                if (Clock::now() >= deadline) return;
                const int k = next++;
                if (k >= deals) return;
                {
                    std::lock_guard<std::mutex> lk(mu);
                    if (done.count(k)) continue;
                }
                const uint64_t deal_seed = mix(seed * 0x9057ull + static_cast<uint64_t>(k));
                Deal d;
                d.deal = k;
                d.pool[0] = pools[k % np].first;
                d.pool[1] = pools[k % np].second;
                // Each player's own estimate of the post, from its view before any bid.
                {
                    std::mt19937_64 deal_rng(deal_seed);
                    Table tb;
                    tb.start(deal_rng, d.pool[0], d.pool[1], 0);
                    for (int q = 0; q < 2; ++q) {
                        SearchParams sp = P;
                        sp.seed = mix(deal_seed + 101 + q);
                        const BidEval be = analyze_bid(tb.v[q], sp);
                        d.est_raw[q] = be.raw_lead_value;
                        d.est_used[q] = be.lead_value;
                    }
                }
                for (int s = 0; s < 2; ++s) {
                    // Seat s holds the post: make it jockey and have the other side pass.
                    std::mt19937_64 deal_rng(deal_seed);
                    std::mt19937_64 rng(mix(deal_seed + 17));  // same search seeds both times
                    Table tb;
                    tb.start(deal_rng, d.pool[0], d.pool[1], s);
                    if (s == 0) {
                        d.h[0] = tb.g.hand(0);
                        d.h[1] = tb.g.hand(1);
                    }
                    tb.act(Action::make_bid(0));
                    for (int g2 = 0; g2 < 2000 && tb.in_hand(); ++g2) {
                        if (Clock::now() >= deadline) return;
                        tb.act(decide(tb, P, rng()));
                    }
                    d.net[s] = (d.pool[1] - tb.g.pool(1)) - (d.pool[0] - tb.g.pool(0));
                    d.out[s] = tb.g.phase() == Phase::GameOver ? -2 : tb.g.last_hand_end() == HandEnd::Domino ? tb.g.jockey() : -1;
                    d.edge[s] = 100.0 * game_edge_after(tb.g, 0);
                }
                std::lock_guard<std::mutex> lk(mu);
                done.insert(k);
                rows.push_back(d);
                char hx[2][16];
                std::snprintf(hx[0], sizeof hx[0], "%x", static_cast<unsigned>(d.h[0]));
                std::snprintf(hx[1], sizeof hx[1], "%x", static_cast<unsigned>(d.h[1]));
                out << d.deal << ',' << d.pool[0] << ',' << d.pool[1] << ',' << hx[0] << ',' << hx[1] << ',' << d.net[0] << ',' << d.net[1] << ','
                    << d.out[0] << ',' << d.out[1] << ',' << fmt("%.3f", d.edge[0]) << ',' << fmt("%.3f", d.edge[1]) << ','
                    << fmt("%.3f", d.est_raw[0]) << ',' << fmt("%.3f", d.est_raw[1]) << ',' << fmt("%.3f", d.est_used[0]) << ','
                    << fmt("%.3f", d.est_used[1]) << '\n';
                out.flush();
                if (++fresh % 500 == 0) report(false);
            }
        });
    for (auto& th : ts) th.join();
    report(true);
    return 0;
}
// ---------------------------------------------------------------- bids

int run_bids(std::map<std::string, std::string>& a) {
    const auto get = [&](const char* k, const std::string& d) { return a.count(k) ? a[k] : d; };
    const int deals = std::max(1, std::atoi(get("deals", "30").c_str()));
    const bool equity = get("engine", "equity") != "chips";
    const int dets = std::atoi(get("dets", "32").c_str());
    const long long nodes = std::atoll(get("nodes", "20000").c_str());
    const int cdets = std::atoi(get("cont-dets", "8").c_str());
    const long long cnodes = std::atoll(get("cont-nodes", "3000").c_str());
    const std::string models_dir = get("models", "");
    const std::string dir = get("dir", "check-bids");
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::max(1, std::atoi(get("threads", std::to_string(std::max(1, hw - 1))).c_str()));
    const uint64_t seed = std::strtoull(get("seed", "1").c_str(), nullptr, 10);
    const auto list = [&](const char* k, const char* d) {
        std::vector<int> out;
        std::stringstream ss(get(k, d));
        for (std::string x; std::getline(ss, x, ',');)
            if (const int v = std::atoi(x.c_str()); v >= 1 && v <= 30) out.push_back(v);
        return out;
    };
    const std::vector<int> pools = list("pools", "1,2,3,4,5,6,8,10,12"), big = list("big", "20,30");
    // Every pair of the late-game pools (once: a-b with seat 0 jockey is b-a with seat 1 jockey),
    // and each of them against the big pools, either seat as jockey.
    struct BState {
        int p0, p1, jockey;
    };
    std::vector<BState> states;
    for (size_t i = 0; i < pools.size(); ++i) {
        for (size_t j = i; j < pools.size(); ++j) {
            states.push_back({pools[i], pools[j], 0});
            if (j != i) states.push_back({pools[i], pools[j], 1});
        }
        for (int b : big)
            for (int j = 0; j < 2; ++j) states.push_back({pools[i], b, j});
    }

    const std::string models_line = (models_dir.empty() ? "none (untrained)" : load_models_from(models_dir)) + load_met_arg(a);
    fs::create_directories(dir);
    const std::string csv = dir + "/results.csv", dcsv = dir + "/done.csv";
    const std::string settings = std::string("bids, engine ") + (equity ? "equity" : "chips") + ", " + std::to_string(dets) + "x" +
                                 std::to_string(nodes) + ", play-outs at " + std::to_string(cdets) + "x" + std::to_string(cnodes) +
                                 ", models " + models_line + ", seed " + std::to_string(seed);
    // A gate must test the build in front of it: start from nothing unless told to carry on.
    if (get("resume", "0") != "1") {
        std::ofstream(csv, std::ios::trunc);
        std::ofstream(dcsv, std::ios::trunc);
    }
    if (!open_results(csv, settings, "my_pool,opp_pool,role,faced_bid,chosen,alternative,what,chosen_won,alt_won") ||
        !open_results(dcsv, settings, "state,deal"))
        return 1;
    const SearchParams P = make_params(dets, nodes, equity, true), PC = make_params(cdets, cnodes, equity, true);

    struct Row {
        int my_pool, opp_pool;
        std::string role, what;
        int cw, aw;
    };
    std::vector<Row> rows;
    std::set<std::pair<int, int>> done;
    {
        std::ifstream in(dcsv);
        for (std::string line; std::getline(in, line);) {
            int s, d;
            if (std::sscanf(line.c_str(), "%d,%d", &s, &d) == 2) done.insert({s, d});
        }
        std::ifstream rin(csv);
        for (std::string line; std::getline(rin, line);) {
            if (line.empty() || line[0] == '#' || line[0] == 'm') continue;
            std::vector<std::string> f;
            std::stringstream ls(line);
            for (std::string x; std::getline(ls, x, ',');) f.push_back(x);
            if (f.size() != 9) continue;
            rows.push_back({std::atoi(f[0].c_str()), std::atoi(f[1].c_str()), f[2], f[6], std::atoi(f[7].c_str()), std::atoi(f[8].c_str())});
        }
    }

    const auto bid_name = [](const Action& x) { return x.kind == Action::Accept ? std::string("accept") : "bid " + std::to_string(x.bid); };
    // Play one action, then the rest of the game with the quicker engine on both sides. Returns the winner.
    const auto finish = [&](Table t, std::mt19937_64 deal_rng, const Action& first, uint64_t s0) {
        t.act(first);
        for (int guard = 0; guard < 200000 && t.g.phase() != Phase::GameOver; ++guard) {
            if (t.g.phase() == Phase::HandOver) {
                t.next_hand(deal_rng);
                continue;
            }
            t.act(decide(t, PC, mix(++s0)));
        }
        return t.g.phase() == Phase::GameOver ? t.g.winner() : -1;
    };

    std::mutex mu;
    std::ofstream out(csv, std::ios::app), dout(dcsv, std::ios::app);
    const long long total = static_cast<long long>(states.size()) * deals;
    std::atomic<long long> next{0};
    std::atomic<long long> finished{static_cast<long long>(done.size())};
    const auto t0 = Clock::now();
    std::printf("sbcheck bids: %zu scores x %d deals, %s engine, %d threads, %d x %lld\nmodels: %s\n%zu deals already done. Folder: %s\n",
                states.size(), deals, equity ? "equity" : "chip", threads, dets, nodes, models_line.c_str(), done.size(), dir.c_str());
    std::fflush(stdout);

    const auto write_report = [&](bool final) {
        // Groups: the mover's pool, the other pool, the mover's role, what was tried instead.
        struct G {
            long long n = 0, cw = 0, aw = 0;
            double sq = 0;
        };
        std::map<std::tuple<int, int, std::string, std::string>, G> by_state;
        std::map<std::pair<std::string, std::string>, G> pooled;
        std::map<std::tuple<int, std::string, std::string>, G> by_pool;
        for (const Row& r : rows) {
            for (G* g : {&by_state[{r.my_pool, r.opp_pool, r.role, r.what}], &pooled[{r.role, r.what}], &by_pool[{r.my_pool, r.role, r.what}]}) {
                ++g->n;
                g->cw += r.cw;
                g->aw += r.aw;
                g->sq += (r.aw - r.cw) * (r.aw - r.cw);
            }
        }
        const auto diff = [](const G& g) { return g.n ? static_cast<double>(g.aw - g.cw) / g.n : 0.0; };
        const auto se = [&](const G& g) {
            if (g.n < 2) return 1.0;
            const double m = diff(g);
            return std::sqrt(std::max(1e-9, g.sq / g.n - m * m) / g.n);
        };
        struct Flag {
            double z, d;
            std::string text;
        };
        // The more scores are tested, the more of them cross any fixed line by luck. The line for one
        // score is set so that about half a score in the whole run would cross it by luck (never below 2.5).
        long long cells = 0;
        for (const auto& [k, g] : by_state) cells += g.n >= 12;
        const auto upper_z = [](double p) {  // z with one-sided tail p
            double lo = 0, hi = 8;
            for (int i = 0; i < 60; ++i) {
                const double m = (lo + hi) / 2;
                (0.5 * std::erfc(m / std::sqrt(2.0)) > p ? lo : hi) = m;
            }
            return (lo + hi) / 2;
        };
        const double zline = std::max(2.5, upper_z(0.5 / static_cast<double>(std::max(1LL, cells))));
        long long watch = 0;
        std::vector<Flag> all, bad;
        for (const auto& [k, g] : by_state) {
            const double d = diff(g), z = d / std::max(se(g), 0.5 / g.n);
            char b[300];
            std::snprintf(b, sizeof b, "| %d-%d | %s | %s | %lld | %.0f | %.0f | %+.0f | %.1f |", std::get<0>(k), std::get<1>(k), std::get<2>(k).c_str(),
                          std::get<3>(k).c_str(), g.n, 100.0 * g.cw / g.n, 100.0 * g.aw / g.n, 100 * d, z);
            all.push_back({z, d, b});
            if (g.n >= 12 && z >= 2.5) ++watch;
            if (g.n >= 12 && d >= 0.10 && z >= zline) bad.push_back({z, d, b});
        }
        // The mover's chips, over every opponent pool: enough decisions to see a leak of a few points.
        std::vector<Flag> pall, plbad;
        for (const auto& [k, g] : by_pool) {
            const double d = diff(g), z = d / std::max(se(g), 0.5 / g.n);
            char b[300];
            std::snprintf(b, sizeof b, "| %d | %s | %s | %lld | %.1f | %.1f | %+.1f | %.1f | %.1f |", std::get<0>(k), std::get<1>(k).c_str(),
                          std::get<2>(k).c_str(), g.n, 100.0 * g.cw / g.n, 100.0 * g.aw / g.n, 100 * d, 100 * se(g), z);
            pall.push_back({z, d, b});
            if (g.n >= 100 && d >= 0.03 && z >= 3.5) plbad.push_back({z, d, b});
        }
        std::vector<Flag> pbad;
        std::string ptable;
        for (const auto& [k, g] : pooled) {
            const double d = diff(g), z = d / std::max(se(g), 0.5 / g.n);
            char b[300];
            std::snprintf(b, sizeof b, "| %s | %s | %lld | %.1f | %.1f | %+.1f | %.1f |", k.first.c_str(), k.second.c_str(), g.n, 100.0 * g.cw / g.n,
                          100.0 * g.aw / g.n, 100 * d, 100 * se(g));
            ptable += std::string(b) + "\n";
            if (g.n >= 100 && d >= 0.02 && z >= 3.0) pbad.push_back({z, d, b});
        }
        std::sort(all.begin(), all.end(), [](const Flag& x, const Flag& y) { return x.z > y.z; });
        std::sort(bad.begin(), bad.end(), [](const Flag& x, const Flag& y) { return x.z > y.z; });
        std::ofstream o(dir + "/REPORT.md");
        o << "# Bid audit\n\n";
        const bool ok = bad.empty() && pbad.empty() && plbad.empty();
        o << (ok ? "**PASS**" : "**FAIL**") << (final ? "" : " (so far, still running)") << ": "
          << bad.size() << " score(s) where another bid clearly beats the engine's, " << plbad.size()
          << " chip count(s) where a kind of decision loses, " << pbad.size() << " kind(s) of decision that lose overall.\n\n";
        o << "Settings: " << settings << ". " << finished.load() << " of " << total << " deals, " << rows.size() << " comparisons.\n\n";
        o << "At every bidding decision the engine's action and the nearest other actions are each played out to the end of the game "
             "by a quicker engine on both sides, on the same deals. Win % is for the player making the decision. A score fails when the other "
             "action wins at least 10 points more over at least 12 decisions and the gap is ";
        {
            char zb[200];
            std::snprintf(zb, sizeof zb, "%.1f standard errors or more (the line rises with the number of scores tested, %lld here, so that luck alone "
                          "puts about half a score over it in a whole run)", zline, cells);
            o << zb;
        }
        o << "; a kind of decision at one chip count fails when it loses 3 points or more over at least 100 decisions at 3.5 standard errors; a kind of "
             "decision fails when it loses 2 points or more over all scores at 3 standard errors.\n\n";
        {
            char wb[200];
            std::snprintf(wb, sizeof wb, "Scores at 2.5 standard errors or more: %lld. Luck alone gives about %.1f.\n\n", watch, 0.0062 * static_cast<double>(cells));
            o << wb;
        }
        const char* head = "| score (mover-other) | mover is | tried instead | decisions | engine's bid wins % | other wins % | other - engine | z |\n|---|---|---|---|---|---|---|---|\n";
        if (!bad.empty()) {
            o << "## Failing scores\n\n" << head;
            for (const Flag& f : bad) o << f.text << "\n";
            o << "\n";
        }
        if (!pbad.empty()) {
            o << "## Failing kinds of decision\n\n| mover is | tried instead | decisions | engine's bid wins % | other wins % | other - engine | se |\n|---|---|---|---|---|---|---|\n";
            for (const Flag& f : pbad) o << f.text << "\n";
            o << "\n";
        }
        const char* phead = "| mover's chips | mover is | tried instead | decisions | engine's bid wins % | other wins % | other - engine | se | z |\n|---|---|---|---|---|---|---|---|---|\n";
        if (!plbad.empty()) {
            std::sort(plbad.begin(), plbad.end(), [](const Flag& x, const Flag& y) { return x.z > y.z; });
            o << "## Failing chip counts\n\n" << phead;
            for (const Flag& f : plbad) o << f.text << "\n";
            o << "\n";
        }
        o << "## All scores together\n\n| mover is | tried instead | decisions | engine's bid wins % | other wins % | other - engine | se |\n|---|---|---|---|---|---|---|\n"
          << ptable << "\nA negative difference means the engine's bid was the better one.\n\n";
        o << "## Closest calls by score (the 15 where the other action did best)\n\n" << head;
        for (size_t i = 0; i < all.size() && i < 15; ++i) o << all[i].text << "\n";
        o << "\n## By the mover's chips (every opponent pool together)\n\n" << phead;
        for (const Flag& f : pall) o << f.text << "\n";
        o << "\nEvery comparison: `results.csv`.\n";
        return ok;
    };

    std::vector<std::thread> ts;
    for (int t = 0; t < threads; ++t)
        ts.emplace_back([&] {
            for (;;) {
                const long long k = next++;
                if (k >= total) return;
                const int si = static_cast<int>(k % static_cast<long long>(states.size()));
                const int di = static_cast<int>(k / static_cast<long long>(states.size()));
                {
                    std::lock_guard<std::mutex> lk(mu);
                    if (done.count({si, di})) continue;
                }
                const BState& st = states[static_cast<size_t>(si)];
                const uint64_t deal_seed = mix(seed * 0xB1D5ull + static_cast<uint64_t>(si) * 1000003ull + static_cast<uint64_t>(di));
                std::mt19937_64 deal_rng(deal_seed);
                Table tb;
                tb.start(deal_rng, st.p0, st.p1, st.jockey);
                std::vector<std::string> lines;
                std::vector<Row> mine;
                uint64_t ks = mix(deal_seed ^ 0xA0D17ull);
                for (int node = 0; node < 64 && tb.g.phase() == Phase::Bidding; ++node) {
                    const int w = tb.g.to_move();
                    const View& v = tb.v[w];
                    const Action chosen = decide(tb, P, mix(ks + static_cast<uint64_t>(node)));
                    const auto can = [&](int b) {
                        const int c = v.bid_cost(w, b);
                        return b <= v.max_bid(w) && !(c > 0 && c >= v.pool(w));
                    };
                    std::vector<std::pair<Action, std::string>> alts;
                    if (v.high_bidder() < 0) {
                        const int x = chosen.bid;
                        if (x >= 1) alts.push_back({Action::make_bid(0), "pass instead of opening"});
                        if (x >= 2) alts.push_back({Action::make_bid(x - 1), "open 1 lower"});
                        if (can(x + 1)) alts.push_back({Action::make_bid(x + 1), x == 0 ? "open at 1 instead of passing" : "open 1 higher"});
                    } else if (chosen.kind == Action::Accept) {
                        if (can(v.current_bid() + 1)) alts.push_back({Action::make_bid(v.current_bid() + 1), "raise instead of accepting"});
                    } else {
                        alts.push_back({Action::accept(), "accept instead of raising"});
                    }
                    if (!alts.empty()) {
                        const uint64_t s0 = ks + 1000ull * static_cast<uint64_t>(node + 1);
                        const int wc = finish(tb, deal_rng, chosen, s0);
                        for (const auto& [alt, what] : alts) {
                            const int wa = finish(tb, deal_rng, alt, s0);
                            if (wc < 0 || wa < 0) continue;
                            const std::string role = tb.g.jockey() == w ? "jockey" : "opener";
                            mine.push_back({tb.g.pool(w), tb.g.pool(1 - w), role, what, wc == w, wa == w});
                            lines.push_back(std::to_string(tb.g.pool(w)) + "," + std::to_string(tb.g.pool(1 - w)) + "," + role + "," +
                                            std::to_string(v.high_bidder() < 0 ? -1 : v.current_bid()) + "," + bid_name(chosen) + "," + bid_name(alt) + "," +
                                            what + "," + std::to_string(wc == w) + "," + std::to_string(wa == w));
                        }
                    }
                    tb.act(chosen);
                }
                std::lock_guard<std::mutex> lk(mu);
                for (const auto& l : lines) out << l << '\n';
                out.flush();
                dout << si << ',' << di << '\n';
                dout.flush();
                done.insert({si, di});
                for (const Row& r : mine) rows.push_back(r);
                const long long f = ++finished;
                if (f % 50 == 0 || f == total) {
                    write_report(false);
                    const double mins = std::chrono::duration<double>(Clock::now() - t0).count() / 60;
                    std::printf("%lld of %lld deals (%.1f min)\n", f, total, mins);
                    std::fflush(stdout);
                }
            }
        });
    for (auto& th : ts) th.join();
    const bool pass = write_report(true);
    std::printf("%s. Report: %s/REPORT.md\n", pass ? "PASS" : "FAIL", dir.c_str());
    return pass ? 0 : 2;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode != "rollout" && mode != "disagree" && mode != "post" && mode != "bids") {
        std::fprintf(stderr, "usage: sbcheck rollout|disagree|post|bids [--option value ...] (see the top of tools/sbcheck.cpp)\n");
        return 1;
    }
    std::map<std::string, std::string> a;
    for (int i = 2; i + 1 < argc; i += 2) {
        std::string k = argv[i];
        if (k.rfind("--", 0) == 0) k = k.substr(2);
        a[k] = argv[i + 1];
    }
    return mode == "rollout" ? run_rollout(a) : mode == "disagree" ? run_disagree(a) : mode == "bids" ? run_bids(a) : run_post(a);
}
