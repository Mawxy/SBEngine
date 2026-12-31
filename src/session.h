#pragma once
// Text command interface to the engine, shared by the browser GUI (WebAssembly),
// the desktop app, and any command-line front end. Similar in spirit to UCI for
// chess engines: the front end sends one command per call and gets JSON back.
//
// Commands (seats are 1 and 2; moves use notation-spec.md):
//   new <my-seat> [pools <a> <b>]     start a game from my seat's point of view
//   hand <7 tiles> [opp <7 tiles>] [lead <seat>]
//                                      start a hand with my tiles; lead = forced leader.
//                                      With opp, the opponent's tiles are known too: the engine
//                                      then also keeps the full game (omniscient eval, the
//                                      opponent's own view) as long as their draws are entered
//                                      with the tile (d52); a plain d ends that for the hand
//   move <move>                        next action by whoever is to act
//   blocked                            end the hand as blocked
//   reveal <tiles>                     opponent's remaining tiles at hand end (settles chips)
//   pools <a> <b>                      sync chip pools
//   undo                               take back the last command
//   state                              current state
//   id                                 which bot this is: name ("Flightline N-", "N" or "N+", by the
//                                      loaded networks and the equity setting), version, models
//   equity [on|off]                    engine setting: play and analyze by game equity (win %
//                                      points, from the match equity table) instead of chips.
//                                      Off by default; stays on through new games. analyze and
//                                      review say which in "unit" ("chips" or "equity")
//   analyze [dets] [nodes] [seed]      engine analysis of the current position
//   review [dets] [nodes] [seed]       grade the decision at the current position: the
//                                      mover's view, and (games dealt by the app) the
//                                      full view with both hands known
//   peek                               (games dealt by the app) both hands and the boneyard
//   record [legacy] [<date> <time>]    game record (.sbg text, docs/SBG_FORMAT.md; legacy: the old
//                                      one-line-per-hand form). Date as yyyy.MM.dd HH:mm.
//   import\n<text>                     convert a .sbg record to a command log (no state change)
//
// Live-play irregularities (table games; bare minimum, see docs/SBG_FORMAT.md):
//   misplay <tile> <L|R|U|D|C>         the player to act put a tile down illegally and took it back
//   expose <seat> <tile>               a seat showed a tile by accident
//   adjust <kind> <seat> <points>      off-board points. kind: miscount (seat = last mover, points =
//                                      the claim; the difference from the true count moves),
//                                      correct (an overcount taken back, points negative),
//                                      muggins, penalty (points to that seat)
//   bogus <tile> <L|R|U|D|C>           an illegal play left on the table: the hand stops here
//   jockey <0|1|2>                     set who is jockey for the next hand (0 = nobody)
//   log                                the command log (for replaying elsewhere)
//
// Play against the engine (the session is the referee and deals the tiles):
//   match <my-seat> [seed]             start a game against the engine
//   next                               deal the next hand
//   botchoice [dets] [nodes]           the engine's move for its seat (does not play it)
//   arena [seed]                       bot vs bot: both seats are played by engines
//   state <seat>                       (arena) the game as that seat sees it
//   Moves for both seats use `move`; draws need no tile, the referee knows it.

#include <string>
#include <vector>

#include "search.h"

namespace sb {

// The bot's public name and version. One code base, three bots, told apart by what is loaded
// and how it plays:
//   Flightline N-   no trained networks (classic evaluation, calibrated bidding)
//   Flightline N    the trained networks (NNUE evaluation, learned bidding, info-set network), by chips
//   Flightline N+   the trained networks, by game equity
constexpr const char* kEngineVersion = "6.0";  // VERSIONS.md says what each version is
std::string engine_name(bool equity);  // "Flightline N+", from the loaded models and the equity setting

std::string tile_code(int t);  // "64"
int parse_tile(const std::string& s);  // "64", "6-4", "46"; -1 if invalid

// Directions on the table, as seen from the recording seat (the bottom of the app's board).
enum Dir : int8_t { kDirL = 0, kDirR = 1, kDirU = 2, kDirD = 3 };
char dir_letter(int d);  // 'L' 'R' 'U' 'D'

// Choices a move can carry that don't change the game, only how the table looks:
// which side of the spinner a new arm goes, and which way round the lead tile lies.
struct PlayHint {
    int8_t dir = -1;     // spinner side for a new arm (-1: next free side)
    bool flip = false;   // lead: low pip on the left
};

// The table as the players see it: tile chains per arm, and each arm's direction.
// Arm indices match Layout's.
struct Diagram {
    struct Piece {
        int8_t tile;
        int8_t in;   // pip facing the center / spinner
        int8_t out;  // pip facing outward
    };
    int center = -1;     // lead tile before a spinner exists
    bool flip = false;   // center drawn low pip on the left (Layout arm 0, the high end, points right)
    int spinner = -1;    // spinner tile
    std::vector<Piece> arms[4];
    int n_arms = 0;
    int8_t dir[4] = {kDirL, kDirR, kDirU, kDirD};  // Layout arm index -> direction
    uint8_t used = 0;    // directions taken around the spinner (bit per Dir)

