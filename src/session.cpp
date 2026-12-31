#include "session.h"

#include "met.h"
#include "sbg.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstdio>
#include <sstream>

namespace sb {

// ---------------------------------------------------------------- notation

std::string tile_code(int t) { return std::to_string(tile_hi(t)) + std::to_string(tile_lo(t)); }

int parse_tile(const std::string& in) {
    std::string s;
    for (char c : in)
        if (c != '-' && c != '[' && c != ']') s += c;
    if (s.size() != 2 || !std::isdigit(static_cast<unsigned char>(s[0])) ||
        !std::isdigit(static_cast<unsigned char>(s[1])))
        return -1;
    const int a = s[0] - '0', b = s[1] - '0';
    if (a > 6 || b > 6) return -1;
    return tile_id(a, b);
}

char dir_letter(int d) { return "LRUD"[d & 3]; }

static int dir_from_letter(char c) {
    switch (c) {
        case 'l': return kDirL;
        case 'r': return kDirR;
        case 'u': return kDirU;
        case 'd': return kDirD;
    }
    return -1;
}

uint8_t Diagram::spinner_sides() const {
    if (spinner < 0 || n_arms >= 4) return 0;
    const uint8_t longs = static_cast<uint8_t>(((1 << kDirL) | (1 << kDirR)) & ~used);
    if (longs) return longs;
    return static_cast<uint8_t>(((1 << kDirU) | (1 << kDirD)) & ~used);
}

int Diagram::next_spinner_dir() const {
    const uint8_t m = spinner_sides();
    for (int d = 0; d < 4; ++d)
        if (m & (1 << d)) return d;
    return -1;
}

int Diagram::arm_at(int d) const {
    for (int i = 0; i < n_arms; ++i)
        if (dir[i] == d) return i;
    return -1;
}

int canonical_target(const Layout& l, int target) {
    if (target < 0 || target >= l.arm_count()) return target;
    for (int j = 0; j < target; ++j)
        if (l.arm(j) == l.arm(target)) return j;
    return target;
}

std::string target_code(const Layout& l, const Diagram& g, int target, int spinner_dir) {
    if (target == kTargetLead || l.empty()) return "";
    if (target == kTargetSpinner) {
        const int d = (spinner_dir >= 0 && (g.spinner_sides() & (1 << spinner_dir))) ? spinner_dir : g.next_spinner_dir();
        return d < 0 ? "@S" : std::string("@") + dir_letter(d);
    }
    if (target < 0 || target >= g.n_arms) return "@?";
    return std::string("@") + dir_letter(g.dir[target]);
}

std::string move_code(const Layout& before, const Diagram& g, const Action& a, int drawn, PlayHint hint) {
    switch (a.kind) {
        case Action::Play:
            if (a.target == kTargetLead) {
                const std::string t = tile_code(a.tile);
                return hint.flip && !is_double(a.tile) ? std::string{t[1], t[0]} : t;
            }
            return tile_code(a.tile) + target_code(before, g, a.target, hint.dir);
        case Action::Draw: return drawn >= 0 ? "d" + tile_code(drawn) : "d";
        case Action::Pass: return "p";
        case Action::Bid: return "b" + std::to_string(a.bid * 5);  // bids are written in points
        case Action::Accept: return "a";
    }
    return "?";
}

static bool has_plain_arm(const Layout& l, int pip) {
    for (int i = 0; i < l.arm_count(); ++i)
        if (l.arm(i).pip == pip && !l.arm(i).dbl) return true;
    return false;
}

bool parse_move(const std::string& raw, const Layout& l, const Diagram& g, Action& out, int& drawn, std::string& err,
                PlayHint* hint) {
    std::string s;
    for (char c : raw)
        if (!std::isspace(static_cast<unsigned char>(c))) s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    // Strip a score annotation such as "+10".
    if (const auto plus = s.find('+'); plus != std::string::npos && plus > 0) s = s.substr(0, plus);
    drawn = -1;
    PlayHint h;
    if (s.empty()) return err = "empty move", false;
    if (s == "a") return out = Action::accept(), true;
    if (s == "p") return out = Action::pass(), true;
    if (s[0] == 'd') {
        out = Action::draw();
        if (s.size() > 1) {
            drawn = parse_tile(s.substr(1));
            if (drawn < 0) return err = "bad tile in draw: " + s, false;
        }
        return true;
    }
    if (s[0] == 'b') {
        // Bids are in points (b15 = 3 chips), as in the .sbg shorthand. A trailing c means chips (b3c = b15).
        const bool chips = s.size() > 2 && (s.back() == 'c' || s.back() == 'C');
        const std::string n = s.substr(1, s.size() - 1 - (chips ? 1 : 0));
        if (n.empty() || n.size() > 3) return err = "bad bid: " + s, false;
        for (char c : n)
            if (!std::isdigit(static_cast<unsigned char>(c))) return err = "bad bid: " + s, false;
        const int v = std::stoi(n);
        if (!chips && v % 5) return err = "bids are in points, a multiple of 5 (b15), or chips with a c (b3c): " + s, false;
        out = Action::make_bid(chips ? v : v / 5);
        return true;
    }

    // Shorthand: the side letter straight after the tile, as in 64r, 53u, 53s.
    if (s.find('@') == std::string::npos && s.size() >= 3 && std::isdigit(static_cast<unsigned char>(s[s.size() - 2])) &&
        std::string("lruds").find(s.back()) != std::string::npos)
        s.insert(s.size() - 1, "@");
    const auto at = s.find('@');
    const std::string ts = s.substr(0, at);
    const int t = parse_tile(ts);
    if (t < 0) return err = "bad tile: " + s, false;
    if (l.empty()) {
        // The lead is written as it lies, left pip first: 64 puts the 6 on the left, 46 the 4.
        std::string digits;
        for (char c : ts)
            if (std::isdigit(static_cast<unsigned char>(c))) digits += c;
        h.flip = digits.size() == 2 && digits[0] < digits[1];
        if (hint) *hint = h;
        return out = Action::play(t, kTargetLead), true;
    }

    int target = -1;
    if (at == std::string::npos) {
        std::vector<int8_t> tg;
        l.targets(t, tg);
        if (tg.empty()) return err = tile_code(t) + " does not fit anywhere", false;
        bool one_place = tg.size() == 1;
        // Equal arms (two ends showing the same plain number) are one choice to the engine,
        // but on the table they are different sides.
        if (one_place && tg[0] != kTargetSpinner) {
            int sides = 0;
            for (int i = 0; i < l.arm_count(); ++i) sides += l.arm(i) == l.arm(tg[0]) ? 1 : 0;
            one_place = sides == 1;
        }
        if (one_place && tg[0] == kTargetSpinner && __builtin_popcount(g.spinner_sides()) > 1) one_place = false;
        if (!one_place) return err = tile_code(t) + " fits more than one place; add @L, @R, @U or @D", false;
        target = tg[0];
    } else {
        const std::string tgt = s.substr(at + 1);
        const int d = tgt.size() == 1 ? dir_from_letter(tgt[0]) : -1;
        if (tgt == "s") {
            target = kTargetSpinner;  // the spinner's next free side
        } else if (d >= 0) {
            const int arm = g.arm_at(d);
            if (arm >= 0) {
                target = arm;
            } else if (g.spinner_sides() & (1 << d)) {
                target = kTargetSpinner;
                h.dir = static_cast<int8_t>(d);
            } else if (g.spinner >= 0 && g.n_arms < 4 && !(g.used & (1 << d))) {
                return err = std::string("the spinner's left and right sides fill before up and down"), false;
            } else {
                return err = std::string("no open end on the ") + "LRUD"[d] + " side", false;
            }
        } else if (tgt.size() >= 1 && std::isdigit(static_cast<unsigned char>(tgt[0]))) {
            // Older pip form: @n is the end showing n, @nd a double end showing n.
            const int pip = tgt[0] - '0';
            const bool want_dbl = tgt.size() == 2 && tgt[1] == 'd';
            if (tgt.size() > 2 || (tgt.size() == 2 && !want_dbl)) return err = "bad end: @" + tgt, false;
            for (int i = 0; i < l.arm_count() && target < 0; ++i)
                if (l.arm(i).pip == pip && l.arm(i).dbl == want_dbl) target = i;
            if (target < 0 && !want_dbl && l.spinner_open() && l.spinner_pip() == pip && !has_plain_arm(l, pip)) target = kTargetSpinner;
            if (target < 0 && !want_dbl)
                for (int i = 0; i < l.arm_count() && target < 0; ++i)
                    if (l.arm(i).pip == pip) target = i;
            if (target < 0) return err = "no open end @" + tgt, false;
        } else {
            return err = "bad end: @" + tgt + " (use L, R, U, D or S)", false;
        }
    }
    if (!l.is_legal(t, target)) return err = tile_code(t) + " cannot go on that end", false;
    if (hint) *hint = h;
    out = Action::play(t, target);
    return true;
}

// ---------------------------------------------------------------- diagram

void Diagram::play(const Layout& before, int t, int target, PlayHint hint) {
    using P = Piece;
    const auto i8 = [](int x) { return static_cast<int8_t>(x); };
    if (target == kTargetLead) {
        for (auto& a : arms) a.clear();
        used = 0;
        if (is_double(t)) {
            spinner = t;
            center = -1;
            n_arms = 0;
        } else {
            center = t;
            flip = hint.flip;
            n_arms = 2;
            dir[0] = flip ? kDirR : kDirL;  // Layout arm 0 is the high end
            dir[1] = flip ? kDirL : kDirR;
        }
        return;
    }
    if (target == kTargetSpinner) {
        const int sp = before.spinner_pip();
        const int d = (hint.dir >= 0 && (spinner_sides() & (1 << hint.dir))) ? hint.dir : next_spinner_dir();
        arms[n_arms] = {P{i8(t), i8(sp), i8(tile_other(t, sp))}};
        dir[n_arms] = i8(d);
        used |= static_cast<uint8_t>(1 << d);
        ++n_arms;
        return;
    }
    const int v = before.arm(target).pip;
    if (is_double(t) && !before.has_spinner()) {
        // The double at the end of the line becomes the spinner. The line stays where it is:
        // it is now the spinner's arm on the side away from where the double was played.
        std::vector<P> chain;
        for (auto it = arms[target].rbegin(); it != arms[target].rend(); ++it) chain.push_back(P{it->tile, it->out, it->in});
        const int near = target == 0 ? tile_hi(center) : tile_lo(center);
        const int far = target == 0 ? tile_lo(center) : tile_hi(center);
        chain.push_back(P{i8(center), i8(near), i8(far)});
        for (const P& p : arms[1 - target]) chain.push_back(p);
        const int8_t line_dir = dir[1 - target];
        for (auto& a : arms) a.clear();
        arms[0] = chain;
        dir[0] = line_dir;
        used = static_cast<uint8_t>(1 << line_dir);
        center = -1;
        spinner = t;
        n_arms = 1;
        return;
    }
    arms[target].push_back(P{i8(t), i8(v), i8(is_double(t) ? v : tile_other(t, v))});
}

// ---------------------------------------------------------------- JSON helpers

namespace {

std::string q(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += c;
        else if (c == '\n') o += "\\n";
        else o += c;
    }
    return o + "\"";
}

std::string num(double x) {
    char b[32];
    std::snprintf(b, sizeof b, "%.3f", x);
    return b;
}

std::string tiles_json(TileMask m) {
    std::string s = "[";
    for (TileMask x = m; x; x &= x - 1) {
        if (s.size() > 1) s += ',';
        s += q(tile_code(first_tile(x)));
    }
    return s + "]";
}

// Outcome probabilities from one player's side.
std::string side_json(const Outcome& o) {
    return "\"out\":" + num(o.out) + ",\"win\":" + num(o.win()) + ",\"tie\":" + num(o.tie) + ",\"oppOut\":" + num(o.opp_out) +
           ",\"loss\":" + num(o.loss()) + ",\"game\":" + num(o.game);
}

// What a play leaves on the table: the points it scores and the pips that can be played on next
// (one for each place, the spinner's free sides included). Nothing for a draw or a pass.
std::string after_json(const Layout& before, const Action& a) {
    if (a.kind != Action::Play) return "";
    Layout l = before;
    l.play(a.tile, a.target);
    const int c = l.count();
    std::string s = ",\"pts\":" + std::to_string(c > 0 && c % 5 == 0 ? c : 0) + ",\"ends\":[";
    bool first = true;
    const auto add = [&](int pip) { s += (first ? "" : ",") + std::to_string(pip); first = false; };
    for (int i = 0; i < l.arm_count(); ++i) add(l.arm(i).pip);
    if (l.spinner_open())
        for (int i = l.arm_count(); i < (l.arm_count() < 2 ? 2 : 4); ++i) add(l.spinner_pip());
    return s + "]";
}

// Hand outcome by seat, given Seat 1's side.
std::string hand_json(const Outcome& s1) {
    return "{\"s1Out\":" + num(s1.out) + ",\"s1Win\":" + num(s1.win()) + ",\"tie\":" + num(s1.tie) +
           ",\"s2Win\":" + num(s1.loss()) + ",\"s2Out\":" + num(s1.opp_out) + ",\"s1Game\":" + num(s1.game) + "}";
}

std::string err_json(const std::string& e) { return "{\"ok\":false,\"error\":" + q(e) + "}"; }

std::vector<std::string> split(const std::string& line) {
    std::istringstream in(line);
    std::vector<std::string> v;
    for (std::string w; in >> w;) v.push_back(w);
    return v;
}

bool parse_tiles(const std::vector<std::string>& args, size_t from, size_t to, TileMask& m, std::string& err) {
    m = 0;
    for (size_t i = from; i < to; ++i) {
        const int t = parse_tile(args[i]);
        if (t < 0) return err = "bad tile: " + args[i], false;
        if (m & tile_bit(t)) return err = "duplicate tile: " + args[i], false;
        m |= tile_bit(t);
    }
    return true;
}

// ---------------------------------------------------------------- bare positions
// External protocols (OBDP) send only my hand and a list of open-end pips. To search
// it, build a layout with those open ends from tiles that are not in my hand: a line
// for two ends, a spinner with one arm per end for three or four. Chains use no
// doubles and are as short as possible, so as few tiles as possible are marked played.

bool chain_dfs(int cur, int to, int depth, TileMask& used, std::vector<int>& path) {
    if (depth == 0) return cur == to;
    for (int x = 0; x < kNumPips; ++x) {
        if (x == cur) continue;
        const int t = tile_id(cur, x);
        if (used & tile_bit(t)) continue;
        used |= tile_bit(t);
        path.push_back(t);
        if (chain_dfs(x, to, depth - 1, used, path)) return true;
        used &= ~tile_bit(t);
        path.pop_back();
    }
    return false;
}

bool chain(int from, int to, TileMask& used, std::vector<int>& path) {
    for (int d = 1; d <= 4; ++d) {
        path.clear();
        if (chain_dfs(from, to, d, used, path)) return true;
    }
    return false;
}

// Extend arm `arm` of L along path (path[0] is already on it when start == 1).
bool extend_arm(Layout& L, int arm, const std::vector<int>& path, size_t start) {
    for (size_t i = start; i < path.size(); ++i) {
        if (!L.is_legal(path[i], arm)) return false;
        L.play(path[i], arm);
    }
    return true;
}

bool layout_from_ends(const std::vector<int>& ends, TileMask hand, Layout& out, std::string& err) {
    out = Layout{};
    if (ends.empty()) return true;
    if (ends.size() == 2) {
        TileMask used = hand;
        std::vector<int> path;
        if (!chain(ends[0], ends[1], used, path)) return err = "cannot build a line with those ends", false;
        Layout L;
        L.play(path[0], kTargetLead);
        const int grow = tile_other(path[0], ends[0]);
        int arm = L.arm(0).pip == grow ? 0 : 1;
        if (!extend_arm(L, arm, path, 1)) return err = "line build failed", false;
        out = L;
        return true;
    }
    if (ends.size() == 3 || ends.size() == 4) {
        for (int s = 0; s < kNumPips; ++s) {
            const int sp = tile_id(s, s);
            if (hand & tile_bit(sp)) continue;
            TileMask used = hand | tile_bit(sp);
            std::vector<std::vector<int>> paths(ends.size());
            bool ok = true;
            for (size_t i = 0; i < ends.size() && ok; ++i) ok = chain(s, ends[i], used, paths[i]);
            if (!ok) continue;
            Layout L;
            L.play(sp, kTargetLead);
            for (size_t i = 0; i < ends.size() && ok; ++i) {
                if (!L.is_legal(paths[i][0], kTargetSpinner)) { ok = false; break; }
                L.play(paths[i][0], kTargetSpinner);
                ok = extend_arm(L, L.arm_count() - 1, paths[i], 1);
            }
            if (!ok) continue;
            out = L;
            return true;
        }
        return err = "cannot build a spinner with those ends", false;
    }
    return err = "need 0, 2, 3 or 4 open ends", false;
}

// Direction letters (L/R/U/D, as BotArena's .sbg arrows) for each of our arms.
bool dir_in_use(const std::array<char, 4>& dir, const Layout& L, char d) {
    for (int i = 0; i < L.arm_count(); ++i)
        if (dir[i] == d) return true;
    return false;
}

char next_free_dir(const std::array<char, 4>& dir, const Layout& L) {
    for (char c : std::string("LRUD"))
        if (!dir_in_use(dir, L, c)) return c;
    return '?';
}

// Rebuild the layout from the tiles played this hand, in order. Each token is a tile, then
// optionally the arm it went on (C, L, R, U, D). The arm is followed when it fits; otherwise
// the first end the tile fits is used (BotArena's turn prompts are not always consistent).
bool layout_from_plays(const std::vector<std::string>& toks, TileMask hand, Layout& L, std::array<char, 4>& dir,
                       std::string& err) {
    L = Layout{};
    dir.fill('?');
    for (const std::string& tok : toks) {
        const int t = tok.size() >= 2 ? parse_tile(tok.substr(0, 2)) : -1;
        if (t < 0) return err = "bad play: " + tok, false;
        if (hand & tile_bit(t)) return err = "tile " + tile_code(t) + " is both in your hand and on the board", false;
        if (L.played() & tile_bit(t)) return err = "tile " + tile_code(t) + " was played twice", false;
        const char d = tok.size() > 2 ? static_cast<char>(std::toupper(static_cast<unsigned char>(tok[2]))) : 'X';
        if (L.empty()) {
            L.play(t, kTargetLead);
            if (!is_double(t)) {
                const int left = tok[0] - '0';  // a lead is written as it lies, left pip first
                const int i = L.arm(0).pip == left ? 0 : 1;
                dir[i] = 'L';
                dir[1 - i] = 'R';
            }
            continue;
        }
        int target = -1;
        for (int i = 0; i < L.arm_count() && target < 0; ++i)
            if (dir[i] == d && L.is_legal(t, i)) target = i;
        if (target < 0 && L.is_legal(t, kTargetSpinner) && (d == 'X' || d == 'C' || !dir_in_use(dir, L, d)))
            target = kTargetSpinner;
        for (int i = 0; i < L.arm_count() && target < 0; ++i)
            if (L.is_legal(t, i)) target = i;
        if (target < 0 && L.is_legal(t, kTargetSpinner)) target = kTargetSpinner;
        if (target < 0) return err = "the play " + tok + " does not fit the board", false;
        const bool had_spinner = L.has_spinner();
        if (target == kTargetSpinner) {
            const char nd = (d == 'L' || d == 'R' || d == 'U' || d == 'D') && !dir_in_use(dir, L, d) ? d : next_free_dir(dir, L);
            L.play(t, target);
            dir[L.arm_count() - 1] = nd;
        } else {
            const char other = L.arm_count() == 2 ? dir[1 - target] : '?';
            L.play(t, target);
            if (!had_spinner && L.has_spinner()) {  // a double on a line end became the spinner
                dir.fill('?');
                dir[0] = other;
            }
        }
    }
    return true;
}

const char* phase_name(Phase p) {
    switch (p) {
        case Phase::Bidding: return "bidding";
        case Phase::Play: return "play";
        case Phase::HandOver: return "handover";
        case Phase::GameOver: return "gameover";
    }
    return "?";
}

}  // namespace

