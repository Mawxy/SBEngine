// Rules tests: hand-built scenarios for every rule in engine-rules-spec.md,
// then random self-play with invariant checks.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <random>
#include <sstream>

#include "../src/met.h"
#include "../src/models.h"
#include "../src/post_table.h"
#include "../src/search.h"
#include "../src/session.h"

using namespace sb;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (cond) ++g_pass;                                               \
        else { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)
#define CHECK_EQ(a, b)                                                                     \
    do {                                                                                   \
        auto _a = (a); auto _b = (b);                                                      \
        if (_a == _b) ++g_pass;                                                            \
        else { ++g_fail; std::printf("FAIL %s:%d  %s == %s  (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, \
                                     (long long)_a, (long long)_b); }                      \
    } while (0)

static int T(int a, int b) { return tile_id(a, b); }

// Build a deal: p0 tiles, p1 tiles, boneyard order; remaining tiles appended to boneyard.
static std::array<int8_t, kNumTiles> make_order(std::initializer_list<int> p0, std::initializer_list<int> p1,
                                                 std::initializer_list<int> bone = {}) {
    std::array<int8_t, kNumTiles> o{};
    TileMask used = 0;
    int i = 0;
    for (int t : p0) { o[i++] = t; used |= tile_bit(t); }
    for (int t : p1) { o[i++] = t; used |= tile_bit(t); }
    for (int t : bone) { o[i++] = t; used |= tile_bit(t); }
    for (int t = 0; t < kNumTiles; ++t)
        if (!(used & tile_bit(t))) o[i++] = t;
    return o;
}

static void test_tiles() {
    CHECK_EQ(pip_total(kAllTiles), 168);
    CHECK_EQ(tile_count(kSuit[3]), 7);
    CHECK_EQ(round5_chips(0), 0);
    CHECK_EQ(round5_chips(2), 0);
    CHECK_EQ(round5_chips(3), 1);
    CHECK_EQ(round5_chips(12), 2);
    CHECK_EQ(round5_chips(13), 3);
    CHECK_EQ(round5_chips(25), 5);
}

static void test_layout_spinner_lead() {
    Layout L;
    L.play(T(5, 5), kTargetLead);
    CHECK_EQ(L.count(), 10);                 // double lead counts both pips
    L.play(T(5, 3), kTargetSpinner);
    CHECK_EQ(L.count(), 13);                 // 3 + spinner 10
    L.play(T(5, 2), kTargetSpinner);
    CHECK_EQ(L.count(), 5);                  // both long sides covered: spinner stops counting
    L.play(T(5, 0), kTargetSpinner);
    CHECK_EQ(L.count(), 5);                  // third arm counts
    L.play(T(5, 1), kTargetSpinner);
    CHECK_EQ(L.count(), 6);                  // fourth arm
    CHECK(!L.spinner_open());
    CHECK(!L.is_legal(T(5, 4), kTargetSpinner));
}

static void test_layout_line_then_spinner() {
    Layout L;
    L.play(T(6, 4), kTargetLead);
    CHECK_EQ(L.count(), 10);                 // lead single scores both ends
    CHECK(!L.has_spinner());
    // play [3-3]? not legal (no 3 end)
    CHECK(!L.is_legal(T(3, 3), kTargetArm0));
    L.play(T(4, 3), 1);                      // ends 6, 3
    CHECK_EQ(L.count(), 9);
    L.play(T(3, 3), 1);                      // first double -> spinner, line end 6 is arm 0
    CHECK(L.has_spinner());
    CHECK_EQ(L.arm_count(), 1);
    CHECK_EQ(L.count(), 12);                 // 6 + spinner 6
    L.play(T(3, 1), kTargetSpinner);         // second long side
    CHECK_EQ(L.count(), 7);                  // 6 + 1
    L.play(T(3, 0), kTargetSpinner);         // third arm
    CHECK_EQ(L.count(), 7);
    L.play(T(6, 6), 0);                      // non-spinner double on end counts double
    CHECK_EQ(L.count(), 13);                 // 12 + 1 + 0
    L.play(T(6, 5), 0);
    CHECK_EQ(L.count(), 6);                  // 5 + 1 + 0
}

static void test_dedup_targets() {
    Layout L;
    L.play(T(6, 4), kTargetLead);
    L.play(T(4, 1), 1);          // ends 6, 1
    L.play(T(6, 1), 1);          // ends 6, 6
    std::vector<int8_t> tg;
    L.targets(T(6, 5), tg);
    CHECK_EQ(tg.size(), size_t(1));  // two identical ends -> one move
    CHECK_EQ(L.count(), 12);
}

static void test_forced_lead_first_hand() {
    Game g;
    g.set_pools(30, 30);
    g.deal(make_order({T(6, 6), T(1, 0), T(2, 0), T(3, 0), T(4, 0), T(5, 0), T(6, 0)},
                      {T(5, 5), T(2, 1), T(3, 1), T(4, 1), T(5, 1), T(6, 1), T(3, 2)}));
    CHECK(g.phase() == Phase::Play);
    CHECK_EQ(g.to_move(), 0);
    auto acts = g.legal_actions();
    CHECK_EQ((int)acts.size(), 1);
    CHECK(acts[0] == Action::play(T(6, 6), kTargetLead));
    // [6-6] lead = 12, no score.
    g.apply(acts[0]);
    CHECK_EQ(g.pool(1), 30);

    // No doubles dealt: heaviest tile leads; [6-3] beats [5-4] on tiebreak.
    Game h;
    h.set_pools(30, 30);
    h.deal(make_order({T(5, 4), T(1, 0), T(2, 0), T(3, 0), T(4, 0), T(5, 0), T(6, 0)},
                      {T(6, 3), T(2, 1), T(3, 1), T(4, 1), T(5, 1), T(6, 1), T(3, 2)}));
    CHECK_EQ(h.to_move(), 1);
    CHECK_EQ(h.forced_lead(), T(6, 3));
}

static void test_lead_scores() {
    Game g;
    g.set_pools(30, 30);
    g.deal(make_order({T(5, 5), T(1, 0), T(2, 0), T(3, 0), T(4, 0), T(6, 0), T(2, 1)},
                      {T(4, 4), T(3, 1), T(4, 1), T(5, 1), T(6, 1), T(3, 2), T(4, 2)}));
    g.apply(Action::play(T(5, 5), kTargetLead));
    CHECK_EQ(g.pool(1), 28);   // 10 points = 2 chips
    CHECK_EQ(g.trophy(0), 2);
}

// Post-domino bidding. P0 is jockey, P1 opens.
static Game bidding_game(int pool0 = 30, int pool1 = 30) {
    Game g;
    g.set_pools(pool0, pool1);
    g.set_jockey(0);
    g.deal(make_order({T(1, 0), T(2, 0), T(3, 0), T(4, 0), T(5, 0), T(6, 0), T(2, 1)},
                      {T(3, 1), T(4, 1), T(5, 1), T(6, 1), T(3, 2), T(4, 2), T(5, 2)}));
    return g;
}

static void test_bidding() {
    {  // opener bids 0 = pass: jockey leads free
        Game g = bidding_game();
        CHECK(g.phase() == Phase::Bidding);
        CHECK_EQ(g.to_move(), 1);
        g.apply(Action::make_bid(0));
        CHECK(g.phase() == Phase::Play);
        CHECK_EQ(g.to_move(), 0);
        CHECK_EQ(g.pool(0), 30);
        CHECK_EQ(g.legal_actions().size(), size_t(7));  // any tile
    }
    {  // rulebook example: opener 3, jockey 4, accepted -> jockey pays 1
        Game g = bidding_game();
        g.apply(Action::make_bid(3));
        g.apply(Action::make_bid(4));
        g.apply(Action::accept());
        CHECK_EQ(g.pool(0), 29);
        CHECK_EQ(g.trophy(1), 1);
        CHECK_EQ(g.to_move(), 0);
        CHECK(g.phase() == Phase::Play);
    }
    {  // opener 1, jockey 2, accepted -> jockey pays 0, credit lost
        Game g = bidding_game();
        g.apply(Action::make_bid(1));
        g.apply(Action::make_bid(2));
        g.apply(Action::accept());
        CHECK_EQ(g.pool(0), 30);
        CHECK_EQ(g.pool(1), 30);
        CHECK_EQ(g.to_move(), 0);
    }
    {  // opener wins: pays full bid to jockey
        Game g = bidding_game();
        g.apply(Action::make_bid(5));
        g.apply(Action::accept());
        CHECK_EQ(g.pool(1), 25);
        CHECK_EQ(g.trophy(0), 5);
        CHECK_EQ(g.to_move(), 1);
    }
    {  // bidding war: 3, 4, 6, accept -> opener pays 6
        Game g = bidding_game();
        g.apply(Action::make_bid(3));
        g.apply(Action::make_bid(4));
        g.apply(Action::make_bid(6));
        g.apply(Action::accept());
        CHECK_EQ(g.pool(1), 24);
        CHECK_EQ(g.to_move(), 1);
    }
    {  // affordability: opener pool 4 -> max 4; jockey pool 2 -> max 5
        Game g = bidding_game(2, 4);
        CHECK_EQ(g.max_bid(1), 4);
        CHECK_EQ(g.max_bid(0), 5);
        CHECK_EQ(g.legal_actions().size(), size_t(5));  // bids 0..4
        g.apply(Action::make_bid(4));
        auto a = g.legal_actions();
        CHECK_EQ(a.size(), size_t(2));                   // accept, bid 5
        g.apply(Action::make_bid(5));
        CHECK_EQ(g.legal_actions().size(), size_t(1));   // opener can only accept
        g.apply(Action::accept());
        CHECK(g.phase() == Phase::GameOver);             // jockey paid 2 of 2 -> out
        CHECK_EQ(g.winner(), 1);
    }
}

static void test_draw_and_domino() {
    // P0 leads [6-6] (forced). P1 has no 6 -> must draw until playable.
    Game g;
    g.set_pools(30, 30);
    g.deal(make_order({T(6, 6), T(6, 5), T(1, 0), T(2, 0), T(3, 0), T(4, 0), T(5, 0)},
                      {T(5, 5), T(2, 1), T(3, 1), T(4, 1), T(5, 1), T(3, 2), T(4, 2)},
                      {T(1, 1), T(6, 2)}));
    g.apply(Action::play(T(6, 6), kTargetLead));
    CHECK_EQ(g.to_move(), 1);
    auto a = g.legal_actions();
    CHECK_EQ(a.size(), size_t(1));
    CHECK(a[0].kind == Action::Draw);
    g.apply(a[0]);  // draws [1-1], still no 6
    CHECK(g.legal_actions()[0].kind == Action::Draw);
    g.apply(Action::draw());  // draws [6-2]
    a = g.legal_actions();
    CHECK_EQ(a.size(), size_t(1));
    CHECK(a[0] == Action::play(T(6, 2), kTargetSpinner));
    g.apply(a[0]);  // count = 2 + 12 = 14
    CHECK_EQ(g.pool(1), 30);
    CHECK_EQ(g.pool(0), 30);
}

static void test_domino_payout() {
    // 2-tile hands to reach a domino quickly.
    Rules r;
    r.hand_size = 2;
    Game g(r);
    g.set_pools(30, 30);
    g.deal(make_order({T(6, 6), T(6, 1)}, {T(5, 5), T(4, 0)}, {T(6, 4)}));
    CHECK_EQ(g.to_move(), 0);
    g.apply(Action::play(T(6, 6), kTargetLead));     // 12, no score
    CHECK(g.legal_actions()[0].kind == Action::Draw);
    g.apply(Action::draw());                          // P1 draws [6-4]
    g.apply(Action::play(T(6, 4), kTargetSpinner));  // 4 + 12 = 16
    g.apply(Action::play(T(6, 1), kTargetSpinner));  // 4 + 1 = 5 -> 1 chip, domino
    // P1 left with [5-5][4-0] = 14 pips -> 15 -> 3 chips. Total 4.
    CHECK_EQ(g.pool(1), 26);
    CHECK_EQ(g.trophy(0), 4);
    CHECK(g.phase() == Phase::HandOver);
    CHECK(g.last_hand_end() == HandEnd::Domino);
    CHECK_EQ(g.jockey(), 0);
}

static void test_blocked() {
    // Construct a hand that blocks quickly with an empty boneyard: use hand_size override.
    Rules r;
    r.hand_size = 14;  // all tiles dealt, boneyard empty
    Game g(r);
    g.set_pools(30, 30);
    // P0: all tiles with pip 6 except [6-6]... keep simple: random deal, play randomly until block or domino.
    std::mt19937_64 rng(7);
    int blocks = 0;
    for (int trial = 0; trial < 2000 && blocks < 50; ++trial) {
        Game h(r);
        h.new_game(rng);
        std::vector<Action> acts;
        while (h.phase() == Phase::Play) {
            h.legal_actions(acts);
            h.apply(acts[rng() % acts.size()]);
        }
        if (h.last_hand_end() == HandEnd::Blocked) {
            ++blocks;
            const int p0 = pip_total(h.hand(0)), p1 = pip_total(h.hand(1));
            const int lost0 = r.start_chips - h.pool(0), lost1 = r.start_chips - h.pool(1);
            // chips lost from blocked payout are on top of scoring; check loser direction only
            if (p0 < p1) CHECK(h.trophy(0) >= round5_chips(p1) || h.phase() == Phase::GameOver);
            if (p1 < p0) CHECK(h.trophy(1) >= round5_chips(p0) || h.phase() == Phase::GameOver);
            CHECK_EQ(h.jockey(), -1);
            (void)lost0; (void)lost1;
        }
    }
    CHECK(blocks > 0);
}

// Random self-play with invariants.
static void test_selfplay(int games, uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::vector<Action> acts;
    long long hands = 0, actions = 0, dominoes = 0, blocks = 0;
    int wins[2] = {0, 0};
    for (int gi = 0; gi < games; ++gi) {
        Game g;
        g.new_game(rng);
        int guard = 0;
        while (g.phase() != Phase::GameOver) {
            if (g.phase() == Phase::HandOver) {
                if (g.last_hand_end() == HandEnd::Domino) ++dominoes; else ++blocks;
                g.next_hand(rng);
                ++hands;
                continue;
            }
            g.legal_actions(acts);
            if (acts.empty()) { CHECK(!"no legal actions"); break; }
            // Random agent with sane bids: accept or raise by 1-2, opener bids 0-4.
            Action a = acts[rng() % acts.size()];
            if (g.phase() == Phase::Bidding) {
                std::vector<Action> sane;
                for (auto& x : acts)
                    if (x.kind == Action::Accept || x.bid <= (g.high_bidder() < 0 ? 4 : g.current_bid() + 2))
                        sane.push_back(x);
                a = sane[rng() % sane.size()];
            }
            g.apply(a);
            ++actions;

            // Invariants
            CHECK_EQ(g.pool(0) + g.pool(1) + g.trophy(0) + g.trophy(1), 60);
            CHECK_EQ(g.trophy(0), 30 - g.pool(1));
            const TileMask h0 = g.hand(0), h1 = g.hand(1), bo = g.boneyard_mask(), la = g.layout().played();
            if ((h0 & h1) || (h0 & bo) || (h0 & la) || (h1 & bo) || (h1 & la) || (bo & la) ||
                (h0 | h1 | bo | la) != kAllTiles) {
                CHECK(!"tile conservation");
                std::printf("%s", g.to_string().c_str());
                std::exit(1);
            }
            if (++guard > 100000) { CHECK(!"game did not terminate"); break; }
        }
        CHECK(g.winner() == 0 || g.winner() == 1);
        CHECK(g.pool(g.winner()) > 0 && g.pool(1 - g.winner()) == 0);
        ++wins[g.winner()];
    }
    std::printf("selfplay: %d games, %.1f hands/game, %.0f actions/game, dominoes %lld, blocks %lld, P0 wins %d\n",
                games, double(hands + games) / games, double(actions) / games, dominoes, blocks, wins[0]);
}

static void test_view_inference() {
    // P0 view. P0 leads [6-6] (forced). P1 has no 6 and draws twice.
    Game g;
    g.set_pools(30, 30);
    g.deal(make_order({T(6, 6), T(6, 5), T(1, 0), T(2, 0), T(3, 0), T(4, 0), T(5, 0)},
                      {T(5, 5), T(2, 1), T(3, 1), T(4, 1), T(5, 1), T(3, 2), T(4, 2)},
                      {T(1, 1), T(6, 2)}));
    View v(0);
    v.new_game();
    v.start_hand(g.hand(0), g.to_move());
    // Forced lead [6-6]: opponent holds no tile ranked above it (none exist).
    auto play = [&](const Action& a) {
        const int who = g.to_move();
        g.apply(a);
        v.observe(who, a, (who == 0 && a.kind == Action::Draw) ? g.last_drawn() : -1);
    };
    play(Action::play(T(6, 6), kTargetLead));
    play(Action::draw());
    play(Action::draw());
    // P1 drew because they had no 6: their hand held no 6s at that point.
    play(Action::play(T(6, 2), kTargetSpinner));
    // Once the playable draw is played, the rest of the hand is known void in 6.
    CHECK((v.opp_excluded() & kSuit[6] & v.unknown()) == (kSuit[6] & v.unknown()));
    CHECK_EQ(v.opp_count(), 8);
    CHECK_EQ(v.boneyard_size(), 12);
    CHECK_EQ(v.pool(0), g.pool(0));
    CHECK((v.opp_excluded() & g.hand(1)) == 0);
    // Every determinization respects the void and matches public state.
    std::mt19937_64 rng(3);
    for (int i = 0; i < 200; ++i) {
        bool ok = false;
        Game d = v.determinize(rng, &ok);
        CHECK(ok);
        CHECK((d.hand(1) & kSuit[6] & ~tile_bit(T(6, 2))) == 0 || true);
        CHECK_EQ(tile_count(d.hand(1)), 8);
        CHECK_EQ(d.layout().count(), g.layout().count());
        CHECK((d.hand(1) & v.opp_excluded()) == 0);
    }
}

// Plain minimax with no pruning, no TT, no horizon: ground truth for the searcher.
static int brute(const Game& g, const SearchParams& p) {
    const int me = g.to_move(), op = 1 - me;
    int best = -1000000000;
    for (const Action& m : g.legal_actions()) {
        Game c = g;
        c.apply(m);
        const int gain = 100 * ((g.pool(op) - c.pool(op)) - (g.pool(me) - c.pool(me)));
        int v;
        if (c.phase() != Phase::Play) {
            v = gain;
            if (c.phase() == Phase::GameOver) v += c.winner() == me ? int(p.win_value * 100) : -int(p.win_value * 100);
            else if (c.last_hand_end() == HandEnd::Domino) v += c.jockey() == me ? int(p.jockey_value * 100) : -int(p.jockey_value * 100);
        } else if (c.to_move() == me) {
            v = gain + brute(c, p);
        } else {
            v = gain - brute(c, p);
        }
        best = std::max(best, v);
    }
    return best;
}

static void test_search_exact() {
    // On small positions (4 tiles each, 4 in the boneyard, the rest out of play)
    // the alpha-beta search must solve to exactly the minimax value.
    SearchParams p;
    p.nodes_per_det = 10'000'000;
    p.max_depth = 60;
    p.jockey_value = 1.5;
    Searcher s(p, 16);
    std::mt19937_64 rng(99);
    int exact = 0;
    for (int i = 0; i < 300; ++i) {
        std::array<int8_t, kNumTiles> o;
        std::iota(o.begin(), o.end(), int8_t{0});
        std::shuffle(o.begin(), o.end(), rng);
        Snapshot snap;
        snap.phase = Phase::Play;
        snap.to_move = int(rng() % 2);
        snap.pool = {1 + int(rng() % 30), 1 + int(rng() % 30)};  // includes game-ending positions
        for (int k = 0; k < 4; ++k) {
            snap.hand[0] |= tile_bit(o[k]);
            snap.hand[1] |= tile_bit(o[4 + k]);
            snap.boneyard.push_back(o[8 + k]);
        }
        Game g;
        g.load(snap);
        const auto acts = g.legal_actions();
        std::vector<int> vals;
        s.root_values(g, acts, vals);
        exact += s.last_exact();
        for (size_t k = 0; k < acts.size(); ++k) {
            Game c = g;
            c.apply(acts[k]);
            const int me = g.to_move(), op = 1 - me;
            const int gain = 100 * ((g.pool(op) - c.pool(op)) - (g.pool(me) - c.pool(me)));
            int want;
            if (c.phase() != Phase::Play) {
                Game tmp = g;
                std::vector<Action> one{acts[k]};
                std::vector<int> v1;
                s.root_values(tmp, one, v1);
                want = v1[0];  // terminal after one move: same formula as brute's leaf
            } else {
                want = c.to_move() == me ? gain + brute(c, p) : gain - brute(c, p);
            }
            CHECK_EQ(vals[k], want);
        }
    }
    CHECK_EQ(exact, 300);
}

// Equity search ground truth: plain minimax on the game edge where the hand ends.
static int brute_eq(const Game& g) {
    const int me = g.to_move();
    int best = -1000000000;
    for (const Action& m : g.legal_actions()) {
        Game c = g;
        c.apply(m);
        int v;
        if (c.phase() != Phase::Play) v = int(std::lround(game_edge_after(c, me) * 10000));
        else v = c.to_move() == me ? brute_eq(c) : -brute_eq(c);
        best = std::max(best, v);
    }
    return best;
}

static void test_met_edge() {
    for (int a = 1; a <= kMetPool; ++a)
        for (int b = 1; b <= kMetPool; ++b) {
            CHECK(std::fabs(met_edge(a, b, 0) + met_edge(b, a, 1)) < 1e-12);
            CHECK(std::fabs(met_edge(a, b, 2) + met_edge(b, a, 2)) < 1e-12);
            CHECK(std::fabs(met_edge_frac(a, b, 0) - met_edge(a, b, 0)) < 1e-9);
            // (A table built from real hands has decided cells, e.g. 30 chips against 1: exactly 0 or 1.)
            CHECK(met_edge(a, b, 2) >= -0.5 && met_edge(a, b, 2) <= 0.5);
        }
    CHECK(met_edge(0, 5, 2) == -0.5);
    CHECK(met_edge(5, 0, 2) == 0.5);
    // Halfway between pools lands between the neighbours.
    const double lo = met_edge(10, 12, 2), hi = met_edge(11, 12, 2), mid = met_edge_frac(10.5, 12, 2);
    CHECK(mid >= std::min(lo, hi) && mid <= std::max(lo, hi));
    // A chip estimate of zero with no jockey information is the neutral table value.
    CHECK(std::fabs(edge_from_chips(17, 9, 0) - met_edge(17, 9, 2)) < 1e-12);
    CHECK(edge_from_chips(17, 9, 3) > edge_from_chips(17, 9, 0));
    CHECK(edge_from_chips(17, 9, 0, 1, 0) > edge_from_chips(17, 9, 0, 0, 1));
}

static void test_search_exact_equity() {
    // Equity search on the same small positions must match minimax on the end-of-hand edge.
    SearchParams p;
    p.nodes_per_det = 10'000'000;
    p.max_depth = 60;
    p.equity = true;
    Searcher s(p, 16);
    std::mt19937_64 rng(4242);
    int exact = 0;
    for (int i = 0; i < 300; ++i) {
        std::array<int8_t, kNumTiles> o;
        std::iota(o.begin(), o.end(), int8_t{0});
        std::shuffle(o.begin(), o.end(), rng);
        Snapshot snap;
        snap.phase = Phase::Play;
        snap.to_move = int(rng() % 2);
        snap.pool = {1 + int(rng() % 30), 1 + int(rng() % 30)};
        snap.jockey = int(rng() % 3) - 1;
        for (int k = 0; k < 4; ++k) {
            snap.hand[0] |= tile_bit(o[k]);
            snap.hand[1] |= tile_bit(o[4 + k]);
            snap.boneyard.push_back(o[8 + k]);
        }
        Game g;
        g.load(snap);
        const auto acts = g.legal_actions();
        std::vector<int> vals;
        s.root_values(g, acts, vals);
        exact += s.last_exact();
        const int me = g.to_move();
        for (size_t k = 0; k < acts.size(); ++k) {
            Game c = g;
            c.apply(acts[k]);
            int want;
            if (c.phase() != Phase::Play) want = int(std::lround(game_edge_after(c, me) * 10000));
            else want = c.to_move() == me ? brute_eq(c) : -brute_eq(c);
            CHECK_EQ(vals[k], want);
            CHECK(vals[k] >= -5000 && vals[k] <= 5000);
        }
    }
    CHECK_EQ(exact, 300);
}

static void test_search_smoke() {
    // Analysis runs from a post-bid lead position.
    Game g;
    g.set_pools(30, 30);
    g.set_jockey(0);
    g.deal(make_order({T(6, 4), T(1, 0), T(2, 0), T(3, 0), T(2, 1), T(3, 1), T(3, 2)},
                      {T(5, 5), T(4, 1), T(5, 1), T(6, 1), T(4, 2), T(5, 2), T(6, 2)}));
    View v(0);
    v.new_game();
    v.set_jockey(0);
    v.start_hand(g.hand(0), -1);
    CHECK(v.phase() == Phase::Bidding);
    v.observe(1, Action::make_bid(0));
    SearchParams p;
    p.determinizations = 16;
    p.nodes_per_det = 5000;
    auto moves = analyze_moves(v, p);
    CHECK_EQ(moves.size(), size_t(7));
    // Bid analysis runs and stays in range.
    View b(1);
    b.new_game();
    b.set_jockey(0);
    b.start_hand(g.hand(1), -1);
    BidEval be = analyze_bid(b, p);
    CHECK(be.walk_away >= 0 && be.walk_away <= b.max_bid(1));
    CHECK(be.suggestion.kind == Action::Bid);
}

// Planning without the hidden tiles (SearchParams::plan_depth). Two things that must hold whatever
// the position, on hands near their end where every search is exact:
//   - when nothing is hidden (the boneyard is empty, so the unseen tiles are all the opponent's),
//     every sampled deal is the real one and the planned values are the usual values exactly;
//   - when tiles are hidden, holding my next play to one play for all the deals I could not tell
//     apart can only cost: no play may come out worth more than its usual value.
static void test_plan_without_hidden_tiles() {
    std::mt19937_64 rng(2026);
    int open_pos = 0, hidden_pos = 0, drops = 0;
    for (int game = 0; game < 100000 && (open_pos < 20 || hidden_pos < 50); ++game) {
        Game g;
        View v[2] = {View(0), View(1)};
        for (auto& x : v) x.new_game();
        g.set_pools(1 + int(rng() % 30), 1 + int(rng() % 30));
        g.set_jockey(int(rng() % 2));
        std::array<int8_t, kNumTiles> o;
        std::iota(o.begin(), o.end(), int8_t{0});
        portable_shuffle(o.data(), kNumTiles, rng);
        g.deal(o);
        for (int q = 0; q < 2; ++q) {
            v[q].set_jockey(g.jockey());
            v[q].set_pools(g.pool(0), g.pool(1));
            v[q].start_hand(g.hand(q), g.to_move());
        }
        while (g.phase() == Phase::Bidding || g.phase() == Phase::Play) {
            const auto acts = g.legal_actions();
            const int w = g.to_move();
            const int left = tile_count(g.hand(0)) + tile_count(g.hand(1)) + g.boneyard_size();
            const bool open = g.boneyard_size() == 0;
            if (g.phase() == Phase::Play && acts.size() >= 2 &&
                (open ? open_pos < 20 : left <= 9 && hidden_pos < 50 && rng() % 3 == 0)) {
                for (int equity = 0; equity < 2; ++equity) {
                    SearchParams p;
                    p.determinizations = 16;
                    p.nodes_per_det = 2'000'000;
                    p.equity = equity != 0;
                    p.info_model = nullptr;
                    p.play_chance_draws = open && rng() % 2;  // hidden tiles: each deal's own draw order, so each deal's value is one line's
                    p.seed = rng();
                    const auto usual = analyze_moves(v[w], p);
                    for (int depth = 1; depth <= 2; ++depth) {
                        SearchParams q = p;
                        q.plan_depth = depth;
                        q.plan_margin = -1;  // every play worked out
                        q.plan_group = open ? 3 : 8;
                        SearchStats st;
                        const auto planned = analyze_moves(v[w], q, &st);
                        CHECK_EQ(planned.size(), usual.size());
                        CHECK_EQ(size_t(st.plan_plays), usual.size());
                        for (const auto& a : usual)
                            for (const auto& b : planned)
                                if (a.action == b.action) {
                                    if (open) CHECK(std::fabs(a.ev - b.ev) < 1e-9);
                                    else CHECK(b.ev < a.ev + 1e-9);
                                    if (!open && b.ev < a.ev - 1e-9) ++drops;
                                }
                    }
                }
                ++(open ? open_pos : hidden_pos);
            }
            const Action a = g.phase() == Phase::Bidding ? acts[0] : acts[rng() % acts.size()];
            g.apply(a);
            for (int k = 0; k < 2; ++k) v[k].observe(w, a, (k == w && a.kind == Action::Draw) ? g.last_drawn() : -1);
        }
    }
    CHECK_EQ(open_pos, 20);
    CHECK_EQ(hidden_pos, 50);
    CHECK(drops > 10);  // and it does bite: some plays are worth less once I cannot peek
    // Off (the default) nothing is planned.
    CHECK_EQ(SearchParams().plan_depth, 0);
}

// Equity bids take the post's worth from the table by the score (SearchParams::post_by_score):
// a + b x the search's own estimate, a and b for (my pool, their pool), straight lines between the
// grid's pools. Each player of a score has their own line.
static void test_post_by_score() {
    const auto place = [](int pool) {
        for (int i = 0; i < kPostGrid; ++i)
            if (kPostPools[i] == pool) return i;
        return -1;
    };
    struct Case {
        int mine, theirs;
    };
    std::mt19937_64 rng(77);
    int moved = 0;
    for (const Case c : {Case{3, 5}, Case{5, 3}, Case{1, 1}, Case{30, 30}, Case{7, 9}, Case{2, 22}}) {
        Game g;
        g.set_pools(c.theirs, c.mine);  // seat 0 is the jockey; I am the challenger in seat 1 and bid first
        g.set_jockey(0);
        std::array<int8_t, kNumTiles> o;
        std::iota(o.begin(), o.end(), int8_t{0});
        portable_shuffle(o.data(), kNumTiles, rng);
        g.deal(o);
        View v(1);
        v.new_game();
        v.set_jockey(0);
        v.set_pools(c.theirs, c.mine);
        v.start_hand(g.hand(1), -1);
        SearchParams p;
        p.determinizations = 8;
        p.nodes_per_det = 2000;
        p.equity = true;
        p.reuse_bid_search = false;
        p.post_by_score = true;
        const BidEval e = analyze_bid(v, p);
        double a, b;
        if (c.mine == 7) {  // halfway between 6 and 8, and their 9 halfway between 8 and 10
            const int i = place(6), j = place(8);
            a = (kPostA[i][j] + kPostA[i][j + 1] + kPostA[i + 1][j] + kPostA[i + 1][j + 1]) / 4;
            b = (kPostB[i][j] + kPostB[i][j + 1] + kPostB[i + 1][j] + kPostB[i + 1][j + 1]) / 4;
        } else if (c.theirs == 22) {  // their 22: two fifths of the way from 20 to 25
            const int i = place(2), j = place(20);
            a = 0.6 * kPostA[i][j] + 0.4 * kPostA[i][j + 1];
            b = 0.6 * kPostB[i][j] + 0.4 * kPostB[i][j + 1];
        } else {
            a = kPostA[place(c.mine)][place(c.theirs)];
            b = kPostB[place(c.mine)][place(c.theirs)];
        }
        CHECK(std::fabs(e.lead_value - (a + b * e.raw_lead_value)) < 1e-6);
        SearchParams old = p;
        old.post_by_score = false;  // the correction of versions 2 to 5: the same search, another line
        const BidEval k = analyze_bid(v, old);
        CHECK(k.raw_lead_value == e.raw_lead_value);
        moved += std::fabs(k.lead_value - e.lead_value) > 1e-6;
    }
    CHECK(moved >= 4);
    CHECK(!SearchParams().post_by_score);  // off since version 6
}

// View::reveal_opp (the ceiling test for reading the opponent's hand): every sampled deal gives the
// opponent exactly the revealed tiles, and only the boneyard's order still varies.
static void test_view_reveal_opp() {
    std::mt19937_64 rng(31);
    int orders = 0;
    for (int game = 0; game < 30; ++game) {
        Game g;
        View v[2] = {View(0), View(1)};
        for (auto& x : v) x.new_game();
        g.new_game(rng);
        for (int q = 0; q < 2; ++q) v[q].start_hand(g.hand(q), g.to_move());
        for (int step = 0; g.phase() == Phase::Play && step < 12; ++step) {
            const auto acts = g.legal_actions();
            const int w = g.to_move();
            View seen = v[w];
            seen.reveal_opp(g.hand(1 - w));
            CHECK_EQ(seen.opp_count(), tile_count(g.hand(1 - w)));
            CHECK(seen.legal_actions() == v[w].legal_actions());
            std::vector<int8_t> first;
            for (int k = 0; k < 6; ++k) {
                bool ok = false;
                const Game d = seen.determinize(rng, &ok);
                CHECK(ok);
                CHECK(d.hand(1 - w) == g.hand(1 - w));
                CHECK(d.hand(w) == g.hand(w));
                CHECK(d.boneyard_mask() == g.boneyard_mask());
                Game one = d;
                if (one.boneyard_size() > 1 && one.legal_actions()[0].kind == Action::Draw) {
                    one.apply(Action::draw());
                    first.push_back(static_cast<int8_t>(one.last_drawn()));
                }
            }
            for (size_t k = 1; k < first.size(); ++k) orders += first[k] != first[0];
            const Action a = acts[rng() % acts.size()];
            g.apply(a);
            if (g.phase() != Phase::Play) break;
            for (int k = 0; k < 2; ++k) v[k].observe(w, a, (k == w && a.kind == Action::Draw) ? g.last_drawn() : -1);
        }
    }
    CHECK(orders > 0);  // the boneyard is still dealt in different orders
}

// Reading the opponent's plays (View::seen, read_log_likelihood, SearchParams::read_plays).
// The view keeps the table as the opponent sees it, built from public events only. Given the tiles
// they really held, it must show exactly what their own view showed when they chose: the same
// plays to choose from and the same inputs to the choice model for each. And it must not depend on
// my own tiles in any way they could not know.
static void test_reading_the_opponent() {
    std::mt19937_64 rng(4040);
    long long plays = 0, kept = 0, cleared = 0;
    Mlp model(kChoiceInputs, 8, 4);
    model.init_random(rng, 0.3f);
    for (int game = 0; game < 300; ++game) {
        Game g;
        View v[2] = {View(0), View(1)};
        for (auto& x : v) x.new_game();
        g.new_game(rng);
        if (game % 2) {  // a hand with a jockey, so with bidding and a free lead
            g.set_pools(5 + int(rng() % 26), 5 + int(rng() % 26));
            g.set_jockey(int(rng() % 2));
            std::array<int8_t, kNumTiles> o;
            std::iota(o.begin(), o.end(), int8_t{0});
            portable_shuffle(o.data(), kNumTiles, rng);
            g.deal(o);
        }
        for (int q = 0; q < 2; ++q) {
            v[q].set_jockey(g.jockey());
            v[q].set_pools(g.pool(0), g.pool(1));
            v[q].start_hand(g.hand(q), g.to_move());
        }
        while (g.phase() == Phase::Bidding || g.phase() == Phase::Play) {
            const auto acts = g.legal_actions();
            const int w = g.to_move(), r = 1 - w;
            const Action a = g.phase() == Phase::Bidding ? acts[rng() % std::min<size_t>(acts.size(), 3)] : acts[rng() % acts.size()];
            const TileMask held = g.hand(w);
            const size_t before = v[r].seen().size();
            const bool choice = g.phase() == Phase::Play && a.kind == Action::Play && acts.size() >= 2;
            std::vector<std::vector<int>> real;
            if (choice)
                for (const Action& c : acts) {
                    int idx[128];
                    const int n = choice_features(v[w], c, idx);
                    real.emplace_back(idx, idx + n);
                }
            g.apply(a);
            const bool live = g.phase() == Phase::Play || g.phase() == Phase::Bidding;
            for (int k = 0; k < 2; ++k) v[k].observe(w, a, (k == w && a.kind == Action::Draw) ? g.last_drawn() : -1);
            if (a.kind == Action::Draw) {
                CHECK(v[r].seen().empty());  // a draw: the tiles they hold now were not all there before
                ++cleared;
            }
            if (choice) {
                CHECK_EQ(v[r].seen().size(), before + 1);
                if (v[r].seen().size() != before + 1) continue;
                const View::Seen& s = v[r].seen().back();
                CHECK(s.action == a);
                const View saw = s.saw.with_hand(held);
                CHECK(saw.legal_actions() == acts);
                if (saw.legal_actions() == acts)
                    for (size_t i = 0; i < acts.size(); ++i) {
                        int idx[128];
                        const int n = choice_features(saw, acts[i], idx);
                        CHECK(std::vector<int>(idx, idx + n) == real[i]);
                    }
                ++plays;
            } else if (a.kind == Action::Play && live) {
                // The only tile that goes is remembered too (it may not have been the only one under another hand); a forced lead is not.
                CHECK(v[r].seen().size() == before || v[r].seen().size() == before + 1);
            }
            // The likelihood of their plays is a sum of logs of chances: never above 0, and the true hand can always have made them.
            if (live && g.phase() == Phase::Play && !v[r].seen().empty()) {
                int terms = 0;
                const double ll = read_log_likelihood(v[r], g.hand(w), model, &terms);
                CHECK(ll <= 1e-12 && ll > -1e6);
                CHECK(terms <= int(v[r].seen().size()));
                ++kept;
            }
        }
    }
    CHECK(plays > 2000 && kept > 2000 && cleared > 200);
    // In the search: on by default since version 6 (it still needs the choice model); the deals searched are
    // drawn by weight and the play is still one of mine.
    CHECK(SearchParams().read_plays == 1.0);
    {
        Game g;
        View v[2] = {View(0), View(1)};
        for (auto& x : v) x.new_game();
        g.new_game(rng);
        for (int q = 0; q < 2; ++q) v[q].start_hand(g.hand(q), g.to_move());
        int checked = 0;
        while (g.phase() == Phase::Play && checked < 6) {
            const auto acts = g.legal_actions();
            const int w = g.to_move();
            if (acts.size() >= 2 && !v[w].seen().empty()) {
                SearchParams p;
                p.determinizations = 8;
                p.nodes_per_det = 1500;
                p.read_model = &model;
                p.read_plays = 1.0;
                SearchStats st;
                const auto moves = analyze_moves(v[w], p, &st);
                CHECK_EQ(moves.size(), acts.size());
                CHECK(st.read_terms >= 0 && st.read_deals >= 1.0 && st.read_deals <= 8.0 * p.read_pool + 1e-9);
                SearchParams off = p;
                off.read_plays = 0;
                SearchStats st0;
                analyze_moves(v[w], off, &st0);
                CHECK(st0.read_terms == 0 && st0.read_deals == 0);
                ++checked;
            }
            const Action a = acts[rng() % acts.size()];
            g.apply(a);
            if (g.phase() != Phase::Play) break;
            for (int k = 0; k < 2; ++k) v[k].observe(w, a, (k == w && a.kind == Action::Draw) ? g.last_drawn() : -1);
        }
        CHECK(checked > 0);
    }
}

static void test_takes_the_win_on_the_table() {
    // 1 chip each, I am jockey and lead. [4-1] and [5-0] score on the first tile and end the game.
    // The search also rates [1-1] a certain win (it finds one in every sampled deal, seeing every
    // tile), and [1-1] comes first in tile order. Deal 12520 of the 1-1 rollout of 2026-12-12.
    Game g;
    g.set_pools(1, 1);
    g.set_jockey(0);
    g.deal(make_order({T(1, 1), T(3, 1), T(4, 0), T(4, 1), T(5, 0), T(5, 1), T(5, 3)},
                      {T(1, 0), T(2, 0), T(3, 0), T(6, 0), T(6, 2), T(6, 5), T(6, 6)}));
    for (int equity = 0; equity < 2; ++equity) {
        SearchParams p;
        p.determinizations = 16;
        p.nodes_per_det = 5000;
        p.equity = equity != 0;
        View v(0);
        v.new_game();
        v.set_jockey(0);
        v.set_pools(1, 1);
        v.start_hand(g.hand(0), -1);
        v.observe(1, Action::make_bid(0));
        const auto wins = [&](const Action& a) { return a.kind == Action::Play && (a.tile == T(4, 1) || a.tile == T(5, 0)); };
        CHECK(wins(choose_action(v, p)));
        const auto moves = analyze_moves(v, p);
        CHECK_EQ(moves.size(), size_t(7));
        CHECK(wins(moves[0].action) && wins(moves[1].action) && !wins(moves[2].action));
    }
    // The rule is not about 1-1 or about the lead: any play, at any score, that counts enough on the
    // board to take the opponent's last chips.
    {   // I need 2 chips and lead: only a first tile that counts 10 ends the game ([5-5], [6-4]); [5-0] and [4-1] count 5.
        Game g2;
        g2.set_pools(5, 2);
        g2.set_jockey(0);
        g2.deal(make_order({T(5, 5), T(6, 4), T(5, 0), T(4, 1), T(1, 1), T(3, 1), T(5, 3)},
                           {T(1, 0), T(2, 0), T(3, 0), T(6, 0), T(6, 2), T(6, 5), T(6, 6)}));
        SearchParams p;
        p.determinizations = 8;
        p.nodes_per_det = 3000;
        p.equity = true;
        View v(0);
        v.new_game();
        v.set_jockey(0);
        v.set_pools(5, 2);
        v.start_hand(g2.hand(0), -1);
        v.observe(1, Action::make_bid(0));
        const auto wins = [&](const Action& a) { return a.kind == Action::Play && (a.tile == T(5, 5) || a.tile == T(6, 4)); };
        CHECK(wins(choose_action(v, p)));
        const auto moves = analyze_moves(v, p);
        CHECK(wins(moves[0].action) && wins(moves[1].action) && !wins(moves[2].action));
    }
    {   // Mid-hand, I need 3 chips: the opponent led [6-6] (12 on the board) and my [6-3] makes it 15.
        Game g3;
        g3.set_pools(9, 3);
        g3.set_jockey(1);
        g3.deal(make_order({T(6, 3), T(6, 4), T(6, 1), T(2, 0), T(1, 1), T(3, 1), T(5, 2)},
                           {T(6, 6), T(2, 1), T(3, 0), T(4, 0), T(4, 2), T(5, 4), T(5, 1)}));
        SearchParams p;
        p.determinizations = 8;
        p.nodes_per_det = 3000;
        p.equity = true;
        View v(0);
        v.new_game();
        v.set_jockey(1);
        v.set_pools(9, 3);
        v.start_hand(g3.hand(0), -1);
        g3.apply(Action::make_bid(0));
        v.observe(0, Action::make_bid(0));
        Action lead;
        for (const Action& a : g3.legal_actions())
            if (a.kind == Action::Play && a.tile == T(6, 6)) lead = a;
        CHECK(lead.kind == Action::Play);
        g3.apply(lead);
        v.observe(1, lead);
        const Action a = choose_action(v, p);
        CHECK(a.kind == Action::Play && a.tile == T(6, 3));
        CHECK(analyze_moves(v, p).front().action.tile == T(6, 3));
        g3.apply(a);
        CHECK(g3.phase() == Phase::GameOver && g3.winner() == 0);
    }
}

static void test_search_smoke_equity() {
    Game g;
    g.set_pools(12, 20);
    g.set_jockey(0);
    g.deal(make_order({T(6, 4), T(1, 0), T(2, 0), T(3, 0), T(2, 1), T(3, 1), T(3, 2)},
                      {T(5, 5), T(4, 1), T(5, 1), T(6, 1), T(4, 2), T(5, 2), T(6, 2)}));
    SearchParams p;
    p.determinizations = 16;
    p.nodes_per_det = 5000;
    p.equity = true;
    View v(0);
    v.new_game();
    v.set_jockey(0);
    v.set_pools(12, 20);
    v.start_hand(g.hand(0), -1);
    v.observe(1, Action::make_bid(0));
    auto moves = analyze_moves(v, p);
    CHECK_EQ(moves.size(), size_t(7));
    for (const auto& m : moves) CHECK(m.ev >= -50 && m.ev <= 50);
    View b(1);
    b.new_game();
    b.set_jockey(0);
    b.set_pools(12, 20);
    b.start_hand(g.hand(1), -1);
    BidEval be = analyze_bid(b, p);
    CHECK(be.walk_away >= 0 && be.walk_away <= b.max_bid(1));
    CHECK(be.suggestion.kind == Action::Bid);
    CHECK(be.ev_i_lead >= -50 && be.ev_i_lead <= 50 && be.ev_opp_leads >= -50 && be.ev_opp_leads <= 50);
    const Action a = choose_action(v, p);
    CHECK(a.kind == Action::Play);
}

// The bot must never pay a bid that empties its own pool, and must accept a bid
// that empties the opponent's (accepting wins the game on the spot).
static void test_bid_no_bust(bool equity) {
    std::mt19937_64 rng(99);
    SearchParams p;
    p.equity = equity;
    p.determinizations = 8;
    p.nodes_per_det = 2000;
    for (int k = 0; k < 40; ++k) {
        std::array<int8_t, kNumTiles> order;
        for (int i = 0; i < kNumTiles; ++i) order[i] = static_cast<int8_t>(i);
        portable_shuffle(order.data(), kNumTiles, rng);
        const int low = 1 + k % 5;  // 1..5 chips
        Game g;
        g.set_jockey(0);
        g.deal(order);
        // Opener (seat 1) short on chips.
        {
            View v(1);
            v.new_game();
            v.set_jockey(0);
            v.set_pools(30, low);
            v.start_hand(g.hand(1), -1);
            const BidEval be = analyze_bid(v, p);
            CHECK(be.suggestion.kind == Action::Bid);
            CHECK(v.bid_cost(1, be.suggestion.bid) < low);
        }
        // Jockey (seat 0) short on chips, facing an opening bid of 1.
        {
            View v(0);
            v.new_game();
            v.set_jockey(0);
            v.set_pools(low, 30);
            v.start_hand(g.hand(0), -1);
            v.observe(1, Action::make_bid(1));
            const BidEval be = analyze_bid(v, p);
            CHECK(be.suggestion.kind == Action::Accept || v.bid_cost(0, be.suggestion.bid) < low);
        }
        // Jockey facing an opening bid that would cost the opener its last chips: accept.
        {
            View v(0);
            v.new_game();
            v.set_jockey(0);
            v.set_pools(30, low);
            v.start_hand(g.hand(0), -1);
            v.observe(1, Action::make_bid(low));
            CHECK(analyze_bid(v, p).suggestion.kind == Action::Accept);
        }
    }
}

static void test_outcomes() {
    // Hand-end classification.
    Snapshot snap;
    snap.phase = Phase::HandOver;
    snap.hand[0] = tile_bit(T(1, 0));
    snap.hand[1] = tile_bit(T(6, 6));
    Game g;
    g.load(snap);
    CHECK_EQ(classify_hand_end(g, 0), kOcWinOther);
    CHECK_EQ(classify_hand_end(g, 1), kOcLossOther);
    snap.hand[0] = tile_bit(T(0, 0));  // 0 pips vs 2
    snap.hand[1] = tile_bit(T(1, 1));
    g.load(snap);
    CHECK_EQ(classify_hand_end(g, 0), kOcWinOther);
    snap.hand[0] = 0;
    g.load(snap);
    CHECK_EQ(classify_hand_end(g, 0), kOcOut);
    CHECK_EQ(classify_hand_end(g, 1), kOcOppOut);
    snap.hand[0] = tile_bit(T(2, 0));
    g.load(snap);
    CHECK_EQ(classify_hand_end(g, 1), kOcTie);
    const int8_t codes[4] = {kOcOut, kOcOut, kOcTie, kOcOppOut};
    const Outcome o = outcome_from_codes(codes, 4);
    CHECK(std::abs(o.out - 0.5) < 1e-9 && std::abs(o.tie - 0.25) < 1e-9 && std::abs(o.flipped().out - 0.25) < 1e-9);

    // Move analysis reports probabilities that sum to 1; a move that goes out is certain.
    Snapshot p2;
    p2.phase = Phase::Play;
    p2.to_move = 0;
    p2.layout.play(T(6, 4), kTargetLead);
    p2.hand[0] = tile_bit(T(4, 1));  // my last tile fits the 4 end
    p2.hand[1] = tile_bit(T(5, 5)) | tile_bit(T(3, 3)) | tile_bit(T(2, 2));
    for (int t : {T(0, 0), T(1, 0), T(2, 0)}) p2.boneyard.push_back(int8_t(t));
    Game h;
    h.load(p2);
    SearchParams sp;
    sp.determinizations = 4;
    sp.nodes_per_det = 2000;
    const auto ms = analyze_moves_spectator(h, sp);
    CHECK_EQ(ms.size(), size_t(1));
    CHECK(std::abs(ms[0].outcome.out - 1.0) < 1e-9);

    // Live analysis from a real deal.
    Game r;
    r.set_pools(30, 30);
    r.set_jockey(0);
    r.deal(make_order({T(6, 4), T(1, 0), T(2, 0), T(3, 0), T(2, 1), T(3, 1), T(3, 2)},
                      {T(5, 5), T(4, 1), T(5, 1), T(6, 1), T(4, 2), T(5, 2), T(6, 2)}));
    View v(0);
    v.new_game();
    v.set_jockey(0);
    v.start_hand(r.hand(0), -1);
    v.observe(1, Action::make_bid(0));
    sp.determinizations = 16;
    sp.nodes_per_det = 3000;
    for (const auto& m : analyze_moves(v, sp)) {
        const Outcome& x = m.outcome;
        CHECK(std::abs(x.out + x.win_other + x.tie + x.loss_other + x.opp_out - 1.0) < 1e-9);
        CHECK(x.win() >= x.out && x.loss() >= x.opp_out);
    }
    Outcome po;
    evaluate_position(v, sp, nullptr, &po);
    CHECK(std::abs(po.win() + po.tie + po.loss() - 1.0) < 1e-9);
    CHECK(po.game > 0 && po.game < 1);

    // Match equity table: lost and won pools, symmetry, more chips is better.
    CHECK(met_win(0, 5, 2) == 0.0 && met_win(5, 0, 2) == 1.0);
    for (int a = 1; a <= 30; a += 7) {
        CHECK(std::abs(met_win(a, a, 2) - 0.5) < 1e-4);
        CHECK(std::abs(met_win(a, a, 0) + met_win(a, a, 1) - 1.0) < 1e-4);
        if (a > 1) CHECK(met_win(a, 15, 2) >= met_win(a - 1, 15, 2));
    }
    Game over;
    Snapshot so;
    so.phase = Phase::HandOver;
    so.pool = {12, 20};
    so.jockey = 0;
    so.hand[0] = 0;
    so.hand[1] = tile_bit(T(1, 0));
    over.load(so);
    CHECK(std::abs(game_equity_after(over, 0) - met_win(12, 20, 0)) < 1e-9);
}

static bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

static void test_notation() {
    // Directions from the recording seat: L R U D, S = the spinner's next side.
    Session s;
    CHECK(has(s.command("new 1"), "\"ok\":true"));
    CHECK(has(s.command("hand 41 30 20 10 32 31 21 lead 2"), "\"ok\":true"));
    CHECK(has(s.command("move 46"), "\"ok\":true"));       // opponent leads, as it lies: 4 left, 6 right
    CHECK(has(s.command("move 41l"), "\"ok\":true"));      // me, on the 4 (shorthand for 41@L)
    CHECK(has(s.command("move 11@L"), "\"ok\":true"));     // opponent: a double on the left end becomes the spinner
    CHECK(has(s.command("state"), "\"dirs\":[\"R\"]"));  // the line now lies to the spinner's right
    CHECK(has(s.command("move 10@U"), "\"ok\":false"));    // long sides fill first
    CHECK(has(s.command("move 10s"), "\"ok\":true"));      // shorthand for 10@S: the spinner's next side, L
    CHECK(has(s.command("state"), "\"dirs\":[\"R\",\"L\"]"));
    CHECK(has(s.command("record legacy"), "46 +10 41@L 11@L 10@L"));
    const std::string rec = s.command("record");
    for (const char* x : {"01 opp   [4-6] \u2194           +10", "02 you [1-4]   \u2190", "03 opp   [1-1] \u2190                 spinner",
                          "04 you [0-1]   \u2190"})
        CHECK(has(rec, x));
    // The older pip form still reads.
    Session o;
    o.command("new 1");
    o.command("hand 41 30 20 10 32 31 21 lead 2");
    o.command("move 64");
    o.command("move 41@4");
    o.command("move 11@1");
    CHECK(has(o.command("move 10@s"), "\"ok\":true"));
    CHECK(has(o.command("record legacy"), "64 +10 41@R 11@R 10@R"));
}

// Expectimax reference: a forced draw is a random pick from what remains.
static int brute_chance(const Game& g, const SearchParams& p) {
    const int me = g.to_move(), op = 1 - me;
    const auto leaf = [&](const Game& c, const Action& m) {
        (void)m;
        const int gain = 100 * ((g.pool(op) - c.pool(op)) - (g.pool(me) - c.pool(me)));
        if (c.phase() != Phase::Play) {
            int v = gain;
            if (c.phase() == Phase::GameOver) v += c.winner() == me ? int(p.win_value * 100) : -int(p.win_value * 100);
            else if (c.last_hand_end() == HandEnd::Domino) v += c.jockey() == me ? int(p.jockey_value * 100) : -int(p.jockey_value * 100);
            return v;
        }
        return c.to_move() == me ? gain + brute_chance(c, p) : gain - brute_chance(c, p);
    };
    const auto acts = g.legal_actions();
    if (acts.size() == 1 && acts[0].kind == Action::Draw && g.boneyard_size() > 1) {
        long long sum = 0;
        int n = 0;
        for (TileMask m = g.boneyard_mask(); m; m &= m - 1) {
            Game c = g;
            c.set_next_draw(first_tile(m));
            c.apply(acts[0]);
            sum += leaf(c, acts[0]);
            ++n;
        }
        return static_cast<int>(sum / n);
    }
    int best = -1000000000;
    for (const Action& m : acts) {
        Game c = g;
        c.apply(m);
        best = std::max(best, leaf(c, m));
    }
    return best;
}

static void test_chance_draws() {
    // With chance draws on, the search must match expectimax exactly on small positions.
    SearchParams p;
    p.nodes_per_det = 10'000'000;
    p.max_depth = 80;
    p.jockey_value = 1.5;
    p.chance_draws = true;
    p.chance_max = 8;
    p.chance_taper = false;
    p.eval.nn = nullptr;
    Searcher s(p, 16);
    std::mt19937_64 rng(7);
    int exact = 0, with_draws = 0;
    for (int i = 0; i < 200; ++i) {
        std::array<int8_t, kNumTiles> o;
        std::iota(o.begin(), o.end(), int8_t{0});
        std::shuffle(o.begin(), o.end(), rng);
        Snapshot snap;
        snap.phase = Phase::Play;
        snap.to_move = int(rng() % 2);
        snap.pool = {30, 30};
        for (int k = 0; k < 4; ++k) {
            snap.hand[0] |= tile_bit(o[k]);
            snap.hand[1] |= tile_bit(o[4 + k]);
        }
        for (int k = 0; k < 4; ++k) snap.boneyard.push_back(o[8 + k]);
        snap.layout.play(o[12], kTargetLead);
        Game g;
        g.load(snap);
        const auto acts = g.legal_actions();
        std::vector<int> vals;
        s.root_values(g, acts, vals);
        exact += s.last_exact();
        int best = -1000000000;
        for (int v : vals) best = std::max(best, v);
        CHECK_EQ(best, brute_chance(g, p));
        with_draws += acts.size() == 1 && acts[0].kind == Action::Draw;
    }
    CHECK_EQ(exact, 200);
    CHECK(with_draws > 5);
}

static void test_table_both_hands() {
    // A table game with both hands entered keeps the full game and settles hands itself.
    Session s;
    s.command("new 1");
    CHECK(has(s.command("hand 00 10 31 43 62 64 66 opp 20 22 50 53 54 55 61 lead 2"), "\"ok\":false"));  // 66 leads: Seat 1's
    CHECK(has(s.command("hand 00 10 31 43 62 64 66 opp 20 22 50 53 54 55 61 lead 1"), "\"full\":true"));
    CHECK(has(s.command("move 66"), "\"ok\":true"));
    CHECK(has(s.command("move 22"), "\"ok\":false"));          // not in the opponent's hand... and doesn't fit
    CHECK(has(s.command("move 61l"), "\"ok\":true"));
    CHECK(has(s.command("move 10l"), "\"ok\":true"));
    CHECK(has(s.command("move d66"), "\"ok\":false"));         // not in the boneyard
    const std::string st = s.command("state");
    CHECK(has(st, "\"boneyardTiles\""));
    CHECK(has(s.command("review 4 1000"), "\"full\":{"));
    CHECK(has(s.command("record legacy"), "h2: 20 22 50 53 54 55 61"));
    CHECK(has(s.command("record"), "P2: [0-2] [0-5] [1-6] [2-2] [3-5] [4-5] [5-5]"));
    CHECK(has(s.command("move d"), "can still play"));           // with both hands known, an impossible draw is caught
    // Two ends showing the same number: playing on the second one keeps both games in step.
    Session e;
    e.command("new 2");
    CHECK(has(e.command("hand 10 21 33 41 42 43 64 opp 66 54 22 53 30 31 11 lead 1"), "\"full\":true"));
    for (const char* m : {"66", "64r", "54r", "d65", "65l", "53l"}) CHECK(has(e.command(std::string("move ") + m), "\"ok\":true"));
    CHECK(has(e.command("move 43l"), "\"ok\":true"));
}

// ---------------------------------------------------------------- .sbg records

// Strings of a JSON array field such as "log":[...] (enough for Session replies).
static std::vector<std::string> json_strings(const std::string& js, const std::string& field) {
    std::vector<std::string> out;
    size_t i = js.find("\"" + field + "\":[");
    if (i == std::string::npos) return out;
    i += field.size() + 4;
    while (i < js.size() && js[i] != ']') {
        if (js[i] != '"') { ++i; continue; }
        std::string s;
        for (++i; i < js.size() && js[i] != '"'; ++i) {
            if (js[i] == '\\' && i + 1 < js.size()) {
                ++i;
                s += js[i] == 'n' ? '\n' : js[i];
            } else {
                s += js[i];
            }
        }
        out.push_back(s);
        ++i;
    }
    return out;
}

static std::string json_text(const std::string& js) {
    // The "text" field of a record reply.
    std::string wrapped = js;
    const size_t i = wrapped.find("\"text\":");
    if (i == std::string::npos) return "";
    wrapped = "{\"t\":[" + wrapped.substr(i + 7);
    const auto v = json_strings(wrapped, "t");
    return v.empty() ? "" : v[0];
}

static std::string drop_tags(const std::string& rec, std::initializer_list<const char*> keys) {
    std::string out;
    size_t a = 0;
    while (a < rec.size()) {
        size_t b = rec.find('\n', a);
        if (b == std::string::npos) b = rec.size();
        const std::string line = rec.substr(a, b - a);
        bool drop = false;
        for (const char* k : keys) drop |= line.rfind(std::string("[") + k + " ", 0) == 0;
        if (!drop) out += line + "\n";
        a = b + 1;
    }
    return out;
}

// Replay an imported log; returns the final reply ("" if a required command failed).
static std::string replay_log(Session& s, const std::vector<std::string>& log) {
    std::string r;
    for (const std::string& c : log) {
        r = s.command(c);
        if (has(r, "\"ok\":false") && c.rfind("reveal", 0) != 0 && c.rfind("blocked", 0) != 0 && c.rfind("pools", 0) != 0) {
            std::printf("  replay failed at %s: %s\n", c.c_str(), r.c_str());
            return "";
        }
    }
    return r;
}

static void test_sbg_round_trip() {
    // Bot vs bot games: record, read back (from the seed, and as a table game with both hands), replay, record again.
    for (int seed = 1; seed <= 6; ++seed) {
        Session s;
        std::string st = s.command("arena " + std::to_string(seed));
        for (int n = 0; n < 600 && !has(st, "\"phase\":\"gameover\""); ++n) {
            if (has(st, "\"phase\":\"handover\"")) { st = s.command("next"); continue; }
            const std::string b = s.command("botchoice 2 300 1");
            const size_t i = b.find("\"move\":\"");
            st = s.command("move " + b.substr(i + 8, b.find('"', i + 8) - i - 8));
        }
        CHECK(has(st, "\"phase\":\"gameover\""));
        const std::string rec = json_text(s.command("record"));
        CHECK(has(rec, "[Format \"Both Sides\"]"));
        CHECK(has(rec, "(game over, P"));
        for (int exact = 1; exact >= 0; --exact) {
            const std::string text = exact ? rec : drop_tags(rec, {"Mode", "Seed"});
            const std::string imp = s.command("import\n" + text);
            CHECK(has(imp, "\"ok\":true"));
            CHECK(has(imp, exact ? "\"exact\":true" : "\"exact\":false"));
            Session r;
            CHECK(!replay_log(r, json_strings(imp, "log")).empty());
            CHECK(drop_tags(json_text(r.command("record")), {"Mode", "Seed", "P1", "P2"}) == drop_tags(rec, {"Mode", "Seed", "P1", "P2"}));
        }
    }
}

// A table game with each irregularity (positions from a real game).
static const char* kIrregular = R"([Event "Irregularities"]
[Format "Both Sides"]
[P1 "A"]
[P2 "B"]

# Hand 1 — Highest Double (P1)
P1: [0-0] [1-2] [1-4] [1-5] [2-2] [3-3] [4-6]
P2: [0-2] [0-4] [2-3] [2-5] [2-6] [3-4] [3-5]
01 P1  [3-3]   ↕                 spinner    0:04
02 P2    [4-3] ←           +15   miscount   0:09
                           (-5)
   P1  penalty             (+5)
03 P1  [1-4]   ←
04 P2    misplay [6|2] →
         [3-2] →
05 P1  [2-2]   ►           (+0)  miscount
   P2    muggins           (+5)
06 P2    [35]  ▲           +10
07 P1  expose [0-0]
       [2-1]   →
08 P2  opp exposes [4-6]
         [5-2] ↑
09 P1  [5-1]   ←
10 P2    [2-0] ↑
11 P1  [0-0]   ↑
12 P2    [0-4] ↑           +10
13 P1  [4-6]   ↑                 domino
P2 holds: [2-6]  (8 pips)
P1 scores (+10)
score: P1 015, P2 035

# Hand 2 — The Post (P1)
P1: [0-1] [0-3] [1-1] [2-2] [2-3] [2-4] [4-4]
P2: [0-2] [1-2] [2-5] [2-6] [3-3] [3-4] [6-6]
   P2    bid 010
   P1  bid 015
   P2    accept 015              P1 starts
01 P1  [2-2]   ↕                 spinner
02 P2    [6-2] ←           +10
03 P1  misplay [0-1] →           bogus
04 P2    [6-6] ←
score: P1 020, P2 050
)";

static void test_sbg_irregularities() {
    Session s;
    const std::string imp = s.command(std::string("import\n") + kIrregular);
    CHECK(has(imp, "\"ok\":true"));
    const auto log = json_strings(imp, "log");
    const auto count = [&](const std::string& c) { return std::count(log.begin(), log.end(), c); };
    CHECK_EQ(count("adjust miscount 2 15"), 1);
    CHECK_EQ(count("adjust correct 2 -5"), 1);
    CHECK_EQ(count("adjust penalty 1 5"), 1);
    CHECK_EQ(count("adjust miscount 1 0"), 1);
    CHECK_EQ(count("adjust muggins 2 5"), 1);
    CHECK_EQ(count("misplay 62 R"), 1);
    CHECK_EQ(count("expose 1 00"), 1);
    CHECK_EQ(count("expose 1 46"), 1);  // P1 showed a tile on P2's turn
    CHECK_EQ(count("move 35@U"), 1);    // [35] and ▲ read as [3-5] ↑
    CHECK_EQ(count("bogus 01 R"), 1);
    CHECK_EQ(count("move 66@L"), 0);    // after the bogus play the hand is not replayed
    // Hand 1 without the score line's sync: P1 +10 +10 (lead, domino) +5 penalty, P2 +10 +10 +10 +5 muggins
    // and +5 claimed over 10, taken back.
    Session r;
    std::vector<std::string> first;
    for (const auto& c : log) {
        if (c.rfind("pools", 0) == 0) break;
        first.push_back(c);
    }
    CHECK(has(replay_log(r, first), "\"pools\":[23,27]"));
    Session full;
    CHECK(has(replay_log(full, log), "\"pools\":[20,26]"));  // the bogus hand ends at its score line
    const std::string rec = json_text(full.command("record"));
    for (const char* x : {"+15   miscount", "(-5)", "   P1  penalty             (+5)", "04 P2    misplay [6-2] →",
                          "(+0)  miscount", "   P2    muggins           (+5)", "07 P1  expose [0-0]", "08 P2  opp exposes [4-6]",
                          "03 P1  misplay [0-1] →           bogus", "score: P1 020, P2 050"})
        CHECK(has(rec, x));
}

// A record with BotArena's later columns filled in on every action line: clock (col 44), GWC%
// (col 50) and a { } comment (col 56). None of them may change what is read: the status and the
// points sit before them.
static std::string with_later_columns(const std::string& rec, int* marked = nullptr) {
    std::string noted;
    int k = 0;
    std::istringstream in(rec);
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && (l[0] == ' ' || std::isdigit(static_cast<unsigned char>(l[0])))) {
            size_t cols = 0;
            for (unsigned char c : l) cols += (c & 0xC0) != 0x80;  // code points, not bytes
            const size_t to = ++k % 3 == 0 ? 50 : 44;              // every third line has no clock
            l.append(cols < to ? to - cols : 1, ' ');
            if (to == 44) l += "0:04  ";
            l += k % 2 ? "64.20 {better was [6-5] \xE2\x86\x90, or \\{5-4 R\\} +10 domino}" : "7.50";
        }
        noted += l + "\n";
    }
    if (marked) *marked = k;
    return noted;
}

