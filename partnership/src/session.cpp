#include "session.h"

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <sstream>

#include "json.h"

namespace pd {

namespace {
std::vector<std::string> split(const std::string& s) {
  std::istringstream is(s);
  std::vector<std::string> v;
  std::string w;
  while (is >> w) v.push_back(w);
  return v;
}
int seat_arg(const std::string& s) {
  int n = std::atoi(s.c_str());
  return (n >= 1 && n <= 4) ? n - 1 : -1;
}
const char* obj_name(Objective o) { return o == Objective::Points ? "points" : "equity"; }

void tiles_json(Json& j, Mask m) {
  j.arr();
  // high tiles first, doubles kept with their suit
  std::vector<int> ts;
  for (Mask x = m; x; x &= x - 1) ts.push_back(std::countr_zero(x));
  std::sort(ts.begin(), ts.end(), [](int a, int b) {
    if (TB.hi[a] != TB.hi[b]) return TB.hi[a] > TB.hi[b];
    return TB.lo[a] > TB.lo[b];
  });
  for (int t : ts) j.v(tile_str(t));
  j.end_arr();
}
}  // namespace

Session::Session() {
  rules_preset("pagat", rules);
  met.build_default(rules);
#ifdef PD_NO_THREADS
  sp.threads = 1;
#else
  sp.threads = 1;
#endif
}

std::string Session::err(const std::string& msg) {
  Json j;
  j.obj().kv("ok", false).kv("error", msg).end_obj();
  return j.str();
}

Pos Session::pos() const {
  Pos p;
  for (int s = 0; s < NSEAT; s++) p.hand[s] = deal_[s];
  p.turn = (uint8_t)starter_;
  p.starter = (int8_t)starter_;
  p.force66 = force66_;
  for (Move m : moves_) apply(p, m);
  return p;
}

View Session::view(int seat) const {
  View v;
  v.start(seat, mode_ == TABLE ? mine_ : deal_[seat], starter_, force66_);
  for (Move m : moves_) v.observe(m);
  return v;
}

void Session::deal_hand(int starter, bool f66) {
  int order[NTILE];
  for (int i = 0; i < NTILE; i++) order[i] = i;
  for (int i = NTILE - 1; i > 0; i--) {
    int j = (int)rng_.below((uint32_t)(i + 1));
    std::swap(order[i], order[j]);
  }
  for (int s = 0; s < NSEAT; s++) {
    deal_[s] = 0;
    for (int k = 0; k < 7; k++) deal_[s] |= 1u << order[s * 7 + k];
  }
  if (starter < 0) {
    if (f66) {
      for (int s = 0; s < NSEAT; s++)
        if (deal_[s] & (1u << T66)) starter = s;
    } else {
      starter = (int)rng_.below(4);  // drawing for the start
    }
  }
  starter_ = starter;
  force66_ = f66;
  moves_.clear();
  hand_over_ = false;
  awarded_ = false;
  result_ = Outcome{};
  hand_no_++;
}

void Session::finish_match_hand() {
  Pos p = pos();
  result_ = outcome(p, rules);
  hand_over_ = true;
  if (result_.winner >= 0) score_[result_.winner] += result_.points;
  history_.push_back({hand_no_, result_.winner, result_.points, score_[0], score_[1], result_.blocked, result_.domino});
  for (int t = 0; t < 2; t++)
    if (score_[t] >= rules.target) { match_over_ = true; match_winner_ = t; }
  // who starts the next hand
  int next = (starter_ + 1) & 3;
  if (rules.start == StartRule::Winner && result_.winner >= 0) {
    if (result_.domino >= 0) next = result_.domino;
    else {
      int a = result_.winner, b = result_.winner + 2;
      next = pips(p.hand[b]) < pips(p.hand[a]) ? b : a;
    }
  }
  next_starter_ = next;
}

void Session::after_move() {
  if (mode_ == MATCH) {
    Pos p = pos();
    if (outcome(p, rules).over) finish_match_hand();
  } else if (mode_ == TABLE) {
    View v = view(me_);
    int dom;
    bool blk;
    if (v.over(&dom, &blk)) {
      hand_over_ = true;
      result_ = Outcome{};
      result_.over = true;
      result_.blocked = blk;
      result_.domino = dom;
    }
  }
}

std::string Session::command(const std::string& line) {
  auto a = split(line);
  if (a.empty()) return err("empty command");
  const std::string& c = a[0];

  if (c == "help") {
    Json j;
    j.obj().kv("ok", true).kv("help",
        "rules <pagat|fid|mexican|colombian|venezuelan> | rule <target|scoring|first|start|tie> <value> | "
        "params samples=N nodes=N threads=N objective=points|equity seed=N | newmatch [seed] | nexthand | "
        "table <me 1-4> <starter 1-4> <first66 0|1> <7 tiles> | score <team1> <team2> | play <move> | undo | "
        "state [all|1-4] | analyze | eval [all|1-4] | bot | award <team 0-2> <points> | met <s1> <s2> <startTeam 1|2>")
     .end_obj();
    return j.str();
  }
  if (c == "rules") {
    if (a.size() < 2 || !rules_preset(a[1], rules)) return err("unknown preset");
    met.build_default(rules);
    Json j;
    j.obj().kv("ok", true).key("rules").raw(rules_json(rules)).end_obj();
    return j.str();
  }
  if (c == "rule") {
    if (a.size() < 3 || !rules_set(rules, a[1], a[2])) return err("bad rule setting");
    met.build_default(rules);
    Json j;
    j.obj().kv("ok", true).key("rules").raw(rules_json(rules)).end_obj();
    return j.str();
  }
  if (c == "params") return cmd_params(a);
  if (c == "newmatch") {
    seed_ = a.size() > 1 ? std::strtoull(a[1].c_str(), nullptr, 10) : 1;
    rng_ = Rng(seed_);
    mode_ = MATCH;
    score_[0] = score_[1] = 0;
    hand_no_ = 0;
    match_over_ = false;
    match_winner_ = -1;
    history_.clear();
    deal_hand(-1, rules.first66);
    return state_json("none");
  }
  if (c == "nexthand") {
    if (mode_ != MATCH) return err("no match in progress");
    if (!hand_over_) return err("the hand is still in play");
    if (match_over_) return err("the match is over");
    deal_hand(next_starter_, false);
    return state_json("none");
  }
  if (c == "table") return cmd_table(a);
  if (c == "score") {
    if (a.size() < 3) return err("score <team1> <team2>");
    score_[0] = std::max(0, std::atoi(a[1].c_str()));
    score_[1] = std::max(0, std::atoi(a[2].c_str()));
    return state_json("none");
  }
  if (c == "state") return state_json(a.size() > 1 ? a[1] : "none");
  if (c == "met") {
    if (a.size() < 4) return err("met <s1> <s2> <startTeam 1|2>");
    Json j;
    double e = met.eq(std::atoi(a[1].c_str()), std::atoi(a[2].c_str()), std::atoi(a[3].c_str()) == 2 ? 1 : 0);
    j.obj().kv("ok", true).kd("team1", e).kd("mean_hand_points", met.mean_abs, 2).kv("records", met.nrec).end_obj();
    return j.str();
  }
  if (mode_ == NONE) return err("start a match (newmatch) or a table hand (table) first");
  if (c == "play") return cmd_play(a);
  if (c == "undo") {
    if (moves_.empty()) return err("nothing to undo");
    if (mode_ == MATCH && hand_over_) {
      // take back the hand's score
      if (result_.winner >= 0) score_[result_.winner] -= result_.points;
      if (!history_.empty()) history_.pop_back();
      match_over_ = false;
      match_winner_ = -1;
    }
    if (mode_ == TABLE && awarded_) return err("the result was already entered");
    moves_.pop_back();
    hand_over_ = false;
    result_ = Outcome{};
    return state_json("none");
  }
  if (c == "analyze") return cmd_analyze(a);
  if (c == "eval") return cmd_eval(a);
  if (c == "bot") return cmd_bot(a);
  if (c == "award") return cmd_award(a);
  return err("unknown command '" + c + "' (try help)");
}

std::string Session::cmd_params(const std::vector<std::string>& a) {
  for (size_t i = 1; i < a.size(); i++) {
    auto eq = a[i].find('=');
    if (eq == std::string::npos) return err("params key=value");
    std::string k = a[i].substr(0, eq), v = a[i].substr(eq + 1);
    if (k == "samples") sp.samples = std::clamp(std::atoi(v.c_str()), 1, 2000);
    else if (k == "nodes") sp.nodes = std::clamp(std::atoll(v.c_str()), 1000LL, 100000000LL);
    else if (k == "threads") sp.threads = std::clamp(std::atoi(v.c_str()), 1, 256);
    else if (k == "seed") sp.seed = std::strtoull(v.c_str(), nullptr, 10);
    else if (k == "objective") {
      if (v == "points") sp.obj = Objective::Points;
      else if (v == "equity") sp.obj = Objective::Equity;
      else return err("objective points|equity");
    } else return err("unknown param " + k);
  }
#ifdef PD_NO_THREADS
  sp.threads = 1;
#endif
  Json j;
  j.obj().kv("ok", true).key("params").obj().kv("samples", sp.samples).kv("nodes", (long long)sp.nodes)
      .kv("threads", sp.threads).kv("objective", obj_name(sp.obj)).end_obj().end_obj();
  return j.str();
}

std::string Session::cmd_table(const std::vector<std::string>& a) {
  if (a.size() < 11) return err("table <me 1-4> <starter 1-4> <first66 0|1> <7 tiles>");
  int me = seat_arg(a[1]), st = seat_arg(a[2]);
  if (me < 0 || st < 0) return err("seats are 1-4");
  bool f66 = a[3] == "1";
  Mask m = 0;
  for (int i = 4; i < 11; i++) {
    int t = parse_tile(a[i]);
    if (t < 0) return err("could not read tile '" + a[i] + "'");
    if (m & (1u << t)) return err(tile_str(t) + " listed twice");
    m |= 1u << t;
  }
  if (f66) {
    bool has = m & (1u << T66);
    if (st == me && !has) return err("you start with the 6-6 lead but do not hold the 6-6");
    if (st != me && has) return err("you hold the 6-6, so you are the starter");
  }
  if (mode_ != TABLE) { score_[0] = score_[1] = 0; hand_no_ = 0; history_.clear(); }
  mode_ = TABLE;
  me_ = me;
  mine_ = m;
  for (auto& d : deal_) d = 0;
  starter_ = st;
  force66_ = f66;
  moves_.clear();
  hand_over_ = false;
  awarded_ = false;
  match_over_ = false;
  result_ = Outcome{};
  hand_no_++;
  return state_json("none");
}

std::string Session::cmd_award(const std::vector<std::string>& a) {
  if (mode_ != TABLE) return err("award is for table mode; match mode scores itself");
  if (!hand_over_) return err("the hand is not over");
  if (awarded_) return err("already entered");
  if (a.size() < 3) return err("award <team 1|2, or 0 for no score> <points>");
  int t = std::atoi(a[1].c_str()), p = std::max(0, std::atoi(a[2].c_str()));
  if (t < 0 || t > 2) return err("team is 1, 2 or 0");
  result_.winner = t - 1;
  result_.points = t == 0 ? 0 : p;
  if (t > 0) score_[t - 1] += p;
  awarded_ = true;
  history_.push_back({hand_no_, result_.winner, result_.points, score_[0], score_[1], result_.blocked, result_.domino});
  for (int k = 0; k < 2; k++)
    if (score_[k] >= rules.target) { match_over_ = true; match_winner_ = k; }
  return state_json("none");
}

std::string Session::cmd_play(const std::vector<std::string>& a) {
  if (hand_over_) return err("the hand is over");
  if (a.size() < 2) return err("play <move>");
  std::string ms;
  for (size_t i = 1; i < a.size(); i++) ms += a[i];
  std::string e;
  Move m;
  if (mode_ == MATCH) {
    Pos p = pos();
    Move mv[MAXMOVES];
    int n = gen_moves(p, mv);
    if (!parse_move(ms, mv, n, m, e)) return err(e);
  } else {
    View v = view(me_);
    if (v.turn == me_) {
      Move mv[MAXMOVES];
      int n = gen_moves(v.mine, v.endL, v.endR, v.force66, mv);
      if (!parse_move(ms, mv, n, m, e)) return err(e);
    } else {
      // another seat: any tile that fits an end and is still possible for them
      std::string s;
      for (char ch : ms) s += (char)std::tolower((unsigned char)ch);
      if (s == "pass" || s == "p" || s == "knock") m = Move{};
      else {
        int side = -1;
        if (!s.empty() && (s.back() == 'l' || s.back() == 'r')) { side = s.back() == 'l' ? 0 : 1; s.pop_back(); }
        int t = parse_tile(s);
        if (t < 0) return err("could not read tile '" + ms + "'");
        Move cand[2];
        int nc = 0;
        if (v.endL < 0) cand[nc++] = Move{(int8_t)t, 0};
        else {
          if (TB.lo[t] == v.endL || TB.hi[t] == v.endL) cand[nc++] = Move{(int8_t)t, 0};
          if (v.endR != v.endL && (TB.lo[t] == v.endR || TB.hi[t] == v.endR)) cand[nc++] = Move{(int8_t)t, 1};
        }
        if (nc == 0) return err(tile_str(t) + " does not match either end");
        if (nc == 2 && side < 0) return err(tile_str(t) + " fits both ends: add L or R");
        m = nc == 1 ? cand[0] : (cand[0].side == side ? cand[0] : cand[1]);
      }
      if (!v.check(m, e)) return err(e);
    }
  }
  moves_.push_back(m);
  after_move();
  return state_json("none");
}

std::string Session::analysis_json(const Analysis& A, const View& v, bool played, Move pm) {
  Json j;
  int team = A.seat & 1;
  double sign = team == 0 ? 1 : -1;
  j.obj().kv("ok", true).kv("seat", A.seat + 1).kv("forced", A.forced).kv("samples", A.samples)
      .kv("nodes", A.nodes).kd("ms", A.ms, 1).kv("exact", A.exact).kv("objective", obj_name(sp.obj));
  j.key("moves").arr();
  for (auto& m : A.moves) {
    j.obj().kv("move", move_str(m.m, v.endL, v.endR)).kd("mean", m.mean, 2).kd("se", m.se, 2)
        .kd("pwin", m.pwin, 3).kd("plose", m.plose, 3).kd("match", m.match, 4).end_obj();
  }
  j.end_arr();
  if (!A.moves.empty()) {
    const MoveStat& b = A.moves[0];
    j.kv("best", move_str(b.m, v.endL, v.endR));
    j.key("eval").obj().kd("points", sign * b.mean, 2).kd("se", b.se, 2)
        .kd("pwin", team == 0 ? b.pwin : b.plose, 3).kd("plose", team == 0 ? b.plose : b.pwin, 3)
        .kd("match", team == 0 ? b.match : 1 - b.match, 4).end_obj();
  }
  if (played) j.kv("played", move_str(pm, v.endL, v.endR));
  j.end_obj();
  return j.str();
}

std::string Session::cmd_analyze(const std::vector<std::string>&) {
  if (hand_over_) return err("the hand is over");
  View v;
  if (mode_ == MATCH) {
    Pos p = pos();
    v = view(p.turn);
  } else {
    v = view(me_);
    if (v.turn != me_) return err("analyze works on your turn; use eval for the position");
  }
  Analysis A = analyze(v, rules, met, ctx(), sp);
  return analysis_json(A, v, false, Move{});
}

std::string Session::cmd_bot(const std::vector<std::string>&) {
  if (mode_ != MATCH) return err("bot plays in match mode");
  if (hand_over_) return err("the hand is over");
  Pos p = pos();
  View v = view(p.turn);
  Move mv[MAXMOVES];
  int n = gen_moves(p, mv);
  Analysis A;
  A.seat = p.turn;
  Move pick;
  if (n <= 1) {
    pick = n == 0 ? Move{} : mv[0];
    A.forced = true;
    MoveStat ms;
    ms.m = pick;
    A.moves.push_back(ms);
  } else {
    A = analyze(v, rules, met, ctx(), sp);
    pick = A.moves[0].m;
  }
  std::string reply = analysis_json(A, v, true, pick);
  moves_.push_back(pick);
  after_move();
  return reply;
}

std::string Session::cmd_eval(const std::vector<std::string>& a) {
  if (hand_over_) return err("the hand is over");
  std::string who = a.size() > 1 ? a[1] : (mode_ == TABLE ? std::to_string(me_ + 1) : "turn");
  PosEval E;
  int team;
  if (who == "all") {
    if (mode_ != MATCH) return err("all hands are not known in table mode");
    E = evaluate_exact(pos(), rules, met, ctx(), sp);
    team = 0;
  } else {
    int s = who == "turn" ? -1 : seat_arg(who);
    if (mode_ == MATCH) {
      if (s < 0) s = pos().turn;
    } else {
      s = me_;
    }
    View v = view(s);
    E = evaluate(v, rules, met, ctx(), sp);
    team = s & 1;
  }
  double sign = team == 0 ? 1 : -1;
  Json j;
  j.obj().kv("ok", true).kv("viewer", who).kd("points", sign * E.mean, 2).kd("se", E.se, 2)
      .kd("pwin", team == 0 ? E.pwin : E.plose, 3).kd("plose", team == 0 ? E.plose : E.pwin, 3)
      .kd("match", team == 0 ? E.match : 1 - E.match, 4).kv("samples", E.samples).kv("nodes", E.nodes)
      .kd("ms", E.ms, 1).end_obj();
  return j.str();
}

std::string Session::state_json(const std::string& who) {
  Json j;
  j.obj().kv("ok", true).kv("mode", mode_ == MATCH ? "match" : mode_ == TABLE ? "table" : "none");
  j.key("rules").raw(rules_json(rules));
  j.key("params").obj().kv("samples", sp.samples).kv("nodes", (long long)sp.nodes).kv("threads", sp.threads)
      .kv("objective", obj_name(sp.obj)).end_obj();
  j.key("score").arr().v(score_[0]).v(score_[1]).end_arr();
  j.kv("target", rules.target).kv("hand", hand_no_);
  if (mode_ == NONE) { j.end_obj(); return j.str(); }
  j.kv("starter", starter_ + 1).kv("first66", force66_);
  if (mode_ == TABLE) j.kv("me", me_ + 1);
  j.kv("status", match_over_ ? "matchover" : hand_over_ ? "handover" : "play");

  // replay for display
  View base;
  base.start(mode_ == TABLE ? me_ : 0, mode_ == TABLE ? mine_ : deal_[0], starter_, force66_);
  std::deque<std::pair<int, int>> chain;
  std::vector<std::pair<int, std::string>> log;
  for (Move m : moves_) {
    int s = base.turn;
    log.push_back({s, move_str(m, base.endL, base.endR)});
    if (!m.pass()) {
      int lo = TB.lo[m.tile], hi = TB.hi[m.tile];
      if (base.endL < 0) chain.push_back({lo, hi});
      else if (m.side == 0) { int o = lo == base.endL ? hi : lo; chain.push_front({o, base.endL}); }
      else { int o = lo == base.endR ? hi : lo; chain.push_back({base.endR, o}); }
    }
    base.observe(m);
  }
  j.kv("turn", base.turn + 1);
  j.key("chain").arr();
  for (auto& c : chain) j.v(std::to_string(c.first) + "-" + std::to_string(c.second));
  j.end_arr();
  if (base.endL >= 0) j.key("ends").arr().v((int)base.endL).v((int)base.endR).end_arr();
  else j.key("ends").null();
  j.key("counts").arr();
  for (int s = 0; s < NSEAT; s++) j.v(base.count[s]);
  j.end_arr();
  j.key("voids").arr();
  for (int s = 0; s < NSEAT; s++) {
    j.arr();
    for (int n = 0; n < 7; n++)
      if (base.voids[s] & (1 << n)) j.v(n);
    j.end_arr();
  }
  j.end_arr();
  j.key("played");
  tiles_json(j, base.played);

  int vis = -2;  // -2 none, -1 all, else seat
  if (who == "all") vis = -1;
  else if (seat_arg(who) >= 0) vis = seat_arg(who);
  if (mode_ == TABLE) vis = me_;
  bool reveal = mode_ == MATCH && hand_over_;
  Pos p;
  if (mode_ == MATCH) p = pos();
  j.key("hands").arr();
  for (int s = 0; s < NSEAT; s++) {
    bool show = reveal || vis == -1 || vis == s;
    if (!show) { j.null(); continue; }
    Mask h = mode_ == MATCH ? p.hand[s] : (s == me_ ? base.mine : 0);
    if (mode_ == TABLE && s != me_) { j.null(); continue; }
    tiles_json(j, h);
  }
  j.end_arr();

  // legal moves for the seat to move, if visible
  j.key("legal").arr();
  if (!hand_over_) {
    int t = base.turn;
    bool show = (mode_ == MATCH && (vis == -1 || vis == t)) || (mode_ == TABLE && t == me_);
    if (show) {
      Mask h = mode_ == MATCH ? p.hand[t] : base.mine;
      Move mv[MAXMOVES];
      int n = gen_moves(h, base.endL, base.endR, base.force66, mv);
      for (int i = 0; i < n; i++) j.v(move_str(mv[i], base.endL, base.endR));
      if (n == 0) j.v("pass");
    }
  }
  j.end_arr();
  if (mode_ == TABLE && !hand_over_ && base.turn != me_) {
    // tiles the seat to move could still hold
    j.key("possible");
    tiles_json(j, base.allowed(base.turn));
  }

  j.key("log").arr();
  for (auto& l : log) j.obj().kv("seat", l.first + 1).kv("move", l.second).end_obj();
  j.end_arr();

  if (hand_over_) {
    j.key("result").obj().kv("blocked", result_.blocked).kv("domino", result_.domino >= 0 ? result_.domino + 1 : 0);
    if (mode_ == MATCH || awarded_) j.kv("winner", result_.winner + 1).kv("points", result_.points);
    if (mode_ == MATCH) {
      j.key("pips").arr().v(result_.pips[0]).v(result_.pips[1]).end_arr();
      j.kv("tiebreak", result_.tiebreak != 0);
    }
    if (mode_ == TABLE && !awarded_) {
      // points we can work out from what is known
      int unk = pips(base.unknown()), my = pips(base.mine);
      int sug = -1, sw = 0;
      if (result_.domino >= 0) {
        sw = (result_.domino & 1) + 1;
        if (rules.score_all) sug = unk + my;
        else if (result_.domino == ((me_ + 2) & 3)) sug = unk;  // partner out: the rest is the opponents'
        else if ((result_.domino & 1) != (me_ & 1) && base.count[(me_ + 2) & 3] == 0) sug = my;
      }
      j.kv("suggest_team", sw).kv("suggest_points", sug);
    }
    j.end_obj();
  }
  if (match_over_) j.kv("match_winner", match_winner_ + 1);
  if (mode_ == MATCH && hand_over_ && !match_over_) j.kv("next_starter", next_starter_ + 1);
  j.key("history").arr();
  for (auto& h : history_)
    j.obj().kv("hand", h.hand).kv("winner", h.winner + 1).kv("points", h.points).kv("blocked", h.blocked)
        .kv("domino", h.domino + 1).key("score").arr().v(h.s0).v(h.s1).end_arr().end_obj();
  j.end_arr();
  j.end_obj();
  return j.str();
}

}  // namespace pd
