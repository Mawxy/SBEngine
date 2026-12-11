# `.sbg` File Format Specification

This document explains how **Spectacular Bid** (and related domino variants) matches are recorded in `.sbg` text files. The `.sbg` file format supports three distinct annotation formats (`Both Sides`, `One Side`, and `One Side + Draws`) specified in the `[Format "..."]` header. All three formats use plain, human-readable text with fixed-width visual columns so you can read and edit them easily in any text editor.

---

## Design Philosophy

The `.sbg` file format is designed to balance **structured constraints that benefit parsing tools** with **human-friendly visual elements**:

- **The Format Spectrum**: On one end of the spectrum, the format could have been a compressed binary format, optimized for database storage or electronic transmission, with the understanding that it would be read and written exclusively with software tools. On the other end, the format could have been a graphical, print-ready, step-by-step guide for reconstructing a match at a physical table with real tiles. Parsing functionality has become quite sophisticated, and such a document could still serve the purpose of sharing matches between machines. We ended up balanced in the middle, with a lightweight fixed-width text file format with Unicode support to enhance the visual design.
- **Hand-Recorded Matches**: For matches recorded by hand, the details of the format are not important; record actions in the most convenient, efficient notation possible. Any serious attempt to study or preserve the match will involve entering recorded plays and draws into a computer, which will take care of the structuring.
- **Tool-Assisted Annotation & Typability**: For matches recorded with an annotation tool, the "typability" of the format is also unimportant; annotation tooling can support rapid-entry keyboard shorthand independently of the raw file format.
- **Human Readability & Table Reconstruction**: In the other direction, if opened and printed from a text editor, a human player can easily read the transcript and reconstruct the game move-by-move at a physical table.

---

## 1. Overview: The Three `.sbg` Annotation Formats

All `.sbg` match records share the same core `.sbg` format conventions:
- **Character Encoding & Column Indexing**: **UTF-8** (no BOM), **BMP-only** Unicode code points (`1ch` = 1 visual column), and LF (`\n`) line endings.
- **Opening Lead & Directional Arms**: `↕` for double leads (`[d-d]`), `↔` for non-double leads (`[a-b]`), and `←`, `→`, `↑`, `↓` for directional board arms (placed at Column 15).

The `[Format "..."]` header item indicates which of the three annotation formats is used. The table below summarizes the differences between the three formats:

