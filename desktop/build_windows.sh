#!/bin/bash
# Build the Windows programs (x64) with Zig as the C++ cross-compiler:
#   pip install ziglang==0.13.0
#   desktop/build_windows.sh
#   -> desktop/SpectacularBid.exe  (the app; needs gui/spectacular-bid.html built first)
#   -> desktop/sbtrain.exe         (unattended training)
#   -> desktop/sbsweep.exe         (settings tested by games won, with the equity table check)
#   -> desktop/sbcheck.exe         (equity table rollouts, chip vs equity disagreements)
#   -> desktop/sbtable.exe         (match equity table from hands at every score)
#   -> desktop/sbcli.exe           (command-line engine: HaviEngine series, OBDP server)
#   -> desktop/sbbench.exe         (speed benchmark with a fingerprint of the engine's answers)
#   -> desktop/sbread.exe          (the choice model: rows from game records, training, the reading check)
# OUT=<folder> desktop/build_windows.sh writes the exes there instead of desktop/ (e.g. a dated
# folder, so the builds in use are left as they are).
set -e
cd "$(dirname "$0")/.."
OUT="${OUT:-desktop}"
PY="${PYTHON:-python3}"
mkdir -p "$OUT"
ENGINE="src/layout.cpp src/game.cpp src/view.cpp src/search.cpp src/session.cpp src/sbg.cpp src/nnue.cpp src/nnue_weights.cpp src/models.cpp src/met.cpp src/met_table.cpp"
$PY desktop/embed.py gui/spectacular-bid.html tools/gui_html.h
$PY -m ziglang c++ -target x86_64-windows-gnu -std=c++20 -O2 -DSB_THREADS -DNDEBUG -Isrc \
  $ENGINE src/mlp.cpp tools/desktop.cpp \
  -o "$OUT/SpectacularBid.exe" -lws2_32 -lshell32 -Wl,--subsystem,windows
$PY -m ziglang c++ -target x86_64-windows-gnu -std=c++20 -O2 -DSB_TRAIN_THREADS -DNDEBUG -Isrc \
  $ENGINE src/mlp.cpp tools/sbtrain.cpp \
  -o "$OUT/sbtrain.exe"
for t in sbsweep sbcheck sbtable sbcli sbbench sbread; do
  $PY -m ziglang c++ -target x86_64-windows-gnu -std=c++20 -O2 -DSB_TRAIN_THREADS -DNDEBUG -Isrc \
    $ENGINE src/mlp.cpp tools/$t.cpp \
    -o "$OUT/$t.exe"
done
rm -f "$OUT"/*.pdb "$OUT"/*.lib *.pdb *.lib
echo "built in $OUT: SpectacularBid.exe, sbtrain.exe, sbsweep.exe, sbcheck.exe, sbtable.exe, sbcli.exe and sbbench.exe"
