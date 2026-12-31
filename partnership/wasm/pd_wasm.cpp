// WebAssembly entry points: the browser sends text commands and gets JSON back.
#include <cstdlib>
#include <cstring>
#include <string>
#include "session.h"

static pd::Session* g_session = nullptr;
static std::string g_reply;

extern "C" {
__attribute__((export_name("pd_alloc"))) char* pd_alloc(int n) { return (char*)std::malloc((size_t)n + 1); }
__attribute__((export_name("pd_free"))) void pd_free(char* p) { std::free(p); }
__attribute__((export_name("pd_command"))) const char* pd_command(const char* cmd) {
  if (!g_session) g_session = new pd::Session();
  g_reply = g_session->command(cmd);
  return g_reply.c_str();
}
__attribute__((export_name("pd_reply_len"))) int pd_reply_len() { return (int)g_reply.size(); }
}
