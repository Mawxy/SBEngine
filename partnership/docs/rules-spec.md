# Partnership Dominoes: rules evaluation and engine spec

Source: [Pagat, Partnership Dominoes](https://www.pagat.com/domino/line/partnership.html). This file records how the engine reads every rule, where the page leaves a choice open, and what that means for the engine.

## The game in one paragraph

Four players in fixed partnerships, partners opposite. A double-six set (28 tiles) is dealt out completely, seven each, so there is no boneyard. Players add tiles to a single line with two open ends, matching numbers. Doubles are placed crosswise but are **not** spinners: the line always has exactly two ends. A player who can play must; a player who cannot knocks (passes). The hand ends when someone plays their last tile (dominoes) or the line is blocked. The winning team scores pips; the first team to the target wins the match.

## Rules as implemented (default preset: `pagat`)

| Rule | Engine reading |
|---|---|
| Seats | Seats 1-4 in turn order (counter-clockwise). Team 1 = Seats 1 & 3, Team 2 = Seats 2 & 4. |
| Deal | All 28 tiles, 7 each. |
| First hand of a match | The holder of the 6-6 leads it. |
| Later hands | The lead passes to the right, which with counter-clockwise play is the next seat in turn order. Any tile may lead. |
| Play | Must play if able. A tile that fits both ends with different results is a choice of end (notation `3-5L` / `3-5R`). |
| Pass | Only when no tile fits. |
| Domino | That player's team wins the hand and scores the pips left in the **losing team's** hands. |
| Block | Lower team pip total wins and scores the losers' pips. Equal totals: no score. |
| Match | First team to 100 or more. Only one team scores per hand, so there is never a tie at the target. |

## Presets

| Preset | Target | Winners score | First hand | Next starter | Tied block |
|---|---|---|---|---|---|
| `pagat` (also `venezuelan`) | 100 | losers' tiles | 6-6 holder leads 6-6 | next in rotation | no score |
| `fid` (Federation) | 200 | all unplayed tiles | random seat, any tile | next in rotation | no score |
| `mexican` | 100 | losers' tiles | 6-6 holder leads 6-6 | winner of the hand | starting team wins |
| `colombian` | 100 | losers' tiles | 6-6 holder leads 6-6 | winner of the hand | blocking team wins |

Each setting can also be changed on its own: `rule target 200`, `rule scoring all`, `rule first any`, `rule start winner`, `rule tie blocker`.

## Where the page leaves a choice open, and the call made

1. **"Passes to the right."** Play is counter-clockwise, so the player to the right is the next to play. The engine rotates the lead by one seat in turn order.
2. **Winner starts, but which partner?** Pagat says the winning team decides between them. The engine does not model that decision: the player who went out starts; after a won block, the winning partner with fewer pips starts. A tied block with no score passes the lead in rotation.
3. **Federation first starter "chosen by drawing tiles."** The engine picks a random seat, which is what a draw amounts to.
4. **Blocked-game test.** Pagat ends a hand after four passes in a row. Because every tile is dealt, this is the same as: *both ends show the same number and all seven tiles of that number are on the table.* If the ends differ, say a and b, the number a appears an odd number of times among the played halves, but the seven a-tiles have eight a-halves, so one a-tile is still in someone's hand and can be played. The engine uses this test, which lets it end a blocked hand the moment it happens without playing out the knocks.
5. **"Blocking team."** The team of the player who placed the last tile.
6. **Scoring all tiles after a block.** Pagat: the winners score the pips held by all four players. Implemented that way.

## Variations on the page that are not implemented

- Dividing scores by 10 with a minimum of 1.
- Redeal when a player holds 5 (or 4) doubles.
- Doscientos pass bonuses (20/10 points for making the next player knock), Quinientos game bonuses and capicú/chuchazo bonuses.
- Each team scoring its own tiles after a block (lowest total wins).
- South American round counting, Sudanese 51-point and 50-point double-blank versions, Milo.

Each of these changes only the scoring function or the deal, so any can be added later as a `rule` switch.

## What the rules mean for an engine

- **No boneyard.** The only hidden information is how the 21 tiles you cannot see are split among the other three hands. Hand sizes are always known.
- **Passes are hard information.** A knock with ends a and b proves that player holds no a and no b, for the rest of the hand (no drawing, so a void never ends). The engine keeps a void set per seat and every sampled deal honors it.
- **The 6-6 lead** tells everyone who held it, and nothing else.
- **Teams alternate every turn** (1, 2, 3, 4 = Team 1, 2, 1, 2), so the game is a two-sided zero-sum game and standard negamax applies directly. A pass is a turn that changes nothing but the player to move.
- **Short game.** At most 28 plays. A whole hand with all four hands known solves exactly in about 100,000-200,000 positions, a few milliseconds.
- **The real difficulty is information.** Partners cannot talk, so the engine's partner and opponents are all modeled by sampling deals consistent with what has been seen (Perfect Information Monte Carlo). Soft signals (what a partner's lead says about their strong suit) are not yet modeled.
