#!/bin/sh
# Builds gui/pd_engine.wasm with clang 18 and the WASI sysroot from wasi-sdk 22:
#   https://github.com/WebAssembly/wasi-sdk/releases/tag/wasi-sdk-22
#   wasi-sysroot-22.0.tar.gz and libclang_rt.builtins-wasm32-wasi-22.0.tar.gz unpacked into $WASI (default ../wasi)
set -e
cd "$(dirname "$0")/.."
WASI=${WASI:-$(pwd)/../wasi}
RT=$(dirname "$(find "$WASI/lib" -name 'libclang_rt.builtins-wasm32.a' | head -1)")
clang++ --target=wasm32-wasi --sysroot="$WASI/wasi-sysroot" -O3 -std=c++20 -fno-exceptions -DPD_NO_THREADS -DPD_SMALL_TT -DNDEBUG \
  -mexec-model=reactor -Isrc -nodefaultlibs \
  src/core.cpp src/view.cpp src/met.cpp src/met_data.cpp src/search.cpp src/session.cpp wasm/pd_wasm.cpp \
  -lc++ -lc++abi -lc "$RT/libclang_rt.builtins-wasm32.a" \
  -Wl,--export=pd_alloc -Wl,--export=pd_command -Wl,--export=pd_free -Wl,--export=pd_reply_len \
  -Wl,--initial-memory=33554432 -Wl,--strip-all \
  -o gui/pd_engine.wasm
ls -l gui/pd_engine.wasm
