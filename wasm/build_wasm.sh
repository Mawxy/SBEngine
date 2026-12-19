#!/bin/bash
# Build the working tree's engine as WebAssembly with clang + the WASI sysroot (no Emscripten
# needed), and a page with that one engine. The full page, with every Flightline version and
# the trained networks, comes from desktop/build_app.py, which needs the same two variables.
#   WASI_SYSROOT   path to wasi-sysroot (github.com/WebAssembly/wasi-sdk releases, wasi-sysroot-24.0)
#   WASI_RESOURCE  clang resource dir containing lib/wasip1/libclang_rt.builtins-wasm32.a
#                  (from libclang_rt.builtins-wasm32-wasi-24.0) and include -> clang's builtin headers
set -e
cd "$(dirname "$0")/.."
clang++ --target=wasm32-wasip1 --sysroot="$WASI_SYSROOT" -resource-dir "$WASI_RESOURCE" \
  -std=c++20 -O3 -fno-exceptions -DNDEBUG -mexec-model=reactor -Isrc \
  src/*.cpp wasm/wasm_api.cpp \
  -o wasm/sbengine.wasm -Wl,--strip-all
python3 gui/build.py wasm/sbengine.wasm arena gui/spectacular-bid.html --standalone
