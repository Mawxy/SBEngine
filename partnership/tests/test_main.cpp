// Rules, inference, solver and session tests.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "core.h"
#include "met.h"
#include "search.h"
#include "session.h"
#include "view.h"

using namespace pd;

static int fails = 0, checks = 0;
#define CHECK(c)                                                       \
  do {                                                                 \
    checks++;                                                          \
    if (!(c)) { fails++; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } \
  } while (0)

static Mask tiles(std::initializer_list<const char*> l) {
  Mask m = 0;
  for (auto s : l) m |= 1u << parse_tile(s);
  return m;
}

static void deal(Rng& r, Mask h[4]) {
  int o[28];
  for (int i = 0; i < 28; i++) o[i] = i;
  for (int i = 27; i > 0; i--) { int j = (int)r.below(i + 1); std::swap(o[i], o[j]); }
  for (int s = 0; s < 4; s++) { h[s] = 0; for (int k = 0; k < 7; k++) h[s] |= 1u << o[s * 7 + k]; }
}

// Plain minimax, no pruning, no table: the reference for the solver.
static float brute(Pos p, const Rules& r, const ValueMap& vm) {
  Outcome o = outcome(p, r);
  if (o.over) {
    float v0 = vm.v[o.winner + 1][o.points];
    return (p.turn & 1) ? -v0 : v0;
  }
  Move mv[MAXMOVES];
  int n = gen_moves(p, mv);
  if (n == 0) { apply(p, Move{}); return -brute(p, r, vm); }
  float best = -1e9f;
  for (int i = 0; i < n; i++) {
    Pos c = p;
    apply(c, mv[i]);
    float v = -brute(c, r, vm);
    if (v > best) best = v;
  }
  return best;
}

static void test_tables() {
  int tot = 0;
  for (int t = 0; t < NTILE; t++) tot += TB.pip[t];
  CHECK(tot == MAXPTS);
  for (int n = 0; n < 7; n++) CHECK(cnt(TB.suit[n]) == 7);
  CHECK(tile_str(T66) == "6-6");
  CHECK(parse_tile("5-3") == parse_tile("3-5"));
  CHECK(parse_tile("[0:6]") == TB.id[0][6]);
  CHECK(parse_tile("7-1") == -1);
}

static void test_moves_and_outcome() {
  Rules r;
  Pos p;
  p.hand[0] = tiles({"6-6", "1-2"});
  p.force66 = true;
  Move mv[MAXMOVES];
  CHECK(gen_moves(p, mv) == 1 && mv[0].tile == T66);
  // two ends, tile fits both with different results
  p.force66 = false;
  p.endL = 3; p.endR = 5;
  p.hand[0] = tiles({"3-5", "5-5", "0-1"});
  int n = gen_moves(p, mv);
  CHECK(n == 3);  // 3-5 left, 3-5 right, 5-5 right
  std::string e;
  Move m;
  CHECK(!parse_move("3-5", mv, n, m, e));
  CHECK(parse_move("3-5R", mv, n, m, e) && m.side == 1);
  Pos q = p;
  apply(q, m);
  CHECK(q.endL == 3 && q.endR == 3);
  CHECK(parse_move("5-5", mv, n, m, e));
  CHECK(!parse_move("pass", mv, n, m, e));
  // equal ends: one move per tile
  p.endL = p.endR = 5;
  CHECK(gen_moves(p, mv) == 2);

  // domino scoring: losers' tiles only vs all tiles
  Pos d;
  d.endL = 1; d.endR = 2;
  d.hand[0] = 0; d.last = 0;
  d.hand[1] = tiles({"6-6"}); d.hand[2] = tiles({"0-5"}); d.hand[3] = tiles({"1-1", "4-4"});
  Outcome o = outcome(d, r);
  CHECK(o.over && !o.blocked && o.winner == 0 && o.points == 12 + 2 + 8);
  Rules all = r; all.score_all = true;
  CHECK(outcome(d, all).points == 12 + 2 + 8 + 5);

  // blocked: ends 6 and 6, all sixes out
  Pos b;
  b.endL = b.endR = 6;
  b.hand[0] = tiles({"0-1"}); b.hand[1] = tiles({"2-2"}); b.hand[2] = tiles({"0-0"}); b.hand[3] = tiles({"1-1"});
  b.last = 1; b.starter = 0;
  o = outcome(b, r);
  CHECK(o.over && o.blocked && o.winner == 0 && o.points == 6);
  // tie for pips
  b.hand[0] = tiles({"0-3"}); b.hand[2] = tiles({"0-0"}); b.hand[1] = tiles({"1-2"}); b.hand[3] = tiles({"0-0"});
  b.hand[3] = 0; b.hand[1] = tiles({"1-2"});
  b.hand[3] = tiles({"0-1"}) ; b.hand[1] = tiles({"0-2"});  // 3 vs 3
  o = outcome(b, r);
  CHECK(o.blocked && o.winner == -1 && o.points == 0);
  Rules mx; rules_preset("mexican", mx);
  o = outcome(b, mx);
  CHECK(o.winner == 0 && o.points == 3);  // starter's team
  Rules co; rules_preset("colombian", co);
  o = outcome(b, co);
  CHECK(o.winner == 1 && o.points == 3);  // last player (seat 1) blocked it
  // not blocked while someone can play
  b.hand[1] |= tiles({"5-6"});
  CHECK(!outcome(b, r).over);
}

