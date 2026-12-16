// Reading the opponent: tools for a model of how a player chooses, built from game records.
//
//   sbread plays FILE.sbg... --out rows.bin [--games N] [--skip N]
//       Replays Both Sides records (version duels write them) and writes one row per legal play at
//       every play decision that had a choice: what the mover could see after making that play
//       (the information-set network's inputs, plus a few about the play itself and the score),
//       and whether it was the play made. The rows train a model of the mover's choice.
//
//   sbread train rows.bin --out read.bin [--h1 96] [--h2 32] [--epochs 8] [--threads 4]
//       Trains the choice model (models.h) on those rows: for every row, was it the play made?
//   sbread check FILE.sbg... --models DIR [--games N] [--skip N] [--every 6] [--deals 96] [--strength 1]
//       Does reading work? At a sample of play decisions in the records, the mover's guess at each
//       hidden tile being in the other hand, from deals dealt as today and from the same deals
//       weighted by the choice model (the engine's own code: read_log_likelihood), against the truth.
//   sbread worlds FILE.sbg... --out PREFIX [--games N] [--skip N] [--every 6] [--deals 96] [--seed 1]
//       The test of the idea. At a sample of play decisions, deals the hidden tiles the way the
//       engine does now (every deal that fits the hard facts, all alike), and for each deal writes
//       the rows the choice model needs to say how likely the opponent's plays of this hand were
//       had they held that deal's tiles (their plays since their last draw). With the truth beside
//       it: PREFIX.rows.bin (rows; the number is a term), PREFIX.terms.csv (term -> position, deal),
//       PREFIX.deals.csv (position, deal, opponent hand), PREFIX.positions.csv (truth).
//
// Row (112 bytes): uint32 decision number, uint8 chosen (1/0), uint8 n, uint8 inputs[106].
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "../src/mlp.h"
#include "../src/models.h"
#include "../src/search.h"
#include "../src/sbg.h"
#include "../src/session.h"
#include "../src/view.h"

using namespace sb;