// ---------------------------------------------------------------- .sbg move shape

namespace {

// How a play is written in a .sbg record: pips in layout order and the arm arrow.
struct PlayShape {
    int8_t pa = -1, pb = -1, arrow = -1;
    bool spinner = false;
};

PlayShape play_shape(const Layout& before, const Diagram& g, const Action& a, PlayHint hint) {
    PlayShape ps;
    const int t = a.tile;
    const auto i8 = [](int x) { return static_cast<int8_t>(x); };
    ps.spinner = is_double(t) && !before.has_spinner();
    if (a.target == kTargetLead || before.empty()) {
        if (is_double(t)) {
            ps.pa = ps.pb = i8(tile_hi(t));
            ps.arrow = 4;
        } else {
            ps.pa = i8(hint.flip ? tile_lo(t) : tile_hi(t));  // left pip first
            ps.pb = i8(tile_other(t, ps.pa));
            ps.arrow = 5;
        }
        return ps;
    }
    int d, v;
    if (a.target == kTargetSpinner) {
        d = (hint.dir >= 0 && (g.spinner_sides() & (1 << hint.dir))) ? hint.dir : g.next_spinner_dir();
        v = before.spinner_pip();
    } else {
        d = g.dir[a.target];
        v = before.arm(a.target).pip;
    }
    const int out = is_double(t) ? v : tile_other(t, v);
    // Right and up arms: [matching-outward]. Left and down arms: [outward-matching].
    const bool in_first = d == kDirR || d == kDirU;
    ps.pa = i8(in_first ? v : out);
    ps.pb = i8(in_first ? out : v);
    ps.arrow = i8(d < 0 ? 0 : d);
    return ps;
}

// Neither player can play and the boneyard is empty: the hand is blocked (not ended by a payment).
bool stuck(const Game& g) { return !g.layout().empty() && g.boneyard_size() == 0 && !g.can_play(0) && !g.can_play(1); }

}  // namespace

// ---------------------------------------------------------------- session

std::string engine_name(bool equity) {
    if (models().eval) return equity ? "Flightline N+" : "Flightline N";
    return equity ? "Flightline N- (equity)" : "Flightline N-";  // equity without the networks is not one of the three bots
}