static void test_selfplay_invariants() {
  Rules r;
  Rng rng(99);
  int games = 300, blocks = 0;
  for (int g = 0; g < games; g++) {
    Pos p;
    deal(rng, p.hand);
    bool f66 = g % 3 == 0;
    int st = (int)rng.below(4);
    if (f66) for (int s = 0; s < 4; s++) if (p.hand[s] & (1u << T66)) st = s;
    p.turn = (uint8_t)st; p.starter = (int8_t)st; p.force66 = f66;
    Mask init[4] = {p.hand[0], p.hand[1], p.hand[2], p.hand[3]};
    View v[4];
    for (int s = 0; s < 4; s++) v[s].start(s, init[s], st, f66);
    for (int ply = 0; ply < 200; ply++) {
      Outcome o = outcome(p, r);
      int dom; bool blk;
      bool vo = v[(ply) & 3].over(&dom, &blk);
      CHECK(vo == o.over);
      if (o.over) {
        CHECK(blk == o.blocked);
        blocks += o.blocked;
        int tot = pips(p.hand[0] | p.hand[1] | p.hand[2] | p.hand[3]);
        CHECK(o.pips[0] + o.pips[1] == tot);
        break;
      }
      // every view allows the real hands, and samples are consistent
      for (int s = 0; s < 4; s++) {
        CHECK(v[s].mine == p.hand[s]);
        for (int q = 0; q < 4; q++) {
          if (q == s) continue;
          CHECK((p.hand[q] & ~v[s].allowed(q)) == 0);
          CHECK(v[s].count[q] == cnt(p.hand[q]));
        }
        CHECK(v[s].feasible());
        Pos smp;
        Rng r2(ply * 31 + s);
        bool ok = v[s].sample(r2, smp);
        CHECK(ok);
        if (ok) {
          CHECK(smp.hand[s] == p.hand[s]);
          Mask un = 0;
          for (int q = 0; q < 4; q++) {
            CHECK(cnt(smp.hand[q]) == cnt(p.hand[q]));
            if (q != s) CHECK((smp.hand[q] & ~v[s].allowed(q)) == 0);
            CHECK((un & smp.hand[q]) == 0);
            un |= smp.hand[q];
          }
          CHECK(un == (p.hand[0] | p.hand[1] | p.hand[2] | p.hand[3]));
        }
      }
      Move mv[MAXMOVES];
      int n = gen_moves(p, mv);
      Move m = n ? mv[rng.below(n)] : Move{};
      std::string e;
      for (int s = 0; s < 4; s++) { bool ok = v[s].check(m, e); CHECK(ok); if (!ok) std::printf("  %s\n", e.c_str()); }
      for (int s = 0; s < 4; s++) v[s].observe(m);
      apply(p, m);
    }
  }
  std::printf("self-play invariants: %d games, %d blocked\n", games, blocks);
}