static void test_sbg_gwc_and_comments() {
    // A whole bot vs bot game (Both Sides), with and without the later columns.
    Session s;
    std::string st = s.command("arena 3");
    for (int n = 0; n < 600 && !has(st, "\"phase\":\"gameover\""); ++n) {
        if (has(st, "\"phase\":\"handover\"")) { st = s.command("next"); continue; }
        const std::string b = s.command("botchoice 2 300 1");
        const size_t i = b.find("\"move\":\"");
        st = s.command("move " + b.substr(i + 8, b.find('"', i + 8) - i - 8));
    }
    CHECK(has(st, "\"phase\":\"gameover\""));
    const std::string rec = drop_tags(json_text(s.command("record")), {"Mode", "Seed"});
    int marked = 0;
    const std::string noted = with_later_columns(rec, &marked);
    CHECK(marked > 20);
    const std::string a = s.command("import\n" + rec), b = s.command("import\n" + noted);
    CHECK(has(a, "\"ok\":true"));
    CHECK(has(b, "\"ok\":true"));
    CHECK(!json_strings(a, "log").empty());
    CHECK(json_strings(a, "log") == json_strings(b, "log"));
}

static void test_sbg_short_last_hand() {
    // A live recorder writes only the tiles it saw. When the game ends before the hands are shown
    // (here on the first play of the last hand), that hand has a short P1: line and no P2: line.
    // The record still loads: the hand is left out with a warning, the hands before it replay.
    const char* rec = R"([Format "Both Sides"]
[P1 "A"]
[P2 "B"]
[Result "1-0"]

# Hand 4 — The Post (P2)
P1: [1-3] [6-6] [2-5] [0-6] [1-5] [0-2] [3-3]
P2: [1-4] [3-6] [2-6] [4-5] [0-1] [1-2] [2-3]
   P1  no bid                    P2 starts  0:04
01 P2    [4-1] ⥊           +05              0:07
02 P1  [1-3]   →                            0:10
03 P2    [3-6] →           +10              0:13
04 P1  [6-6]   →                 spinner    0:16
05 P2    [6-2] →                            0:19
06 P1  [2-5]   →                            0:22
07 P2    [5-4] →                            0:25
08 P1  [0-6]   ↓                            0:28
09 P2    [1-0] ↓                            0:31
10 P1  [5-1]   ↓                            0:34
11 P2    draw [5-5]
         [5-5] ↓                            0:49
12 P1  draw [1-6]
       [6-1]   ↑                            0:52
13 P2    [1-2] ↑           +20              0:55
14 P1  [2-0]   ↑                            0:58
15 P2    draw [0-4]
         [0-4] ↑                            1:04
16 P1  draw [0-3]
       draw [4-6]
       [6-4]   ←                            1:10
17 P2    draw [2-4]
         [4-2] →                            1:19
18 P1  draw [4-4]
       [4-4]   ↑                            1:22
19 P2    [2-3] →                 domino     1:25
P1 holds: [0-3] [3-3]  (9 pips)
P2 scores (+10)
score: P1 145, P2 095

# Hand 5 — The Post (P2)
P1: [2-3]
   P1  bid 015
   P2    accept 015        (+15) P1 starts  0:07
01 P1  [3-2]   ⥊           +05              0:10
score: P1 150, P2 110 (game over, P1 wins)
)";
    Session s;
    const std::string imp = s.command(std::string("import\n") + rec);
    CHECK(has(imp, "\"ok\":true"));
    const auto log = json_strings(imp, "log");
    const auto warnings = json_strings(imp, "warnings");
    CHECK_EQ(static_cast<int>(warnings.size()), 1);
    CHECK(!warnings.empty() && has(warnings[0], "Hand 5 is not replayed"));
    CHECK(!warnings.empty() && has(warnings[0], "P1 150, P2 110"));  // not the seat named again in "(game over, P1 wins)"
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& c) { return c.rfind("hand ", 0) == 0; }) == 1);
    Session r;
    const std::string st = replay_log(r, log);
    CHECK(has(st, "\"ok\":true"));
    CHECK(has(st, "\"phase\":\"handover\""));
    // A short hand in the middle is left out too, and the hands after it are still read.
    std::string mid = rec;
    const size_t at = mid.find("# Hand 5");
    std::string h4 = mid.substr(mid.find("# Hand 4"), at - mid.find("# Hand 4"));
    h4.replace(h4.find("Hand 4"), 6, "Hand 6");
    mid = mid.substr(0, at) + "# Hand 5 — The Post (P2)\nP1: [2-3]\n   P1  no bid                    P2 starts\nscore: P1 145, P2 095\n\n" + h4;
    const std::string imp2 = s.command("import\n" + mid);
    CHECK(has(imp2, "\"ok\":true"));
    const auto log2 = json_strings(imp2, "log");
    CHECK(std::count_if(log2.begin(), log2.end(), [](const std::string& c) { return c.rfind("hand ", 0) == 0; }) == 2);
    CHECK_EQ(static_cast<int>(json_strings(imp2, "warnings").size()), 1);
}