std::string Session::command(const std::string& line) {
    if (line.rfind("import", 0) == 0 && (line.size() == 6 || std::isspace(static_cast<unsigned char>(line[6])))) {
        // import <.sbg text>: the record as a command log (replayed by the front end).
        const SbgImport r = sbg_import(line.substr(std::min<size_t>(line.size(), 7)));
        if (!r.ok) return err_json(r.error);
        std::string s = "{\"ok\":true,\"exact\":" + std::string(r.exact ? "true" : "false") + ",\"log\":[";
        for (size_t i = 0; i < r.log.size(); ++i) s += (i ? "," : "") + q(r.log[i]);
        s += "],\"warnings\":[";
        for (size_t i = 0; i < r.warnings.size(); ++i) s += (i ? "," : "") + q(r.warnings[i]);
        return s + "]}";
    }
    const std::vector<std::string> args = split(line);
    if (args.empty()) return err_json("empty command");
    const std::string& cmd = args[0];

    if (cmd == "position") {
        // position <my tiles> ends <pips...> [opp <n>] [pools <mine> <theirs>] [search <dets> <nodes> <seed>] [rank]
        // A bare position with no history (see layout_from_ends). Replies with the engine's move, or with
        // "rank" with every legal move, best first.
        TileMask hand = 0;
        std::vector<int> ends;
        std::vector<std::string> plays;
        bool use_plays = false, rank = false;
        int opp_n = -1, bone_n = -1, pool_me = 30, pool_opp = 30, dets = 32;
        long long nodes = 20000;
        unsigned long long seed = 1;
        std::string mode = "hand", err;
        for (size_t i = 1; i < args.size(); ++i) {
            const std::string& w = args[i];
            if (w == "rank") {
                rank = true;
                continue;
            }
            if (w == "ends" || w == "opp" || w == "pools" || w == "search" || w == "plays" || w == "bone") {
                mode = w;
                use_plays |= w == "plays";
                continue;
            }
            if (mode == "hand") {
                const int t = parse_tile(w);
                if (t < 0 || (hand & tile_bit(t))) return err_json("bad or duplicate tile: " + w);
                hand |= tile_bit(t);
            } else if (mode == "ends") {
                if (w.size() != 1 || w[0] < '0' || w[0] > '6') return err_json("bad end: " + w);
                ends.push_back(w[0] - '0');
            } else if (mode == "plays") {
                plays.push_back(w);
            } else if (mode == "bone") {
                bone_n = std::atoi(w.c_str());
            } else if (mode == "opp") {
                opp_n = std::atoi(w.c_str());
            } else if (mode == "pools") {

                pool_me = std::atoi(w.c_str());
                if (i + 1 < args.size()) pool_opp = std::atoi(args[++i].c_str());
            } else if (mode == "search") {
                dets = std::max(1, std::atoi(w.c_str()));
                if (i + 1 < args.size()) nodes = std::max(100LL, std::atoll(args[++i].c_str()));
                if (i + 1 < args.size()) seed = std::strtoull(args[++i].c_str(), nullptr, 10);
            }
        }
        if (!hand) return err_json("no tiles in hand");
        Layout L;
        std::array<char, 4> dir;
        dir.fill('?');
        if (use_plays) {
            if (!layout_from_plays(plays, hand, L, dir, err)) return err_json(err);
        } else {
            if (!layout_from_ends(ends, hand, L, err)) return err_json(err);
            if (!L.has_spinner()) {
                for (int i = 0; i < L.arm_count(); ++i) dir[i] = !ends.empty() && L.arm(i).pip == ends[0] && (i == 0 || dir[0] != 'L') ? 'L' : 'R';
                if (L.arm_count() == 2 && dir[0] == dir[1]) dir[1] = dir[0] == 'L' ? 'R' : 'L';
            } else {
                for (int i = 0; i < L.arm_count(); ++i) dir[i] = "LRUD"[i];
            }
        }
        const int unknown_n = kNumTiles - tile_count(hand) - tile_count(L.played());
        if (opp_n <= 0 && bone_n >= 0) opp_n = unknown_n - bone_n;
        View v(0);
        v.new_game();
        v.set_pools(std::max(1, pool_me), std::max(1, pool_opp));
        v.set_position(hand, L, opp_n > 0 ? opp_n : tile_count(hand), 0);
        SearchParams p;
        p.equity = equity_;
        p.determinizations = dets;
        p.nodes_per_det = nodes;
        p.seed = seed;
        if (rank) {
            const auto moves = analyze_moves(v, p);
            std::string s = "{\"ok\":true,\"unit\":" + q(equity_ ? "equity" : "chips") + ",\"moves\":[";
            for (size_t i = 0; i < moves.size(); ++i) {
                const Action& m = moves[i].action;
                s += std::string(i ? "," : "") + "{\"action\":" + q(m.kind == Action::Play ? "play" : m.kind == Action::Draw ? "draw" : "pass");
                if (m.kind == Action::Play)
                    s += ",\"tile\":" + q(tile_code(m.tile)) +
                         ",\"endPip\":" + std::to_string(m.target == kTargetLead ? -1 : m.target == kTargetSpinner ? L.spinner_pip() : L.arm(m.target).pip) +
                         ",\"dir\":" + q(std::string(1, m.target == kTargetLead ? 'C' : m.target == kTargetSpinner ? next_free_dir(dir, L) : dir[m.target]));
                s += ",\"ev\":" + num(moves[i].ev) + "," + side_json(moves[i].outcome) + after_json(L, m) + "}";
            }
            return s + "]}";
        }
        const Action a = choose_action(v, p);
        std::string s = "{\"ok\":true,\"layout\":" + q(L.to_string()) + ",\"action\":";
        if (a.kind != Action::Play) return s + q(a.kind == Action::Draw ? "draw" : "pass") + "}";
        Layout after = L;
        after.play(a.tile, a.target);
        const int c = after.count();
        const int end_pip = a.target == kTargetLead ? -1 : a.target == kTargetSpinner ? L.spinner_pip() : L.arm(a.target).pip;
        const char d = a.target == kTargetLead ? 'C' : a.target == kTargetSpinner ? next_free_dir(dir, L) : dir[a.target];
        return s + "\"play\",\"tile\":" + q(tile_code(a.tile)) + ",\"endPip\":" + std::to_string(end_pip) +
               ",\"dir\":" + q(std::string(1, d)) +
               ",\"points\":" + std::to_string(c > 0 && c % 5 == 0 ? c : 0) + ",\"countAfter\":" + std::to_string(c) + "}";
    }
    if (cmd == "id") {
        const std::string name = engine_name(equity_);
        return "{\"ok\":true,\"name\":" + q(name) + ",\"version\":" + q(kEngineVersion) + ",\"full\":" + q(name + " v" + kEngineVersion) +
               ",\"nnue\":" + (models().eval ? "true" : "false") + ",\"equity\":" + (equity_ ? "true" : "false") +
               ",\"models\":" + q(models().description) + "}";
    }
    if (cmd == "equity") {
        // equity [on|off]: play and analyze by game equity (the chance of winning the game)
        // instead of chips. An engine setting, not part of the game: it is not logged and
        // stays on through new games.
        if (args.size() > 1) {
            if (args[1] != "on" && args[1] != "off") return err_json("usage: equity [on|off]");
            equity_ = args[1] == "on";
        }
        return std::string("{\"ok\":true,\"equity\":") + (equity_ ? "true" : "false") + "}";
    }
    if (cmd == "state") return state_json(args.size() > 1 ? std::atoi(args[1].c_str()) : 0);
    if (cmd == "record") {
        if (args.size() > 1 && args[1] == "legacy") return "{\"ok\":true,\"text\":" + q(legacy_record_text()) + "}";
        std::string date;
        for (size_t i = 1; i < args.size(); ++i) date += (i > 1 ? " " : "") + args[i];
        return "{\"ok\":true,\"text\":" + q(record_text(date)) + "}";
    }
    if (cmd == "analyze") {
        if (!started_ || hands_.empty()) return err_json("nothing to analyze");
        const int dets = args.size() > 1 ? std::max(1, std::atoi(args[1].c_str())) : 32;
        const long long nodes = args.size() > 2 ? std::max(100LL, std::atoll(args[2].c_str())) : 20000;
        const unsigned long long seed = args.size() > 3 ? std::strtoull(args[3].c_str(), nullptr, 10) : 1;
        // "detail" adds what a move list for others needs: points and open ends after each play, bids at their prices.
        return analyze_json(dets, nodes, seed, args.size() > 4 && args[4] == "detail");
    }
    if (cmd == "review") {
        if (!started_ || hands_.empty()) return err_json("nothing to review");
        const int dets = args.size() > 1 ? std::max(1, std::atoi(args[1].c_str())) : 32;
        const long long nodes = args.size() > 2 ? std::max(100LL, std::atoll(args[2].c_str())) : 20000;
        const unsigned long long seed = args.size() > 3 ? std::strtoull(args[3].c_str(), nullptr, 10) : 1;
        return review_json(dets, nodes, seed);
    }
    if (cmd == "peek") return peek_json();
    if (cmd == "log") {
        std::string s = "{\"ok\":true,\"log\":[";
        for (size_t i = 0; i < log_.size(); ++i) s += (i ? "," : "") + q(log_[i]);
        return s + "]}";
    }
    if (cmd == "botchoice") {
        if (!match_ || (game_.phase() != Phase::Play && game_.phase() != Phase::Bidding) || (!arena_ && game_.to_move() == me_))
            return err_json("it is not the engine's turn");
        const View& bv = game_.to_move() == me_ ? view_ : bot_view_;
        SearchParams p;
        p.equity = equity_;
        p.determinizations = args.size() > 1 ? std::max(1, std::atoi(args[1].c_str())) : 32;
        p.nodes_per_det = args.size() > 2 ? std::max(100LL, std::atoll(args[2].c_str())) : 20000;
        p.seed = args.size() > 3 ? std::strtoull(args[3].c_str(), nullptr, 10) : 1;
        // Ceiling test (never set in play): SB_SEE=plays | bids | hand lets the engine choose knowing
        // the other side's tiles exactly, in its plays, its bids or both. Everything else is as usual:
        // the same search, the boneyard's order unknown. Against the ordinary engine this measures the
        // most that reading the opponent's hand from their bids and plays could win.
        View seen = bv;
        if (const char* see = std::getenv("SB_SEE")) {
            const std::string s = see;
            const bool bidding = game_.phase() == Phase::Bidding;
            if (s == "hand" || (s == "plays" && !bidding) || (s == "bids" && bidding)) seen.reveal_opp(game_.hand(1 - bv.me()));
        }
        // Off-model play test (never set in play): SB_TRICK=<percent> makes that share of this
        // program's plays, where it has a choice, a random legal play instead of the engine's. An
        // opponent that reads plays is then reading some that mean nothing. The draw depends only on
        // the seed given, so the same position with the same seed is tricked the same way.
        if (const char* trick = std::getenv("SB_TRICK")) {
            const double share = std::atof(trick) / 100.0;
            if (share > 0 && game_.phase() == Phase::Play) {
                const std::vector<Action> acts = bv.legal_actions();
                std::mt19937_64 r(p.seed * 0x9E3779B97F4A7C15ull + 0x7121Cull);
                r.discard(4);
                if (acts.size() >= 2 && static_cast<double>(r() >> 11) / 9007199254740992.0 < share)
                    return "{\"ok\":true,\"move\":" + q(move_code(bv.layout(), diag_, acts[r() % acts.size()])) + ",\"tricked\":true}";
            }
        }
        const Action a = choose_action(seen, p);
        return "{\"ok\":true,\"move\":" + q(move_code(bv.layout(), diag_, a)) + "}";
    }
    if (cmd == "undo") {
        if (log_.size() <= 1) return err_json("nothing to undo");
        // Against the engine, take back to your own last decision.
        do {
            log_.pop_back();
            replay();
        } while (match_ && !arena_ && log_.size() > 1 && log_.back().rfind("move", 0) == 0 &&
                 (game_.phase() == Phase::Play || game_.phase() == Phase::Bidding) && game_.to_move() != me_);
        return state_json();
    }

    const std::string e = exec(args);
    if (!e.empty()) return err_json(e);
    if (cmd == "new" || cmd == "match" || cmd == "arena") log_.clear();
    log_.push_back(line);
    return state_json();
}

