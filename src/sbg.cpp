#include "sbg.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>

#include "tile.h"

namespace sb {

// ---------------------------------------------------------------- writing helpers

namespace {

size_t cp_len(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s) n += (c & 0xC0) != 0x80;
    return n;
}

std::string pad(const std::string& s, size_t w) {
    const size_t n = cp_len(s);
    return n >= w ? s + " " : s + std::string(w - n, ' ');
}

}  // namespace

std::string sbg_line(const std::string& turn, const std::string& who, const std::string& action, const std::string& pts,
                     const std::string& status) {
    std::string s = pad(turn, kSbgCols[0]) + pad(who, kSbgCols[1]) + pad(action, kSbgCols[2]) + pad(pts, kSbgCols[3]) + status;
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

std::string sbg_pips(int a, int b) { return "[" + std::to_string(a) + "-" + std::to_string(b) + "]"; }
std::string sbg_tile(int t) { return sbg_pips(tile_lo(t), tile_hi(t)); }

const char* sbg_arrow(int arrow) {
    static const char* k[] = {"←", "→", "↑", "↓", "↕", "↔"};
    return arrow >= 0 && arrow < 6 ? k[arrow] : "?";
}

std::string sbg_points(int p) {
    char b[16];
    std::snprintf(b, sizeof b, "+%02d", p);
    return b;
}

// ---------------------------------------------------------------- reading

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> words(const std::string& s) {
    std::istringstream in(s);
    std::vector<std::string> v;
    for (std::string w; in >> w;) v.push_back(w);
    return v;
}

// Tiles in brackets with any separator (or none): [6-4], [6|4], [6 4], [64] -> [6-4].
std::string normalize_tiles(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '[') {
            const size_t e = s.find(']', i);
            if (e != std::string::npos) {
                std::string dg;
                for (size_t k = i + 1; k < e; ++k)
                    if (std::isdigit(static_cast<unsigned char>(s[k]))) dg += s[k];
                if (dg.size() == 2 && dg[0] <= '6' && dg[1] <= '6') {
                    o += "[" + std::string(1, dg[0]) + "-" + dg[1] + "]";
                    i = e;
                    continue;
                }
            }
        }
        o += s[i];
    }
    return o;
}

// "[a-b]" or a bare "ab": the pips as written.
bool tile_token(const std::string& w, int& a, int& b) {
    if (w.size() == 5 && w[0] == '[' && w[2] == '-' && w[4] == ']') {
        a = w[1] - '0', b = w[3] - '0';
        return a >= 0 && a <= 6 && b >= 0 && b <= 6;
    }
    if (w.size() == 2 && std::isdigit(static_cast<unsigned char>(w[0])) && std::isdigit(static_cast<unsigned char>(w[1]))) {
        a = w[0] - '0', b = w[1] - '0';
        return a <= 6 && b <= 6;
    }
    return false;
}

// 0-3: left, right, up, down; 4: the lead (center); -1: not an arrow.
int arrow_token(const std::string& w) {
    static const std::map<std::string, int> k = {
        {"←", 0}, {"→", 1}, {"↑", 2}, {"↓", 3}, {"↕", 4}, {"↔", 4},
        {"◎", 4}, {"○", 4},                                                 // ◎ ○
        {"⭠", 0}, {"⭢", 1}, {"⭡", 2}, {"⭣", 3},                   // ⭠ ⭢ ⭡ ⭣
        {"\U0001F850", 0}, {"\U0001F852", 1}, {"\U0001F851", 2}, {"\U0001F853", 3},  // 🡐 🡒 🡑 🡓
        {"◄", 0}, {"►", 1}, {"▲", 2}, {"▼", 3},                   // ◄ ► ▲ ▼
        {"l", 0}, {"r", 1}, {"u", 2}, {"d", 3}, {"c", 4}, {"L", 0}, {"R", 1}, {"U", 2}, {"D", 3}, {"C", 4},
    };
    const auto it = k.find(w);
    return it == k.end() ? -1 : it->second;
}