| Feature | `Both Sides` | `One Side` | `One Side + Draws` |
| :--- | :--- | :--- | :--- |
| **`[Format "..."]` Header** | `[Format "Both Sides"]` | `[Format "One Side"]` | `[Format "One Side + Draws"]` |
| **Player Header Tags** | `[P1 "..."]` and `[P2 "..."]` | `[You "..."]` and `[Opp "..."]` | `[You "..."]` and `[Opp "..."]` |
| **Perspective & Player Labels** | Neutral (`P1` and `P2`) | First-person (`you` and `opp`) | First-person (`you` and `opp`) |
| **Starting Hands** | Shows both `P1:` and `P2:` deals | Shows only `you:` (opponent's hand is hidden) | Shows only `you:` during play |
| **Drawn Tiles** | Shows every drawn tile (`draw [a-b]`) | Shows `draw [a-b]` for `you`, bare `draw` for `opp` | Bare `draw` for `opp` inline + `opp draws: [...]` at end of hand |
| **End-of-Hand Draw Reveal** | None (all draws shown inline) | None (opponent draws remain hidden) | `opp draws: [a-b] ...` line before `score:` |

### Why `One Side + Draws` Exists & Reformatting to `Both Sides`

The `One Side + Draws` format exists to allow a live game to be recorded as a **stream over time** without leaking hidden information during play while still enabling full post-hand performance evaluation:
- During the hand, one player (the annotator, `you`) records their own initial hand, their own draws (`draw [a-b]`), and all plays made on the board (with opponent draws recorded inline simply as `draw`).
- Meanwhile, the non-annotating player (`opp`) privately writes down **only their draws** from the boneyard during the hand.
- For a hand that never draws from the boneyard, `opp`'s original 7-tile hand can be reconstructed directly from the plays made and any tiles remaining at the end (`opp holds:`). However, if tiles are drawn from the boneyard, it may not be possible at the end of the hand to determine which tiles `opp` held initially versus which came from the boneyard—and therefore which tiles *could have been played* on a particular turn to evaluate decision quality.
- At the end of the hand, the opponent hands their private draw list to the annotator, who enters it into the `opp draws: [a-b] [c-d] ...` block at the end of the hand (just before `score:`).
- A `One Side + Draws` `.sbg` file can be losslessly reformatted/converted into a complete `Both Sides` `.sbg` file (`convertOneSideDrawsToBothSides`), and two complementary `One Side` files (`you` and `opp` perspectives) can also be merged into a `Both Sides` `.sbg` file (`mergePlayerLogsToMat`).

---

## 1b. Character Encoding, BMP & CP437/WGL4 Fixed-Width Font Coverage Guarantee

- **File & Wire Encoding**: `.sbg` files are encoded in **UTF-8** without a Byte Order Mark (BOM), using standard Unicode Normalization Form C (**NFC**) and Unix LF (`\n`, `0x0A`) line endings (parsers MUST accept both `\n` and `\r\n`).
- **MIME Type**: `application/vnd.spectacularbid.sbg+text; charset=utf-8` (or `text/plain; charset=utf-8`)
- **100% Basic Multilingual Plane (`U+0000`–`U+FFFF`) & CP437 / WGL4 Monospace Core Guarantee**:
  Every character used in the `.sbg` specification resides strictly in the **Basic Multilingual Plane (BMP)** with zero UTF-16 surrogate pairs. Furthermore, all six placement and directional arm indicators (`←`, `↑`, `→`, `↓`, `↔`, `↕`, `U+2190`–`U+2195`) belong to the foundational **IBM CP437** (`0x18`–`0x1B`, `0x1D`, `0x12`) and **Microsoft WGL4** character repertoires:

| Symbol | Meaning | Unicode Code Point | Repertoire | UTF-8 Bytes | UTF-16 Code Units | Visual Column Width |
| :---: | :--- | :--- | :---: | :---: | :---: | :---: |
| ASCII (`0`–`9`, `A`–`Z`, `[`, `-`, `]`, ` `) | Standard text & tiles | `U+0020`–`U+007E` | **ASCII / CP437 / WGL4** | **1 byte** | **1 unit** | **1 col (`1ch`)** |
| `—` | Hand header em dash | `U+2014` (Em Dash) | **BMP / WGL4** | **3 bytes** (`E2 80 94`) | **1 unit** (`\u2014`) | **1 col (`1ch`)** |
| `↕` | Center / opening **double** tile arm | `U+2195` (Up-Down Arrow) | **BMP / CP437 (`0x12`) / WGL4** | **3 bytes** (`E2 86 95`) | **1 unit** (`\u2195`) | **1 col (`1ch`)** |
| `↔` | Center / opening **non-double** tile arm | `U+2194` (Left-Right Arrow) | **BMP / CP437 (`0x1D`) / WGL4** | **3 bytes** (`E2 86 94`) | **1 unit** (`\u2194`) | **1 col (`1ch`)** |
| `←` | Left arm | `U+2190` (Leftwards Arrow) | **BMP / CP437 (`0x1B`) / WGL4** | **3 bytes** (`E2 86 90`) | **1 unit** (`\u2190`) | **1 col (`1ch`)** |
| `↑` | Upper arm | `U+2191` (Upwards Arrow) | **BMP / CP437 (`0x18`) / WGL4** | **3 bytes** (`E2 86 91`) | **1 unit** (`\u2191`) | **1 col (`1ch`)** |
| `→` | Right arm | `U+2192` (Rightwards Arrow) | **BMP / CP437 (`0x1A`) / WGL4** | **3 bytes** (`E2 86 92`) | **1 unit** (`\u2192`) | **1 col (`1ch`)** |
| `↓` | Down arm | `U+2193` (Downwards Arrow) | **BMP / CP437 (`0x19`) / WGL4** | **3 bytes** (`E2 86 93`) | **1 unit** (`\u2193`) | **1 col (`1ch`)** |

- **Implementation & Typography Benefits**:
  - **Guaranteed `1ch` Monospace Cell Alignment (No Proportional Font Fallback)**: By using the canonical **CP437 / WGL4** arrows (`← ↑ → ↓ ↔ ↕`, `U+2190`–`U+2195`), every fixed-width font renders all six placement indicators natively from the primary monospace font file at the exact advance width of an ASCII character.
  - **Zero UTF-16 Surrogate Pairs**: In **JavaScript/TypeScript**, **Java**, **C#**, and **Swift/Objective-C**, `1 visual column === 1 Unicode code point === 1 UTF-16 code unit`. Standard string operations (`line.length`, `line[15]`, `line.slice(7, 27)`, `line.padEnd(...)`) work directly without surrogate-pair splitting.
  - **Uniform 3-Byte Non-ASCII Symbols in UTF-8**: In **Rust**, **Go**, and **C/C++**, every non-ASCII symbol in the specification (`—`, `↕`, `↔`, `←`, `↑`, `→`, `↓`) is uniformly **3 UTF-8 bytes** (`0xE2 ...`).
  - **Backward-Compatible Input Parsing**: While compliant writers emit `↕` (for double leads), `↔` (for non-double leads), `←`, `↑`, `→`, `↓`, compliant parsers also accept alternative center and arrow glyphs (`◎`, `○`, `⭠ ⭡ ⭢ ⭣`, `🡐 🡑 🡒 🡓`, `◄ ▲ ► ▼`, and ASCII `l/r/u/d/c`) on input.

---

## 2. File Header Tags & Multi-Match Divider Syntax

Every match starts with metadata tags in square brackets (`[Key "Value"]`), one per line:

```text
[Event "Spectacular Bid 1-Game Classic Showdown"]
[Round "1"]
[Date "2026.10.28 14:00"]
[Variant "Spectacular Bid"]
[Ruleset URL "http://tiny.cc/sbid"]
[File Version "1.0-preview"]
[Format "Both Sides"]
[P1 "Nora Haviland"]
[P2 "Haviland Bot L4"]
[TimeControl "2min + 10sec delay"]
[MatchLength "1"]
[Result "1-0"]
```

- **`[Event]`**: The event, tournament, or match title.
- **`[Round]`**: The round, match, or table number (placed directly under `[Event]`, e.g. `"1"`).
- **`[Date]`**: The match date and start time in `yyyy.MM.dd HH:mm` 24-hour format (e.g. `"2026.10.28 14:00"`).
- **`[Variant]`**: The domino game variant (e.g. `"Spectacular Bid"`).
- **`[Ruleset URL]`** *(Optional)*: A URL pointing to the ruleset for the variant. For Spectacular Bid, use `"http://tiny.cc/sbid"`.
- **`[File Version]`**: Specification version of the `.sbg` file, starting with `"1.0-preview"`.
- **`[Format]`**: One of `"Both Sides"`, `"One Side"`, or `"One Side + Draws"`.
- **Players**: In `Both Sides` files, the players are listed as `[P1 "..."]` and `[P2 "..."]`. In `One Side` and `One Side + Draws` files, they are listed as `[You "..."]` and `[Opp "..."]`.
- **`[TimeControl]`**: Can be a clock setting (such as `"2min + 10sec delay"`) or `"untimed"`.
- **`[MatchLength]`**: Number of games in the match (`"1"`, `"3"`, `"5"`, etc.).
- **`[Result]`**: The final match score (`"1-0"`, `"0-1"`, `"2-1"`, etc.).

### Multi-Match Divider Syntax (`===`)

Any number of matches may be saved in a single `.sbg` file by separating matches with a divider line consisting of three or more equals signs (`===`), optionally followed by a label:

```text
[Event "Match 1"]
...
score: P1 150, P2 095 (game over, P1 wins)

===

[Event "Match 2"]
...
score: P1 110, P2 155 (game over, P2 wins)
```

---

## 3. Hand Headers and Initial Deals

Each hand begins with a comment line starting with `#`, indicating the hand number (and game number in multi-game matches) along with one of **three starting methods**, followed by the starting tiles dealt to each player:

### 1. `Highest Double`
Used for the opening hand of a game, or after a blocked hand:
```text
# Hand 1 — Highest Double (P1)
P1: [3-3] [3-5] [3-4] [3-6] [2-5] [5-5] [1-2]
P2: [0-2] [2-3] [0-6] [1-6] [0-1] [5-6] [0-0]
```
In `One Side` / `One Side + Draws`:
```text
# Hand 1 — Highest Double (you)
you: [3-3] [3-5] [3-4] [3-6] [2-5] [5-5] [1-2]
```

### 2. `The Post`
Used in **Spectacular Bid** for hands following a domino, which begin with a bidding phase where the player who dominoed the previous hand holds **The Post** (a 3-chip / 15-point credit in the auction):
```text
# Hand 2 — The Post (P1)
```
In `One Side` / `One Side + Draws`:
```text
# Hand 2 — The Post (you)
```

### 3. `x On Set` (`P1 On Set`, `P2 On Set`, `You are On Set`, `Opp is On Set`)
Used for variants that **do not have a bidding phase**. In these variants, when a player dominoes, they are **"On Set"** (i.e., they play first in the following hand):
- In `Both Sides`: `# Hand 2 — P1 On Set` or `# Hand 2 — P2 On Set`
- In `One Side` / `One Side + Draws`: `# Hand 2 — You are On Set` or `# Hand 2 — Opp is On Set`

- **Multi-Game Matches**: In 3-game or 5-game matches, the hand header includes the game number, for example: `# Game 2, Hand 1 — Highest Double (P2)` or `# Game 1, Hand 2 — P1 On Set`.

---

## 4. Fixed-Width Column Layout (6 Columns: `[3, 4, 20, 6, 11, 5]`)

Every action line inside a hand uses a fixed-width visual column layout with a 1-space buffer between columns (measured in BMP Unicode code points so `↕`, `↔`, and `←`/`→`/`↑`/`↓` each occupy 1 visual column and 1 UTF-16 code unit) so that tiles, arm indicators, scores, statuses, and clocks always line up vertically:

| # | Column | Fixed Width | Visual Cols | Longest Valid Value | Notes |
| :- | :--- | :--- | :--- | :--- | :--- |
| 1 | **Turn (`Trn`)** | **3 chars** | `0–2` | `99` (2 chars + 1 buffer) | Two-digit turn number (`01 `, `02 `), or `   ` on auction/continuation lines |
| 2 | **Player (`Who`)** | **4 chars** | `3–6` | `you` / `opp` (3 chars + 1 buffer) | `P1  `, `P2  `, `you `, `opp `, or `    ` on continuation lines |
| 3 | **Action (`Action`)** | **20 chars** | `7–26` | `  opp exposes [6-6]` (19 chars + 1 buffer) | `P2`/`opp` actions indented 2 spaces; **9th char of Action (Col 15) is the arm (`↕`, `↔`, `←`, `→`, `↑`, `↓`) when a tile is played** |
| 4 | **Score (`Pts`)** | **6 chars** | `27–32` | `(+10)` (5 chars + 1 buffer) | `+10   `, `+05   `, `(+0)  `, `(+10) `, `(-5)  `, or `      ` |
| 5 | **Status (`Status`)** | **11 chars** | `33–43` | `opp starts` (10 chars + 1 buffer) | Single status only: `spinner`, `domino`, `blocked`, `miscount`, `bogus`, `P1 starts`, `P2 starts`, `you start`, `opp starts` |
| 6 | **Clock (`Clock`)** | **5 chars** | `44–48` | `10:04` (5 chars) | Left-aligned at fixed **Column 44** (`0:04`, `1:21`, `10:04`); omitted when `[TimeControl "untimed"]` |

```text
Col: 0  3   7       15          27    33         44
     TrnWho Action              Pts   Status     Clock
        P2    bid 015
        P1  bid 020
        P2    accept 020        (+5)  P1 starts  0:03
     01 P1  [5-5]   ↕           +10   spinner    0:04
     02 P2    [6-5] ←                            0:06
     03 P1  [5-3]   →                            0:08
     05 P1  [5-2]   ↑           +10              0:10
```

- **9th Character of Action = Arm Indicator**:
  There is no separate Arm column. Instead, the **9th visual character of the Action column** (index `8` of Action = **Column 15** of the full line) is always used to indicate the arm (`↕`, `↔`, `←`, `→`, `↑`, `↓`) when a tile is played:
  - Unindented (`P1` / `you`): `[5-5]   ↕` or `[4-6]   ↔` (`5` tile chars + `3` spaces + `1` arm char = `9` visual chars, padded with `11` spaces to fill the 20-char Action column).
  - Indented 2 spaces (`P2` / `opp`): `  [6-5] ←` (`2` indent spaces + `5` tile chars + `1` space + `1` arm char = `9` visual chars, padded with `11` spaces to fill the 20-char Action column).

- **How Points Are Recorded (On-Board vs. Off-Board Parentheses Convention)**:
  - **On-Board Scoring (Without Parentheses)**: Direct score from board ends totaling a multiple of 5 on a valid tile play is recorded **without parentheses**—e.g. `+5` (or `+05`), `+10`, `+15`, `+20`, `+30`.
  - **Off-Board Scoring (With Parentheses)**: For **all other scoring**, including accepted bids, points are enclosed **in parentheses**:
    - **Accepted Bid Scores**: During **The Post** auction, the high bidder pays their bid to the opponent for the privilege of starting, **but** the player who last dominoed (**The Post**) receives a **3-chip (`15`-point) credit**:
      - If **The Post** wins the auction with a bid of `20` (`4` chips), they pay `20 - 15 = (+5)` to the accepting opponent. (If The Post wins with a bid of `15` or less, no points are paid.)
      - If the **non-Post player** wins the auction with a bid of `15` (`3` chips), they have no Post credit and pay the full `(+15)` to The Post.
    - Undercounted / forgotten board score on a `miscount` turn: `(+0)`
    - Points claimed via `muggins`: `(+5)`, `(+10)`
    - Points awarded via `penalty`: `(+5)`, `(+10)`
    - Overcount correction deductions: `(-5)`, `(-10)`
    - End-of-hand pip bonuses after a domino (`P1 scores (+10)`, `P2 scores (+10)`, `you score (+10)`, `opp scores (+10)`) and blocked-hand summary lines (`P2 scores pips held by P1 (+10)`).

---

## 5. Layout-Consistent Domino Orientation & Tile Representation

### Domino Tile Representation & Parsing Robustness

- **Canonical Syntax**: Domino tiles in `.sbg` files are formatted using a standard dash (`-`) between end values, e.g. `[6-6]`, `[5-4]`, `[1-0]`, and `[4-6]`.
- **Parsing Robustness Rule**: Compliant parsers and match ingestion tools must be robust to **any separator character** between the two domino ends (including `-`, `❘`, `|`, `/`, `:`, `_`, `,`, `.`, `*`, `~`, whitespace, etc.) as well as **no character at all** between the digits (e.g. `[66]`, `66`).

### Layout-Consistent Orientation

When recording a domino played onto the board, its two numbers are written in the **orientation consistent with the layout**:

- **Starting Tile (`↕` for Doubles, `↔` for Non-Doubles)**:
  - If the starting tile is a **double** (`[d-d]`), use the vertical double arrow symbol **`↕`** (e.g. `01 P1  [5-5]   ↕           +10   spinner    0:04`).
  - If the starting tile is a **non-double** (`[a-b]` where `a != b`), use the horizontal double arrow symbol **`↔`** (e.g. `01 P1  [4-6]   ↔           +10              0:05`), where the first number opens the left (`←`) arm and the second number opens the right (`→`) arm.
- **Right Arm (`→`)**: Written `[matching-outward]`. The number that connects to the open right end comes first, and the new open number comes second.
  - *Example*: If the open number on the RIGHT arm is `4` and the `6-4` tile is played, record it as `[4-6]   →`.
- **Left Arm (`←`)**: Written `[outward-matching]`. The new open number on the left comes first, and the number that connects to the existing left end comes second.
  - *Example*: If the open number on the LEFT arm is `1` and the `2-1` tile is played, record it as `[2-1]   ←`.
- **Upper Arm (`↑`)**: Assuming a 90° clockwise rotation, written `[matching-outward]`. The number that connects to the existing upper end comes first, and the new open number at the top comes second.
  - *Example*: If the open number on the UPPER arm is `3` and the `3-1` tile is played, record it as `[3-1]   ↑`.
- **Down Arm (`↓`)**: Assuming a 90° clockwise rotation, written `[outward-matching]`. The new open number at the bottom comes first, and the number that connects to the existing down end comes second.
  - *Example*: If the open number on the DOWN arm is `2` and the `2-0` tile is played, record it as `[0-2]   ↓`.

*(Note: Unplayed tiles in deals `P1:`/`P2:`/`you:`, boneyard draws `draw [a-b]`, `opp draws:`, and end-of-hand `holds:` lists are written in standard low-to-high `[a-b]` order.)*

---

## 6. Valid Actions (11 Total)

There are **11 valid actions** that can appear in the Action column:

### 1. `no bid`
Used during **The Post** auction when a player declines to bid. When this concludes the bid phase, the Status column (`Cols 33–43`) records who starts (`P1 starts` / `P2 starts` in `Both Sides`, or `you start` / `opp starts` in `One Side`).
```text
   P2    no bid                  P1 starts  0:02
```

### 2. `bid #`
Used during **The Post** auction to bid a point value (such as `bid 015`, `bid 020`, `bid 005`).
```text
   P2    bid 015
   P1  bid 020
```

### 3. `accept #`
Used during **The Post** auction when a player accepts the opponent's bid (such as `accept 015` or `accept 020`). Records any points paid by the high bidder (after applying The Post's 3-chip / 15-point credit) **in parentheses** in the `Pts` column and records who starts (`P1 starts` / `P2 starts` or `you start` / `opp starts`) in the `Status` column:
```text
   P2    accept 020        (+5)  P1 starts  0:03
```