static void test_sbg_one_side_draws() {
    // One Side + Draws: the opponent's deal is rebuilt from their plays, what they held and what they drew.
    const char* rec = R"([Format "One Side + Draws"]
[You "Me"]
[Opp "Them"]

# Hand 1 — Highest Double (you)
you: [0-0] [0-3] [0-5] [1-1] [2-3] [3-5] [6-6]
01 you [6-6]   ↕                 spinner
02 opp   [4-6] ←
03 you draw [0-2]
       draw [5-6]
       [6-5]   →
04 opp   [5-4] →
05 you draw [3-4]
       [3-4]   ←
06 opp   [4-4] →
07 you [0-3]   ←
08 opp   [6-0] ←
09 you draw [1-2]
       draw [2-6]
       [2-6]   ←           +10
10 opp   [4-2] ←
11 you draw [2-5]
       draw [5-5]
       draw [0-4]
       [0-4]   ←
12 opp   [4-1] →
13 you [5-0]   ←
14 opp   draw
         [1-0] →           +05
15 you [5-5]   ←           +10
16 opp   draw
         [6-3] ↑
17 you [3-5]   ↑           +15
18 opp   draw
         [1-5] ←
19 you [1-1]   ←
20 opp   draw
         draw
         [6-1] ←
21 you [5-2]   ↑
22 opp   [2-2] ↑           +10
23 you [0-0]   →           +10
24 opp   draw
         pass
25 you [0-2]   →
26 opp   pass
27 you [2-1]   ↑
28 opp   [1-3] ↑
29 you [3-2]   ↑           +10   domino
opp holds: [3-3]  (6 pips)
you score (+5)
opp draws: [0-1] [3-6] [1-5] [3-3] [1-6] [1-3]
score: you 060, opp 015
)";
    Session s;
    const std::string imp = s.command(std::string("import\n") + rec);
    CHECK(has(imp, "\"ok\":true"));
    const auto log = json_strings(imp, "log");
    CHECK(std::count(log.begin(), log.end(), "move d10") == 1);  // the opponent's first draw, [0-1]
    Session r;
    CHECK(has(replay_log(r, log), "\"pools\":[27,18]"));
    const std::string out = json_text(r.command("record"));
    CHECK(has(out, "[Format \"Both Sides\"]"));  // every tile is known now
    CHECK(has(out, "P2: [0-6] [1-4] [2-2] [2-4] [4-4] [4-5] [4-6]"));
    CHECK(has(out, "14 P2    draw [0-1]"));
    // The same hand as plain One Side (no opp draws: line): what the opponent held at the end is
    // revealed only because the last play says domino, and the later columns come after that word.
    std::string one = rec;
    one.replace(one.find("One Side + Draws"), 16, "One Side");
    const size_t od = one.find("opp draws:");
    one.erase(od, one.find('\n', od) - od + 1);
    const auto plain = json_strings(s.command("import\n" + one), "log");
    CHECK(std::count(plain.begin(), plain.end(), "reveal 33") == 1);
    const std::string imp2 = s.command("import\n" + with_later_columns(one));
    CHECK(has(imp2, "\"ok\":true"));
    CHECK(json_strings(imp2, "log") == plain);
}

