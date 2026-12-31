#include "core.h"

#include <cctype>
#include <cstdlib>

namespace pd {

std::string tile_str(int t) {
  if (t < 0 || t >= NTILE) return "?";
  std::string s;
  s += char('0' + TB.lo[t]);
  s += '-';
  s += char('0' + TB.hi[t]);
  return s;
}

int parse_tile(const std::string& s) {
  int d[2], n = 0;
  for (char c : s) {
    if (c >= '0' && c <= '6') {
      if (n >= 2) return -1;
      d[n++] = c - '0';
    } else if (c == '-' || c == '[' || c == ']' || c == ':' || c == ' ' || c == '|') {
      continue;
    } else if (std::isdigit((unsigned char)c)) {
      return -1;
    }
  }
  if (n != 2) return -1;
  return TB.id[d[0]][d[1]];
}

// ---------------- Rules ----------------
bool rules_preset(const std::string& name, Rules& r) {
  Rules x;
  x.preset = name;
  if (name == "pagat" || name == "venezuelan") {
    // defaults
  } else if (name == "fid" || name == "federation") {
    x.preset = "fid";
    x.target = 200; x.score_all = true; x.first66 = false;
  } else if (name == "mexican") {
    x.start = StartRule::Winner; x.tie = TieRule::Starter;
  } else if (name == "colombian") {
    x.start = StartRule::Winner; x.tie = TieRule::Blocker;
  } else {
    return false;
  }
  r = x;
  return true;
}

bool rules_set(Rules& r, const std::string& k, const std::string& v) {
  if (k == "target") {
    int t = std::atoi(v.c_str());
    if (t < 10 || t > 500) return false;
    r.target = t;
  } else if (k == "scoring") {
    if (v == "all") r.score_all = true;
    else if (v == "losers") r.score_all = false;
    else return false;
  } else if (k == "first") {
    if (v == "66") r.first66 = true;
    else if (v == "any") r.first66 = false;
    else return false;
  } else if (k == "start") {
    if (v == "rotate") r.start = StartRule::Rotate;
    else if (v == "winner") r.start = StartRule::Winner;
    else return false;
  } else if (k == "tie") {
    if (v == "none") r.tie = TieRule::None;
    else if (v == "starter") r.tie = TieRule::Starter;
    else if (v == "blocker") r.tie = TieRule::Blocker;
    else return false;
  } else {
    return false;
  }
  r.preset = "custom";
  return true;
}

std::string rules_json(const Rules& r) {
  std::string s = "{\"preset\":\"" + r.preset + "\",\"target\":" + std::to_string(r.target);
  s += ",\"scoring\":\"";
  s += r.score_all ? "all" : "losers";
  s += "\",\"first\":\"";
  s += r.first66 ? "66" : "any";
  s += "\",\"start\":\"";
  s += r.start == StartRule::Rotate ? "rotate" : "winner";
  s += "\",\"tie\":\"";
  s += r.tie == TieRule::None ? "none" : r.tie == TieRule::Starter ? "starter" : "blocker";
  s += "\"}";
  return s;
}

// ---------------- Moves ----------------
int gen_moves(Mask hand, int endL, int endR, bool force66, Move* out) {
  int n = 0;
  if (endL < 0) {
    if (force66) {
      if (hand & (1u << T66)) out[n++] = Move{(int8_t)T66, 0};
      return n;
    }
    for (Mask m = hand; m; m &= m - 1) out[n++] = Move{(int8_t)std::countr_zero(m), 0};
    return n;
  }
  for (Mask m = hand & TB.suit[endL]; m; m &= m - 1) out[n++] = Move{(int8_t)std::countr_zero(m), 0};
  if (endR != endL)
    for (Mask m = hand & TB.suit[endR]; m; m &= m - 1) out[n++] = Move{(int8_t)std::countr_zero(m), 1};
  return n;
}

void place(int8_t& endL, int8_t& endR, Move m) {
  int t = m.tile;
  int a = TB.lo[t], b = TB.hi[t];
  if (endL < 0) {
    endL = (int8_t)a; endR = (int8_t)b;
  } else if (m.side == 0) {
    endL = (int8_t)(a == endL ? b : a);
  } else {
    endR = (int8_t)(a == endR ? b : a);
  }
}

void apply(Pos& p, Move m) {
  if (!m.pass()) {
    p.hand[p.turn] &= ~(1u << m.tile);
    place(p.endL, p.endR, m);
    p.last = (int8_t)p.turn;
    p.force66 = false;
  }
  p.turn = (uint8_t)((p.turn + 1) & 3);
}

std::string move_str(Move m, int endL, int endR) {
  if (m.pass()) return "pass";
  std::string s = tile_str(m.tile);
  if (endL < 0) return s;
  // Mark the side only when the tile could go on either end with a different result
  bool fitsL = (TB.lo[m.tile] == endL || TB.hi[m.tile] == endL);
  bool fitsR = (TB.lo[m.tile] == endR || TB.hi[m.tile] == endR);
  if (fitsL && fitsR && endL != endR) s += m.side == 0 ? "L" : "R";
  return s;
}

bool parse_move(const std::string& in, const Move* legal, int n, Move& out, std::string& err) {
  std::string s;
  for (char c : in)
    if (!std::isspace((unsigned char)c)) s += (char)std::tolower((unsigned char)c);
  if (s == "pass" || s == "p" || s == "knock") {
    if (n > 0) { err = "a legal play exists, so passing is not allowed"; return false; }
    out = Move{};
    return true;
  }
  int side = -1;
  if (!s.empty() && (s.back() == 'l' || s.back() == 'r')) {
    side = s.back() == 'l' ? 0 : 1;
    s.pop_back();
  }
  int t = parse_tile(s);
  if (t < 0) { err = "could not read tile '" + in + "'"; return false; }
  int found = 0;
  Move cand[2];
  for (int i = 0; i < n; i++)
    if (legal[i].tile == t) cand[found++] = legal[i];
  if (found == 0) { err = tile_str(t) + " is not a legal play"; return false; }
  if (found == 1) {
    out = cand[0];
    return true;
  }
  if (side < 0) { err = tile_str(t) + " fits both ends: add L or R"; return false; }
  out = cand[0].side == side ? cand[0] : cand[1];
  return true;
}

// ---------------- Outcome ----------------
Outcome score_domino(int seat, int p0, int p1, const Rules& r) {
  Outcome o;
  o.over = true;
  o.domino = seat;
  o.pips[0] = p0; o.pips[1] = p1;
  o.winner = seat & 1;
  o.points = r.score_all ? p0 + p1 : o.pips[o.winner ^ 1];
  return o;
}

Outcome score_block(int p0, int p1, int starter, int last, const Rules& r) {
  Outcome o;
  o.over = true;
  o.blocked = true;
  o.last = last;
  o.pips[0] = p0; o.pips[1] = p1;
  if (p0 < p1) o.winner = 0;
  else if (p1 < p0) o.winner = 1;
  else {
    o.tiebreak = 1;
    if (r.tie == TieRule::Starter) o.winner = starter & 1;
    else if (r.tie == TieRule::Blocker) o.winner = last & 1;
    else { o.winner = -1; o.tiebreak = 0; }
  }
  if (o.winner < 0) o.points = 0;
  else o.points = r.score_all ? p0 + p1 : o.pips[o.winner ^ 1];
  return o;
}

Outcome outcome(const Pos& p, const Rules& r) {
  if (p.last >= 0 && p.hand[p.last] == 0)
    return score_domino(p.last, pips(p.hand[0] | p.hand[2]), pips(p.hand[1] | p.hand[3]), r);
  Mask all = p.hand[0] | p.hand[1] | p.hand[2] | p.hand[3];
  if (blocked_ends(all, p.endL, p.endR))
    return score_block(pips(p.hand[0] | p.hand[2]), pips(p.hand[1] | p.hand[3]), p.starter, p.last, r);
  return Outcome{};
}

}  // namespace pd