### 4. `(play) [tile]`
Playing a domino tile to the board. Normally written simply as the tile in brackets (`[5-5]`), though `play [5-5]` is also accepted. Every played tile is written in its layout-consistent orientation and places its arm indicator at the 9th character of the Action column (`↕` for double leads, `↔` for non-double leads, `←`, `→`, `↑`, or `↓` at Col 15).
```text
01 P1  [5-5]   ↕           +10   spinner    0:04
02 P2    [6-5] ←                            0:06
03 P1  [5-3]   →                            0:08
05 P1  [5-2]   ↑           +10              0:10
```

### 5. `draw [tile]`
Drawing a tile from the boneyard when the player has no playable tile in hand.
- In `Both Sides` files (and for `you` in `One Side` / `One Side + Draws` files), the drawn tile is shown: `draw [2-6]`.
- For `opp` in `One Side` / `One Side + Draws` files, the inline tile identity is hidden: `draw`. (In `One Side + Draws`, the ordered list of tiles drawn by `opp` is recorded at the end of the hand on an `opp draws: [a-b] ...` line.)
- Multiple draws on the same turn are written on indented continuation lines, followed by the tile played (in layout orientation) or `pass`.
```text
11 P1  draw [2-6]
       [2-6]   ↑           +10              0:21
```