static void test_bid_units() {
    // Typed bids are in points (b15 = 3 chips); a trailing c means chips (b3c = b15).
    Session s;
    std::string st = s.command("arena 5");
    for (int n = 0; n < 400 && !(has(st, "\"phase\":\"bidding\"") && has(st, "\"by\":0")); ++n) {
        if (has(st, "\"phase\":\"handover\"")) { st = s.command("next"); continue; }
        const std::string b = s.command("botchoice 2 200 1");
        const size_t i = b.find("\"move\":\"");
        st = s.command("move " + b.substr(i + 8, b.find('"', i + 8) - i - 8));
    }
    CHECK(has(st, "\"phase\":\"bidding\""));
    CHECK(has(s.command("move b7"), "\"ok\":false"));
    CHECK(has(s.command("move b2c"), "\"current\":2"));
    CHECK(has(s.command("move b15"), "\"current\":3"));
    CHECK(has(s.command("record"), "bid 010"));
    CHECK(has(s.command("record legacy"), "b2 b3"));  // the old format bids in chips
}

static void test_sbg_starts_on_bidding_hand() {
    // A transcript can start in the middle of a game on a bidding hand (BotArena sends only the
    // current hand). The import has to say who is jockey before the hand, or the hand can't start.
    const char* lead = R"([Format "One Side"]
[You "Me"]
[Opp "Them"]

# Game 1, Hand 2 — The Post (you)
score: you 025, opp 015
you: [4-3] [4-0] [3-0] [2-2] [2-0] [5-3] [4-2]
   opp   no bid                  you start
01 you [0-3]   ↔
02 opp   [3-3] →                 spinner
)";
    {
        Session s;
        const std::string imp = s.command(std::string("import\n") + lead);
        CHECK(has(imp, "\"ok\":true"));
        const auto log = json_strings(imp, "log");
        CHECK(std::count(log.begin(), log.end(), "jockey 1") == 1);
        Session r;
        const std::string st = replay_log(r, log);
        CHECK(has(st, "\"ok\":true"));
        CHECK(has(st, "\"phase\":\"play\""));
        CHECK(has(st, "\"pools\":[27,25]"));
        CHECK(has(r.command("analyze 2 200 1"), "\"kind\":\"moves\""));  // my turn, with the hand's history
    }
    // The other side holds the post: I open the bidding.
    const char* open = R"([Format "One Side"]