    // Sides of the spinner a new arm may take now: the long sides (L, R) fill first, then U and D.
    uint8_t spinner_sides() const;
    int next_spinner_dir() const;  // the default side, -1 if none
    int arm_at(int d) const;       // Layout arm index pointing in direction d, -1 if none
    void play(const Layout& before, int tile, int target, PlayHint hint = {});
};

// Notation for a target on the current layout ("" for a lead): "@L", "@R", "@U", "@D".
// A new arm off the spinner is written with the side it takes (hint.dir, else the next free side).
std::string target_code(const Layout& l, const Diagram& g, int target, int spinner_dir = -1);
// Parse a move in notation. drawn = tile for a known draw, else -1. Accepts the direction form
// (41@R, 53@S for the spinner's next side) and the older pip form (41@4, 53@s, 61@6d).
bool parse_move(const std::string& s, const Layout& l, const Diagram& g, Action& out, int& drawn, std::string& err,
                PlayHint* hint = nullptr);
// Notation for an action played on layout `before`.
std::string move_code(const Layout& before, const Diagram& g, const Action& a, int drawn = -1, PlayHint hint = {});
// The same target the engine's move lists use (first of equal arms, spinner as one target).
int canonical_target(const Layout& l, int target);

class Session {
public:
    std::string command(const std::string& line);

    // For tools that replay records move by move (tools/sbread.cpp). The game with both hands
    // known, if there is one now; the recording seat (0 or 1) and its view; the other seat's own
    // view, while it can be kept (app-dealt games, or both hands entered and every draw shown).
    const Game* referee() const { return full_game(); }
    int seat() const { return me_; }
    const View& view() const { return view_; }
    const View* other_view() const { return match_ || opp_view_ok_ ? &bot_view_ : nullptr; }

private:
    struct HistMove {
        int seat;
        std::string code;
        int points;
        std::string key;  // engine-list form of the same move (equal arms merged, default spinner side)
        // For the .sbg writer.
        int8_t kind = -1;     // Action::Kind
        int8_t pa = -1, pb = -1;  // play: pips as written in the record (layout order)
        int8_t arrow = -1;    // play: 0-3 L R U D, 4 lead double, 5 lead non-double
        bool spinner = false; // first double of the hand
        int8_t drawn = -1;    // draw: the tile, if shown
        int16_t bid = 0;
        int claimed = -1;     // miscount: points claimed instead of `points`
    };
    // Irregularities, placed before move `at` of the hand.
    struct Note {
        enum Kind : int8_t { Misplay, Expose, Muggins, Penalty, Correct, Bogus };
        size_t at;
        Kind kind;
        int8_t seat;       // who did it (expose, misplay, bogus) or who got the points
        int8_t turn_seat;  // the player to act at the time
        int8_t pa = -1, pb = -1, arrow = -1;
        int points = 0;
    };
    struct HandRec {
        int number = 0;
        std::string header;
        TileMask my_hand = 0;
        std::vector<HistMove> moves;
        std::string end;
        TileMask revealed = 0;
        int start_pools[2] = {0, 0};  // chips in each pool when the hand was dealt
        TileMask opp_hand = 0;        // the opponent's starting tiles, when known (table games)
        std::vector<Note> notes;
        int8_t lead_seat = -1;        // forced leader (no bidding), else -1
        int8_t jockey = -1;           // jockey at the start (bidding hand), else -1
        // How the hand ended: 0 still going, 1 domino (end_seat), 2 blocked, 3 game over mid-hand,
        // 4 stopped (bogus play).
        int8_t end_kind = 0;
        int8_t end_seat = -1;
        TileMask held[2] = {0, 0};    // tiles left at the end
        bool held_known[2] = {false, false};
    };

    std::string exec(const std::vector<std::string>& args);  // "" on success, else error
    std::string exec_move(const std::string& code);
    void replay();
    std::string state_json(int seat = 0) const;
    std::string analyze_json(int dets, long long nodes, unsigned long long seed, bool detail = false) const;
    std::string review_json(int dets, long long nodes, unsigned long long seed) const;
    std::string peek_json() const;
    std::string record_text(const std::string& date = "") const;
    std::string legacy_record_text() const;
    void finish_hand_record(int8_t end_kind, int end_seat);
    void transfer(int seat, int points);
    std::string begin_match_hand();
    std::string exec_match_start(const std::vector<std::string>& args);
    std::string exec_rest(const std::vector<std::string>& args);
    std::string exec_match_move(const std::string& code);

    bool started_ = false;
    int me_ = 0;
    View view_{0};
    Diagram diag_;
    std::vector<std::string> log_;
    std::vector<HandRec> hands_;
    bool settled_ = false;
    bool equity_ = false;  // every search scores lines by game equity (SearchParams::equity)

    // Play-against-engine mode.
    bool match_ = false;
    bool arena_ = false;  // both seats played by bots
    Game game_;
    View bot_view_{1};
    std::mt19937_64 rng_;
    unsigned long long seed_ = 1;

    // Table games where both hands are known: the full game (both hands, the boneyard as a
    // set) and the opponent's own view, kept alongside my view.
    bool full_ok_ = false;
    Game full_;
    bool opp_view_ok_ = false;
    // The game with both hands visible, if there is one now (app-dealt games, or a table game
    // with both hands entered).
    const Game* full_game() const { return match_ ? &game_ : full_ok_ ? &full_ : nullptr; }
};

}  // namespace sb