### 6. `pass`
Used during tile play when a player has no playable tile and the boneyard is empty (or after drawing the last boneyard tile without finding a play).
```text
13 P1  pass                                 0:41
```

### 7. `misplay [tile]`
Used in live games when a player places an illegal tile on the board (either a tile that does not match the open end, or a tile played while holding a required play before drawing).
- **If the misplay is corrected**: Record `misplay [tile]` on the turn, followed on a continuation line by the proper play (`[tile]`, `draw [tile]`, or `pass`). The misplayed tile is now known to the opponent (exposed), and `misplay [tile]` already accounts for that without needing a separate `exposed` line.
```text
06 P2    misplay [1-6] ←
         [6-0] ←                            0:18
```
- **If the misplay is NOT corrected**: Record `misplay [tile]` (or `[tile]`) with the status `bogus` in the Status column (see `bogus` below).

### 8. `expose [tile]`, `opp exposes [tile]`, and `you expose [tile]`
Used in live games to record when a player accidentally drops or exposes one or more tiles (for example, face-up on the table). Since a tile can be exposed on either player's turn, distinct phrases and the conventional indentation distinguishing P1 and P2 (`you` and `opp`) are used:
- **`expose [tile]`**: Used when a player exposes a tile on their **own turn**.
- **`opp exposes [tile]`**: Used in `Both Sides` files when either player exposes a tile on the **opponent's turn** (and in `One Side` files when `opp` exposes a tile on `you`'s turn), recorded directly within the turn block of the active player.
- **`you expose [tile]`**: Used in `One Side` files when `you` expose a tile on **`opp`'s turn** (avoiding the awkward `"opp opp exposes [tile]"` phrasing).