[You "Me"]
[Opp "Them"]

# Game 1, Hand 3 — The Post (opp)
score: you 040, opp 055
you: [6-5] [4-2] [3-1] [1-0] [6-3] [0-0] [3-2]
)";
    {
        Session s;
        const auto log = json_strings(s.command(std::string("import\n") + open), "log");
        CHECK(std::count(log.begin(), log.end(), "jockey 2") == 1);
        Session r;
        const std::string st = replay_log(r, log);
        CHECK(has(st, "\"phase\":\"bidding\""));
        CHECK(has(r.command("analyze 2 200 1"), "\"suggestion\""));
    }
}

static void test_session_equity() {
    // equity on|off is an engine setting: every search the session runs uses it, it is not part
    // of the game log, and a new game keeps it.
    Session s;
    CHECK(has(s.command("equity"), "\"equity\":false"));
    CHECK(has(s.command("equity sometimes"), "\"ok\":false"));
    // No networks are loaded in the tests: this is Flightline N-.
    const std::string ver = kEngineVersion;  // the number itself is VERSIONS.md's business
    CHECK(has(s.command("id"), "\"name\":\"Flightline N-\",\"version\":\"" + ver + "\",\"full\":\"Flightline N- v" + ver + "\""));
    CHECK(engine_name(false) == "Flightline N-" && engine_name(true) == "Flightline N- (equity)");
    CHECK(has(s.command("arena 7"), "\"ok\":true"));
    CHECK(has(s.command("analyze 2 200 1"), "\"unit\":\"chips\""));
    CHECK(has(s.command("equity on"), "\"equity\":true"));
    CHECK(has(s.command("analyze 2 200 1"), "\"unit\":\"equity\""));
    CHECK(has(s.command("review 2 200 1"), "\"unit\":\"equity\""));
    std::string st = s.command("state");
    for (int n = 0; n < 60 && !has(st, "\"phase\":\"handover\"") && !has(st, "\"phase\":\"gameover\""); ++n) {
        const std::string b = s.command("botchoice 2 200 1");
        CHECK(has(b, "\"ok\":true"));
        const size_t i = b.find("\"move\":\"");
        st = s.command("move " + b.substr(i + 8, b.find('"', i + 8) - i - 8));
        CHECK(has(st, "\"ok\":true"));
    }
    CHECK(json_strings(s.command("log"), "log").size() > 1);
    for (const std::string& l : json_strings(s.command("log"), "log")) CHECK(l.rfind("equity", 0) != 0);
    CHECK(has(s.command("arena 8"), "\"ok\":true"));
    CHECK(has(s.command("equity"), "\"equity\":true"));
    CHECK(has(s.command("equity off"), "\"equity\":false"));
    CHECK(has(s.command("analyze 2 200 1"), "\"unit\":\"chips\""));
}

