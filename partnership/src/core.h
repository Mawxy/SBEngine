// Partnership Dominoes engine: tiles, rules, positions, moves, hand outcome.
#pragma once
#include <bit>
#include <cstdint>
#include <string>
#include <vector>

namespace pd {

using Mask = uint32_t;
constexpr int NSEAT = 4;
constexpr int NTILE = 28;
constexpr int MAXPTS = 168;  // pips in the whole set

struct Tables {
  uint8_t lo[NTILE]{}, hi[NTILE]{}, pip[NTILE]{};
  int8_t id[7][7]{};
  Mask suit[7]{};
  constexpr Tables() {
    int t = 0;
    for (int a = 0; a < 7; a++)
      for (int b = a; b < 7; b++) {
        lo[t] = (uint8_t)a; hi[t] = (uint8_t)b; pip[t] = (uint8_t)(a + b);
        id[a][b] = id[b][a] = (int8_t)t;
        suit[a] |= 1u << t; suit[b] |= 1u << t;
        t++;
      }
  }
};
inline constexpr Tables TB{};
constexpr Mask ALL_TILES = (1u << NTILE) - 1;
constexpr int T66 = 27;

inline int cnt(Mask m) { return std::popcount(m); }
inline int pips(Mask m) {
  int s = 0;
  while (m) { s += TB.pip[std::countr_zero(m)]; m &= m - 1; }
  return s;
}
inline bool is_double(int t) { return TB.lo[t] == TB.hi[t]; }
std::string tile_str(int t);           // "3-5" (low first)
int parse_tile(const std::string& s);  // accepts "3-5", "5-3", "35", "[3-5]"; -1 on failure

// Portable RNG (same results on every platform)
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed = 1) : s(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) {}
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return (uint32_t)(((next() >> 32) * (uint64_t)n) >> 32); }
  double unit() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
};

// ---------------- Rules ----------------
enum class StartRule : uint8_t { Rotate, Winner };
enum class TieRule : uint8_t { None, Starter, Blocker };

struct Rules {
  std::string preset = "pagat";
  int target = 100;
  bool score_all = false;  // winners score every unplayed tile (incl. their own) instead of the losers' tiles
  bool first66 = true;     // first hand of a match: holder of 6-6 leads it
  StartRule start = StartRule::Rotate;
  TieRule tie = TieRule::None;
};
bool rules_preset(const std::string& name, Rules& r);
bool rules_set(Rules& r, const std::string& key, const std::string& val);
std::string rules_json(const Rules& r);

// ---------------- Moves and positions ----------------
// side 0 = left end (also used for the lead), side 1 = right end. tile -1 = pass.
struct Move {
  int8_t tile = -1;
  int8_t side = 0;
  bool pass() const { return tile < 0; }
  bool operator==(const Move& o) const { return tile == o.tile && side == o.side; }
};

struct Pos {
  Mask hand[NSEAT]{};
  int8_t endL = -1, endR = -1;  // -1: empty layout
  uint8_t turn = 0;
  int8_t last = -1;     // seat that played the last tile
  int8_t starter = 0;   // seat that led this hand
  bool force66 = false; // the lead must be the 6-6
  bool empty() const { return endL < 0; }
  int tiles_left() const { return cnt(hand[0]) + cnt(hand[1]) + cnt(hand[2]) + cnt(hand[3]); }
};

constexpr int MAXMOVES = 16;
int gen_moves(Mask hand, int endL, int endR, bool force66, Move* out);
inline int gen_moves(const Pos& p, Move* out) { return gen_moves(p.hand[p.turn], p.endL, p.endR, p.force66, out); }
// Apply a move for p.turn (no legality check). Pass just advances the turn.
void apply(Pos& p, Move m);
// New ends after placing tile t on side s
void place(int8_t& endL, int8_t& endR, Move m);

std::string move_str(Move m, int endL, int endR);  // "3-5", "3-5L", "3-5R", "pass"
// Parse a move against the legal list. Accepts "pass", "3-5", "3-5L"/"3-5R", "3-5 L".
bool parse_move(const std::string& s, const Move* legal, int n, Move& out, std::string& err);

// ---------------- Outcome ----------------
struct Outcome {
  bool over = false;
  bool blocked = false;
  int domino = -1;   // seat that went out
  int winner = -1;   // team 0/1, -1 = tied block with no score
  int points = 0;
  int pips[2]{};     // unplayed pips held by each team
  int tiebreak = 0;  // 1 if the winner of a tied block was set by the tie rule
  int last = -1;     // seat that played the last tile (blocked hands)
};
// Terminal test for a full-information position.
Outcome outcome(const Pos& p, const Rules& r);
// Same, from known team pip totals (used where hands are not fully known)
Outcome score_block(int pips0, int pips1, int starter, int last, const Rules& r);
Outcome score_domino(int seat, int pips0, int pips1, const Rules& r);

inline bool blocked_ends(Mask all_hands, int endL, int endR) {
  return endL >= 0 && (all_hands & (TB.suit[endL] | TB.suit[endR])) == 0;
}

}  // namespace pd