#### Indentation Convention in `Both Sides` files:
Consistent with the standard indentation rule (P1 unindented at Column 7; P2 indented by 2 spaces at Column 9):
- **On P1's turn**:
  - If P1 exposes on their own turn: written unindented at Column 7:
    ```text
    04 P1  expose [3-6]
           [5-2]   ↑           +10              0:12
    ```
  - If P2 exposes on P1's turn: written indented by 2 spaces at Column 9 within P1's turn block (`19` chars + `1` buffer = `20` chars in the Action column):
    ```text
    04 P1    opp exposes [3-6]
           [5-2]   ↑           +10              0:12
    ```
- **On P2's turn**:
  - If P2 exposes on their own turn: written indented by 2 spaces at Column 9:
    ```text
    05 P2    expose [1-6]
             [6-4] →                            0:16
    ```
  - If P1 exposes on P2's turn: written unindented at Column 7 within P2's turn block:
    ```text
    05 P2  opp exposes [2-3]
             [6-4] →                            0:16
    ```

#### In `One Side` / `One Side + Draws` files:
- **On `you`'s turn**:
  - `you` exposes on own turn (Column 7, unindented):
    ```text
    04 you expose [3-6]
           [5-2]   ↑           +10              0:12
    ```
  - `opp` exposes on `you`'s turn (Column 9, indented 2 spaces):
    ```text
    04 you   opp exposes [3-6]
           [5-2]   ↑           +10              0:12
    ```
