#include "search.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#ifndef PD_NO_THREADS
#include <thread>
#endif

namespace pd {

double now_ms() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

// ---------------- value maps ----------------
void build_points_map(ValueMap& vm) {
  for (int k = 0; k <= MAXPTS; k++) {
    vm.v[0][k] = 0;
    vm.v[1][k] = (float)k;
    vm.v[2][k] = (float)-k;
  }
}

void build_equity_map(ValueMap& eq, const Rules& r, const Met& met, const MatchCtx& m, int starter) {
  int st = starter & 1;
  for (int w = -1; w <= 1; w++)
    for (int k = 0; k <= MAXPTS; k++) {
      int s0 = m.score[0] + (w == 0 ? k : 0);
      int s1 = m.score[1] + (w == 1 ? k : 0);
      if (w < 0) { s0 = m.score[0]; s1 = m.score[1]; }
      int next = (r.start == StartRule::Winner && w >= 0) ? w : 1 - st;
      eq.v[w + 1][k] = (float)met.eq(s0, s1, next);
    }
}

void build_value_map(ValueMap& vm, Objective obj, const Rules& r, const Met& met, const MatchCtx& m, int starter) {
  if (obj == Objective::Points) { build_points_map(vm); return; }
  build_equity_map(vm, r, met, m, starter);
  for (auto& row : vm.v)
    for (float& x : row) x = 2 * x - 1;
}

// ---------------- solver ----------------
namespace {
struct Zob {
  uint64_t tile[NTILE][NSEAT];
  uint64_t ends[8][8];
  uint64_t turn[NSEAT];
  uint64_t f66;
  Zob() {
    Rng r(20261211);
    for (auto& a : tile) for (auto& b : a) b = r.next();
    for (auto& a : ends) for (auto& b : a) b = r.next();
    for (auto& b : turn) b = r.next();
    f66 = r.next();
  }
};
const Zob Z;
constexpr float INF = 1e9f;
}  // namespace

Solver::Solver(int bits) : tt_((size_t)1 << bits), mask_(((uint64_t)1 << bits) - 1) {
  std::memset(tt_.data(), 0, tt_.size() * sizeof(TTEntry));
}

uint64_t Solver::key(const Pos& p) const {
  uint64_t k = 0;
  for (int s = 0; s < NSEAT; s++)
    for (Mask m = p.hand[s]; m; m &= m - 1) k ^= Z.tile[std::countr_zero(m)][s];
  int a = p.endL < 0 ? 7 : p.endL, b = p.endR < 0 ? 7 : p.endR;
  if (a > b) std::swap(a, b);
  k ^= Z.ends[a][b] ^ Z.turn[p.turn];
  if (p.force66) k ^= Z.f66;
  return k;
}

namespace {
inline uint64_t ends_key(const Pos& p) {
  int a = p.endL < 0 ? 7 : p.endL, b = p.endR < 0 ? 7 : p.endR;
  if (a > b) std::swap(a, b);
  return Z.ends[a][b];
}
// key of the position after move m (m.tile >= 0) from p with key k
inline uint64_t child_key(const Pos& p, const Pos& c, uint64_t k, Move m) {
  k ^= Z.turn[p.turn] ^ Z.turn[c.turn];
  if (m.pass()) return k;
  k ^= Z.tile[m.tile][p.turn] ^ ends_key(p) ^ ends_key(c);
  if (p.force66) k ^= Z.f66;
  return k;
}
}  // namespace

float Solver::terminal_value(const Pos& p, bool* term) {
  *term = false;
  if (p.last >= 0 && p.hand[p.last] == 0) {
    *term = true;
    Outcome o = score_domino(p.last, pips(p.hand[0] | p.hand[2]), pips(p.hand[1] | p.hand[3]), *rules_);
    float v0 = vm_->v[o.winner + 1][o.points];
    return (p.turn & 1) ? -v0 : v0;
  }
  if (p.endL >= 0) {
    Mask all = p.hand[0] | p.hand[1] | p.hand[2] | p.hand[3];
    if (blocked_ends(all, p.endL, p.endR)) {
      *term = true;
      Outcome o = score_block(pips(p.hand[0] | p.hand[2]), pips(p.hand[1] | p.hand[3]), p.starter, p.last, *rules_);
      float v0 = vm_->v[o.winner + 1][o.points];
      return (p.turn & 1) ? -v0 : v0;
    }
  }
  return 0;
}

float Solver::static_eval(const Pos& p) {
  // Rough guess at the hand result, team 0 view: fewer tiles and fewer pips are good.
  int p0 = pips(p.hand[0] | p.hand[2]), p1 = pips(p.hand[1] | p.hand[3]);
  int n0 = std::min(cnt(p.hand[0]), cnt(p.hand[2])), n1 = std::min(cnt(p.hand[1]), cnt(p.hand[3]));
  float est = 0.35f * (p1 - p0) + 4.0f * (n1 - n0);
  if (p.turn & 1) est -= 2.0f; else est += 2.0f;  // tempo
  int k = (int)std::lround(std::fabs(est));
  if (k > MAXPTS) k = MAXPTS;
  float v0 = est >= 0 ? vm_->v[1][k] : vm_->v[2][k];
  return (p.turn & 1) ? -v0 : v0;
}

float Solver::negamax(Pos& p, uint64_t k, int depth, float alpha, float beta) {
  if (++nodes > limit_) { abort_ = true; return 0; }
  bool term;
  float tv = terminal_value(p, &term);
  if (term) return tv;

  Move mv[MAXMOVES];
  int n = gen_moves(p, mv);
  if (n == 0) {  // forced pass costs no depth
    Pos c = p;
    apply(c, Move{});
    return -negamax(c, child_key(p, c, k, Move{}), depth, -beta, -alpha);
  }
  if (depth <= 0) return static_eval(p);

  int remaining = p.tiles_left();
  TTEntry& e = tt_[k & mask_];
  int ttbest = -1;
  if (e.key == k) {
    ttbest = e.best;
    if (e.depth >= depth) {
      if (e.flag == 1) return e.val;
      if (e.flag == 2 && e.val >= beta) return e.val;
      if (e.flag == 3 && e.val <= alpha) return e.val;
    }
  }
  if (n == 1) {
    Pos c = p;
    apply(c, mv[0]);
    return -negamax(c, child_key(p, c, k, mv[0]), depth - 1, -beta, -alpha);
  }
  // Order: TT tile first, then doubles, then heavy tiles
  int sc[MAXMOVES];
  for (int i = 0; i < n; i++) {
    int t = mv[i].tile;
    sc[i] = TB.pip[t] + (is_double(t) ? 20 : 0) + (t == ttbest ? 1000 : 0);
  }
  for (int i = 1; i < n; i++) {
    Move m = mv[i]; int s = sc[i], j = i - 1;
    while (j >= 0 && sc[j] < s) { mv[j + 1] = mv[j]; sc[j + 1] = sc[j]; j--; }
    mv[j + 1] = m; sc[j + 1] = s;
  }
  float a0 = alpha, best = -INF;
  int bt = mv[0].tile;
  for (int i = 0; i < n; i++) {
    Pos c = p;
    apply(c, mv[i]);
    float v = -negamax(c, child_key(p, c, k, mv[i]), depth - 1, -beta, -alpha);
    if (abort_) return 0;
    if (v > best) { best = v; bt = mv[i].tile; }
    if (v > alpha) alpha = v;
    if (alpha >= beta) break;
  }
  TTEntry& w = tt_[k & mask_];
  w.key = k;
  w.val = best;
  w.depth = (int8_t)(depth >= remaining ? 127 : depth);
  w.flag = best <= a0 ? 3 : best >= beta ? 2 : 1;
  w.best = (int8_t)bt;
  return best;
}

float Solver::solve(const Pos& start, long long node_limit, bool* exact) {
  Pos p = start;
  int remaining = p.tiles_left();
  limit_ = nodes + node_limit;
  abort_ = false;
  // Try the full hand first; on a budget overrun fall back to iterative deepening.
  float v = negamax(p, key(p), remaining + 1, -INF, INF);
  if (!abort_) { *exact = true; return v; }
  *exact = false;
  float last = 0;
  bool have = false;
  for (int d = 2; d <= remaining; d += 2) {
    abort_ = false;
    limit_ = nodes + node_limit / 2;
    Pos q = start;
    float x = negamax(q, key(q), d, -INF, INF);
    if (abort_) break;
    last = x; have = true;
  }
  if (!have) { Pos q = start; last = static_eval(q); }
  return last;
}

// ---------------- PIMC ----------------
namespace {
struct Acc {
  double s = 0, s2 = 0, win = 0, lose = 0, match = 0, val = 0;
  int n = 0;
};

// Turn a search value for team `team` into hand points and match equity for that team.
void interpret(float u, int team, Objective obj, const ValueMap& eq, double* pts, double* match) {
  if (obj == Objective::Points) {
    int k = (int)std::lround(std::fabs(u));
    if (k > MAXPTS) k = MAXPTS;
    double e0;
    if (k == 0 && std::fabs(u) < 0.5f) e0 = eq.v[0][0];
    else if (u > 0) e0 = eq.v[team + 1][k];
    else e0 = eq.v[(1 - team) + 1][k];
    *pts = u;
    *match = team == 0 ? e0 : 1 - e0;
    return;
  }
  double m = (u + 1) * 0.5;
  *match = m;
  // closest hand result with that equity
  double bestd = 1e9, bp = 0;
  for (int w = -1; w <= 1; w++)
    for (int k = 0; k <= MAXPTS; k++) {
      if (w < 0 && k > 0) break;
      double e0 = eq.v[w + 1][k];
      double et = team == 0 ? e0 : 1 - e0;
      double d = std::fabs(et - m);
      double pt = w < 0 ? 0 : (w == team ? k : -k);
      if (d < bestd - 1e-9 || (std::fabs(d - bestd) < 1e-9 && std::fabs(pt) < std::fabs(bp))) { bestd = d; bp = pt; }
    }
  *pts = bp;
}

template <class F>
void parallel_for(int n, int threads, F f) {
#ifdef PD_NO_THREADS
  (void)threads;
  for (int i = 0; i < n; i++) f(0, i);
#else
  threads = std::max(1, std::min(threads, n));
  if (threads == 1) {
    for (int i = 0; i < n; i++) f(0, i);
    return;
  }
  std::atomic<int> next{0};
  std::vector<std::thread> ts;
  for (int t = 0; t < threads; t++)
    ts.emplace_back([&, t] {
      for (;;) {
        int i = next.fetch_add(1);
        if (i >= n) break;
        f(t, i);
      }
    });
  for (auto& th : ts) th.join();
#endif
}

#ifdef PD_SMALL_TT
constexpr int TT_BITS = 18;
#else
constexpr int TT_BITS = 19;
#endif
}  // namespace

Analysis analyze(const View& v, const Rules& r, const Met& met, const MatchCtx& mc, const SearchParams& sp) {
  double t0 = now_ms();
  Analysis A;
  A.seat = v.me;
  Move mv[MAXMOVES];
  int n = gen_moves(v.mine, v.endL, v.endR, v.force66, mv);
  if (n == 0) mv[n++] = Move{};
  ValueMap vm, eq;
  build_value_map(vm, sp.obj, r, met, mc, v.starter);
  build_equity_map(eq, r, met, mc, v.starter);
  int team = v.me & 1;
  int samples = n == 1 ? std::min(sp.samples, 16) : sp.samples;
  A.forced = n == 1;
  int threads = std::max(1, sp.threads);
  std::vector<std::vector<Acc>> acc(threads, std::vector<Acc>(n));
  std::vector<Solver*> solvers(threads, nullptr);
  std::vector<long long> nodes(threads, 0);
  std::vector<char> inexact(threads, 0);
  parallel_for(samples, threads, [&](int th, int i) {
    if (!solvers[th]) { solvers[th] = new Solver(TT_BITS); solvers[th]->set(&r, &vm); }
    Solver& S = *solvers[th];
    Rng rng(sp.seed * 1000003ull + (uint64_t)i * 7919ull + 17);
    Pos p;
    if (!v.sample(rng, p)) return;
    for (int j = 0; j < n; j++) {
      Pos c = p;
      apply(c, mv[j]);
      bool ex;
      float u = -S.solve(c, sp.nodes, &ex);
      if (!ex) inexact[th] = 1;
      double pts, match;
      interpret(u, team, sp.obj, eq, &pts, &match);
      Acc& a = acc[th][j];
      a.s += pts; a.s2 += pts * pts; a.n++;
      a.win += pts > 0.25; a.lose += pts < -0.25;
      a.match += match;
      a.val += sp.obj == Objective::Points ? pts : match;
    }
  });
  for (int t = 0; t < threads; t++) {
    if (solvers[t]) { nodes[t] = solvers[t]->nodes; delete solvers[t]; }
    A.nodes += nodes[t];
    if (inexact[t]) A.exact = false;
  }
  for (int j = 0; j < n; j++) {
    Acc a;
    for (int t = 0; t < threads; t++) {
      const Acc& b = acc[t][j];
      a.s += b.s; a.s2 += b.s2; a.n += b.n; a.win += b.win; a.lose += b.lose; a.match += b.match; a.val += b.val;
    }
    MoveStat ms;
    ms.m = mv[j];
    if (a.n > 0) {
      ms.mean = a.s / a.n;
      double var = a.s2 / a.n - ms.mean * ms.mean;
      ms.se = a.n > 1 ? std::sqrt(std::max(0.0, var) / (a.n - 1)) : 0;
      ms.pwin = a.win / a.n; ms.plose = a.lose / a.n;
      ms.match = a.match / a.n;
      ms.value = a.val / a.n;
    }
    A.samples = a.n;
    A.moves.push_back(ms);
  }
  std::stable_sort(A.moves.begin(), A.moves.end(), [](const MoveStat& x, const MoveStat& y) { return x.value > y.value; });
  A.ms = now_ms() - t0;
  return A;
}

PosEval evaluate(const View& v, const Rules& r, const Met& met, const MatchCtx& mc, const SearchParams& sp) {
  double t0 = now_ms();
  PosEval E;
  ValueMap vm, eq;
  build_value_map(vm, sp.obj, r, met, mc, v.starter);
  build_equity_map(eq, r, met, mc, v.starter);
  int team = v.me & 1;
  int threads = std::max(1, sp.threads);
  std::vector<Acc> acc(threads);
  std::vector<Solver*> solvers(threads, nullptr);
  parallel_for(sp.samples, threads, [&](int th, int i) {
    if (!solvers[th]) { solvers[th] = new Solver(TT_BITS); solvers[th]->set(&r, &vm); }
    Rng rng(sp.seed * 1000003ull + (uint64_t)i * 7919ull + 29);
    Pos p;
    if (!v.sample(rng, p)) return;
    bool ex;
    float u = solvers[th]->solve(p, sp.nodes, &ex);
    if ((p.turn & 1) != team) u = -u;
    double pts, match;
    interpret(u, team, sp.obj, eq, &pts, &match);
    Acc& a = acc[th];
    a.s += pts; a.s2 += pts * pts; a.n++;
    a.win += pts > 0.25; a.lose += pts < -0.25; a.match += match;
  });
  Acc a;
  for (int t = 0; t < threads; t++) {
    if (solvers[t]) { E.nodes += solvers[t]->nodes; delete solvers[t]; }
    a.s += acc[t].s; a.s2 += acc[t].s2; a.n += acc[t].n; a.win += acc[t].win; a.lose += acc[t].lose; a.match += acc[t].match;
  }
  if (a.n) {
    E.mean = a.s / a.n;
    double var = a.s2 / a.n - E.mean * E.mean;
    E.se = a.n > 1 ? std::sqrt(std::max(0.0, var) / (a.n - 1)) : 0;
    E.pwin = a.win / a.n; E.plose = a.lose / a.n; E.match = a.match / a.n;
  }
  E.samples = a.n;
  E.ms = now_ms() - t0;
  return E;
}

PosEval evaluate_exact(const Pos& p, const Rules& r, const Met& met, const MatchCtx& mc, const SearchParams& sp) {
  double t0 = now_ms();
  PosEval E;
  ValueMap vm, eq;
  build_value_map(vm, sp.obj, r, met, mc, p.starter);
  build_equity_map(eq, r, met, mc, p.starter);
  Solver S(TT_BITS);
  S.set(&r, &vm);
  bool ex;
  float u = S.solve(p, sp.nodes * 8, &ex);
  if (p.turn & 1) u = -u;
  double pts, match;
  interpret(u, 0, sp.obj, eq, &pts, &match);
  E.mean = pts; E.pwin = pts > 0.25; E.plose = pts < -0.25; E.match = match;
  E.samples = 1; E.nodes = S.nodes; E.ms = now_ms() - t0;
  return E;
}

}  // namespace pd
