#pragma once
// The .sbg game record format (docs/SBG_FORMAT.md): fixed-width text, three formats
// (Both Sides, One Side, One Side + Draws). The writer lives in Session::record_text;
// this file has the shared formatting helpers and the reader, which turns a record into
// the command log a Session replays.

#include <string>
#include <vector>

namespace sb {

// Column widths: turn, player, action, points, status (the clock column is not written).
constexpr int kSbgCols[5] = {3, 4, 20, 6, 11};

// One action line, padded by code points (arrows are one column) and right-trimmed.
std::string sbg_line(const std::string& turn, const std::string& who, const std::string& action, const std::string& pts,
                     const std::string& status);
// "[a-b]" exactly as given, and "[lo-hi]" for a tile id.
std::string sbg_pips(int a, int b);
std::string sbg_tile(int tile);
// Arrow for 0-3 (left, right, up, down), 4 (double lead), 5 (non-double lead).
const char* sbg_arrow(int arrow);
// "+05", "+10".
std::string sbg_points(int p);

struct SbgImport {
    bool ok = false;
    std::string error;
    std::vector<std::string> log;  // Session commands
    bool exact = false;            // an app-dealt game replayed from its seed
    std::vector<std::string> warnings;
};

// Read the first match of a .sbg record. Old-style records (no [Format] tag) are not read here.
SbgImport sbg_import(const std::string& text);

}  // namespace sb