- **On `opp`'s turn**:
  - `opp` exposes on own turn (Column 9, indented 2 spaces):
    ```text
    05 opp   expose [1-6]
             [6-4] →                            0:16
    ```
  - `you` exposes on `opp`'s turn (Column 7, unindented, using `you expose [tile]`):
    ```text
    05 opp you expose [2-3]
             [6-4] →                            0:16
    ```

### 9. `muggins`
Used in live games when a player fails to claim the full score they are entitled to (marked with the `miscount` status on their turn) and the opponent claims the unclaimed difference.
- `muggins` can **only** occur immediately after a `miscount` turn where the claimed score was **lower** than the entitled score.
- Include the points claimed ("mugged") in parentheses in the Score column, such as `(+5)` or `(+10)`.
```text
05 P1  [5-2]   ↑           (+0)  miscount   0:10
   P2    muggins           (+5)             0:11
```

### 10. `penalty`
Used in live games to award penalty points to the opponent in two situations:
1. **Repeat Misplay (`+10`)**: If a player commits a `misplay` more than once in a match, the opponent can claim a `penalty` for `(+10)` points:
   ```text
   08 P1  misplay [4-6] →
          [6-1]   →                            0:22
      P2    penalty           (+10)            0:23
   ```
2. **Overcount Correction**: When a player claims **more** points than the actual pip count on the board (for example, P1 claims `+20` when the board count is actually `15`):
   - P1's turn records the full claimed amount (`+20`) and the status `miscount`.
   - If P2 catches and corrects the overcount to `15`, record a continuation line on P1's turn subtracting the excess `(-5)`, followed by `penalty` on P2's turn for `(+5)`:
   ```text
   05 P1  [5-2]   ↑           +20   miscount   0:10
                              (-5)
      P2    penalty           (+5)             0:11
   ```

### 11. `resigns`
Used when a player concedes the game before the opponent has reached the final target score. Recording `resigns` immediately concludes the hand and awards the game/match to the opponent.
```text
14 P2    resigns                            0:42
```

---

## 7. Valid Statuses (7 Status Families)

The Status column (`Cols 33–43`, width `11` chars = `10` chars + `1` buffer space) holds at most a single status per line:

### 1. `spinner`
Marks the first double played in a hand. Once the spinner is played and both of its primary ends (`←` and `→`) are covered, its `↑` (`up`) and `↓` (`down`) arms open for play.
```text
01 P1  [5-5]   ↕           +10   spinner    0:04
01 you [5-5]   ↕           +10   spinner    0:04
```

### 2. `domino`
Marks the final play of a hand when a player plays their last remaining tile. The player who dominoes scores the pip total of the opponent's remaining tiles, rounded to the nearest multiple of 5.
```text
23 P1  [5-4]   ←                 domino     0:46
```

### 3. `blocked`
Marks the final `pass` that locks the board when neither player can play and the boneyard is empty.
```text
26 P2    pass
27 P1  pass                      blocked
```

### 4. `miscount`
Occurs in live play when a player fails to claim the proper number of points they are entitled to on a scoring play (either an undercount or an overcount).