TileMask tile_list(const std::string& s, std::vector<int>* order = nullptr) {
    TileMask m = 0;
    for (const std::string& w : words(normalize_tiles(s))) {
        int a, b;
        if (!tile_token(w, a, b)) continue;
        m |= tile_bit(tile_id(a, b));
        if (order) order->push_back(tile_id(a, b));
    }
    return m;
}

struct Ev {
    enum K { Play, Draw, Pass, Bid, NoBid, Accept, Misplay, Bogus, Expose, Muggins, Penalty, Correct, Resign } k;
    int actor = -1;
    int a = -1, b = -1, arrow = -1;
    int pts = 0;
    bool has_pts = false, miscount = false, blocked = false;
    int line = 0;
};

struct HandIn {
    int number = 0;
    int kind = -1;  // 0 forced lead (highest double), 1 the post (bidding), 2 on set (domino winner leads)
    int seat = -1;
    TileMask deal[2] = {0, 0};
    std::vector<Ev> evs;
    TileMask holds[2] = {0, 0};
    bool holds_known[2] = {false, false};
    std::vector<int> opp_draws;
    bool opp_draws_known = false;
    bool score_known = false, game_over = false;
    int score[2] = {0, 0};
    int domino_seat = -1;
    bool blocked = false;
};

std::string digits(int a, int b) { return std::to_string(a) + std::to_string(b); }

}  // namespace

