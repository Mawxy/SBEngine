// One Flightline version inside the desktop app.
//
// The app holds every tagged version at once. This file is compiled once per version, each time
// against that version's own src/ (taken from its git tag) and with -Dsb=sb_<tag>, which renames
// the engine's namespace. So each version keeps its own search, tables and model slots, and they
// all link into one program (desktop/build_app.py; the generated tools/versions_gen.h lists them).
//
// It uses only what every version has: Session::command, models() and load_models_from().

#include <condition_variable>
#include <mutex>
#include <sstream>
#include <string>

#include "models.h"
#include "session.h"

namespace sb {

namespace {

Models g_plain;       // no trained networks: Flightline N-
Models g_trained;     // the trained networks: Flightline N and N+
bool g_have = false;  // trained networks loaded
bool g_init = false;

// Searches read models() while they run, so requests that want the networks and requests that
// don't take turns: any number of one kind at a time.
std::mutex g_mu;
std::condition_variable g_cv;
int g_running = 0;
bool g_mode_trained = false;

struct Mode {
    explicit Mode(bool trained) {
        std::unique_lock<std::mutex> lk(g_mu);
        g_cv.wait(lk, [&] { return g_running == 0 || g_mode_trained == trained; });
        if (g_running == 0) {
            g_mode_trained = trained;
            models() = trained ? g_trained : g_plain;
        }
        ++g_running;
    }
    ~Mode() {
        std::lock_guard<std::mutex> lk(g_mu);
        if (--g_running == 0) g_cv.notify_all();
    }
};

void init() {
    if (g_init) return;
    g_init = true;
    g_plain = models();
    g_trained = g_plain;
}

}  // namespace

// Loads eval.bin, bid.bin and info.bin from a folder. Returns what was loaded.
std::string app_load_models(const std::string& dir) {
    init();
    models() = g_plain;
    const std::string sum = load_models_from(dir);
    g_trained = models();
    g_have = g_trained.eval != g_plain.eval || g_trained.bid || g_trained.info;
    models() = g_plain;
    g_mode_trained = false;
    return sum;
}

bool app_has_models() { return g_have; }

// bot: 0 = N- (no networks, chips), 1 = N (networks, chips), 2 = N+ (networks, game equity).
// body: "<command>\n<log line>\n<log line>...". Replays the log in a fresh session, then runs
// the command and returns its JSON.
std::string app_run(int bot, const std::string& body) {
    init();
    if (bot != 0 && !g_have)
        return "{\"ok\":false,\"error\":\"Flightline N and N+ need the trained networks (eval.bin, bid.bin, info.bin), and none were loaded.\"}";
    const Mode mode(bot != 0);
    std::istringstream in(body);
    std::string cmd, line;
    std::getline(in, cmd);
    if (!cmd.empty() && cmd.back() == '\r') cmd.pop_back();
    Session session;
    try {
        if (bot == 2) session.command("equity on");
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) session.command(line);
        }
        return session.command(cmd);
    } catch (const std::exception& e) {
        return std::string("{\"ok\":false,\"error\":\"engine error: ") + e.what() + "\"}";
    }
}

}  // namespace sb
