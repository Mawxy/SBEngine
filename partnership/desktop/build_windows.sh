#!/bin/sh
# Cross-builds the Windows programs into desktop/ (needs: pip install ziglang==0.13.0)
set -e
cd "$(dirname "$0")/.."
python3 desktop/embed_page.py
SRC="src/core.cpp src/view.cpp src/met.cpp src/met_data.cpp src/search.cpp src/session.cpp"
ZIG="python3 -m ziglang c++ -target x86_64-windows-gnu -O3 -std=c++20 -DNDEBUG -Isrc -static"
$ZIG $SRC desktop/desktop.cpp desktop/page_html.cpp -lws2_32 -lshell32 -Wl,--subsystem,windows -o desktop/PartnershipDominoes.exe
$ZIG $SRC tools/pdcli.cpp -o desktop/pdcli.exe
$ZIG $SRC tools/pdtool.cpp -o desktop/pdtool.exe
rm -f desktop/*.pdb desktop/*.lib
ls -l desktop/*.exe
