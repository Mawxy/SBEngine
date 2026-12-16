#pragma once
// One player's view of the game: everything that player can see, plus what can be
// inferred about the opponent's hidden tiles. Used for live play, game review and
// self-play. The search never looks at the true hidden tiles; it samples
// determinizations from this view.
//
// Inference model. The opponent's hidden tiles are tracked as groups, each with a
// count and a mask of tiles those slots cannot hold:
//   - Drawing or passing proves the whole hand held no tile matching an open end
//     at that moment, so every current group forbids those tiles.
//   - A tile drawn in the middle of a draw sequence starts unconstrained. If the
//     opponent then draws again, the void rule above covers it.
//   - Forced leads (first hand, or after a blocked hand) bound the opponent's hand:
//     no tile ranks above the forced lead.
// When the opponent plays a tile, it is removed from the most constrained group
// that could hold it. That choice can only loosen constraints, never invent them.

#include <random>
#include <string>
#include <vector>

#include "game.h"

namespace sb {

// Ranking used to pick the forced lead: any double beats any single; higher double
// wins; singles rank by total pips then by higher end.
int lead_key(int t);
TileMask tiles_above_key(int key);

class View {
public:
    explicit View(int me, Rules r = {});

    void new_game();
    // Start a hand with my 7 tiles. If a jockey exists, bidding starts (non-jockey
    // first). Otherwise `leader` is the player holding the forced lead.
    void start_hand(TileMask my_hand, int leader);
    // Record an action by `player`. For my own draws pass the tile I drew.
    void observe(int player, const Action& a, int drawn_tile = -1);
    // End-of-hand settlement when the opponent's tiles are revealed (my domino or a block).
    void settle(TileMask opp_revealed);
    // External sync (chip counts, hand end detected by a referee).
    void set_pools(int p0, int p1);
    void set_jockey(int j) { jockey_ = j; }
    // Load a bare position with no history (external protocols that send only the
    // board): my hand, the layout, the opponent's tile count, and who is to play.
    // Nothing is inferred about the opponent's tiles.
    void set_position(TileMask my_hand, const Layout& layout, int opp_count, int to_move);
    void end_hand(HandEnd e, int jockey);
    // Testing only: tell this view exactly which tiles the opponent holds, as if it had read them
    // perfectly from the bids and plays. Every sampled deal then gives the opponent that hand; the
    // boneyard's order stays unknown. The most that reading the opponent's hand could ever be worth.
    void reveal_opp(TileMask opp_hand);
    // This view as it would be if I held `hand` instead (the same number of tiles, none of them
    // on the table): what the other player might have been looking at, for a model of how they
    // choose. Everything known about the opponent is kept as it is.
    // What is ruled out for the opponent only because of my real tiles is taken back, so the
    // result shows nothing of the hand I really hold.
    View with_hand(TileMask hand) const;

    // Reading the opponent's plays. Beside my own view I keep the table as the OPPONENT sees it
    // (their knowledge of my hand comes from the same public events: my draws, passes and leads),
    // with a stand-in for their tiles. Every play they choose is remembered with that view as it
    // was just before: `seen()` lists their plays of this hand since their last draw, oldest first.
    // seen()[k].saw.with_hand(h) is then what they were looking at if they held h, which a model of
    // how they choose can be asked about (search.cpp, read_log_likelihood). A draw clears the list:
    // the tiles they hold now were not all in their hand before it.
    struct Seen;
    const std::vector<Seen>& seen() const { return seen_; }

    // Sample a full game state consistent with this view. `ok` reports whether
    // all inference constraints could be honored.
    Game determinize(std::mt19937_64& rng, bool* ok = nullptr) const;
    // Legal actions for me (only meaningful when it is my turn).
    std::vector<Action> legal_actions() const;

    int me() const { return me_; }
    int opp() const { return 1 - me_; }
    // A number no other hand of any view in this process has (copies of this view keep it):
    // lets a search made for this hand be recognized as such later in the same hand.
    uint64_t hand_serial() const { return hand_serial_; }
    Phase phase() const { return phase_; }
    int to_move() const { return to_move_; }
    int jockey() const { return jockey_; }
    int winner() const { return winner_; }
    int pool(int p) const { return pool_[p]; }
    TileMask my_hand() const { return my_hand_; }
    int opp_count() const;
    int boneyard_size() const { return bone_count_; }
    const Layout& layout() const { return layout_; }
    int current_bid() const { return bid_; }
    int high_bidder() const { return high_bidder_; }
    HandEnd last_hand_end() const { return last_end_; }
    const Rules& rules() const { return rules_; }
    int bid_cost(int player, int bid) const;
    int max_bid(int player) const;

    // Tiles not visible to me (opponent hand + boneyard).
    TileMask unknown() const { return kAllTiles & ~my_hand_ & ~layout_.played(); }
    // Unknown tiles the opponent provably does not hold.
    TileMask opp_excluded() const;
    std::string to_string() const;

private:
    struct Group {
        int count;
        TileMask forbid;
        // The part of `forbid` that anyone watching the table could work out (draws, passes, forced
        // leads, tiles played), without the tiles that are ruled out only because I hold them.
        // Used by with_hand; nothing else reads it.
        TileMask pub = 0;
    };
    void pay(int payer, int chips);
    void void_opp(TileMask tiles);
    void add_group(int count, TileMask forbid);
    void remove_from_groups(int t);
    void merge_groups();
    void start_mirror(int leader);
    void watch(int player, const Action& a);  // keeps mirror_ and seen_ in step, before the action is applied here

    bool is_mirror_ = false;
    std::vector<View> mirror_;  // none or one: the opponent's side of the table (see seen())
    std::vector<Seen> seen_;
    Rules rules_;
    int me_;
    Phase phase_ = Phase::HandOver;
    int to_move_ = 0;
    int jockey_ = -1;
    int winner_ = -1;
    int hand_number_ = 0;
    uint64_t hand_serial_ = 0;
    std::array<int, 2> pool_{};
    TileMask my_hand_ = 0;
    Layout layout_;
    int bone_count_ = 0;
    std::vector<Group> groups_;
    int bid_ = 0;
    int high_bidder_ = -1;
    int forced_lead_ = -1;  // my forced lead tile, if I am the forced leader
    bool opp_forced_ = false;
    int passes_ = 0;
    HandEnd last_end_ = HandEnd::None;
};

struct View::Seen {
    View saw;       // the opponent's view just before the play, their own tiles a stand-in
    Action action;  // the play they made
};

}  // namespace sb