static void test_solver_vs_brute() {
  Rng rng(5);
  int done = 0;
  Met met;
  Rules rules[3];
  rules_preset("pagat", rules[0]);
  rules_preset("colombian", rules[1]);
  rules_preset("fid", rules[2]);
  for (int it = 0; it < 400; it++) {
    const Rules& r = rules[it % 3];
    met.build(r, {});
    Pos p;
    deal(rng, p.hand);
    p.turn = (uint8_t)rng.below(4); p.starter = (int8_t)p.turn;
    int plies = 13 + (int)rng.below(5);
    bool over = false;
    for (int k = 0; k < plies; k++) {
      if (outcome(p, r).over) { over = true; break; }
      Move mv[MAXMOVES];
      int n = gen_moves(p, mv);
      apply(p, n ? mv[rng.below(n)] : Move{});
    }
    if (over || outcome(p, r).over) continue;
    for (int obj = 0; obj < 2; obj++) {
      ValueMap vm;
      MatchCtx mc; mc.score[0] = (int)rng.below(90); mc.score[1] = (int)rng.below(90);
      build_value_map(vm, obj ? Objective::Equity : Objective::Points, r, met, mc, p.starter);
      Solver S(16);
      S.set(&r, &vm);
      bool ex;
      float a = S.solve(p, 50000000, &ex);
      float b = brute(p, r, vm);
      CHECK(ex);
      CHECK(std::abs(a - b) < 1e-4f);
      if (std::abs(a - b) >= 1e-4f) std::printf("  solver %f brute %f\n", a, b);
    }
    done++;
  }
  std::printf("solver vs brute force: %d positions x 2 objectives\n", done);
}

static void test_met() {
  Rules r;
  Met m;
  std::vector<HandRec> recs;
  Rng rng(3);
  for (int i = 0; i < 2000; i++) {
    int a = (int)rng.below(40), b = (int)rng.below(40);
    recs.push_back(make_rec(a, b, rng.below(5) == 0, rng.below(100) < 55, rng.below(2)));
  }
  m.build(r, recs);
  CHECK(m.eq(99, 0, 0) > m.eq(50, 0, 0));
  CHECK(m.eq(0, 99, 0) < 0.1);
  double s = m.eq(30, 30, 0) + m.eq(30, 30, 1);
  CHECK(std::abs(s - 1.0) < 1e-3);  // symmetry
  CHECK(m.eq(100, 5, 0) == 1.0);
}

static void test_session() {
  Session s;
  s.command("params samples=8 nodes=200000");
  std::string r = s.command("newmatch 3");
  CHECK(r.find("\"ok\":true") != std::string::npos);
  int hands = 0;
  for (int k = 0; k < 2000; k++) {
    r = s.command("state none");
    if (r.find("\"status\":\"matchover\"") != std::string::npos) break;
    if (r.find("\"status\":\"handover\"") != std::string::npos) {
      hands++;
      r = s.command("nexthand");
      CHECK(r.find("\"ok\":true") != std::string::npos);
      continue;
    }
    r = s.command("bot");
    CHECK(r.find("\"ok\":true") != std::string::npos);
  }
  CHECK(s.command("state none").find("matchover") != std::string::npos);
  std::printf("session: full match in %d hands\n", hands + 1);

  // table mode
  Session t;
  r = t.command("table 1 1 1 6-6 5-5 4-4 0-1 0-2 0-3 1-2");
  CHECK(r.find("\"ok\":true") != std::string::npos);
  CHECK(t.command("play 0-1").find("\"ok\":false") != std::string::npos);  // must lead 6-6
  CHECK(t.command("play 6-6").find("\"ok\":true") != std::string::npos);
  CHECK(t.command("play 6-6").find("\"ok\":false") != std::string::npos);
  CHECK(t.command("play pass").find("\"ok\":true") != std::string::npos);  // seat 2 has no six
  CHECK(t.command("play 3-6").find("\"ok\":true") != std::string::npos);  // seat 3
  CHECK(t.command("play 1-6").find("\"ok\":true") != std::string::npos);  // seat 4
  CHECK(t.command("play 4-4").find("\"ok\":false") != std::string::npos); // me: does not fit
  CHECK(t.command("play 0-3").find("\"ok\":true") != std::string::npos);  // me
  CHECK(t.command("play 0-6").find("\"ok\":false") != std::string::npos); // seat 2 showed no sixes
  CHECK(t.command("play 0-5").find("\"ok\":true") != std::string::npos);  // seat 2
  CHECK(t.command("undo").find("\"ok\":true") != std::string::npos);
  CHECK(t.command("eval").find("\"ok\":true") != std::string::npos);
}

int main() {
  test_tables();
  test_moves_and_outcome();
  test_selfplay_invariants();
  test_solver_vs_brute();
  test_met();
  test_session();
  std::printf("%d checks, %d failures\n", checks, fails);
  return fails ? 1 : 0;
}