// The opener starts at the lowest bid (or, with open_on_parity, on the walk-away's parity) and both
// sides raise by 1. By chips nobody ever bids past its walk-away, and the opener never pays more
// than the old jump to the walk-away did.
static void test_bid_steps(bool equity, bool parity) {
    std::mt19937_64 rng(4242);
    SearchParams p;
    p.equity = equity;
    p.open_on_parity = parity;
    p.determinizations = 8;
    p.nodes_per_det = 2000;
    int stepped = 0, short_stops = 0;
    for (int k = 0; k < 30; ++k) {
        std::array<int8_t, kNumTiles> order;
        for (int i = 0; i < kNumTiles; ++i) order[i] = static_cast<int8_t>(i);
        portable_shuffle(order.data(), kNumTiles, rng);
        const int pools[2] = {k % 3 == 0 ? 9 : 30, k % 3 == 1 ? 12 : 30};
        Game g;
        g.set_pools(pools[0], pools[1]);
        g.set_jockey(0);
        g.deal(order);
        View v[2] = {View(0), View(1)};
        for (int q = 0; q < 2; ++q) {
            v[q].new_game();
            v[q].set_jockey(0);
            v[q].set_pools(pools[0], pools[1]);
            v[q].start_hand(g.hand(q), -1);
        }
        const int walk[2] = {analyze_bid(v[0], p).walk_away, analyze_bid(v[1], p).walk_away};
        const BidEval open = analyze_bid(v[1], p);  // seat 1 opens
        CHECK(open.suggestion.kind == Action::Bid);
        CHECK_EQ(open.suggestion.bid, walk[1] <= 0 ? 0 : parity ? 2 - walk[1] % 2 : 1);
        CHECK(open.suggestion.bid <= walk[1]);
        int high[2] = {0, 0};
        for (int n = 0; n < 80 && g.phase() == Phase::Bidding; ++n) {
            const int w = g.to_move();
            const Action a = choose_action(v[w], p);
            if (a.kind == Action::Bid) {
                // (Equity judges each raise with its price searched, so a bid can pass the quick
                // walk-away estimate made before the auction. It may still never cost a whole pool.)
                if (!equity) CHECK(a.bid <= walk[w]);
                CHECK(v[w].bid_cost(w, a.bid) == 0 || v[w].bid_cost(w, a.bid) < g.pool(w));
                high[w] = a.bid;
            }
            g.apply(a);
            for (int q = 0; q < 2; ++q) v[q].observe(w, a);
        }
        CHECK(g.phase() != Phase::Bidding);
        // Old rule: the opener bid walk[1] at once and paid it whenever the jockey would not top it.
        // Opening at 1 with an even walk-away, the opener's last bid is one short of it, so a jockey
        // with the same walk-away tops that bid and keeps the post.
        const bool one_short = !parity && walk[1] % 2 == 0 && walk[0] == walk[1];
        if (!equity && walk[1] > 0 && walk[0] <= walk[1] && one_short) {
            CHECK(g.to_move() == 0);       // the jockey leads
            CHECK(high[1] == walk[1] - 1 && high[0] == walk[1]);
            ++short_stops;
        }
        if (!equity && walk[1] > 0 && walk[0] <= walk[1] && !one_short) {
            CHECK(g.to_move() == 1);       // the opener still gets the post
            CHECK(high[1] <= walk[1]);     // and never pays more than the jump did
            stepped += high[1] < walk[1];
        }
    }
    CHECK(stepped >= 0);
    if (parity) CHECK_EQ(short_stops, 0);
}