### 5. `bogus`
Used in live play when a `misplay` is **not** corrected and the game continues with non-matching tiles connected on the board.
```text
09 P1  misplay [2-6] ←           bogus      0:24
```

### 6. `P1 starts` / `you start`
Appears on the last line of bidding (`no bid` or `accept #`) for hands that have a bid phase when `P1` (`you` in `One Side` / `One Side + Draws` format) wins the right to play first.
```text
   P2    accept 020        (+5)  P1 starts  0:03
   opp   accept 020        (+5)  you start  0:03
```

### 7. `P2 starts` / `opp starts`
Appears on the last line of bidding (`no bid` or `accept #`) for hands that have a bid phase when `P2` (`opp` in `One Side` / `One Side + Draws` format) wins the right to play first (`"opp starts"` is 10 characters, fitting into the 11-character Status column with 1 buffer space).
```text
   P1  accept 015          (+15) P2 starts  0:02
   you accept 015          (+15) opp starts 0:02
```

---

## 8. End-of-Hand Summary Lines & `opp draws:` Block

At the end of every hand, the file records the tiles still held in hand (with their raw pip total in parentheses, e.g. `(12 pips)`), the off-board pip score awarded, the optional `opp draws:` block (in `One Side + Draws` format), and the updated running score:

### `opp draws:` Block (`One Side + Draws` Format)
In `One Side + Draws` format, if the opponent drew tiles from the boneyard during the hand, their ordered list of drawn tiles is recorded at the end of the hand before `score:`:
```text
opp holds: [3-5] [2-2]  (12 pips)
you score (+10)
opp draws: [1-1] [6-6] [1-4] [0-4] [4-4]
score: you 050, opp 035
```

### After a `domino` (Two Separate Lines):
When one player dominoes, the other player's remaining tiles and raw pip total are recorded on a `holds:` line, followed on a separate line by the dominoing player scoring the rounded multiple-of-5 pip bonus in parentheses:
- **In `Both Sides` format**:
  ```text
  P2 holds: [3-5] [2-2]  (12 pips)
  P1 scores (+10)
  score: P1 100, P2 040
  ```
- **In `One Side` / `One Side + Draws` format**:
  ```text
  opp holds: [3-5] [2-2]  (12 pips)
  you score (+10)
  score: you 100, opp 040
  ```

### After a `blocked` hand:
When a hand ends with the `blocked` status, both players reveal their unplayed tiles and raw pip counts on `holds:` lines. The player with the lower pip count scores the opponent's pip total (rounded to the nearest multiple of 5, in parentheses). When a blocked game ends in a tie, neither player scores:
- **When P1 has the lower total**:
  ```text
  P1 holds: [0-0]  (0 pips)
  P2 holds: [1-1] [3-3]  (8 pips)
  P1 scores pips held by P2 (+10)
  score: P1 040, P2 060
  ```
- **When P2 has the lower total**:
  ```text
  P1 holds: [1-1] [3-3]  (8 pips)
  P2 holds: [0-0]  (0 pips)
  P2 scores pips held by P1 (+10)
  score: P1 030, P2 070
  ```
- **When P1 and P2 tie for fewest pips**:
  ```text
  P1 holds: [1-2]  (3 pips)
  P2 holds: [0-3]  (3 pips)
  P1 and P2 tie for fewest pips. No score
  score: P1 030, P2 060
  ```

---

## 9. Rapid-Entry Keyboard Shorthand (Live Annotation Input)

Apps and live match annotators may accept compact rapid-entry keyboard tokens that expand automatically into layout-oriented, fixed-column `.sbg` lines:

| Shorthand Token | Expanded `.sbg` Action | Description |
| :--- | :--- | :--- |
| `55c` | `[5-5]   ↕` | Play double `[5-5]` at center (`↕`); first double gets `spinner` status |
| `64c` | `[6-4]   ↔` | Play non-double `[6-4]` at center (`↔`) |
| `64r`, `21l`, `31u`, `20d` | `[6-4]   →`, `[2-1]   ←`, etc. | Play tile on right (`r`), left (`l`), up (`u`), or down (`d`) arm (auto-oriented to board) |
| `64r claim 15` | `[6-4]   →           +15   miscount` | Play tile with a miscounted score claim |
| `bogus 64l` | `[6-4]   ←                 bogus` | Play tile flagged with `bogus` status |
| `dr 26` / `d26` / `dr` | `draw [2-6]` / `draw` | Draw tile `[2-6]` from boneyard (or hidden draw `dr`) |
| `pass` / `p` | `pass` | Pass turn |
| `nb` | `no bid` | Pass during the auction phase |
| `b15` | `bid 015` | Bid `15` points during a Post auction |
| `ac` / `ac 20` | `accept 020` | Accept opponent's bid |
| `m64l` | `misplay [6-4] ←` | Retracted illegal tile play |
| `ex36` | `expose [3-6]` | Active player accidentally exposes tile `[3-6]` |
| `ox66` | `opp exposes [6-6]` | Opponent accidentally exposes `[6-6]` on active player's turn (`you expose [6-6]` in `One Side` on `opp`'s turn) |
| `mug 5` | `muggins             (+5)` | Claim `muggins` points after opponent's `miscount` |
| `pen 10` | `penalty             (+10)` | Claim `penalty` points after infraction |
| `res` | `resigns` | Active player resigns the game |