void Session::replay() {
    const std::vector<std::string> log = log_;
    for (const auto& line : log) exec(split(line));
}

std::string Session::exec(const std::vector<std::string>& args) {
    const std::string& cmd = args[0];

    if (cmd == "new") {
        if (args.size() < 2 || (args[1] != "1" && args[1] != "2")) return "usage: new <1|2> [pools <a> <b>]";
        started_ = true;
        me_ = args[1][0] - '1';
        view_ = View(me_);
        view_.new_game();
        if (args.size() == 5 && args[2] == "pools") view_.set_pools(std::atoi(args[3].c_str()), std::atoi(args[4].c_str()));
        full_ok_ = false;
        opp_view_ok_ = false;
        diag_ = Diagram{};
        hands_.clear();
        settled_ = false;
        match_ = false;
        arena_ = false;
        return "";
    }
    if (cmd == "match" || cmd == "arena") {
        arena_ = cmd == "arena";
        if (arena_) {
            // arena [seed]: both seats are played by bots; viewed from Seat 1.
            std::vector<std::string> a2 = {"match", "1"};
            if (args.size() > 1) a2.push_back(args[1]);
            return exec_match_start(a2);
        }
        return exec_match_start(args);
    }
    if (!started_) return "start a game first (new <seat>)";
    if (cmd == "next") {
        if (!match_) return "next is for games against the engine";
        if (game_.phase() != Phase::HandOver) return "the current hand is not over";
        game_.next_hand(rng_);
        return begin_match_hand();
    }
    if (match_ && (cmd == "hand" || cmd == "reveal" || cmd == "blocked" || cmd == "pools" || cmd == "jockey" || cmd == "misplay" ||
                   cmd == "bogus" || cmd == "expose" || cmd == "adjust"))
        return "the engine deals and settles hands in this mode";
    return exec_rest(args);
}

std::string Session::exec_match_start(const std::vector<std::string>& args) {
    {
        if (args.size() < 2 || (args[1] != "1" && args[1] != "2")) return "usage: match <1|2> [seed]";
        started_ = true;
        match_ = true;
        me_ = args[1][0] - '1';
        view_ = View(me_);
        view_.new_game();
        bot_view_ = View(1 - me_);
        bot_view_.new_game();
        seed_ = args.size() > 2 ? std::strtoull(args[2].c_str(), nullptr, 10) : 1;
        rng_.seed(seed_);
        game_ = Game();
        game_.new_game(rng_);
        hands_.clear();
        settled_ = true;
        return begin_match_hand();
    }
}

std::string Session::exec_rest(const std::vector<std::string>& args) {
    const std::string& cmd = args[0];
    if (cmd == "hand") {
        if (view_.phase() != Phase::HandOver) return "the current hand is not over";
        size_t lead_at = args.size(), opp_at = args.size();
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "lead") lead_at = i;
            if (args[i] == "opp") opp_at = i;
        }
        TileMask m, om = 0;
        std::string err;
        if (!parse_tiles(args, 1, std::min(lead_at, opp_at), m, err)) return err;
        if (tile_count(m) != view_.rules().hand_size) return "a hand has 7 tiles";
        if (opp_at < args.size()) {
            const size_t end = lead_at > opp_at ? lead_at : args.size();
            if (!parse_tiles(args, opp_at + 1, end, om, err)) return err;
            if (tile_count(om) != view_.rules().hand_size) return "the opponent's hand has 7 tiles";
            if (om & m) return "a tile can't be in both hands";
        }
        int leader = -1;
        if (view_.jockey() < 0) {
            if (lead_at + 1 >= args.size() || (args[lead_at + 1] != "1" && args[lead_at + 1] != "2"))
                return "who holds the forced lead? add: lead <seat>";
            leader = args[lead_at + 1][0] - '1';
        }
        const int jockey = view_.jockey();
        full_ok_ = false;
        opp_view_ok_ = false;
        if (om) {
            // Both hands known: deal the full game the same way (boneyard order is arbitrary;
            // draws are entered with their tiles).
            std::array<int8_t, kNumTiles> order{};
            int k = 0;
            const TileMask hs[2] = {me_ == 0 ? m : om, me_ == 0 ? om : m};
            for (int q = 0; q < 2; ++q)
                for (TileMask x = hs[q]; x; x &= x - 1) order[k++] = static_cast<int8_t>(first_tile(x));
            for (TileMask x = kAllTiles & ~m & ~om; x; x &= x - 1) order[k++] = static_cast<int8_t>(first_tile(x));
            full_ = Game();
            full_.set_pools(view_.pool(0), view_.pool(1));
            full_.set_jockey(jockey);
            full_.deal(order);
            if (jockey < 0 && full_.to_move() != leader)
                return "with these hands the forced lead is Seat " + std::to_string(full_.to_move() + 1) + "'s " +
                       tile_code(full_.forced_lead());
            full_ok_ = true;
            bot_view_ = View(1 - me_);
            bot_view_.new_game();
            bot_view_.set_jockey(jockey);
            bot_view_.set_pools(view_.pool(0), view_.pool(1));
            bot_view_.start_hand(om, leader);
            opp_view_ok_ = true;
        }
        view_.start_hand(m, leader);
        diag_ = Diagram{};
        settled_ = false;
        HandRec h;
        h.number = static_cast<int>(hands_.size()) + 1;
        h.header = "#" + std::to_string(h.number) +
                   (jockey >= 0 ? " jockey " + std::to_string(jockey + 1) : " lead " + std::to_string(leader + 1));
        h.my_hand = m;
        h.opp_hand = om;
        h.lead_seat = static_cast<int8_t>(jockey >= 0 ? -1 : leader);
        h.jockey = static_cast<int8_t>(jockey);
        h.start_pools[0] = view_.pool(0);
        h.start_pools[1] = view_.pool(1);
        hands_.push_back(h);
        return "";
    }
    // Allowed before the first hand: a record can start on a bidding hand.
    if (cmd == "jockey") {
        if (args.size() != 2 || args[1].size() != 1 || args[1][0] < '0' || args[1][0] > '2') return "usage: jockey <0|1|2>";
        if (view_.phase() != Phase::HandOver) return "the jockey can only be set between hands";
        view_.set_jockey(args[1][0] - '1');
        return "";
    }
    if (hands_.empty()) return "enter your hand first";

    if (cmd == "move") {
        if (args.size() != 2) return "usage: move <move>";
        return exec_move(args[1]);
    }
    if (cmd == "blocked") {
        if (hands_.back().end_kind == 2) return "";  // already blocked (both hands known: the game saw it)
        if (view_.phase() != Phase::Play || view_.boneyard_size() > 0) return "a hand can only block with an empty boneyard";
        view_.end_hand(HandEnd::Blocked, -1);
        hands_.back().held[me_] = view_.my_hand(), hands_.back().held_known[me_] = true;
        finish_hand_record(2, -1);
        return "";
    }
    if (cmd == "reveal") {
        const bool my_domino = view_.last_hand_end() == HandEnd::Domino && view_.jockey() == me_;
        const bool blocked = view_.last_hand_end() == HandEnd::Blocked;
        if (view_.phase() != Phase::HandOver || settled_ || !(my_domino || blocked)) return "nothing to settle";
        TileMask m;
        std::string err;
        if (!parse_tiles(args, 1, args.size(), m, err)) return err;
        if ((m & ~view_.unknown()) != 0) return "those tiles are not hidden";
        if (tile_count(m) != view_.opp_count()) return "opponent holds " + std::to_string(view_.opp_count()) + " tiles";
        view_.settle(m);
        settled_ = true;
        hands_.back().revealed = m;
        hands_.back().held[1 - me_] = m, hands_.back().held_known[1 - me_] = true;
        finish_hand_record(hands_.back().end_kind, hands_.back().end_seat);  // a payout can end the game
        return "";
    }
    if (cmd == "pools") {
        if (args.size() != 3) return "usage: pools <a> <b>";
        view_.set_pools(std::atoi(args[1].c_str()), std::atoi(args[2].c_str()));
        return "";
    }
    // Irregularities (bare minimum: see docs/SBG_FORMAT.md).
    const auto arrow_of = [](const std::string& d, int tile) -> int {
        if (d.size() != 1) return -1;
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(d[0])));
        if (c == 'c') return is_double(tile) ? 4 : 5;
        return dir_from_letter(c);
    };
    const auto pips_of = [](const std::string& t, int8_t& a, int8_t& b) {
        std::string dg;
        for (char c : t)
            if (std::isdigit(static_cast<unsigned char>(c))) dg += c;
        a = static_cast<int8_t>(dg[0] - '0');
        b = static_cast<int8_t>(dg[1] - '0');
    };
    const bool in_play = view_.phase() == Phase::Play || view_.phase() == Phase::Bidding;
    HandRec& hr = hands_.back();
    if (cmd == "misplay" || cmd == "bogus") {
        const int t = args.size() == 3 ? parse_tile(args[1]) : -1;
        const int ar = t >= 0 ? arrow_of(args[2], t) : -1;
        if (t < 0 || ar < 0) return "usage: " + cmd + " <tile> <L|R|U|D|C>";
        if (view_.phase() != Phase::Play) return "no play expected now";
        const int who = view_.to_move();
        Note n{hr.moves.size(), cmd == "bogus" ? Note::Bogus : Note::Misplay, static_cast<int8_t>(who), static_cast<int8_t>(who)};
        pips_of(args[1], n.pa, n.pb);
        n.arrow = static_cast<int8_t>(ar);
        hr.notes.push_back(n);
        if (cmd == "bogus") {
            // The table no longer follows the rules: stop the hand here. The next hand starts from
            // pools and jockey set by the record (pools, jockey).
            view_.end_hand(HandEnd::None, -1);
            if (opp_view_ok_) bot_view_.end_hand(HandEnd::None, -1);
            full_ok_ = opp_view_ok_ = false;
            settled_ = true;
            finish_hand_record(4, who);
        }
        return "";
    }
    if (cmd == "expose") {
        const int t = args.size() == 3 ? parse_tile(args[2]) : -1;
        if (t < 0 || (args[1] != "1" && args[1] != "2")) return "usage: expose <seat> <tile>";
        const int seat = args[1][0] - '1';
        Note n{hr.moves.size(), Note::Expose, static_cast<int8_t>(seat), static_cast<int8_t>(in_play ? view_.to_move() : seat)};
        n.pa = static_cast<int8_t>(tile_lo(t)), n.pb = static_cast<int8_t>(tile_hi(t));
        hr.notes.push_back(n);
        return "";
    }
    if (cmd == "adjust") {
        if (args.size() != 4 || (args[2] != "1" && args[2] != "2")) return "usage: adjust <miscount|correct|muggins|penalty> <seat> <points>";
        const int seat = args[2][0] - '1';
        const int pts = std::atoi(args[3].c_str());
        const std::string& k = args[1];
        if (k == "miscount") {
            HistMove* last = nullptr;
            for (auto it = hr.moves.rbegin(); it != hr.moves.rend() && !last; ++it)
                if (it->kind == Action::Play) last = &*it;
            if (!last || last->seat != seat + 1) return "miscount: that seat made no play to claim for";
            const int was = last->claimed >= 0 ? last->claimed : last->points;
            last->claimed = pts;
            transfer(seat, pts - was);
            return "";
        }
        Note::Kind nk;
        if (k == "correct") nk = Note::Correct;
        else if (k == "muggins") nk = Note::Muggins;
        else if (k == "penalty") nk = Note::Penalty;
        else return "adjust: kind is miscount, correct, muggins or penalty";
        Note n{hr.moves.size(), nk, static_cast<int8_t>(seat), static_cast<int8_t>(in_play ? view_.to_move() : seat)};
        n.points = pts;
        hr.notes.push_back(n);
        transfer(seat, pts);
        return "";
    }
    return "unknown command: " + cmd;
}

