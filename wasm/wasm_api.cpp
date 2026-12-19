// WebAssembly entry points. The page writes a command (UTF-8, NUL-terminated)
// into memory from sb_alloc, calls sb_command, and reads back a JSON string.
//
// sb_models loads the trained networks (eval.bin, bid.bin, info.bin) from the folder /models,
// which the page serves from memory through its WASI file calls. Without that call the engine
// is Flightline N- (no trained networks). The same file is built against every tagged version
// (desktop/build_versions.sh), so it uses only what all of them have.

#include <cstdlib>
#include <string>

#include "models.h"
#include "session.h"

static sb::Session* g_session = nullptr;
static std::string g_out;

extern "C" {

// One thread that never exits: thread-local destructors have nothing to wait for. (The WASI
// C++ runtime without threads does not supply this.)
int __cxa_thread_atexit(void (*)(void*), void*, void*) { return 0; }

__attribute__((export_name("sb_alloc"))) char* sb_alloc(int n) { return static_cast<char*>(std::malloc(n)); }

__attribute__((export_name("sb_free"))) void sb_free(char* p) { std::free(p); }

__attribute__((export_name("sb_models"))) const char* sb_models() {
    g_out = sb::load_models_from("/models");
    return g_out.c_str();
}

__attribute__((export_name("sb_command"))) const char* sb_command(const char* line) {
    if (!g_session) g_session = new sb::Session();
    g_out = g_session->command(line);
    return g_out.c_str();
}
}