namespace {
struct Row {
    uint32_t decision;
    uint8_t chosen, n;
    uint8_t idx[106];
};
static_assert(sizeof(Row) == 112, "row");

std::vector<std::string> split_games(const std::string& text) {
    std::vector<std::string> out;
    size_t at = 0;
    for (;;) {
        const size_t e = text.find("\n===\n", at);
        out.push_back(text.substr(at, e == std::string::npos ? std::string::npos : e - at));
        if (e == std::string::npos) break;
        at = e + 5;
    }
    return out;
}

int cmd_plays(const std::vector<std::string>& files, const std::string& out_path, int max_games, int skip) {
    FILE* out = std::fopen(out_path.c_str(), "wb");
    if (!out) { std::fprintf(stderr, "cannot write %s\n", out_path.c_str()); return 1; }
    uint32_t decision = 0;
    long long rows = 0, games = 0, bad = 0, forced = 0;
    for (const std::string& f : files) {
        std::ifstream in(f, std::ios::binary);
        std::stringstream ss; ss << in.rdbuf();
        std::string text = ss.str();
        for (size_t p; (p = text.find("\r\n")) != std::string::npos;) text.erase(p, 1);
        for (const std::string& g : split_games(text)) {
            if (g.find("[Round") == std::string::npos) continue;
            if (skip > 0) { --skip; continue; }
            if (max_games >= 0 && games >= max_games) break;
            const SbgImport imp = sbg_import(g);
            if (!imp.ok) { ++bad; continue; }
            Session s;
            bool good = true;
            for (const std::string& line : imp.log) {
                const Game* ref = s.referee();
                if (ref && ref->phase() == Phase::Play && line.rfind("move", 0) == 0) {
                    const Game before = *ref;
                    const int w = before.to_move();
                    const View* vp = w == s.seat() ? &s.view() : s.other_view();
                    const std::vector<Action> acts = before.legal_actions();
                    if (vp && acts.size() >= 2) {
                        const View v = *vp;
                        if (v.legal_actions() != acts) { good = false; break; }
                        s.command(line);
                        const Game* after = s.referee();
                        if (!after) { good = false; break; }
                        int chosen = -1;
                        for (size_t i = 0; i < acts.size(); ++i) {
                            Game c = before;
                            c.apply(acts[i]);
                            if (c.to_string() == after->to_string()) { chosen = static_cast<int>(i); break; }
                        }
                        if (chosen < 0) { good = false; break; }
                        for (size_t i = 0; i < acts.size(); ++i) {
                            int idx[128];
                            Row r{};
                            r.decision = decision;
                            r.chosen = static_cast<int>(i) == chosen;
                            r.n = static_cast<uint8_t>(choice_features(v, acts[i], idx));
                            for (int k = 0; k < r.n; ++k) r.idx[k] = static_cast<uint8_t>(idx[k]);
                            std::fwrite(&r, sizeof r, 1, out);
                            ++rows;
                        }
                        ++decision;
                        continue;
                    }
                    if (acts.size() < 2) ++forced;
                }
                s.command(line);
            }
            if (!good) ++bad;
            ++games;
        }
    }
    std::fclose(out);
    std::printf("%lld games, %u decisions with a choice, %lld rows, %lld forced turns, %lld records not usable; %d inputs\n", games, decision, rows,
                forced, bad, kChoiceInputs);
    return 0;
}

struct Past {       // one play the seat chose from, this hand, since its last draw
    View view;      // what it saw before the play
    Action action;
};

int cmd_worlds(const std::vector<std::string>& files, const std::string& prefix, int max_games, int skip, int every, int deals, uint64_t seed) {
    FILE* rows = std::fopen((prefix + ".rows.bin").c_str(), "wb");
    FILE* terms = std::fopen((prefix + ".terms.csv").c_str(), "w");
    FILE* dl = std::fopen((prefix + ".deals.csv").c_str(), "w");
    FILE* pos = std::fopen((prefix + ".positions.csv").c_str(), "w");
    if (!rows || !terms || !dl || !pos) { std::fprintf(stderr, "cannot write %s.*\n", prefix.c_str()); return 1; }
    std::fprintf(terms, "term,position,deal\n");
    std::fprintf(dl, "position,deal,opp_hand\n");
    std::fprintf(pos, "position,game,opp_hand,unknown,opp_count,plays_read,boneyard,fallbacks\n");
    std::mt19937_64 rng(seed);
    uint32_t term = 0;
    long long games = 0, positions = 0, n_rows = 0;
    for (const std::string& f : files) {
        std::ifstream in(f, std::ios::binary);
        std::stringstream ss; ss << in.rdbuf();
        std::string text = ss.str();
        for (size_t p; (p = text.find("\r\n")) != std::string::npos;) text.erase(p, 1);
        for (const std::string& g : split_games(text)) {
            if (g.find("[Round") == std::string::npos) continue;
            if (skip > 0) { --skip; continue; }
            if (max_games >= 0 && games >= max_games) break;
            const SbgImport imp = sbg_import(g);
            if (!imp.ok) continue;
            ++games;
            Session s;
            std::vector<Past> past[2];
            int hand_no = -1;
            for (const std::string& line : imp.log) {
                const Game* ref = s.referee();
                if (!ref || ref->phase() != Phase::Play || line.rfind("move", 0) != 0 || !s.other_view()) {
                    s.command(line);
                    continue;
                }
                const Game before = *ref;
                if (before.hand_number() != hand_no) { hand_no = before.hand_number(); past[0].clear(); past[1].clear(); }
                const int w = before.to_move(), o = 1 - w;
                const View v = w == s.seat() ? s.view() : *s.other_view();
                const std::vector<Action> acts = before.legal_actions();
                // The mover reads the other seat: deals as the engine samples them, each with the rows of that seat's plays.
                if (acts.size() >= 2 && rng() % static_cast<uint64_t>(every) == 0) {
                    int fallbacks = 0;
                    for (int d = 0; d < deals; ++d) {
                        bool ok = true;
                        const Game world = v.determinize(rng, &ok);
                        fallbacks += !ok;
                        TileMask h = world.hand(o);
                        std::fprintf(dl, "%lld,%d,%x\n", positions, d, static_cast<unsigned>(h));
                        // Walk back through their plays: before each one they also held the tile they then played.
                        for (size_t k = past[o].size(); k-- > 0;) {
                            const Past& pk = past[o][k];
                            h |= tile_bit(pk.action.tile);
                            const View hv = pk.view.with_hand(h);
                            const std::vector<Action> cand = hv.legal_actions();
                            if (cand.size() < 2) continue;
                            std::fprintf(terms, "%u,%lld,%d\n", term, positions, d);
                            for (const Action& a : cand) {
                                int idx[128];
                                Row r{};
                                r.decision = term;
                                r.chosen = a == pk.action;
                                r.n = static_cast<uint8_t>(choice_features(hv, a, idx));
                                for (int q = 0; q < r.n; ++q) r.idx[q] = static_cast<uint8_t>(idx[q]);
                                std::fwrite(&r, sizeof r, 1, rows);
                                ++n_rows;
                            }
                            ++term;
                        }
                    }
                    std::fprintf(pos, "%lld,%lld,%x,%x,%d,%zu,%d,%d\n", positions, games, static_cast<unsigned>(before.hand(o)),
                                 static_cast<unsigned>(v.unknown()), v.opp_count(), past[o].size(), before.boneyard_size(), fallbacks);
                    ++positions;
                }
                s.command(line);
                const Game* after = s.referee();
                if (!after) break;
                // Remember the mover's own play (for when the other seat reads it), or forget on a draw.
                Action made{};
                bool found = false;
                for (const Action& a : acts) {
                    Game c = before;
                    c.apply(a);
                    if (c.to_string() == after->to_string()) { made = a; found = true; break; }
                }
                if (!found) break;
                if (made.kind == Action::Draw) past[w].clear();
                else if (made.kind == Action::Play) past[w].push_back(Past{v, made});
            }
        }
    }
    std::fclose(rows); std::fclose(terms); std::fclose(dl); std::fclose(pos);
    std::printf("%lld games, %lld positions, %d deals each, %u terms, %lld rows\n", games, positions, deals, term, n_rows);
    return 0;
}

int cmd_train(const std::string& rows_path, const std::string& out_path, int h1, int h2, int epochs, int threads) {
    FILE* f = std::fopen(rows_path.c_str(), "rb");
    if (!f) { std::fprintf(stderr, "cannot read %s\n", rows_path.c_str()); return 1; }
    std::vector<MlpSample> data;
    Row r;
    while (std::fread(&r, sizeof r, 1, f) == 1) {
        MlpSample m{};
        m.n = static_cast<uint8_t>(std::min<int>(r.n, 103));
        std::memcpy(m.idx, r.idx, m.n);
        m.target = r.chosen ? 1.0f : 0.0f;
        data.push_back(m);
    }
    std::fclose(f);
    Mlp net(kChoiceInputs, h1, h2);
    std::mt19937_64 rng(7);
    net.init_random(rng, 0.3f);
    TrainOptions opt;
    opt.epochs = epochs;
    opt.threads = threads;
    const TrainResult tr = train_mlp(net, data, opt);
    std::printf("%zu rows; held-out squared error %.4f against %.4f for one number (%.1f%% explained)\n", data.size(), tr.holdout_mse,
                tr.holdout_var, 100 * (1 - tr.holdout_mse / tr.holdout_var));
    if (!net.save(out_path)) { std::fprintf(stderr, "cannot write %s\n", out_path.c_str()); return 1; }
    return 0;
}

int cmd_check(const std::vector<std::string>& files, int max_games, int skip, int every, int deals, uint64_t seed, double strength) {
    const Mlp* model = models().read;
    if (!model) { std::fprintf(stderr, "no choice model (read.bin) in the --models folder\n"); return 1; }
    std::mt19937_64 rng(seed);
    struct Sum { long long n = 0; double flat = 0, today = 0, read = 0, ll_today = 0, ll_read = 0, ess = 0; };
    Sum by[5];  // plays read: 0, 1, 2, 3-4, 5+
    long long games = 0;
    for (const std::string& f : files) {
        std::ifstream in(f, std::ios::binary);
        std::stringstream ss; ss << in.rdbuf();
        std::string text = ss.str();
        for (size_t p; (p = text.find("\r\n")) != std::string::npos;) text.erase(p, 1);
        for (const std::string& g : split_games(text)) {
            if (g.find("[Round") == std::string::npos) continue;
            if (skip > 0) { --skip; continue; }
            if (max_games >= 0 && games >= max_games) break;
            const SbgImport imp = sbg_import(g);
            if (!imp.ok) continue;
            ++games;
            Session s;
            for (const std::string& line : imp.log) {
                const Game* ref = s.referee();
                if (ref && ref->phase() == Phase::Play && line.rfind("move", 0) == 0 && s.other_view() && ref->legal_actions().size() >= 2 &&
                    rng() % static_cast<uint64_t>(every) == 0) {
                    const int w = ref->to_move(), o = 1 - w;
                    const View& v = w == s.seat() ? s.view() : *s.other_view();
                    const TileMask truth = ref->hand(o), unk = v.unknown();
                    const int k = v.opp_count(), hidden = tile_count(unk);
                    if (hidden > k) {
                        std::vector<TileMask> hands(deals);
                        std::vector<double> wt(deals);
                        double top = -1e300;
                        for (int d = 0; d < deals; ++d) {
                            hands[d] = v.determinize(rng).hand(o);
                            wt[d] = strength * read_log_likelihood(v, hands[d], *model);
                            top = std::max(top, wt[d]);
                        }
                        double sum = 0, sq = 0;
                        for (double& x : wt) { x = std::exp(x - top); sum += x; sq += x * x; }
                        const double p0 = static_cast<double>(k) / hidden, mix = 1.0 / deals;
                        double today = 0, read = 0, ll_t = 0, ll_r = 0;
                        for (TileMask m = unk; m; m &= m - 1) {
                            const TileMask bit = m & (~m + 1);
                            double a = 0, b = 0;
                            for (int d = 0; d < deals; ++d)
                                if (hands[d] & bit) a += 1, b += wt[d];
                            a = (a / deals) * (1 - mix) + mix * p0;          // a little of the flat guess mixed in: a thin sample rules nothing out
                            b = (b / sum) * (1 - 2 * mix) + 2 * mix * p0;
                            const bool held = truth & bit;
                            if (held) today += a, read += b;
                            ll_t -= std::log(held ? a : 1 - a);
                            ll_r -= std::log(held ? b : 1 - b);
                        }
                        const size_t nr = v.seen().size();
                        Sum& q = by[nr == 0 ? 0 : nr == 1 ? 1 : nr == 2 ? 2 : nr <= 4 ? 3 : 4];
                        ++q.n; q.flat += p0; q.today += today / k; q.read += read / k; q.ll_today += ll_t / hidden; q.ll_read += ll_r / hidden; q.ess += sum * sum / sq;
                    }
                }
                s.command(line);
            }
        }
    }
    Sum all;
    for (const Sum& q : by) { all.n += q.n; all.flat += q.flat; all.today += q.today; all.read += q.read; all.ll_today += q.ll_today; all.ll_read += q.ll_read; all.ess += q.ess; }
    const char* names[5] = {"their plays read: 0", "their plays read: 1", "their plays read: 2", "their plays read: 3 to 4", "their plays read: 5+"};
    std::printf("%lld games, %d deals per position, strength %.2f\n", games, deals, strength);
    const auto show = [&](const char* name, const Sum& q) {
        if (!q.n) return;
        std::printf("%-26s %6lld positions | chance put on a tile they hold: flat %.1f%%, today %.1f%%, reading %.1f%% | log loss per hidden tile: today %.4f, reading %.4f (%+.1f%%) | deals that still count %.0f of %d\n",
                    name, q.n, 100 * q.flat / q.n, 100 * q.today / q.n, 100 * q.read / q.n, q.ll_today / q.n, q.ll_read / q.n, 100 * (q.ll_read / q.ll_today - 1), q.ess / q.n, deals);
    };
    show("all positions", all);
    for (int i = 0; i < 5; ++i) show(names[i], by[i]);
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> files;
    std::string out;
    int games = -1, skip = 0, every = 6, deals = 96, h1 = 96, h2 = 32, epochs = 8, threads = 4;
    uint64_t seed = 1;
    double strength = 1.0;
    const std::string cmd = argc > 1 ? argv[1] : "";
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--games" && i + 1 < argc) games = std::atoi(argv[++i]);
        else if (a == "--skip" && i + 1 < argc) skip = std::atoi(argv[++i]);
        else if (a == "--every" && i + 1 < argc) every = std::max(1, std::atoi(argv[++i]));
        else if (a == "--deals" && i + 1 < argc) deals = std::max(1, std::atoi(argv[++i]));
        else if (a == "--seed" && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--models" && i + 1 < argc) std::fprintf(stderr, "Engine models: %s\n", load_models_from(argv[++i]).c_str());
        else if (a == "--h1" && i + 1 < argc) h1 = std::atoi(argv[++i]);
        else if (a == "--h2" && i + 1 < argc) h2 = std::atoi(argv[++i]);
        else if (a == "--epochs" && i + 1 < argc) epochs = std::atoi(argv[++i]);
        else if (a == "--threads" && i + 1 < argc) threads = std::atoi(argv[++i]);
        else if (a == "--strength" && i + 1 < argc) strength = std::atof(argv[++i]);
        else files.push_back(a);
    }
    if (cmd == "plays" && !files.empty() && !out.empty()) return cmd_plays(files, out, games, skip);
    if (cmd == "train" && files.size() == 1 && !out.empty()) return cmd_train(files[0], out, h1, h2, epochs, threads);
    if (cmd == "check" && !files.empty()) return cmd_check(files, games, skip, every, deals, seed, strength);
    if (cmd == "worlds" && !files.empty() && !out.empty()) return cmd_worlds(files, out, games, skip, every, deals, seed);
    std::fprintf(stderr, "usage: sbread plays FILE.sbg... --out rows.bin [--games N] [--skip N]\n"
                         "       sbread train rows.bin --out read.bin [--h1 96] [--h2 32] [--epochs 8] [--threads 4]\n"
                         "       sbread check FILE.sbg... --models DIR [--games N] [--skip N] [--every 6] [--deals 96] [--strength 1]\n"
                         "       sbread worlds FILE.sbg... --out PREFIX [--games N] [--skip N] [--every 6] [--deals 96] [--seed 1]\n");
    return 1;
}
