// Command-line front end: one session command per input line, one JSON reply per
// output line (see src/session.h). The desktop app talks to the engine this way,
// the same way chess GUIs talk to Stockfish over UCI.
//
//   import <record with line breaks written as \n>
//
//   sbcli [models_dir] [--bot N-|N|N+] [--equity]
//     models_dir  loads eval.bin / bid.bin / info.bin (and met.txt, if there) from it (e.g. training/promoted)
//     --equity    play and analyze by game equity instead of chips (the same as sending "equity on")
//     --bot       which Flightline to be: N- (no trained networks; models_dir is ignored),
//                 N (trained networks, by chips), N+ (trained networks, by game equity).
//                 N and N+ need a models_dir with eval.bin and stop if it is missing.

#include <iostream>
#include <string>

#include "../src/models.h"
#include "../src/session.h"

int main(int argc, char** argv) {
    std::ios::sync_with_stdio(false);
    bool equity = false;
    std::string models_dir;
    std::string bot;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--equity") equity = true;
        else if (a == "--bot" && i + 1 < argc) bot = argv[++i];
        else models_dir = a;
    }
    if (!bot.empty() && bot != "N-" && bot != "N" && bot != "N+") {
        std::cerr << "unknown --bot " << bot << " (use N-, N or N+)" << std::endl;
        return 1;
    }
    if (bot == "N-") models_dir.clear(), equity = false;
    if (bot == "N") equity = false;
    if (bot == "N+") equity = true;
    const std::string loaded = models_dir.empty() ? sb::models().description : sb::load_models_from(models_dir);
    if ((bot == "N" || bot == "N+") && !sb::models().eval) {
        std::cerr << "Flightline " << bot << " needs the trained networks: give the models folder (eval.bin, bid.bin, info.bin)" << std::endl;
        return 1;
    }
    sb::Session s;
    if (equity) s.command("equity on");
    if (argc > 1) {
        std::cerr << "Engine: " << sb::engine_name(equity) << " v" << sb::kEngineVersion << std::endl;
        std::cerr << "Engine models: " << loaded << (equity ? ", equity play" : "") << std::endl;
    }
    for (std::string line; std::getline(std::cin, line);) {
        if (line == "quit") break;
        if (line.empty()) continue;
        // import takes a whole record; on one line, write its line breaks as \n.
        if (line.rfind("import ", 0) == 0)
            for (size_t i = 0; (i = line.find("\\n", i)) != std::string::npos;) line.replace(i, 2, "\n");
        std::string out;
        try {
            out = s.command(line);
        } catch (const std::exception& e) {
            out = std::string("{\"ok\":false,\"error\":\"internal: ") + e.what() + "\"}";
        }
        std::cout << out << '\n' << std::flush;
    }
}
