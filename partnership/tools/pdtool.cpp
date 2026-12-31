// Batch tools: strength tests on mirrored deals, self-play data for the match equity table.
//   pdtool vs <greedy|random|engine> <deals> <samples> <nodes> <threads> [seed]
//   pdtool gendata <hands> <samples> <nodes> <threads> <out.txt> [seed]
//   pdtool embed <in.txt> <out.cpp>
//   pdtool met <rules preset>
//   pdtool ab <deals> <samples> <nodes> <threads> [seed]   equity vs points objective, full matches
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core.h"
#include "met.h"
#include "search.h"
#include "view.h"

using namespace pd;

enum Policy { ENGINE, GREEDY, RANDOM, ENGINE_EQ };

static void deal(Rng& r, Mask h[4]) {
  int o[28];
  for (int i = 0; i < 28; i++) o[i] = i;
  for (int i = 27; i > 0; i--) { int j = (int)r.below(i + 1); std::swap(o[i], o[j]); }
  for (int s = 0; s < 4; s++) { h[s] = 0; for (int k = 0; k < 7; k++) h[s] |= 1u << o[s * 7 + k]; }
}

struct HandOut { Outcome o; int starter; };

static HandOut play_hand(const Mask hands[4], int starter, bool f66, const Policy pol[4], const Rules& r, const Met& met,
                         const MatchCtx& mc, SearchParams sp, uint64_t seed) {
  Pos p;
  for (int s = 0; s < 4; s++) p.hand[s] = hands[s];
  p.turn = (uint8_t)starter; p.starter = (int8_t)starter; p.force66 = f66;
  View v[4];
  for (int s = 0; s < 4; s++) v[s].start(s, hands[s], starter, f66);
  Rng rng(seed);
  for (int ply = 0; ply < 200; ply++) {
    Outcome o = outcome(p, r);
    if (o.over) return {o, starter};
    Move mv[MAXMOVES];
    int n = gen_moves(p, mv);
    Move m;
    if (n == 0) m = Move{};
    else if (n == 1) m = mv[0];
    else {
      Policy q = pol[p.turn];
      if (q == RANDOM) m = mv[rng.below(n)];
      else if (q == GREEDY) {
        int bi = 0, bs = -1;
        for (int i = 0; i < n; i++) {
          int s = TB.pip[mv[i].tile] * 2 + (is_double(mv[i].tile) ? 1 : 0);
          if (s > bs) { bs = s; bi = i; }
        }
        m = mv[bi];
      } else {
        SearchParams x = sp;
        x.obj = q == ENGINE_EQ ? Objective::Equity : Objective::Points;
        x.seed = seed + ply * 977;
        Analysis A = analyze(v[p.turn], r, met, mc, x);
        m = A.moves[0].m;
      }
    }
    for (int s = 0; s < 4; s++) v[s].observe(m);
    apply(p, m);
  }
  return {Outcome{}, starter};
}

template <class F>
static void run_parallel(int n, int threads, F f) {
  std::atomic<int> next{0};
  std::vector<std::thread> ts;
  for (int t = 0; t < threads; t++)
    ts.emplace_back([&] {
      for (;;) {
        int i = next.fetch_add(1);
        if (i >= n) break;
        f(i);
      }
    });
  for (auto& t : ts) t.join();
}