void Session::transfer(int seat, int points) {
    // Off-board points to `seat` (negative: taken back), paid in chips from the other pool.
    const int chips = (points + (points >= 0 ? 2 : -2)) / 5;
    if (!chips) return;
    int p[2] = {view_.pool(0), view_.pool(1)};
    const int o = 1 - seat;
    p[o] = std::max(0, p[o] - chips);
    view_.set_pools(p[0], p[1]);
    if (opp_view_ok_) bot_view_.set_pools(p[0], p[1]);
    if (full_ok_) {
        full_.set_pools(p[0], p[1]);
        if (p[0] <= 0 || p[1] <= 0) full_ok_ = opp_view_ok_ = false;
    }
    if (view_.phase() == Phase::GameOver) finish_hand_record(hands_.back().end_kind ? hands_.back().end_kind : 3, hands_.back().end_seat);
}

void Session::finish_hand_record(int8_t end_kind, int end_seat) {
    HandRec& h = hands_.back();
    if (h.end_kind == 0) {
        h.end_kind = end_kind;
        h.end_seat = static_cast<int8_t>(end_seat);
    }
    switch (h.end_kind) {
        case 1: h.end = "end domino " + std::to_string(h.end_seat + 1); break;
        case 2: h.end = "end blocked"; break;
        case 4: h.end = "end bogus"; break;
        default: h.end.clear();
    }
    const Phase ph = match_ ? game_.phase() : view_.phase();
    if (ph == Phase::GameOver) {
        const int w = match_ ? game_.winner() : view_.winner();
        h.end += (h.end.empty() ? "" : "; ") + std::string("game over, seat ") + std::to_string(w + 1) + " wins";
    }
}

std::string Session::begin_match_hand() {
    View* views[2] = {&view_, &bot_view_};
    const int me[2] = {me_, 1 - me_};
    for (int i = 0; i < 2; ++i) {
        views[i]->set_jockey(game_.jockey());
        views[i]->set_pools(game_.pool(0), game_.pool(1));
        views[i]->start_hand(game_.hand(me[i]), game_.to_move());
    }
    diag_ = Diagram{};
    HandRec h;
    h.number = static_cast<int>(hands_.size()) + 1;
    h.header = "#" + std::to_string(h.number) +
               (game_.jockey() >= 0 ? " jockey " + std::to_string(game_.jockey() + 1)
                                    : " lead " + std::to_string(game_.to_move() + 1));
    h.my_hand = game_.hand(me_);
    h.jockey = static_cast<int8_t>(game_.jockey());
    h.lead_seat = static_cast<int8_t>(game_.jockey() >= 0 ? -1 : game_.to_move());
    if (arena_) h.opp_hand = game_.hand(1 - me_);  // bot vs bot: the referee knows both hands
    h.start_pools[0] = game_.pool(0);
    h.start_pools[1] = game_.pool(1);
    hands_.push_back(h);
    return "";
}

std::string Session::exec_match_move(const std::string& code) {
    const Phase ph = game_.phase();
    if (ph != Phase::Play && ph != Phase::Bidding) return "no move expected now";
    const Layout before = game_.layout();
    Action a;
    int drawn = -1;
    std::string err;
    PlayHint hint;
    if (!parse_move(code, before, diag_, a, drawn, err, &hint)) return err;
    const int who = game_.to_move();
    bool found = false;
    const int ct = canonical_target(before, a.target);
    for (const Action& x : game_.legal_actions())
        found |= x.kind == a.kind && (a.kind == Action::Play   ? (x.tile == a.tile && x.target == ct)
                                      : a.kind == Action::Bid ? x.bid == a.bid
                                                              : true);
    if (!found) return (who == me_ ? "illegal move: " : "illegal engine move: ") + code;

    int pts = 0;
    if (a.kind == Action::Play) {
        Layout l = before;
        l.play(a.tile, a.target);
        const int c = l.count();
        pts = (c > 0 && c % 5 == 0) ? c : 0;
    }
    const Diagram dg = diag_;
    if (a.kind == Action::Play) diag_.play(before, a.tile, a.target, hint);
    game_.apply(a);
    const int d = a.kind == Action::Draw ? game_.last_drawn() : -1;
    view_.observe(who, a, who == me_ ? d : -1);
    bot_view_.observe(who, a, who != me_ ? d : -1);
    Action ca = a;
    if (a.kind == Action::Play) ca.target = static_cast<int8_t>(ct);
    {
        HistMove hm{who + 1, move_code(before, dg, a, (who == me_ || arena_) ? d : -1, hint), pts, move_code(before, dg, ca)};
        hm.kind = static_cast<int8_t>(a.kind);
        hm.bid = a.bid;
        if (a.kind == Action::Draw) hm.drawn = static_cast<int8_t>((who == me_ || arena_) ? d : -1);
        if (a.kind == Action::Play) {
            const PlayShape ps = play_shape(before, dg, a, hint);
            hm.pa = ps.pa, hm.pb = ps.pb, hm.arrow = ps.arrow, hm.spinner = ps.spinner;
        }
        hands_.back().moves.push_back(hm);
    }

    if (game_.phase() == Phase::HandOver || game_.phase() == Phase::GameOver) {
        for (View* v : {&view_, &bot_view_}) {
            if (v->phase() == Phase::Play || v->phase() == Phase::Bidding) v->end_hand(game_.last_hand_end(), game_.jockey());
            v->set_jockey(game_.jockey());
            v->set_pools(game_.pool(0), game_.pool(1));
        }
        HandRec& h = hands_.back();
        h.revealed = game_.hand(1 - me_);
        for (int p = 0; p < 2; ++p) h.held[p] = game_.hand(p), h.held_known[p] = true;
        // What ended it: the last tile played (domino), a pass (block), or a payment that emptied a pool.
        if (a.kind == Action::Play && game_.hand(who) == 0) finish_hand_record(1, who);
        else if (stuck(game_)) finish_hand_record(2, -1);
        else finish_hand_record(3, -1);
    }
    return "";
}

std::string Session::exec_move(const std::string& code) {
    if (match_) return exec_match_move(code);
    const Phase ph = view_.phase();
    if (ph != Phase::Play && ph != Phase::Bidding) return "no move expected now";
    const Layout before = view_.layout();
    Action a;
    int drawn = -1;
    std::string err;
    PlayHint hint;
    if (!parse_move(code, before, diag_, a, drawn, err, &hint)) return err;
    const int who = view_.to_move();
    const int ct = canonical_target(before, a.target);

    if (ph == Phase::Bidding) {
        if (a.kind == Action::Bid) {
            const int lo = view_.high_bidder() < 0 ? 0 : view_.current_bid() + 1;
            if (a.bid < lo || a.bid > view_.max_bid(who))
                return "bid must be " + std::to_string(lo) + " to " + std::to_string(view_.max_bid(who));
        } else if (a.kind == Action::Accept) {
            if (view_.high_bidder() < 0) return "nothing to accept";
        } else {
            return "bidding: use b<n> or a";
        }
    } else if (who == me_) {
        const auto legal = view_.legal_actions();
        bool found = false;
        for (const auto& x : legal) found |= (x.kind == a.kind && (a.kind != Action::Play || (x.tile == a.tile && x.target == ct)));
        if (!found) return "illegal move for you: " + code;
        if (a.kind == Action::Draw && (drawn < 0 || !(view_.unknown() & tile_bit(drawn))))
            return "enter the tile you drew, e.g. d32";
    } else {
        if (a.kind == Action::Play) {
            if (!(view_.unknown() & tile_bit(a.tile))) return tile_code(a.tile) + " is not in the opponent's hand";
        } else if (a.kind == Action::Draw) {
            if (view_.boneyard_size() == 0) return "the boneyard is empty";
            if (drawn >= 0 && !(view_.unknown() & tile_bit(drawn))) return tile_code(drawn) + " is not in the boneyard";
        } else if (a.kind == Action::Pass) {
            if (view_.boneyard_size() > 0) return "cannot pass while the boneyard has tiles";
        } else {
            return "not a play-phase move";
        }
    }

    int pts = 0;
    if (a.kind == Action::Play) {
        Layout l = before;
        l.play(a.tile, a.target);
        const int c = l.count();
        pts = (c > 0 && c % 5 == 0) ? c : 0;
    }
    // The full game (both hands known): check the move against it and keep it in step.
    if (full_ok_) {
        if (a.kind == Action::Draw && full_.can_play(who)) return "Seat " + std::to_string(who + 1) + " can still play, so can't draw";
        if (a.kind == Action::Draw && drawn < 0) {
            full_ok_ = opp_view_ok_ = false;  // an unseen draw: the full game can't follow any more this hand
        } else {
            if (a.kind == Action::Draw) {
                if (!full_.set_next_draw(drawn)) return tile_code(drawn) + " is not in the boneyard";
            }
            bool ok = false;
            for (const Action& x : full_.legal_actions())
                ok |= x.kind == a.kind && (a.kind == Action::Play   ? (x.tile == a.tile && x.target == ct)
                                           : a.kind == Action::Bid ? x.bid == a.bid
                                                                   : true);
            if (!ok) {
                if (a.kind == Action::Play && !(full_.hand(who) & tile_bit(a.tile)))
                    return tile_code(a.tile) + " is not in Seat " + std::to_string(who + 1) + "'s hand";
                return "with both hands known, that move is not legal: " + code;
            }
        }
    }
    const int opp_drawn = who != me_ ? drawn : -1;
    if (who != me_) drawn = -1;  // my view never sees the opponent's draws
    {
        Action ca = a;
        if (a.kind == Action::Play) ca.target = static_cast<int8_t>(ct);
        const int shown = who == me_ ? drawn : (full_ok_ ? opp_drawn : -1);
        HistMove hm{who + 1, move_code(before, diag_, a, shown, hint), pts, move_code(before, diag_, ca)};
        hm.kind = static_cast<int8_t>(a.kind);
        hm.bid = a.bid;
        if (a.kind == Action::Draw) hm.drawn = static_cast<int8_t>(shown);
        if (a.kind == Action::Play) {
            const PlayShape ps = play_shape(before, diag_, a, hint);
            hm.pa = ps.pa, hm.pb = ps.pb, hm.arrow = ps.arrow, hm.spinner = ps.spinner;
        }
        hands_.back().moves.push_back(hm);
    }
    if (a.kind == Action::Play) diag_.play(before, a.tile, a.target, hint);
    if (full_ok_) full_.apply(a);  // same arm as my view (equal arms are one choice to the engine, not to the table)
    if (opp_view_ok_) bot_view_.observe(who, a, who != me_ ? opp_drawn : -1);
    view_.observe(who, a, drawn);
    // With both hands known the full game settles the hand itself (domino payout, blocks).
    if (full_ok_ && (full_.phase() == Phase::HandOver || full_.phase() == Phase::GameOver)) {
        if (view_.phase() == Phase::Play || view_.phase() == Phase::Bidding) view_.end_hand(full_.last_hand_end(), full_.jockey());
        view_.set_jockey(full_.phase() == Phase::GameOver ? view_.jockey() : full_.jockey());
        view_.set_pools(full_.pool(0), full_.pool(1));
        settled_ = true;
        hands_.back().revealed = full_.hand(1 - me_);
    }

    if ((view_.phase() == Phase::HandOver || view_.phase() == Phase::GameOver) && hands_.back().end_kind == 0) {
        HandRec& h = hands_.back();
        h.held[me_] = view_.my_hand(), h.held_known[me_] = true;
        if (full_ok_) h.held[1 - me_] = full_.hand(1 - me_), h.held_known[1 - me_] = true;
        const bool out = a.kind == Action::Play && (who == me_ ? view_.my_hand() == 0 : view_.opp_count() == 0);
        if (out && who != me_) h.held[who] = 0, h.held_known[who] = true;
        if (out) finish_hand_record(1, who);
        else if (full_ok_ ? stuck(full_) : (a.kind == Action::Pass && view_.last_hand_end() == HandEnd::Blocked)) finish_hand_record(2, -1);
        else finish_hand_record(3, -1);
    }
    return "";
}