---

## 10. Machine Discovery, Schemas & Consumable REST API

External apps, tournament recorders, and match analysis clients can automatically discover and consume `.sbg` specifications and services via standard endpoints:

- **Well-Known Discovery Manifest (JSON)**: `GET /.well-known/spectacular-bid-formats.json` (also at `GET /api/formats` and `GET /api/formats/sbg`)
- **JSON Schema (Draft 2020-12)**: `GET /api/formats/sbg.schema.json`
- **Formal EBNF Grammar**: `GET /api/formats/sbg.ebnf`
- **Markdown Specification**: `GET /SBG_FORMAT.md` and `GET /api/formats/sbg.md`
- **Validate & Parse (`.sbg` → JSON AST)**: `POST /api/formats/parse` (`{ "content": "..." }`)
- **Convert (`Both Sides` ↔ `One Side` / `One Side + Draws`)**: `POST /api/formats/convert` (`{ "matContent": "...", "perspective": "you" | "opp" }`)
- **Merge (`2 × One Side` → `Both Sides`)**: `POST /api/formats/merge` (`{ "youPlayerLog": "...", "oppPlayerLog": "..." }`)

---

## 11. This engine's implementation (2026-11-07)

The engine writes and reads this format. Code: `src/sbg.*` (reader, line helpers) and `Session::record_text` in `src/session.cpp` (writer). Tests: `test_sbg_*` in `tests/test_rules.cpp`.

### Writing (`record`)
- **Both Sides** for bot vs bot games, and for table games where both hands and every draw were entered. Otherwise **One Side** from the recording seat. The engine never writes One Side + Draws.
- Points in the file, chips in the engine: 1 chip = 5 points, each player starts with 30. A score is 5 times the chips taken from the other pool. `bid 015` is 3 chips.
- Typed moves bid in points too: `b15` = `bid 015`. A trailing `c` types chips (`b3c` = `b15`). The other rapid-entry shorthand in section 9 is not read; typed moves use the notation in `docs/NOTATION.md`.
- Extra tags, which other readers should ignore: `[View]` (the recording seat, `1` = P1), `[Mode]` (`table`, `match` or `arena`) and `[Seed]` (the deal seed for app-dealt games).
- Where the spec leaves a choice:
  - `[Date]` comes from the app (`record <yyyy.MM.dd HH:mm>`), otherwise `????.??.?? ??:??`. `[Result "*"]` while the game is going.
  - Deal and holds lists low to high. In-play scores `+05`, `+10`. No clock column.
  - The recording player is written `you hold:` and `you score`.
  - A game that ends mid-hand on a payment has no `holds:` or `scores` lines, only `score: ... (game over, P1 wins)`.
  - A hand can block right after a play or a draw (neither player can play, boneyard empty). `blocked` goes on that hand's last action, whatever it is.
  - A first hand with no doubles is still headed `Highest Double`; the heaviest tile leads.
- `record legacy` still writes the old one-line-per-hand format (used by `arena/havi_series.mjs` for `hands.csv`).

### Reading (`import`)
- `import` followed by the record text (the GUI does this; in `sbcli` write the line breaks as `\n`). Returns the command log a session replays, plus warnings.
- All three formats. Only the first match in a file and the first game of a match are read. Records without a `[Format]` tag are read by the GUI's old reader.
- Tiles with any separator or none, the alternate arrows, a missing clock and CRLF line endings are all accepted.
- `[Mode "match"|"arena"]` with `[Seed]` replays exactly from the seed. Anything else replays as a table game from the `[View]` seat (P1 / you by default).
- The opponent's deal is rebuilt from what they played, held at the end and drew (`opp draws:`), so a One Side + Draws record replays with both hands known. This also works for One Side when the opponent never drew.
- An `On Set` hand is read as a post hand where the opener passes (`b0`).
- After each hand the pools are set from its `score:` line, and the next hand's post or lead comes from its header, so small differences never carry over.
- `resigns` ends the replay.

### Live-play irregularities (bare minimum)
| Action | What the engine does |
|---|---|
| `misplay` (taken back) | Noted in the record. No other effect. |
| `expose`, `opp exposes`, `you expose` | Noted. Not used for inference. |
| `miscount` | The claimed points are scored instead of the true count; the difference moves chips. |
| `(-N)` correction line | Taken back from the player who overclaimed. |
| `muggins`, `penalty` | The points go to the claimant. |
| `bogus` | The hand stops at that play. The next hand starts from the hand's `score:` line. |

Session commands behind these (table games only): `misplay`, `expose`, `adjust`, `bogus`, `jockey`; see `src/session.h`.

### Not supported
Section 10 (REST endpoints, JSON schema, EBNF), clocks, and multi-game matches beyond game 1.
