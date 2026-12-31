#include "view.h"

namespace pd {

void View::start(int me_, Mask my_tiles, int starter_, bool force66_) {
  *this = View{};
  me = me_;
  mine = my_tiles;
  holds[me] = my_tiles;
  starter = (int8_t)starter_;
  turn = (uint8_t)starter_;
  force66 = force66_;
  if (force66) {
    // The starter holds the 6-6.
    if (starter_ != me) holds[starter_] |= 1u << T66;
  }
}

Mask View::allowed(int seat) const {
  if (seat == me) return mine;
  Mask a = unknown();
  for (int n = 0; n < 7; n++)
    if (voids[seat] & (1 << n)) a &= ~TB.suit[n];
  // Tiles proved to be in another seat's hand
  for (int s = 0; s < NSEAT; s++)
    if (s != seat) a &= ~holds[s];
  return a;
}

bool assign_feasible(Mask tiles, const int cap[NSEAT], const Mask allow[NSEAT]) {
  int total = 0;
  for (int s = 0; s < NSEAT; s++) total += cap[s];
  if (total != cnt(tiles)) return false;
  // Hall: for every non-empty seat subset S, tiles allowed only within S must fit S's capacity.
  for (int S = 1; S < 16; S++) {
    Mask outside = 0;
    int c = 0;
    for (int s = 0; s < NSEAT; s++) {
      if (S & (1 << s)) c += cap[s];
      else outside |= allow[s];
    }
    int only = cnt(tiles & ~outside);
    if (only > c) return false;
  }
  // tiles nobody may hold
  Mask any = 0;
  for (int s = 0; s < NSEAT; s++) any |= allow[s];
  return (tiles & ~any) == 0;
}

bool View::feasible() const {
  int cap[NSEAT];
  Mask allow[NSEAT];
  for (int s = 0; s < NSEAT; s++) {
    cap[s] = s == me ? 0 : count[s];
    allow[s] = s == me ? 0 : allowed(s);
  }
  if (cnt(mine) != count[me]) return false;
  return assign_feasible(unknown(), cap, allow);
}

bool View::sample(Rng& rng, Pos& out) const {
  int cap[NSEAT];
  Mask allow[NSEAT];
  for (int s = 0; s < NSEAT; s++) {
    cap[s] = s == me ? 0 : count[s];
    allow[s] = s == me ? 0 : allowed(s);
  }
  Mask rest = unknown();
  if (!assign_feasible(rest, cap, allow)) return false;
  Mask hand[NSEAT]{};
  hand[me] = mine;
  // Visit tiles in random order; choose a seat weighted by remaining capacity, keeping the rest feasible.
  int order[NTILE], n = 0;
  for (Mask m = rest; m; m &= m - 1) order[n++] = std::countr_zero(m);
  for (int i = n - 1; i > 0; i--) {
    int j = (int)rng.below((uint32_t)(i + 1));
    int t = order[i]; order[i] = order[j]; order[j] = t;
  }
  for (int i = 0; i < n; i++) {
    int t = order[i];
    Mask bit = 1u << t;
    rest &= ~bit;
    int cand[NSEAT], w[NSEAT], nc = 0;
    for (int s = 0; s < NSEAT; s++)
      if (s != me && cap[s] > 0 && (allow[s] & bit)) { cand[nc] = s; w[nc] = cap[s]; nc++; }
    bool placed = false;
    while (nc > 0 && !placed) {
      int tot = 0;
      for (int k = 0; k < nc; k++) tot += w[k];
      int r = (int)rng.below((uint32_t)tot), k = 0;
      while (r >= w[k]) { r -= w[k]; k++; }
      int s = cand[k];
      cap[s]--;
      if (assign_feasible(rest, cap, allow)) {
        hand[s] |= bit;
        placed = true;
      } else {
        cap[s]++;
        cand[k] = cand[nc - 1]; w[k] = w[nc - 1]; nc--;
      }
    }
    if (!placed) return false;  // cannot happen when the start was feasible
  }
  out = Pos{};
  for (int s = 0; s < NSEAT; s++) out.hand[s] = hand[s];
  out.endL = endL; out.endR = endR;
  out.turn = turn;
  out.last = last;
  out.starter = starter;
  out.force66 = force66;
  return true;
}

bool View::check(Move m, std::string& err) const {
  int s = turn;
  if (m.pass()) {
    if (s == me) {
      Move mv[MAXMOVES];
      if (gen_moves(mine, endL, endR, force66, mv) > 0) { err = "you have a legal play, so you cannot pass"; return false; }
      return true;
    }
    if (endL < 0) { err = "the leader cannot pass"; return false; }
    View v = *this;
    v.observe(m);
    if (!v.feasible()) { err = "that pass contradicts what is known about the hands"; return false; }
    return true;
  }
  int t = m.tile;
  if (t < 0 || t >= NTILE) { err = "bad tile"; return false; }
  Mask bit = 1u << t;
  if (played & bit) { err = tile_str(t) + " is already on the table"; return false; }
  if (s == me) {
    if (!(mine & bit)) { err = tile_str(t) + " is not in your hand"; return false; }
  } else {
    if (mine & bit) { err = tile_str(t) + " is in your hand"; return false; }
    if (count[s] <= 0) { err = "that seat has no tiles left"; return false; }
    if (!(allowed(s) & bit)) { err = "seat " + std::to_string(s + 1) + " cannot hold " + tile_str(t) + " (it passed on that number earlier)"; return false; }
  }
  if (endL < 0) {
    if (force66 && t != T66) { err = "the first lead must be the 6-6"; return false; }
  } else {
    int e = m.side == 0 ? endL : endR;
    if (TB.lo[t] != e && TB.hi[t] != e) { err = tile_str(t) + " does not match that end"; return false; }
  }
  if (s != me) {
    View v = *this;
    v.observe(m);
    if (!v.feasible()) { err = "that play contradicts what is known about the hands"; return false; }
  }
  return true;
}

void View::observe(Move m) {
  int s = turn;
  if (m.pass()) {
    voids[s] |= (uint8_t)((1 << endL) | (1 << endR));
  } else {
    Mask bit = 1u << m.tile;
    played |= bit;
    count[s]--;
    if (s == me) mine &= ~bit;
    holds[s] &= ~bit;
    place(endL, endR, m);
    last = (int8_t)s;
    force66 = false;
  }
  turn = (uint8_t)((turn + 1) & 3);
}

bool View::over(int* dom, bool* blk) const {
  *dom = -1; *blk = false;
  if (last >= 0 && count[last] == 0) { *dom = last; return true; }
  if (endL >= 0 && endL == endR && (played & TB.suit[endL]) == TB.suit[endL]) { *blk = true; return true; }
  return false;
}

}  // namespace pd