SbgImport sbg_import(const std::string& text) {
    SbgImport r;
    std::map<std::string, std::string> tags;
    std::vector<HandIn> hands;
    int you = 0;  // One Side: the seat "you" sit in ([View], default Seat 1)
    bool both = true, tags_done = false, stop = false;
    int owner = -1;  // whose turn the current action lines belong to

    const auto seat_of = [&](const std::string& w) -> int {
        const std::string l = lower(w);
        if (l == "p1") return 0;
        if (l == "p2") return 1;
        if (l == "you") return you;
        if (l == "opp") return 1 - you;
        return -1;
    };
    const auto settle_format = [&]() {
        if (tags_done) return;
        tags_done = true;
        const std::string f = lower(tags.count("Format") ? tags["Format"] : "");
        both = f.empty() ? !tags.count("You") : f == "both sides";
        if (tags.count("View") && tags["View"] == "2") you = 1;
    };

    std::istringstream in(text);
    int ln = 0;
    for (std::string raw; !stop && std::getline(in, raw);) {
        ++ln;
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        // { ... } comments (the last column of an action line, as in PGN) are taken out before the
        // line is read; inside one, \{ \} and \\ are literals. Tags and hand headers are left alone.
        if (raw.find('{') != std::string::npos) {
            const size_t f = raw.find_first_not_of(" \t");
            if (f != std::string::npos && raw[f] != '[' && raw[f] != '#') {
                std::string out;
                bool in_comment = false;
                for (size_t i = 0; i < raw.size(); ++i) {
                    const char c = raw[i];
                    if (in_comment) {
                        if (c == '\\') ++i;
                        else if (c == '}') in_comment = false;
                    } else if (c == '{') {
                        in_comment = true;
                    } else {
                        out += c;
                    }
                }
                raw = out;
            }
        }
        const std::string t = trim(raw);
        if (t.empty()) continue;
        if (t.rfind("===", 0) == 0) {
            if (!tags.empty() || !hands.empty()) {
                r.warnings.push_back("only the first match in the file was read");
                break;
            }
            continue;
        }
        // Tag: [Key "Value"] (keys may contain spaces).
        if (t[0] == '[' && t.back() == ']') {
            const size_t q1 = t.find('"'), q2 = t.rfind('"');
            if (q1 != std::string::npos && q2 > q1) {
                tags[trim(t.substr(1, q1 - 1))] = t.substr(q1 + 1, q2 - q1 - 1);
                continue;
            }
        }
        settle_format();
        const std::string l = lower(t);

        // Hand header: # [Game n,] Hand n — Highest Double (P1) | The Post (P1) | P1 On Set | You are On Set ...
        if (t[0] == '#') {
            HandIn h;
            const size_t gp = l.find("game");
            if (gp != std::string::npos && std::atoi(l.c_str() + gp + 4) > 1) {
                r.warnings.push_back("only the first game of the match was read");
                stop = true;
                break;
            }
            const size_t hp = l.find("hand");
            h.number = hp != std::string::npos ? std::atoi(l.c_str() + hp + 4) : static_cast<int>(hands.size()) + 1;
            const size_t p1 = l.find('('), p2 = l.find(')');
            if (p1 != std::string::npos && p2 > p1) h.seat = seat_of(trim(t.substr(p1 + 1, p2 - p1 - 1)));
            if (l.find("highest double") != std::string::npos) h.kind = 0;
            else if (l.find("post") != std::string::npos) h.kind = 1;
            else if (l.find("on set") != std::string::npos) {
                h.kind = 2;
                if (l.find("p1 on set") != std::string::npos) h.seat = 0;
                else if (l.find("p2 on set") != std::string::npos) h.seat = 1;
                else if (l.find("you are on set") != std::string::npos) h.seat = you;
                else if (l.find("opp is on set") != std::string::npos) h.seat = 1 - you;
            }
            if (h.kind < 0 || h.seat < 0) {
                r.error = "line " + std::to_string(ln) + ": can't read the hand header";
                return r;
            }
            hands.push_back(h);
            owner = -1;
            continue;
        }
        if (hands.empty()) continue;  // stray text before the first hand
        HandIn& h = hands.back();

        // Summary lines.
        const std::vector<std::string> w0 = words(t);
        const int s0 = w0.empty() ? -1 : seat_of(w0[0]);
        if (s0 >= 0 && w0.size() >= 2 && (lower(w0[1]) == "holds:" || lower(w0[1]) == "hold:")) {
            h.holds[s0] = tile_list(t.substr(t.find(':') + 1));
            h.holds_known[s0] = true;
            continue;
        }
        if (s0 >= 0 && w0.size() >= 2 && lower(w0[1]) == "draws:") {
            h.opp_draws.clear();
            tile_list(t.substr(t.find(':') + 1), &h.opp_draws);
            h.opp_draws_known = true;
            continue;
        }
        if (l.rfind("score:", 0) == 0) {
            const std::vector<std::string> w = words(t.substr(6));
            for (size_t i = 0; i + 1 < w.size(); ++i) {
                const int st = seat_of(w[i]);
                // Only a number is a score: "(game over, P1 wins)" names a seat again.
                if (st >= 0 && std::isdigit(static_cast<unsigned char>(w[i + 1][0]))) h.score[st] = std::atoi(w[i + 1].c_str()), h.score_known = true;
            }
            h.game_over = l.find("game over") != std::string::npos;
            continue;
        }
        const size_t colon = t.find(':');
        if (colon != std::string::npos && colon < 5 && seat_of(trim(t.substr(0, colon))) >= 0) {  // deal: "P1: [3-3] ..."
            h.deal[seat_of(trim(t.substr(0, colon)))] = tile_list(t.substr(colon + 1));
            continue;
        }
        if (s0 >= 0 && w0.size() >= 2 && (lower(w0[1]) == "scores" || lower(w0[1]) == "score" || lower(w0[1]) == "and")) continue;

        // Action line. Turn number (cols 0-2), player (cols 3-6), then the action.
        size_t i = 0;
        while (i < raw.size() && std::isdigit(static_cast<unsigned char>(raw[i]))) ++i;
        const bool has_turn = i > 0 && (i == raw.size() || raw[i] == ' ' || raw[i] == '\t');
        if (!has_turn) i = 0;
        while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t')) ++i;
        int who = -1;
        if (i <= 6) {
            size_t e = i;
            while (e < raw.size() && raw[e] != ' ' && raw[e] != '\t') ++e;
            who = seat_of(raw.substr(i, e - i));
            if (who >= 0) i = e;
        }
        std::vector<std::string> w = words(normalize_tiles(raw.substr(i)));
        Ev ev;
        ev.line = ln;
        std::string status;
        // The columns after the status, right to left: GWC% (col 50, a bare percentage with two
        // decimals such as 64.20, or xx.x) and the clock (col 44, 0:04). Neither is needed.
        const auto is_gwc = [](const std::string& x) {
            const size_t dot = x.find('.');
            if (dot == std::string::npos || dot == 0 || dot > 3 || x.find('.', dot + 1) != std::string::npos) return false;
            for (size_t i = 0; i < x.size(); ++i)
                if (i != dot && !std::isdigit(static_cast<unsigned char>(x[i]))) return false;
            const size_t dec = x.size() - dot - 1;
            return dec == 2 || (dec == 1 && dot >= 2);
        };
        if (!w.empty() && is_gwc(w.back())) w.pop_back();
        if (!w.empty() && w.back().find(':') != std::string::npos && std::isdigit(static_cast<unsigned char>(w.back()[0]))) w.pop_back();  // clock
        if (w.size() >= 2 && (lower(w.back()) == "starts" || lower(w.back()) == "start") && seat_of(w[w.size() - 2]) >= 0) {
            w.resize(w.size() - 2);
        } else if (!w.empty()) {
            const std::string st = lower(w.back());
            // forfeit (a draw made while holding a play: the game goes to the opponent) is read and
            // dropped; the score line that follows says the game is over.
            if (st == "spinner" || st == "domino" || st == "blocked" || st == "miscount" || st == "bogus" || st == "forfeit")
                status = st, w.pop_back();
        }
        if (!w.empty()) {
            std::string p = w.back();
            const bool paren = p.size() > 2 && p.front() == '(' && p.back() == ')';
            if (paren) p = p.substr(1, p.size() - 2);
            if (p.size() >= 2 && (p[0] == '+' || p[0] == '-') && std::isdigit(static_cast<unsigned char>(p[1]))) {
                ev.pts = std::atoi(p.c_str());
                ev.has_pts = true;
                w.pop_back();
            }
        }
        const bool auction = !w.empty() && (lower(w[0]) == "bid" || lower(w[0]) == "accept" || (lower(w[0]) == "no" && w.size() > 1));
        std::string k0 = w.empty() ? "" : lower(w[0]);
        if (who >= 0 && !auction && k0 != "muggins" && k0 != "penalty") owner = who;  // a new turn
        ev.actor = auction ? who : owner;
        if (k0 == "play" && w.size() > 1) w.erase(w.begin()), k0 = lower(w[0]);
        int a, b;
        const auto tile_arrow = [&](size_t at) {
            if (at < w.size() && tile_token(w[at], a, b)) {
                ev.a = a, ev.b = b;
                if (at + 1 < w.size()) ev.arrow = arrow_token(w[at + 1]);
                return true;
            }
            return false;
        };
        if (w.empty()) {
            if (!ev.has_pts) continue;
            ev.k = Ev::Correct;
        } else if (k0 == "no" && w.size() > 1 && lower(w[1]) == "bid") {
            ev.k = Ev::NoBid;
        } else if (k0 == "bid" && w.size() > 1) {
            ev.k = Ev::Bid;
            ev.pts = std::atoi(w[1].c_str());
        } else if (k0 == "accept") {
            ev.k = Ev::Accept;
        } else if (k0 == "pass" || k0 == "p") {
            ev.k = Ev::Pass;
            ev.blocked = status == "blocked";
        } else if (k0 == "draw") {
            ev.k = Ev::Draw;
            tile_arrow(1);
        } else if (k0 == "misplay" && tile_arrow(1)) {
            ev.k = status == "bogus" ? Ev::Bogus : Ev::Misplay;
        } else if (k0 == "expose" && tile_arrow(1)) {
            ev.k = Ev::Expose;
        } else if (k0 == "opp" && w.size() > 2 && lower(w[1]) == "exposes" && tile_arrow(2)) {
            ev.k = Ev::Expose;
            ev.actor = both ? 1 - owner : 1 - you;
        } else if (k0 == "you" && w.size() > 2 && lower(w[1]) == "expose" && tile_arrow(2)) {
            ev.k = Ev::Expose;
            ev.actor = you;
        } else if (k0 == "muggins" || k0 == "penalty") {
            ev.k = k0 == "muggins" ? Ev::Muggins : Ev::Penalty;
            ev.actor = who >= 0 ? who : (owner >= 0 ? 1 - owner : -1);
        } else if (k0 == "resigns" || k0 == "resign") {
            ev.k = Ev::Resign;
        } else if (tile_arrow(0)) {
            ev.k = status == "bogus" ? Ev::Bogus : Ev::Play;
            ev.miscount = status == "miscount";
            if (status == "domino") h.domino_seat = owner;
        } else {
            r.warnings.push_back("line " + std::to_string(ln) + ": skipped (not understood): " + t);
            continue;
        }
        if (ev.actor < 0 && ev.k != Ev::Correct) {
            r.error = "line " + std::to_string(ln) + ": can't tell whose action this is";
            return r;
        }
        if (status == "blocked") h.blocked = ev.blocked = true;
        h.evs.push_back(ev);
    }
    settle_format();
    if (hands.empty()) {
        r.error = "No hands found. Paste a game record (.sbg), the text from Record in the game log.";
        return r;
    }

    const int view = both ? (tags.count("View") && tags["View"] == "2" ? 1 : 0) : you;
    const std::string mode = tags.count("Mode") ? tags["Mode"] : "";
    const auto bid_chips = [](int pts) { return (pts + 2) / 5; };
    const auto move_of = [&](const Ev& e, bool first_play, bool first_auction, int drawn) -> std::string {
        switch (e.k) {
            case Ev::Play:
                if (first_play || e.arrow == 4) return digits(e.a, e.b);  // the lead, left pip first
                return digits(e.a, e.b) + (e.arrow >= 0 && e.arrow < 4 ? std::string("@") + "LRUD"[e.arrow] : "");
            case Ev::Draw: return drawn >= 0 ? "d" + std::to_string(tile_hi(drawn)) + std::to_string(tile_lo(drawn)) : "d";
            case Ev::Pass: return "p";
            case Ev::Bid: return "b" + std::to_string(bid_chips(e.pts) * 5);  // points, rounded to a chip
            case Ev::NoBid: return first_auction ? "b0" : "a";
            case Ev::Accept: return "a";
            default: return "";
        }
    };

    // Games the app dealt: replay exactly from the seed.
    if ((mode == "match" || mode == "arena") && tags.count("Seed")) {
        r.exact = true;
        r.log.push_back(mode == "arena" ? "arena " + tags["Seed"] : "match " + std::to_string(view + 1) + " " + tags["Seed"]);
        for (size_t hi = 0; hi < hands.size(); ++hi) {
            if (hi) r.log.push_back("next");
            bool first_play = true, first_auction = true;
            for (const Ev& e : hands[hi].evs) {
                const std::string m = move_of(e, first_play, first_auction, -1);
                if (m.empty()) {
                    r.warnings.push_back("line " + std::to_string(e.line) + ": ignored in an app-dealt game");
                    continue;
                }
                if (e.k == Ev::Play) first_play = false;
                if (e.k == Ev::Bid || e.k == Ev::NoBid || e.k == Ev::Accept) first_auction = false;
                r.log.push_back("move " + m);
            }
        }
        r.ok = true;
        return r;
    }

    // Table games: replay from the recording seat.
    r.log.push_back("new " + std::to_string(view + 1));
    const int opp = 1 - view;
    for (size_t hi = 0; hi < hands.size(); ++hi) {
        const HandIn& h = hands[hi];
        const auto tiles_of = [](TileMask m) {
            std::string s;
            for (TileMask x = m; x; x &= x - 1) s += " " + std::to_string(tile_hi(first_tile(x))) + std::to_string(tile_lo(first_tile(x)));
            return s;
        };
        if (tile_count(h.deal[view]) != 7) {
            // A recorder that only writes the tiles it saw leaves a short hand line (or none) when
            // a game ends before the hands are shown, usually on the last hand. Such a hand cannot
            // be replayed from this seat; it is left out and the rest of the record is read.
            const std::string who = both ? (view ? "P2" : "P1") : "you";
            const std::string seen = std::to_string(tile_count(h.deal[view]));
            std::string wmsg = "Hand " + std::to_string(h.number) + " is not replayed: the record has " + seen + " of the seven tiles " +
                               (both ? who + " was" : "you were") + " dealt.";
            if (h.score_known) {
                const auto pts = [](int v) { char b[16]; std::snprintf(b, sizeof b, "%03d", v); return std::string(b); };
                wmsg += std::string(h.game_over ? " The game ended in that hand: " : " Score after it: ") + (both ? "P1 " : view ? "opp " : "you ") +
                        pts(h.score[0]) + ", " + (both ? "P2 " : view ? "you " : "opp ") + pts(h.score[1]) + ".";
            }
            r.warnings.push_back(wmsg);
            if (h.game_over) break;
            if (h.score_known) {
                const int p1 = 30 - h.score[1] / 5, p2 = 30 - h.score[0] / 5;
                if (p1 > 0 && p2 > 0) r.log.push_back("pools " + std::to_string(p1) + " " + std::to_string(p2));
            }
            continue;
        }
        bool has_bogus = false, has_resign = false;
        int opp_inline_draws = 0;
        TileMask opp_played = 0;
        for (const Ev& e : h.evs) {
            has_bogus |= e.k == Ev::Bogus;
            has_resign |= e.k == Ev::Resign;
            if (e.actor == opp && e.k == Ev::Draw) ++opp_inline_draws;
            if (e.actor == opp && e.k == Ev::Play) opp_played |= tile_bit(tile_id(e.a, e.b));
        }
        // The opponent's deal: given (Both Sides), or rebuilt from what they played and held,
        // less what they drew (One Side + Draws, or One Side with no opponent draws).
        TileMask opp_deal = tile_count(h.deal[opp]) == 7 ? h.deal[opp] : 0;
        std::vector<int> opp_draw_tiles;
        if (!opp_deal && !has_bogus && !has_resign) {
            const bool held = h.holds_known[opp] || h.domino_seat == opp;
            const bool draws_ok = h.opp_draws_known ? static_cast<int>(h.opp_draws.size()) == opp_inline_draws : opp_inline_draws == 0;
            if (held && draws_ok) {
                TileMask dm = 0;
                for (int t : h.opp_draws) dm |= tile_bit(t);
                const TileMask d = (opp_played | (h.holds_known[opp] ? h.holds[opp] : 0)) & ~dm;
                if (tile_count(d) == 7 && !(d & h.deal[view])) {
                    opp_deal = d;
                    opp_draw_tiles = h.opp_draws;
                }
            }
        } else if (opp_deal) {
            for (const Ev& e : h.evs)
                if (e.actor == opp && e.k == Ev::Draw && e.a >= 0) opp_draw_tiles.push_back(tile_id(e.a, e.b));
        }

        // The first hand of a record needs it too when it is not a forced lead: a transcript can
        // start in the middle of a game (BotArena sends only the current hand).
        if (hi || h.kind != 0) r.log.push_back("jockey " + std::to_string(h.kind == 0 ? 0 : h.seat + 1));
        std::string hc = "hand" + tiles_of(h.deal[view]);
        if (opp_deal) hc += " opp" + tiles_of(opp_deal);
        if (h.kind == 0) hc += " lead " + std::to_string(h.seat + 1);
        r.log.push_back(hc);
        if (h.kind == 2) r.log.push_back("move b0");  // on set: the domino winner leads, no bidding

        bool first_play = true, first_auction = true, ended = false, blocked_sent = false;
        size_t opp_draw_i = 0;
        for (const Ev& e : h.evs) {
            const std::string s1 = std::to_string(e.actor + 1);
            const std::string arrow = e.arrow >= 0 && e.arrow < 4 ? std::string(1, "LRUD"[e.arrow]) : "C";
            switch (e.k) {
                case Ev::Play:
                case Ev::Pass:
                case Ev::Bid:
                case Ev::NoBid:
                case Ev::Accept:
                case Ev::Draw: {
                    int drawn = -1;
                    if (e.k == Ev::Draw) {
                        if (e.actor == view || opp_deal) {
                            if (e.a >= 0) drawn = tile_id(e.a, e.b);
                            else if (e.actor == opp && opp_draw_i < opp_draw_tiles.size()) drawn = opp_draw_tiles[opp_draw_i];
                        }
                        if (e.actor == opp) ++opp_draw_i;
                        if (e.actor == view && drawn < 0)
                            r.warnings.push_back("line " + std::to_string(e.line) + ": your draw has no tile; the replay may stop here");
                    }
                    r.log.push_back("move " + move_of(e, first_play, first_auction, drawn));
                    if (e.k == Ev::Play) first_play = false;
                    if (e.k == Ev::Bid || e.k == Ev::NoBid || e.k == Ev::Accept) first_auction = false;
                    if (e.k == Ev::Play && e.miscount && e.has_pts) r.log.push_back("adjust miscount " + s1 + " " + std::to_string(e.pts));
                    if (e.blocked) r.log.push_back("blocked"), blocked_sent = true;
                    break;
                }
                case Ev::Misplay: r.log.push_back("misplay " + digits(e.a, e.b) + " " + arrow); break;
                case Ev::Bogus:
                    r.log.push_back("bogus " + digits(e.a, e.b) + " " + arrow);
                    r.warnings.push_back("hand " + std::to_string(h.number) + ": a bogus play was left on the table; the rest of that hand is not replayed");
                    ended = true;
                    break;
                case Ev::Expose: r.log.push_back("expose " + s1 + " " + digits(e.a, e.b)); break;
                case Ev::Muggins: r.log.push_back("adjust muggins " + s1 + " " + std::to_string(e.pts)); break;
                case Ev::Penalty: r.log.push_back("adjust penalty " + s1 + " " + std::to_string(e.pts)); break;
                case Ev::Correct:
                    if (e.actor >= 0) r.log.push_back("adjust correct " + s1 + " " + std::to_string(e.pts));
                    break;
                case Ev::Resign:
                    r.warnings.push_back("Seat " + s1 + " resigned; the replay ends there");
                    r.ok = true;
                    return r;
            }
            if (ended) break;
        }
        if (!ended) {
            if (h.blocked && !blocked_sent) r.log.push_back("blocked");
            if (!opp_deal && h.holds_known[opp] && (h.blocked || h.domino_seat == view)) r.log.push_back("reveal" + tiles_of(h.holds[opp]));
        }
        if (h.game_over) break;
        if (h.score_known) {
            // Points won are chips taken from the other pool (30 chips of 5 points each).
            const int p1 = 30 - h.score[1] / 5, p2 = 30 - h.score[0] / 5;
            if (p1 > 0 && p2 > 0) r.log.push_back("pools " + std::to_string(p1) + " " + std::to_string(p2));
        }
    }
    r.ok = true;
    return r;
}

}  // namespace sb
