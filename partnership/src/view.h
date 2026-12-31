// One player's knowledge of a hand, inference from passes, and determinization.
#pragma once
#include "core.h"

namespace pd {

struct View {
  int me = 0;
  Mask mine = 0;          // my unplayed tiles
  Mask played = 0;
  int8_t endL = -1, endR = -1;
  uint8_t turn = 0;
  int8_t last = -1, starter = 0;
  bool force66 = false;
  int count[NSEAT]{7, 7, 7, 7};
  uint8_t voids[NSEAT]{};  // bit n: seat holds no tile with an n (proved by a pass)
  Mask holds[NSEAT]{};     // tiles known to be in a seat's hand (my own tiles)

  void start(int me_, Mask my_tiles, int starter_, bool force66_);
  // Is this a possible move by the seat to move? (For other seats: consistent with what is known.)
  bool check(Move m, std::string& err) const;
  void observe(Move m);  // move by seat `turn`
  Mask unknown() const { return ALL_TILES & ~played & ~mine; }
  Mask allowed(int seat) const;
  bool feasible() const;  // some deal of the unknown tiles fits every constraint
  bool sample(Rng& rng, Pos& out) const;
  // Hand over? (domino by a seat whose count hit 0, or blocked: both ends n and every n tile played)
  bool over(int* domino_seat, bool* blocked) const;
};

// Exact feasibility check for assigning `tiles` to seats with capacities and allowed masks (Hall's condition).
bool assign_feasible(Mask tiles, const int cap[NSEAT], const Mask allow[NSEAT]);

}  // namespace pd