std::string Session::state_json(int seat) const {
    // seat: 0 = my seat; 1 or 2 = that seat's view (only in arena games).
    const int me = (arena_ && seat > 0) ? seat - 1 : me_;
    const View& v = me == me_ ? view_ : bot_view_;
    std::string s = "{\"ok\":true,\"started\":" + std::string(started_ ? "true" : "false");
    if (!started_) return s + ",\"phase\":\"setup\"}";
    const Layout& l = v.layout();
    const int opp = 1 - me;
    s += ",\"me\":" + std::to_string(me + 1);
    s += ",\"phase\":" + q(phase_name(v.phase()));
    s += ",\"handNumber\":" + std::to_string(hands_.size());
    s += ",\"toMove\":" + std::to_string(v.to_move() + 1);
    s += ",\"pools\":[" + std::to_string(v.pool(0)) + "," + std::to_string(v.pool(1)) + "]";
    s += ",\"jockey\":" + std::to_string(v.jockey() + 1);
    // P(Seat 1 wins the game) from the table, as of the start of a hand with these pools.
    s += ",\"metS1\":" + num(v.phase() == Phase::GameOver ? (v.winner() == 0 ? 1.0 : 0.0)
                                                           : met_win(v.pool(0), v.pool(1), v.jockey() == 0 ? 0 : v.jockey() == 1 ? 1 : 2));
    s += ",\"winner\":" + std::to_string(v.winner() + 1);
    s += ",\"myHand\":" + tiles_json(v.my_hand());
    s += ",\"myPips\":" + std::to_string(pip_total(v.my_hand()));
    s += ",\"oppCount\":" + std::to_string(hands_.empty() ? 0 : v.opp_count());
    s += ",\"boneyard\":" + std::to_string(hands_.empty() ? 0 : v.boneyard_size());
    s += ",\"unknown\":" + tiles_json(hands_.empty() ? 0 : v.unknown());
    s += ",\"excluded\":" + tiles_json(hands_.empty() ? 0 : v.opp_excluded());

    const char* end = "none";
    if (v.last_hand_end() == HandEnd::Domino) end = "domino";
    if (v.last_hand_end() == HandEnd::Blocked) end = "blocked";
    s += ",\"lastEnd\":" + q(end);
    const bool can_settle = (v.phase() == Phase::HandOver) && !settled_ &&
                            ((v.last_hand_end() == HandEnd::Domino && v.jockey() == me) || v.last_hand_end() == HandEnd::Blocked);
    s += ",\"needsReveal\":" + std::string(can_settle && !match_ ? "true" : "false");
    s += ",\"match\":" + std::string(match_ ? "true" : "false");
    const bool over = match_ && (game_.phase() == Phase::HandOver || game_.phase() == Phase::GameOver);
    s += ",\"revealed\":" + tiles_json(over ? game_.hand(opp) : 0);
    s += ",\"arena\":" + std::string(arena_ ? "true" : "false");
    if (arena_) s += ",\"hands\":[" + tiles_json(game_.hand(0)) + "," + tiles_json(game_.hand(1)) + "]";
    // Table game with both hands known: both racks and the boneyard's tiles.
    s += ",\"full\":" + std::string(!match_ && full_ok_ ? "true" : "false");
    if (!match_ && full_ok_) {
        s += ",\"hands\":[" + tiles_json(full_.hand(0)) + "," + tiles_json(full_.hand(1)) + "]";
        s += ",\"boneyardTiles\":" + tiles_json(full_.boneyard_mask());
    }

    s += ",\"bid\":{\"current\":" + std::to_string(v.current_bid()) + ",\"by\":" + std::to_string(v.high_bidder() + 1) +
         ",\"maxMe\":" + std::to_string(v.max_bid(me)) + ",\"maxOpp\":" + std::to_string(v.max_bid(opp)) + "}";

    // Layout drawing model.
    s += ",\"layout\":{\"count\":" + std::to_string(l.count());
    s += ",\"center\":" + (diag_.center >= 0 ? q(tile_code(diag_.center)) : std::string("null"));
    s += ",\"spinner\":" + (diag_.spinner >= 0 ? q(tile_code(diag_.spinner)) : std::string("null"));
    s += ",\"flip\":" + std::string(diag_.center >= 0 && diag_.flip ? "true" : "false");
    s += ",\"dirs\":[";
    for (int i = 0; i < diag_.n_arms; ++i) s += std::string(i ? "," : "") + "\"" + dir_letter(diag_.dir[i]) + "\"";
    s += "],\"arms\":[";
    for (int i = 0; i < diag_.n_arms; ++i) {
        if (i) s += ',';
        s += '[';
        for (size_t k = 0; k < diag_.arms[i].size(); ++k) {
            const auto& p = diag_.arms[i][k];
            if (k) s += ',';
            s += "{\"t\":" + q(tile_code(p.tile)) + ",\"in\":" + std::to_string(p.in) + ",\"out\":" + std::to_string(p.out) + "}";
        }
        s += ']';
    }
    s += "],\"ends\":[";
    bool first = true;
    if (!l.empty()) {
        for (int i = 0; i < l.arm_count(); ++i) {
            const ArmEnd e = l.arm(i);
            s += std::string(first ? "" : ",") + "{\"arm\":" + std::to_string(i) + ",\"pip\":" + std::to_string(e.pip) +
                 ",\"dbl\":" + (e.dbl ? "true" : "false") + ",\"dir\":\"" + dir_letter(diag_.dir[i]) + "\",\"code\":" +
                 q(target_code(l, diag_, i)) + "}";
            first = false;
        }
        // Every side of the spinner a new arm could take now.
        if (l.spinner_open())
            for (int d = 0; d < 4; ++d) {
                if (!(diag_.spinner_sides() & (1 << d))) continue;
                s += std::string(first ? "" : ",") + "{\"arm\":-1,\"pip\":" + std::to_string(l.spinner_pip()) +
                     ",\"spinner\":true,\"dir\":\"" + dir_letter(d) + "\",\"code\":" + q(target_code(l, diag_, kTargetSpinner, d)) + "}";
                first = false;
            }
    }
    s += "]}";

    // My legal moves.
    s += ",\"legal\":[";
    if (!hands_.empty() && v.to_move() == me && v.phase() == Phase::Play) {
        // Every place on the table, so equal ends and spinner sides can each be chosen.
        bool firstl = true;
        const auto add = [&](const Action& a, const std::string& code) {
            s += std::string(firstl ? "" : ",") + "{\"n\":" +
                 q(a.kind == Action::Play ? tile_code(a.tile) + code : move_code(l, diag_, a)) +
                 ",\"kind\":" + q(a.kind == Action::Play ? "play" : a.kind == Action::Draw ? "draw" : "pass");
            if (a.kind == Action::Play) s += ",\"tile\":" + q(tile_code(a.tile)) + ",\"code\":" + q(code);
            s += "}";
            firstl = false;
        };
        for (const Action& a : v.legal_actions()) {
            if (a.kind != Action::Play || a.target == kTargetLead) add(a, "");
            else if (a.target == kTargetSpinner) {
                for (int d = 0; d < 4; ++d)
                    if (diag_.spinner_sides() & (1 << d)) add(a, target_code(l, diag_, kTargetSpinner, d));
            } else {
                for (int i = 0; i < l.arm_count(); ++i)
                    if (canonical_target(l, i) == a.target) add(a, target_code(l, diag_, i));
            }
        }
    }
    s += "]";

    // History.
    s += ",\"history\":[";
    for (size_t h = 0; h < hands_.size(); ++h) {
        const HandRec& r = hands_[h];
        if (h) s += ',';
        s += "{\"hand\":" + std::to_string(r.number) + ",\"header\":" + q(r.header) + ",\"end\":" + q(r.end) + ",\"moves\":[";
        for (size_t k = 0; k < r.moves.size(); ++k) {
            if (k) s += ',';
            s += "{\"seat\":" + std::to_string(r.moves[k].seat) + ",\"n\":" + q(r.moves[k].code) + ",\"k\":" + q(r.moves[k].key) +
                 ",\"pts\":" + std::to_string(r.moves[k].points) + "}";
        }
        s += "]}";
    }
    s += "]}";
    return s;
}