int main(int argc, char** argv) {
  if (argc < 2) { std::printf("see header for usage\n"); return 1; }
  std::string cmd = argv[1];
  Rules rules;
  Met met;
  met.build_default(rules);

  if (cmd == "vs" && argc >= 7) {
    std::string opp = argv[2];
    int deals = std::atoi(argv[3]);
    SearchParams sp;
    sp.samples = std::atoi(argv[4]); sp.nodes = std::atoll(argv[5]); sp.threads = 1;
    int threads = std::atoi(argv[6]);
    uint64_t seed = argc > 7 ? std::strtoull(argv[7], nullptr, 10) : 1;
    Policy op = opp == "greedy" ? GREEDY : opp == "random" ? RANDOM : ENGINE;
    std::vector<double> diff(deals);
    std::vector<int> wins(deals);
    double t0 = now_ms();
    run_parallel(deals, threads, [&](int d) {
      Rng r(seed * 7777 + d);
      Mask h[4];
      deal(r, h);
      int st = d & 3;
      double tot = 0;
      int w = 0;
      for (int side = 0; side < 2; side++) {
        // engine on team `eng`
        int eng = side;
        Policy pol[4];
        for (int s = 0; s < 4; s++) pol[s] = (s & 1) == eng ? ENGINE : op;
        MatchCtx mc;
        HandOut ho = play_hand(h, st, false, pol, rules, met, mc, sp, seed * 31 + d * 2 + side);
        double pts = ho.o.winner == eng ? ho.o.points : ho.o.winner < 0 ? 0 : -ho.o.points;
        tot += pts;
        w += ho.o.winner == eng ? 1 : ho.o.winner < 0 ? 0 : -1;
      }
      diff[d] = tot / 2;
      wins[d] = w;
    });
    double m = 0, s2 = 0;
    int ww = 0;
    for (int d = 0; d < deals; d++) { m += diff[d]; s2 += diff[d] * diff[d]; ww += wins[d]; }
    m /= deals;
    double se = std::sqrt((s2 / deals - m * m) / (deals - 1));
    std::printf("engine vs %s: %d mirrored deal pairs, engine nets %+.2f points per hand (se %.2f); hand wins minus losses %+d; %.0f s\n",
                opp.c_str(), deals, m, se, ww, (now_ms() - t0) / 1000);
    return 0;
  }

  if (cmd == "gendata" && argc >= 7) {
    int hands = std::atoi(argv[2]);
    SearchParams sp;
    sp.samples = std::atoi(argv[3]); sp.nodes = std::atoll(argv[4]); sp.threads = 1;
    int threads = std::atoi(argv[5]);
    std::string out = argv[6];
    uint64_t seed = argc > 7 ? std::strtoull(argv[7], nullptr, 10) : 1;
    std::ofstream f(out, std::ios::app);
    std::mutex mu;
    std::atomic<int> done{0};
    double t0 = now_ms();
    run_parallel(hands, threads, [&](int i) {
      Rng r(seed * 1000003 + i);
      Mask h[4];
      deal(r, h);
      int st = i & 3;
      Policy pol[4] = {ENGINE, ENGINE, ENGINE, ENGINE};
      MatchCtx mc;
      HandOut ho = play_hand(h, st, false, pol, rules, met, mc, sp, seed * 17 + i);
      const Outcome& o = ho.o;
      int stt = st & 1;
      std::lock_guard<std::mutex> g(mu);
      f << o.pips[stt] << ' ' << o.pips[1 - stt] << ' ' << (int)o.blocked << ' '
        << (int)(o.domino >= 0 && (o.domino & 1) == stt) << ' ' << (int)(o.blocked && (o.last & 1) == stt) << '\n';
      int d = ++done;
      if (d % 200 == 0) {
        std::printf("%d hands, %.1f s\n", d, (now_ms() - t0) / 1000);
        std::fflush(stdout);
      }
    });
    return 0;
  }

  if (cmd == "embed" && argc >= 4) {
    std::ifstream f(argv[2]);
    std::vector<HandRec> recs;
    int a, b, bl, so, sl;
    while (f >> a >> b >> bl >> so >> sl) recs.push_back(make_rec(a, b, bl, so, sl));
    std::ofstream o(argv[3]);
    o << "// Self-play hand outcomes used to build the match equity table (generated by tools/pdtool gendata).\n";
    o << "// " << recs.size() << " hands, free lead, engine in all four seats.\n";
    o << "#include \"met.h\"\nnamespace pd {\nstatic const HandRec kRecs[] = {";
    for (size_t i = 0; i < recs.size(); i++) {
      if (i % 12 == 0) o << "\n ";
      o << ' ' << recs[i] << 'u' << ',';
    }
    o << "\n};\nconst std::vector<HandRec>& default_hand_records() {\n"
         "  static const std::vector<HandRec> v(kRecs, kRecs + sizeof(kRecs) / sizeof(kRecs[0]));\n  return v;\n}\n}  // namespace pd\n";
    std::printf("embedded %zu records\n", recs.size());
    return 0;
  }

  if (cmd == "met") {
    if (argc > 2) rules_preset(argv[2], rules);
    met.build_default(rules);
    std::printf("preset %s: %d records, mean points per hand %.2f, no-score hands %.3f\n", rules.preset.c_str(), met.nrec,
                met.mean_abs, met.pT);
    double ps = 0, po = 0;
    for (int k = 0; k <= MAXPTS; k++) { ps += met.pS[k]; po += met.pO[k]; }
    std::printf("starting team wins the hand %.3f, other team %.3f\n", ps, po);
    int pts[] = {0, 20, 40, 60, 80, 90};
    std::printf("P(Team 1 wins match), Team 1 to start next hand. rows Team 1 score, cols Team 2 score\n      ");
    for (int b : pts) std::printf("%7d", b);
    std::printf("\n");
    for (int a : pts) {
      std::printf("%5d ", a);
      for (int b : pts) std::printf("%7.3f", met.eq(a * rules.target / 100, b * rules.target / 100, 0));
      std::printf("\n");
    }
    return 0;
  }

  if (cmd == "ab" && argc >= 6) {
    // Full matches: equity objective (team A) vs points objective (team B), each deal sequence played twice with teams swapped.
    int matches = std::atoi(argv[2]);
    SearchParams sp;
    sp.samples = std::atoi(argv[3]); sp.nodes = std::atoll(argv[4]); sp.threads = 1;
    int threads = std::atoi(argv[5]);
    uint64_t seed = argc > 6 ? std::strtoull(argv[6], nullptr, 10) : 1;
    std::vector<int> res(matches);
    std::atomic<int> done{0};
    double t0 = now_ms();
    run_parallel(matches, threads, [&](int mi) {
      int score = 0;
      for (int side = 0; side < 2; side++) {
        Rng r(seed * 99991 + mi);
        int sc[2] = {0, 0};
        int starter = -1;
        Policy pol[4];
        for (int s = 0; s < 4; s++) pol[s] = (s & 1) == side ? ENGINE_EQ : ENGINE;
        for (int hand = 0; hand < 60 && sc[0] < rules.target && sc[1] < rules.target; hand++) {
          Mask h[4];
          deal(r, h);
          bool f66 = hand == 0;
          if (f66) for (int s = 0; s < 4; s++) if (h[s] & (1u << T66)) starter = s;
          MatchCtx mc; mc.score[0] = sc[0]; mc.score[1] = sc[1];
          HandOut ho = play_hand(h, starter, f66, pol, rules, met, mc, sp, seed * 7 + mi * 131 + hand);
          if (ho.o.winner >= 0) sc[ho.o.winner] += ho.o.points;
          starter = (starter + 1) & 3;
        }
        score += sc[side] >= rules.target ? 1 : -1;
      }
      res[mi] = score;
      int d = ++done;
      if (d % 20 == 0) { std::printf("%d match pairs, %.0f s\n", d, (now_ms() - t0) / 1000); std::fflush(stdout); }
    });
    int net = 0, split = 0;
    for (int x : res) { net += x; split += x == 0; }
    std::printf("equity vs points: %d match pairs, equity net %+d matches (%d pairs split)\n", matches, net / 2, split);
    return 0;
  }
  std::printf("bad command\n");
  return 1;
}