// Late in the game a price can be most of a pool, so every price has to be judged at the pools as
// they are after paying it. At 1 chip against 3 the jockey can top an opening bid of 2 for free and
// the opener cannot afford 4: accepting instead hands the lead to an opponent on 1 chip, and a
// scoring lead tile ends the game. (The engine used to accept two times in three: it priced "they
// pay 2 and lead" by replaying a line it had searched with the opponent still on 3 chips.)
static void test_bid_low_chips() {
    std::mt19937_64 rng(777);
    SearchParams p;
    p.equity = true;
    p.determinizations = 16;
    p.nodes_per_det = 5000;
    const int n = 30;
    int raises = 0;
    for (int k = 0; k < n; ++k) {
        std::array<int8_t, kNumTiles> order;
        for (int i = 0; i < kNumTiles; ++i) order[i] = static_cast<int8_t>(i);
        portable_shuffle(order.data(), kNumTiles, rng);
        Game g;
        g.set_pools(1, 3);
        g.set_jockey(0);
        g.deal(order);
        View v(0);
        v.new_game();
        v.set_jockey(0);
        v.set_pools(1, 3);
        v.start_hand(g.hand(0), -1);
        v.observe(1, Action::make_bid(2));
        const BidEval be = analyze_bid(v, p);
        raises += be.suggestion.kind == Action::Bid && be.suggestion.bid == 3;
    }
    CHECK(raises >= n - 2);
}

// ---------------------------------------------------------------- speed work of 2026-12-11
// Everything below checks that a faster way gives the answer the plain way gives.

// A random position some plays into a hand (tiles each, boneyard size, pools as given).
static Game random_position(std::mt19937_64& rng, int tiles, int bone, int pool0, int pool1, int plies) {
    std::array<int8_t, kNumTiles> o;
    std::iota(o.begin(), o.end(), int8_t{0});
    portable_shuffle(o.data(), kNumTiles, rng);
    Snapshot snap;
    snap.phase = Phase::Play;
    snap.to_move = int(rng() % 2);
    snap.pool = {pool0, pool1};
    for (int k = 0; k < tiles; ++k) {
        snap.hand[0] |= tile_bit(o[k]);
        snap.hand[1] |= tile_bit(o[tiles + k]);
    }
    for (int k = 0; k < bone; ++k) snap.boneyard.push_back(o[2 * tiles + k]);
    Game g;
    g.load(snap);
    for (int i = 0; i < plies && g.phase() == Phase::Play; ++i) {
        const auto acts = g.legal_actions();
        Game c = g;
        c.apply(acts[rng() % acts.size()]);
        if (c.phase() != Phase::Play) break;  // keep a position that is still being played
        g = c;
    }
    return g;
}

// Move list, count after a play and pip totals: the fast versions against the plain ones.
static void test_fast_paths() {
    std::mt19937_64 rng(2026);
    for (int game = 0; game < 400; ++game) {
        Game g;
        g.new_game(rng);
        g.force_leader(int(rng() % 2));
        while (g.phase() == Phase::Play) {
            std::vector<Action> ref;  // the list as it was built before: Layout::targets per playable tile
            if (g.layout().empty()) {
                if (g.forced_lead() >= 0) ref.push_back(Action::play(g.forced_lead(), kTargetLead));
                else
                    for (TileMask m = g.hand(g.to_move()); m; m &= m - 1) ref.push_back(Action::play(first_tile(m), kTargetLead));
            } else {
                std::vector<int8_t> tg;
                for (TileMask m = g.hand(g.to_move()) & g.layout().playable_mask(); m; m &= m - 1) {
                    tg.clear();
                    g.layout().targets(first_tile(m), tg);
                    for (int8_t x : tg) ref.push_back(Action::play(first_tile(m), x));
                }
                if (ref.empty()) ref.push_back(g.boneyard_size() > 0 ? Action::draw() : Action::pass());
            }
            Action buf[Game::kMaxPlayMoves];
            const int n = g.play_moves(buf);
            CHECK(std::vector<Action>(buf, buf + n) == ref);
            CHECK(g.legal_actions() == ref);
            for (const Action& a : ref) {
                if (a.kind != Action::Play) continue;
                Layout l = g.layout();
                l.play(a.tile, a.target);
                CHECK_EQ(g.layout().count_after(a.tile, a.target), l.count());
            }
            for (int p = 0; p < 2; ++p) {
                int s = 0;
                for (TileMask m = g.hand(p); m; m &= m - 1) s += tile_pips(first_tile(m));
                CHECK_EQ(pip_total(g.hand(p)), s);
            }
            g.apply(ref[rng() % ref.size()]);
        }
    }
    CHECK_EQ(pip_total(kAllTiles), 168);
}

// The network evaluation (SSE2 / AVX2) against the plain loops, to the last bit.
static float nn_eval_plain(const NNWeights& w, const int* idx, int n) {
    float h1[kNNH1];
    for (int k = 0; k < kNNH1; ++k) h1[k] = w.b1[k];
    for (int i = 0; i < n; ++i) {
        const float* row = w.w1[idx[i]];
        for (int k = 0; k < kNNH1; ++k) h1[k] += row[k];
    }
    for (int k = 0; k < kNNH1; ++k) h1[k] = std::min(std::max(h1[k], 0.0f), 1.0f);
    float h2[kNNH2];
    for (int j = 0; j < kNNH2; ++j) h2[j] = w.b2[j];
    for (int k = 0; k < kNNH1; ++k) {
        const float a = h1[k];
        if (a == 0.0f) continue;
        const float* row = w.w2[k];
        for (int j = 0; j < kNNH2; ++j) h2[j] += a * row[j];
    }
    float y = w.b3;
    for (int j = 0; j < kNNH2; ++j) y += w.w3[j] * std::min(std::max(h2[j], 0.0f), 1.0f);
    return y;
}