std::string Session::analyze_json(int dets, long long nodes, unsigned long long seed, bool detail) const {
    // Every value is reported from Seat 1's side: + favors Seat 1, - favors Seat 2
    // (like chess engines reporting from White's side).
    SearchParams p;
    p.equity = equity_;
    p.determinizations = dets;
    p.nodes_per_det = nodes;
    p.seed = seed;
    SearchStats st;
    const double sgn = me_ == 0 ? 1.0 : -1.0;
    std::string s = std::string("{\"ok\":true,\"perspective\":\"seat1\",\"unit\":\"") + (equity_ ? "equity" : "chips") + "\"";
    const View& v = view_;
    if (arena_) {
        // Spectator: both hands are on show; only the boneyard order is unknown.
        if (game_.phase() == Phase::Bidding) {
            double s1 = 0, s2 = 0;
            Outcome o1, o2;
            evaluate_spectator_bid(game_, p, s1, s2, &st, &o1, &o2);
            s += ",\"kind\":\"bid\",\"spectator\":true,\"seat1Leads\":" + num(s1) + ",\"seat2Leads\":" + num(s2) +
                 ",\"hand1\":" + hand_json(o1) + ",\"hand2\":" + hand_json(o2);
        } else if (game_.phase() == Phase::Play) {
            Outcome o;
            const double e = evaluate_spectator(game_, p, &st, &o);
            s += ",\"kind\":\"position\",\"spectator\":true,\"eval\":" + num(e) + ",\"hand\":" + hand_json(o);
        } else {
            return err_json("no position to evaluate");
        }
        s += ",\"stats\":{\"nodes\":" + std::to_string(st.nodes) + ",\"depth\":" + num(st.avg_depth) +
             ",\"exact\":" + std::to_string(st.exact) + ",\"dets\":" + std::to_string(dets) + ",\"fallbacks\":0" +
             ",\"nnue\":" + (p.eval.nn ? "true" : "false") + ",\"models\":" + q(models().description) + "}}";
        return s;
    }
    // Omniscient read for a table game with both hands known (draws stay random).
    std::string full_part;
    if (!match_ && full_ok_) {
        SearchStats fst;
        if (full_.phase() == Phase::Play) {
            Outcome o;
            const double e = evaluate_spectator(full_, p, &fst, &o);
            full_part = ",\"full\":{\"eval\":" + num(e) + ",\"hand\":" + hand_json(o) + "}";
        } else if (full_.phase() == Phase::Bidding) {
            double s1 = 0, s2 = 0;
            Outcome o1, o2;
            evaluate_spectator_bid(full_, p, s1, s2, &fst, &o1, &o2);
            full_part = ",\"full\":{\"seat1Leads\":" + num(s1) + ",\"seat2Leads\":" + num(s2) + ",\"hand1\":" + hand_json(o1) +
                        ",\"hand2\":" + hand_json(o2) + "}";
        }
    }
    s += full_part;
    if (v.phase() == Phase::Bidding) {
        const BidEval b = analyze_bid(v, p, &st);
        const double s1 = sgn * (me_ == 0 ? b.ev_i_lead : b.ev_opp_leads);
        const double s2 = sgn * (me_ == 0 ? b.ev_opp_leads : b.ev_i_lead);
        // Outcomes for Seat 1 if Seat 1 leads / if Seat 2 leads.
        const Outcome mine1 = me_ == 0 ? b.if_i_lead : b.if_i_lead.flipped();
        const Outcome theirs1 = me_ == 0 ? b.if_opp_leads : b.if_opp_leads.flipped();
        s += ",\"kind\":\"bid\",\"seat1Leads\":" + num(s1) + ",\"seat2Leads\":" + num(s2) +
             ",\"leadValue\":" + num(b.lead_value) + ",\"walkAway\":" + std::to_string(b.walk_away) +
             ",\"hand1\":" + hand_json(me_ == 0 ? mine1 : theirs1) + ",\"hand2\":" + hand_json(me_ == 0 ? theirs1 : mine1);
        if (v.to_move() == me_) s += ",\"suggestion\":" + q(move_code(v.layout(), diag_, b.suggestion));
        // Every bid at its price, in points of game win chance: [bid in points, I lead having paid it,
        // the other side leads having paid it]. From my side here, unlike the rest.
        if (detail) {
            s += ",\"prices\":[";
            for (size_t i = 0; i < b.prices.size(); ++i)
                s += (i ? ",[" : "[") + std::to_string(5 * b.prices[i].bid) + "," + num(b.prices[i].lead) + "," + num(b.prices[i].cede) + "]";
            s += "]";
        }
    } else if (v.phase() == Phase::Play) {
        if (v.to_move() == me_) {
            const auto moves = analyze_moves(v, p, &st);
            const Outcome& o = moves.front().outcome;
            s += ",\"kind\":\"moves\",\"eval\":" + num(sgn * moves.front().ev) +
                 ",\"hand\":" + hand_json(me_ == 0 ? o : o.flipped()) + ",\"moves\":[";
            for (size_t i = 0; i < moves.size(); ++i) {
                if (i) s += ',';
                s += "{\"n\":" + q(move_code(v.layout(), diag_, moves[i].action)) + ",\"ev\":" + num(sgn * moves[i].ev) +
                     ",\"se\":" + num(moves[i].se) + "," + side_json(moves[i].outcome) + (detail ? after_json(v.layout(), moves[i].action) : "") + "}";
            }
            s += "]";
        } else {
            Outcome o;
            const double e = evaluate_position(v, p, &st, &o);
            s += ",\"kind\":\"position\",\"eval\":" + num(sgn * e) + ",\"hand\":" + hand_json(me_ == 0 ? o : o.flipped());
        }
    } else {
        return err_json("no decision to analyze");
    }
    s += ",\"stats\":{\"nodes\":" + std::to_string(st.nodes) + ",\"depth\":" + num(st.avg_depth) +
         ",\"exact\":" + std::to_string(st.exact) + ",\"dets\":" + std::to_string(dets) +
         ",\"fallbacks\":" + std::to_string(st.fallbacks) + ",\"nnue\":" + (p.eval.nn ? "true" : "false") + ",\"models\":" + q(models().description) + "}}";
    return s;
}

std::string Session::peek_json() const {
    const Game* fg = full_game();
    if (!fg || hands_.empty()) return err_json("both hands are not known in this game");
    std::string bone = "[";
    TileMask seen = fg->hand(0) | fg->hand(1) | fg->layout().played();
    for (TileMask m = kAllTiles & ~seen; m; m &= m - 1) bone += (bone.size() > 1 ? "," : "") + q(tile_code(first_tile(m)));
    return "{\"ok\":true,\"hands\":[" + tiles_json(fg->hand(0)) + "," + tiles_json(fg->hand(1)) + "],\"boneyard\":" + bone + "]}";
}

std::string Session::review_json(int dets, long long nodes, unsigned long long seed) const {
    // Grades the decision about to be made. Values from Seat 1's side (+ favors Seat 1);
    // per-move probabilities from the mover's side; "hand" blocks by seat.
    SearchParams p;
    p.equity = equity_;
    p.determinizations = dets;
    p.nodes_per_det = nodes;
    p.seed = seed;
    const Game* fg = full_game();
    const Phase ph = match_ ? game_.phase() : view_.phase();
    if (ph != Phase::Play && ph != Phase::Bidding) return "{\"ok\":true,\"kind\":\"none\"}";
    const int mover = match_ ? game_.to_move() : view_.to_move();
    // The mover's own information: both seats have a view in games the app deals, and in
    // table games where the opponent's hand and draws were entered.
    const View* mv = mover == me_ ? &view_ : (match_ || opp_view_ok_) ? &bot_view_ : nullptr;
    const double ms = mover == 0 ? 1.0 : -1.0;  // mover's side -> Seat 1's side
    SearchStats st;
    std::string s = std::string("{\"ok\":true,\"unit\":\"") + (equity_ ? "equity" : "chips") + "\",\"mover\":" + std::to_string(mover + 1);

    const auto moves_json = [&](const std::vector<MoveEval>& moves, const Layout& l) {
        std::string m = "[";
        for (size_t i = 0; i < moves.size(); ++i) {
            if (i) m += ',';
            m += "{\"n\":" + q(move_code(l, diag_, moves[i].action)) + ",\"ev\":" + num(ms * moves[i].ev) + ",\"se\":" + num(moves[i].se) +
                 "," + side_json(moves[i].outcome) + "}";
        }
        return m + "]";
    };
    const auto seat1 = [&](const Outcome& o) { return mover == 0 ? o : o.flipped(); };

    if (ph == Phase::Play) {
        s += ",\"kind\":\"moves\"";
        if (mv) {
            const auto moves = analyze_moves(*mv, p, &st);
            s += ",\"view\":{\"eval\":" + num(ms * moves.front().ev) + ",\"hand\":" + hand_json(seat1(moves.front().outcome)) +
                 ",\"moves\":" + moves_json(moves, mv->layout()) + ",\"depth\":" + num(st.avg_depth) + "}";
        } else {
            // Table game, opponent to move: only my view exists.
            Outcome o;
            const double e = evaluate_position(view_, p, &st, &o);
            const double sgn = me_ == 0 ? 1.0 : -1.0;
            s += ",\"view\":{\"eval\":" + num(sgn * e) + ",\"hand\":" + hand_json(me_ == 0 ? o : o.flipped()) + ",\"seat\":" +
                 std::to_string(me_ + 1) + "}";
        }
        if (fg) {
            const auto moves = analyze_moves_spectator(*fg, p, &st);
            s += ",\"full\":{\"eval\":" + num(ms * moves.front().ev) + ",\"hand\":" + hand_json(seat1(moves.front().outcome)) +
                 ",\"moves\":" + moves_json(moves, fg->layout()) + "}";
        }
    } else {
        s += ",\"kind\":\"bid\"";
        const View& bv = mv ? *mv : view_;
        const BidEval b = analyze_bid(bv, p, &st);
        const int bme = bv.me();
        const double s1 = bme == 0 ? b.ev_i_lead : -b.ev_opp_leads;
        const double s2 = bme == 0 ? b.ev_opp_leads : -b.ev_i_lead;
        const Outcome h1 = bme == 0 ? b.if_i_lead : b.if_opp_leads.flipped();
        const Outcome h2 = bme == 0 ? b.if_opp_leads : b.if_i_lead.flipped();
        s += ",\"view\":{\"seat\":" + std::to_string(bme + 1) + ",\"seat1Leads\":" + num(s1) + ",\"seat2Leads\":" + num(s2) +
             ",\"leadValue\":" + num(b.lead_value) + ",\"walkAway\":" + std::to_string(b.walk_away) + ",\"hand1\":" + hand_json(h1) +
             ",\"hand2\":" + hand_json(h2);
        if (bv.to_move() == bme) s += ",\"suggestion\":" + q(move_code(bv.layout(), diag_, b.suggestion));
        s += "}";
        if (fg) {
            double f1 = 0, f2 = 0;
            Outcome o1, o2;
            evaluate_spectator_bid(*fg, p, f1, f2, &st, &o1, &o2);
            s += ",\"full\":{\"seat1Leads\":" + num(f1) + ",\"seat2Leads\":" + num(f2) + ",\"hand1\":" + hand_json(o1) +
                 ",\"hand2\":" + hand_json(o2) + "}";
        }
    }
    return s + ",\"dets\":" + std::to_string(dets) + "}";
}

std::string Session::legacy_record_text() const {
    if (!started_) return "";
    std::string s = "[Event \"Spectacular Bid\"]\n[Seat1 \"" + std::string(me_ == 0 ? "You" : match_ ? "Engine" : "Opponent") +
                    "\"]\n[Seat2 \"" + std::string(me_ == 1 ? "You" : match_ ? "Engine" : "Opponent") + "\"]\n[View \"" +
                    std::to_string(me_ + 1) + "\"]\n[Mode \"" + std::string(arena_ ? "arena" : match_ ? "match" : "table") + "\"]\n";
    if (match_) s += "[Seed \"" + std::to_string(seed_) + "\"]\n";
    if (view_.phase() == Phase::GameOver) s += "[Result \"" + std::string(view_.winner() == 0 ? "1-0" : "0-1") + "\"]\n";
    for (size_t hi = 0; hi < hands_.size(); ++hi) {
        const HandRec& h = hands_[hi];
        s += "\n" + h.header + "\n";
        // Starting hands, Seat 1 first (the opponent's only when it was entered).
        for (int seat = 0; seat < 2; ++seat) {
            const TileMask hm = seat == me_ ? h.my_hand : h.opp_hand;
            if (!hm) continue;
            std::string hand;
            for (TileMask m = hm; m; m &= m - 1) hand += " " + tile_code(first_tile(m));
            s += "h" + std::to_string(seat + 1) + ":" + hand + "\n";
        }
        std::string line;
        for (const auto& m : h.moves) {
            if (!line.empty()) line += ' ';
            line += m.kind == Action::Bid ? "b" + std::to_string(m.bid) : m.code;  // the old format bids in chips
            if (m.points > 0) line += " +" + std::to_string(m.points);
        }
        if (!line.empty()) s += line + "\n";
        if (!h.end.empty()) s += h.end + "\n";
        if (h.revealed) {
            std::string r;
            for (TileMask m = h.revealed; m; m &= m - 1) r += " " + tile_code(first_tile(m));
            s += "r" + std::to_string(2 - me_) + ":" + r + "\n";
        }
        // Pools after the hand (Seat 1-Seat 2), and the chips each seat won in it (bid included).
        const bool last = hi + 1 == hands_.size();
        if (!last || !h.end.empty()) {
            const int e0 = last ? view_.pool(0) : hands_[hi + 1].start_pools[0];
            const int e1 = last ? view_.pool(1) : hands_[hi + 1].start_pools[1];
            s += "score " + std::to_string(e0) + "-" + std::to_string(e1) + ", won " + std::to_string(h.start_pools[1] - e1) + "-" +
                 std::to_string(h.start_pools[0] - e0) + "\n";
        }
    }
    return s;
}

}  // namespace sb

