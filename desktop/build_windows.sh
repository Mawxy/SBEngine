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
set -e
cd "$(dirname "$0")/.."
ENGINE="src/layout.cpp src/game.cpp src/view.cpp src/search.cpp src/session.cpp src/sbg.cpp src/nnue.cpp src/nnue_weights.cpp src/models.cpp src/met.cpp src/met_table.cpp"
python3 desktop/embed.py gui/spectacular-bid.html tools/gui_html.h
python3 -m ziglang c++ -target x86_64-windows-gnu -std=c++20 -O2 -DSB_THREADS -DNDEBUG -Isrc \
  $ENGINE src/mlp.cpp tools/desktop.cpp \
  -o desktop/SpectacularBid.exe -lws2_32 -lshell32 -Wl,--subsystem,windows
python3 -m ziglang c++ -target x86_64-windows-gnu -std=c++20 -O2 -DSB_TRAIN_THREADS -DNDEBUG -Isrc \
  $ENGINE src/mlp.cpp tools/sbtrain.cpp \
  -o desktop/sbtrain.exe
for t in sbsweep sbcheck sbtable sbcli; do
  python3 -m ziglang c++ -target x86_64-windows-gnu -std=c++20 -O2 -DSB_TRAIN_THREADS -DNDEBUG -Isrc \
    $ENGINE src/mlp.cpp tools/$t.cpp \
    -o desktop/$t.exe
done
rm -f desktop/*.pdb desktop/*.lib *.pdb *.lib
echo "built desktop/SpectacularBid.exe, sbtrain.exe, sbsweep.exe, sbcheck.exe, sbtable.exe and sbcli.exe"