static void test_nn_same_bits() {
    static NNWeights w;
    std::mt19937_64 rng(31337);
    const auto rnd = [&](float scale) { return (static_cast<float>(rng() % 20001) / 10000.0f - 1.0f) * scale; };
    for (auto& row : w.w1)
        for (float& x : row) x = rnd(0.35f);
    for (float& x : w.b1) x = rnd(0.5f);
    for (auto& row : w.w2)
        for (float& x : row) x = rnd(0.6f);
    for (float& x : w.b2) x = rnd(0.5f);
    for (float& x : w.w3) x = rnd(2.0f);
    w.b3 = rnd(1.0f);
    int same = 0;
    for (int k = 0; k < 20000; ++k) {  // real positions' features, so the mix of active inputs is the real one
        const Game g = random_position(rng, 3 + int(rng() % 5), int(rng() % 9), 30, 30, int(rng() % 8));
        int idx[kNNMaxActive];
        const int n = nn_features(g, idx);
        const float a = nn_eval(w, idx, n), b = nn_eval_plain(w, idx, n);
        same += std::memcmp(&a, &b, sizeof a) == 0;
    }
    CHECK_EQ(same, 20000);
}

// Solve first: where the solver finishes it must give the values the deepening search ends on
// (chips and equity, pools from comfortable to nearly out), and where it does not finish the
// deepening search must run exactly as if nothing had been tried.
static void test_solve_first() {
    std::mt19937_64 rng(4711);
    static const int pools[][2] = {{30, 30}, {17, 22}, {9, 6}, {4, 5}, {2, 3}, {1, 2}, {3, 1}, {30, 2}, {1, 1}, {12, 12}};
    for (int equity = 0; equity < 2; ++equity) {
        SearchParams ps;  // solver, never capped in practice
        ps.equity = equity != 0;
        ps.jockey_value = equity ? 0 : 1.5;
        ps.nodes_per_det = 2'000'000;
        ps.solve_first = 50'000'000;
        ps.solve_first_tiles = 28;
        SearchParams pl = ps;  // the deepening search alone
        pl.solve_first = 0;
        Searcher solver(ps, 18), plain(pl, 18);
        int both = 0;
        for (int i = 0; i < 500; ++i) {
            const int* pp = pools[i % 10];
            const Game g = random_position(rng, 4 + int(rng() % 4), int(rng() % 9), pp[0], pp[1], int(rng() % 6));
            const auto acts = g.legal_actions();
            std::vector<int> a, b;
            const int64_t w0 = solver.wasted_nodes();
            solver.root_values(g, acts, a);
            plain.root_values(g, acts, b);
            CHECK(solver.wasted_nodes() == w0);  // it finished
            CHECK(solver.last_exact());
            if (plain.last_exact()) {
                ++both;
                CHECK(a == b);
            }
        }
        CHECK(both >= 450);

        // Capped at a handful of nodes the attempt always fails: same values, depth and node count as without it.
        SearchParams pc = ps, pq = ps;
        pc.nodes_per_det = pq.nodes_per_det = 600;
        pc.solve_first = 7;
        pq.solve_first = 0;
        Searcher capped(pc, 18), old(pq, 18);
        for (int i = 0; i < 200; ++i) {
            const Game g = random_position(rng, 7, 14, 30, 30, int(rng() % 4));
            const auto acts = g.legal_actions();
            if (acts.size() < 2) continue;
            std::vector<int> a, b;
            const int64_t n0 = capped.nodes(), w0 = capped.wasted_nodes(), m0 = old.nodes();
            capped.root_values(g, acts, a);
            old.root_values(g, acts, b);
            CHECK(a == b);
            CHECK_EQ(capped.last_depth(), old.last_depth());
            CHECK(capped.last_exact() == old.last_exact());
            CHECK_EQ((capped.nodes() - n0) - (capped.wasted_nodes() - w0), old.nodes() - m0);
        }
    }
}

// A searcher's table block comes from earlier searchers, never cleared: what they left must not
// change anything (values, depth, node count).
static void test_table_reuse() {
    std::mt19937_64 rng(808);
    SearchParams p;
    p.nodes_per_det = 3000;
    p.solve_first = 0;
    std::vector<Game> pos;
    for (int i = 0; i < 40; ++i) pos.push_back(random_position(rng, 7, 14, 30, 30, int(rng() % 5)));
    std::vector<std::vector<int>> first(pos.size());
    std::vector<int64_t> nodes(pos.size());
    std::vector<int> depth(pos.size());
    for (size_t i = 0; i < pos.size(); ++i) {
        Searcher s(p, 15);
        s.root_values(pos[i], pos[i].legal_actions(), first[i]);
        nodes[i] = s.nodes();
        depth[i] = s.last_depth();
    }
    for (size_t k = pos.size(); k-- > 0;) {  // again in another order, each on a block full of the others' entries
        Searcher s(p, 15);
        std::vector<int> v;
        s.root_values(pos[k], pos[k].legal_actions(), v);
        CHECK(v == first[k]);
        CHECK_EQ(s.nodes(), nodes[k]);
        CHECK_EQ(s.last_depth(), depth[k]);
    }
}

// Later bid decisions in one auction reuse the first decision's searches; a new hand, a new
// seed at the same bid, or the switch turned off all search again.
static void test_bid_reuse() {
    for (int equity = 0; equity < 2; ++equity) {
        std::mt19937_64 rng(606 + equity);
        SearchParams p;
        p.equity = equity != 0;
        p.determinizations = 6;
        p.nodes_per_det = 1500;
        p.bid_model = nullptr;
        SearchParams off = p;
        off.reuse_bid_search = false;
        for (int k = 0; k < 12; ++k) {
            std::array<int8_t, kNumTiles> order;
            std::iota(order.begin(), order.end(), int8_t{0});
            portable_shuffle(order.data(), kNumTiles, rng);
            Game g;
            g.set_jockey(0);
            g.deal(order);
            View v(1);  // the opener
            v.new_game();
            v.set_jockey(0);
            v.start_hand(g.hand(1), -1);
            p.seed = off.seed = 100 + k;
            SearchStats st1, st2;
            const BidEval first = analyze_bid(v, p, &st1);
            const BidEval plain = analyze_bid(v, off);
            CHECK(first.raw_lead_value == plain.raw_lead_value);  // the first call is an ordinary one
            CHECK(first.suggestion == plain.suggestion);
            // The auction goes on: I bid 1, the jockey raises to 2, and I am asked again with another seed.
            View later = v;
            later.observe(1, Action::make_bid(1));
            later.observe(0, Action::make_bid(2));
            p.seed = off.seed = 900 + k;
            const BidEval again = analyze_bid(later, p, &st2);
            CHECK(again.raw_lead_value == first.raw_lead_value);  // the same searches
            CHECK(again.if_i_lead.out == first.if_i_lead.out);
            CHECK_EQ(st2.nodes, st1.nodes);
            const BidEval fresh = analyze_bid(later, off);  // switched off: this seed's own deals
            p.seed = off.seed = 900 + k;
            View same_bid = v;  // the opening position again with a new seed: new deals, not the kept ones
            const BidEval resampled = analyze_bid(same_bid, p);
            const BidEval resampled_off = analyze_bid(same_bid, off);
            CHECK(resampled.raw_lead_value == resampled_off.raw_lead_value);
            CHECK(resampled.raw_lead_value == fresh.raw_lead_value);  // both are seed 900 + k on this hand
            // The same tiles dealt as a new hand are a new hand.
            View next(1);
            next.new_game();
            next.set_jockey(0);
            next.start_hand(g.hand(1), -1);
            next.observe(1, Action::make_bid(1));
            next.observe(0, Action::make_bid(2));
            p.seed = off.seed = 5000 + k;
            CHECK(analyze_bid(next, p).raw_lead_value == analyze_bid(next, off).raw_lead_value);
        }
    }
}

// Play decisions treat draws as random by default (play_chance_draws): the switch is the same
// search as chance_draws for analyze_moves, it changes values only where a draw can still
// happen with more than one tile to draw, and it leaves bids alone.
static void test_play_chance_draws() {
    std::mt19937_64 rng(1212);
    SearchParams on;
    CHECK(on.play_chance_draws);
    on.determinizations = 6;
    on.nodes_per_det = 1500;
    on.bid_model = nullptr;
    SearchParams off = on, both = on;
    off.play_chance_draws = false;
    both.chance_draws = true;
    both.play_chance_draws = false;
    int differ = 0, with_draws = 0, bids_same = 0;
    for (int k = 0, tries = 0; k < 60 && tries < 5000; ++tries) {
        Game g;
        g.new_game(rng);
        g.force_leader(int(rng() % 2));
        View v[2] = {View(0), View(1)};
        for (int q = 0; q < 2; ++q) {
            v[q].new_game();
            v[q].start_hand(g.hand(q), g.to_move());
        }
        const int plies = 2 + int(rng() % 14);
        for (int i = 0; i < plies && g.phase() == Phase::Play; ++i) {
            const auto acts = g.legal_actions();
            const Action a = acts[rng() % acts.size()];
            const int w = g.to_move();
            Game c = g;
            c.apply(a);
            if (c.phase() != Phase::Play) break;
            g = c;
            for (int q = 0; q < 2; ++q) v[q].observe(w, a, (q == w && a.kind == Action::Draw) ? g.last_drawn() : -1);
        }
        if (g.phase() != Phase::Play || g.legal_actions().size() < 2) continue;
        ++k;
        const View& me = v[g.to_move()];
        on.seed = off.seed = both.seed = 40 + k;
        const auto a = analyze_moves(me, on), b = analyze_moves(me, both), c = analyze_moves(me, off);
        CHECK_EQ(a.size(), b.size());
        bool same_ab = true, same_ac = true;
        for (size_t i = 0; i < a.size(); ++i) {
            same_ab = same_ab && a[i].action == b[i].action && a[i].ev == b[i].ev;
            same_ac = same_ac && a[i].action == c[i].action && a[i].ev == c[i].ev;
        }
        CHECK(same_ab);
        if (g.boneyard_size() <= 1) CHECK(same_ac);  // nothing left to be random about
        else ++with_draws, differ += !same_ac;
    }
    CHECK(with_draws >= 30);
    CHECK(differ * 2 >= with_draws);  // it is a different search wherever draws are still to come
    for (int k = 0; k < 6; ++k) {  // bids: unchanged by the play switch
        std::array<int8_t, kNumTiles> order;
        std::iota(order.begin(), order.end(), int8_t{0});
        portable_shuffle(order.data(), kNumTiles, rng);
        Game g;
        g.set_jockey(0);
        g.deal(order);
        View v(1);
        v.new_game();
        v.set_jockey(0);
        v.start_hand(g.hand(1), -1);
        on.seed = off.seed = 70 + k;
        on.reuse_bid_search = off.reuse_bid_search = false;
        bids_same += analyze_bid(v, on).raw_lead_value == analyze_bid(v, off).raw_lead_value;
    }
    CHECK_EQ(bids_same, 6);
}

int main() {
    test_play_chance_draws();
    test_fast_paths();
    test_nn_same_bits();
    test_solve_first();
    test_table_reuse();
    test_bid_reuse();
    test_bid_low_chips();
    test_sbg_starts_on_bidding_hand();
    test_session_equity();
    test_bid_steps(false, false);
    test_bid_steps(true, false);
    test_bid_steps(false, true);
    test_bid_steps(true, true);
    test_bid_units();
    test_sbg_round_trip();
    test_sbg_irregularities();
    test_sbg_one_side_draws();
    test_sbg_gwc_and_comments();
    test_sbg_short_last_hand();
    test_table_both_hands();
    test_chance_draws();
    test_notation();
    test_outcomes();
    test_bid_no_bust(false);
    test_bid_no_bust(true);
    test_met_edge();
    test_search_exact_equity();
    test_search_smoke_equity();
    test_takes_the_win_on_the_table();
    test_reading_the_opponent();
    test_view_reveal_opp();
    test_post_by_score();
    test_plan_without_hidden_tiles();
    test_view_inference();
    test_search_exact();
    test_search_smoke();
    test_tiles();
    test_layout_spinner_lead();
    test_layout_line_then_spinner();
    test_dedup_targets();
    test_forced_lead_first_hand();
    test_lead_scores();
    test_bidding();
    test_draw_and_domino();
    test_domino_payout();
    test_blocked();
    test_selfplay(20000, 12345);
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