namespace sb {

// The game record in .sbg form (docs/SBG_FORMAT.md). Both Sides when every tile is known
// (bot vs bot, or table games with both hands and every draw entered), else One Side from my seat.
std::string Session::record_text(const std::string& date) const {
    if (!started_) return "";
    bool both = arena_;
    if (!match_) {
        both = !hands_.empty();
        for (const HandRec& h : hands_) {
            if (!h.opp_hand) both = false;
            for (const HistMove& m : h.moves)
                if (m.kind == Action::Draw && m.drawn < 0) both = false;
        }
    }
    const int start = view_.rules().start_chips;
    const auto lab = [&](int seat) -> std::string { return both ? (seat == 0 ? "P1" : "P2") : (seat == me_ ? "you" : "opp"); };
    const auto ind = [&](int seat) { return both ? seat == 1 : seat != me_; };
    const auto act = [&](int seat, const std::string& a) { return (ind(seat) ? "  " : "") + a; };
    // Third-person verbs: "P1 scores", "opp scores", but "you score".
    const auto verb = [&](int seat, const char* v) { return lab(seat) + " " + v + (!both && seat == me_ ? "" : "s"); };
    const auto tiles = [](TileMask m) {
        std::vector<int> v;
        for (TileMask x = m; x; x &= x - 1) v.push_back(first_tile(x));
        std::sort(v.begin(), v.end(), [](int a, int b) {
            return tile_lo(a) != tile_lo(b) ? tile_lo(a) < tile_lo(b) : tile_hi(a) < tile_hi(b);
        });
        std::string s;
        for (int t : v) s += (s.empty() ? "" : " ") + sbg_tile(t);
        return s;
    };
    const auto pts3 = [](int p) {
        char b[16];
        std::snprintf(b, sizeof b, "%03d", p);
        return std::string(b);
    };
    const bool over = view_.phase() == Phase::GameOver;
    const int winner = match_ ? game_.winner() : view_.winner();

    std::string s = "[Event \"Spectacular Bid\"]\n[Round \"1\"]\n[Date \"" + (date.empty() ? std::string("????.??.?? ??:??") : date) +
                    "\"]\n[Variant \"Spectacular Bid\"]\n[Ruleset URL \"http://tiny.cc/sbid\"]\n[File Version \"1.0-preview\"]\n[Format \"" +
                    (both ? "Both Sides" : "One Side") + "\"]\n";
    const std::string other = match_ ? "Engine" : "Opponent";
    if (both) {
        const auto name = [&](int seat) { return arena_ ? std::string("Engine") : seat == me_ ? std::string("You") : other; };
        s += "[P1 \"" + name(0) + "\"]\n[P2 \"" + name(1) + "\"]\n";
    } else {
        s += "[You \"You\"]\n[Opp \"" + other + "\"]\n";
    }
    std::string result = "*";
    if (over) result = (both ? winner == 0 : winner == me_) ? "1-0" : "0-1";
    s += "[TimeControl \"untimed\"]\n[MatchLength \"1\"]\n[Result \"" + result + "\"]\n";
    // Our own tags: whose seat the record is from, how it was played, the deal seed.
    s += "[View \"" + std::to_string(me_ + 1) + "\"]\n[Mode \"" + std::string(arena_ ? "arena" : match_ ? "match" : "table") + "\"]\n";
    if (match_) s += "[Seed \"" + std::to_string(seed_) + "\"]\n";

    for (size_t hi = 0; hi < hands_.size(); ++hi) {
        const HandRec& h = hands_[hi];
        s += "\n# Hand " + std::to_string(h.number) + " — " +
             (h.jockey >= 0 ? "The Post (" + lab(h.jockey) + ")" : "Highest Double (" + lab(std::max<int>(0, h.lead_seat)) + ")") + "\n";
        for (int seat = 0; seat < 2; ++seat) {
            if (!both && seat != me_) continue;
            const TileMask hm = seat == me_ ? h.my_hand : h.opp_hand;
            if (hm) s += lab(seat) + ": " + tiles(hm) + "\n";
        }

        // Action lines.
        int last_play = -1;
        for (size_t i = 0; i < h.moves.size(); ++i)
            if (h.moves[i].kind == Action::Play) last_play = static_cast<int>(i);
        int turn = 0, owner = -1, high = 0, high_seat = -1;
        bool open = false, first_bid = true;
        const auto turn_cols = [&](int seat, std::string& trn, std::string& who) {
            if (open && owner == seat) {
                trn.clear(), who.clear();
                return;
            }
            char b[16];
            std::snprintf(b, sizeof b, "%02d", ++turn);
            trn = b;
            who = lab(seat);
            owner = seat;
        };
        const auto emit_notes = [&](size_t at) {
            for (const Note& n : h.notes) {
                if (n.at != at) continue;
                std::string trn, who;
                switch (n.kind) {
                    case Note::Misplay:
                    case Note::Bogus:
                        turn_cols(n.turn_seat, trn, who);
                        open = true;
                        s += sbg_line(trn, who, act(n.seat, "misplay " + sbg_pips(n.pa, n.pb) + " " + sbg_arrow(n.arrow)), "",
                                      n.kind == Note::Bogus ? "bogus" : "") + "\n";
                        break;
                    case Note::Expose: {
                        turn_cols(n.turn_seat, trn, who);
                        open = true;
                        const std::string t = sbg_pips(n.pa, n.pb);
                        const std::string a = n.seat == n.turn_seat ? "expose " + t
                                            : (!both && n.seat == me_) ? "you expose " + t
                                                                         : "opp exposes " + t;
                        s += sbg_line(trn, who, act(n.seat, a), "", "") + "\n";
                        break;
                    }
                    case Note::Muggins:
                    case Note::Penalty:
                        s += sbg_line("", lab(n.seat), act(n.seat, n.kind == Note::Muggins ? "muggins" : "penalty"),
                                      "(" + std::string(n.points >= 0 ? "+" : "") + std::to_string(n.points) + ")", "") + "\n";
                        break;
                    case Note::Correct:
                        s += sbg_line("", "", "", "(" + std::string(n.points >= 0 ? "+" : "") + std::to_string(n.points) + ")", "") + "\n";
                        break;
                }
            }
        };
        for (size_t i = 0; i <= h.moves.size(); ++i) {
            emit_notes(i);
            if (i == h.moves.size()) break;
            const HistMove& m = h.moves[i];
            const int seat = m.seat - 1;
            if (m.kind == Action::Bid || m.kind == Action::Accept) {
                std::string a, pts, status;
                bool final = false;
                int leader = -1;
                if (m.kind == Action::Bid && m.bid == 0 && first_bid) {
                    a = "no bid";
                    final = true;
                    leader = 1 - seat;  // the jockey leads for free
                } else if (m.kind == Action::Bid) {
                    a = "bid " + pts3(m.bid * 5);
                    high = m.bid, high_seat = seat;
                } else {
                    a = "accept " + pts3(high * 5);
                    final = true;
                    leader = high_seat;
                    const int cost = leader == h.jockey ? std::max(0, high - view_.rules().jockey_credit) : high;
                    if (cost > 0) pts = "(+" + std::to_string(cost * 5) + ")";
                }
                if (final && leader >= 0) status = (!both && leader == me_) ? "you start" : lab(leader) + " starts";
                first_bid = false;
                s += sbg_line("", lab(seat), act(seat, a), pts, status) + "\n";
                continue;
            }
            std::string trn, who, a, pts, status;
            turn_cols(seat, trn, who);
            if (m.kind == Action::Play) {
                const std::string t = sbg_pips(m.pa, m.pb);
                a = act(seat, ind(seat) ? t + " " + sbg_arrow(m.arrow) : t + "   " + sbg_arrow(m.arrow));
                if (m.claimed >= 0) {
                    pts = m.claimed < m.points ? "(+" + std::to_string(m.claimed) + ")" : sbg_points(m.claimed);
                    status = "miscount";
                } else if (m.points > 0) {
                    pts = sbg_points(m.points);
                }
                if (status.empty() && h.end_kind == 1 && static_cast<int>(i) == last_play) status = "domino";
                if (status.empty() && m.spinner) status = "spinner";
            } else if (m.kind == Action::Draw) {
                a = act(seat, m.drawn >= 0 ? "draw " + sbg_tile(m.drawn) : "draw");
            } else {
                a = act(seat, "pass");
            }
            if (h.end_kind == 2 && i + 1 == h.moves.size() && (status.empty() || status == "spinner")) status = "blocked";
            open = m.kind == Action::Draw;
            s += sbg_line(trn, who, a, pts, status) + "\n";
        }

        // End of the hand.
        if (h.end_kind == 0) continue;
        const auto holds = [&](int seat) {
            const std::string v = lab(seat) + (!both && seat == me_ ? " hold:" : " holds:");
            const std::string t = tiles(h.held[seat]);
            return v + (t.empty() ? "" : " " + t) + "  (" + std::to_string(pip_total(h.held[seat])) + " pips)\n";
        };
        if (h.end_kind == 1) {
            const int w = h.end_seat, l = 1 - w;
            if (h.held_known[l]) {
                s += holds(l);
                s += verb(w, "score") + " (+" + std::to_string(round5_chips(pip_total(h.held[l])) * 5) + ")\n";
            }
        } else if (h.end_kind == 2) {
            for (int seat = 0; seat < 2; ++seat)
                if (h.held_known[seat]) s += holds(seat);
            if (h.held_known[0] && h.held_known[1]) {
                const int a = pip_total(h.held[0]), b = pip_total(h.held[1]);
                if (a == b) {
                    s += (both ? std::string("P1 and P2") : std::string("you and opp")) + " tie for fewest pips. No score\n";
                } else {
                    const int w = a < b ? 0 : 1, l = 1 - w;
                    s += verb(w, "score") + " pips held by " + lab(l) + " (+" + std::to_string(round5_chips(pip_total(h.held[l])) * 5) +
                         ")\n";
                }
            }
        }
        const bool last = hi + 1 == hands_.size();
        const int e0 = last ? view_.pool(0) : hands_[hi + 1].start_pools[0];
        const int e1 = last ? view_.pool(1) : hands_[hi + 1].start_pools[1];
        const int sc[2] = {(start - e1) * 5, (start - e0) * 5};  // points won = chips taken from the other pool
        const int f = both ? 0 : me_;
        s += "score: " + lab(f) + " " + pts3(sc[f]) + ", " + lab(1 - f) + " " + pts3(sc[1 - f]);
        if (last && over) s += " (game over, " + (!both && winner == me_ ? std::string("you win") : lab(winner) + " wins") + ")";
        s += "\n";
    }
    return s;
}

}  // namespace sb
