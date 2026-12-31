Flightline @VERSION@, the Spectacular Bid engine
====================================================

This is the engine by itself: it finds the best move and gives an evaluation, the way
Stockfish does for chess. It has no window. You type a command, it answers with one line
of JSON. Programs can drive it the same way.

For a board you can click on, with this engine built in, open the analysis page:
    https://mawxy.github.io/SBEngine/

Spectacular Bid is a two-player All Fives dominoes game with bidding for the lead.


Start it
--------
    @RUN@

That starts Flightline N+, the strongest of the three bots. Nothing is installed and
nothing goes over the network. Type quit to stop.

The same program is all three bots:
    @PROG@ models --bot N+     trained networks, plays to win the game (game equity)
    @PROG@ models --bot N      trained networks, plays for chips
    @PROG@ --bot N-            no trained networks


A first session
---------------
You are Seat 1, you hold 6-6 6-5 5-4 4-3 3-2 2-1 1-0 and you have the forced lead:

    new 1
    hand 66 65 54 43 32 21 10 lead 1
    analyze
    move 66
    move 63@R
    analyze

"new 1" starts a game seen from Seat 1. "hand" gives your seven tiles (the first hand, and
any hand after a blocked one, also needs "lead <seat>"). "move" plays the next move for
whoever is to act, yours or the opponent's. "analyze" rates every legal move, best first.

To play against the engine instead (it deals and keeps its own tiles hidden):

    match 1
    state
    move <your move>     when it is your turn
    botchoice            the engine's move when it is its turn; play it with move


Moves
-----
A tile is two digits, higher first: 64, 66, 30. NOTATION.md has all of it. In short:

    64        lead the 6-4, or play it where it is the only fit
    41@R      play the 4-1 on the right arm (L, R, U, D; S is the spinner's next open side)
    d         the opponent draws        d32    you draw the 3-2
    p         pass
    b15       bid 15 points             a      accept the bid


Commands
--------
    new <seat>                      start a game from your seat (1 or 2)
    hand <7 tiles> [lead <seat>]    start a hand with your tiles
    move <move>                     the next move by whoever is to act
    undo                            take back the last command
    state                           the position: tiles, layout, legal moves, pools
    analyze [deals] [nodes] [seed]  rate the legal moves
    review [deals] [nodes] [seed]   grade the decision at this point
    blocked                         end the hand as blocked
    reveal <tiles>                  the opponent's remaining tiles at the end of a hand
    pools <a> <b>                   set the chip pools
    jockey <0|1|2>                  who is jockey for the next hand (0 = nobody)
    record                          the game so far as a .sbg record (SBG_FORMAT.md)
    match <seat> [seed]             play against the engine
    next                            (match) deal the next hand
    botchoice [deals] [nodes]       (match) the engine's move for its seat
    arena [seed]                    the engine plays both seats
    id                              which bot and version this is
    quit

Strength: analyze looks at a number of possible deals of the tiles you cannot see, and
searches each one up to a number of positions. The default is 32 deals x 20000. More of
either is stronger and slower: "analyze 64 20000" is what the test matches use, and
"analyze 256 30000" is a long think.


Reading an answer
-----------------
    "unit"   "equity" (N+) or "chips" (N, N-)
    "eval"   the position for Seat 1: above 0 favors Seat 1, below 0 favors Seat 2.
             In equity it is points of game-winning chance, 0 even, 50 certain.
    "moves"  every legal move, best first, from the side of the player to move:
             "n" the move, "ev" its value, "se" the sampling error of that value,
             "out" chance the mover goes out, "win" chance the mover wins the hand,
             "tie", "oppOut" and "loss" the rest, "game" chance the mover wins the game
    "hand"   the same chances by seat (s1Out, s1Win, tie, s2Win, s2Out, s1Game)

An answer that starts {"ok":false gives the reason in "error".


What is in this folder
----------------------
    @PROGNAME@       the engine
    models/          its trained networks (from @MODELS@)
    NOTATION.md      how moves are written
    SBG_FORMAT.md    the game record format

Built from https://github.com/Mawxy/SBEngine at @VERSION@ (commit @COMMIT@).
