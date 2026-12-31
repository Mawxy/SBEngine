// Spectacular Bid desktop app (Windows).
//
// One small .exe: it serves the same GUI as the browser version from 127.0.0.1 and
// opens it in an Edge app window (no tabs or address bar). The page keeps game
// state with its built-in WebAssembly engine, but sends every search to this
// process, where the engine runs natively and on several cores at once.
//
// The exe holds every Flightline version listed in versions.json (tools/engine_entry.cpp is
// compiled once per version), and the page says which one, and which bot, each search is for.
//
//   GET  /            the GUI (with window.SB_NATIVE = true)
//   POST /api/run?v=<version>&bot=<nminus|n|nplus>
//                     body: "<command>\n<log line>\n<log line>..."; replays the log in a
//                     fresh session of that version, runs the command, returns its JSON.
//                     Without v: the default version. Without bot: N+ if the trained
//                     networks are loaded, else N-.
//   GET  /api/info    the versions in this exe, the default, and the networks in use
//   GET  /api/ping    keep-alive from the page; the app exits about 20 s after the window closes
//
// The same file builds on Linux for testing (it prints the address instead of opening a window;
// SB_PORT picks another port, SB_STAY=1 keeps it running without a page).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <thread>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

#include "gui_html.h"      // generated: const unsigned char kGuiHtml[]; const unsigned long kGuiHtmlLen;
#include "models_embed.h"  // generated: the round 2 networks (kEmbeddedModels)
#include "versions_gen.h"  // generated: kVersions[], kDefaultVersion

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
using sock_t = SOCKET;
static void close_sock(sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
using sock_t = int;
static constexpr sock_t INVALID_SOCKET = -1;
static void close_sock(sock_t s) { close(s); }
#endif

namespace {

int g_port = 47615;  // fixed, so the page's saved game survives restarts
std::string g_models = "classic evaluation";  // what the versions loaded
std::string g_models_from;                    // where from
std::string g_models_id;                      // a fingerprint of the files: the page files saved analysis under it
bool g_have_models = false;
std::atomic<long long> g_last_ping{0};
std::atomic<bool> g_pinged{false};

long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void send_all(sock_t s, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        const int n = send(s, data.data() + off, static_cast<int>(data.size() - off), 0);
        if (n <= 0) return;
        off += static_cast<size_t>(n);
    }
}

void reply(sock_t s, int code, const char* type, const std::string& body) {
    std::ostringstream h;
    h << "HTTP/1.1 " << code << (code == 200 ? " OK" : " Error") << "\r\nContent-Type: " << type
      << "\r\nContent-Length: " << body.size() << "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    send_all(s, h.str() + body);
}

std::string json_str(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += c;
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o + "\"";
}

const EngineVersion* find_version(const std::string& v) {
    for (const EngineVersion& e : kVersions)
        if (v == e.v) return &e;
    return nullptr;
}

// Value of a query parameter in a request line ("POST /api/run?v=5&bot=nplus HTTP/1.1").
std::string query(const std::string& first, const std::string& key) {
    const size_t q = first.find('?'), end = first.find(' ', q == std::string::npos ? 0 : q);
    if (q == std::string::npos) return "";
    const std::string qs = "&" + first.substr(q + 1, end == std::string::npos ? std::string::npos : end - q - 1);
    const size_t at = qs.find("&" + key + "=");
    if (at == std::string::npos) return "";
    const size_t from = at + key.size() + 2;
    return qs.substr(from, qs.find('&', from) - from);
}

std::string run_command(const std::string& first, const std::string& body) {
    const std::string v = query(first, "v"), bot = query(first, "bot");
    const EngineVersion* e = find_version(v.empty() ? kDefaultVersion : v);
    if (!e) return "{\"ok\":false,\"error\":\"This app does not have Flightline version " + json_str(v).substr(1, json_str(v).size() - 2) + ".\"}";
    int b = g_have_models ? 2 : 0;
    if (bot == "nminus") b = 0;
    else if (bot == "n") b = 1;
    else if (bot == "nplus") b = 2;
    else if (!bot.empty()) return "{\"ok\":false,\"error\":\"Unknown bot (use nminus, n or nplus).\"}";
    return e->run(b, body);
}

std::string info_json() {
    std::string s = "{\"ok\":true,\"default\":" + json_str(kDefaultVersion) + ",\"versions\":[";
    bool first = true;
    for (const EngineVersion& e : kVersions) {
        s += std::string(first ? "" : ",") + "{\"v\":" + json_str(e.v) + ",\"tag\":" + json_str(e.tag) + ",\"what\":" + json_str(e.what) + "}";
        first = false;
    }
    return s + "],\"trained\":" + (g_have_models ? "true" : "false") + ",\"models\":" + json_str(g_models) + ",\"modelsFrom\":" + json_str(g_models_from) + ",\"modelsId\":" + json_str(g_models_id) + "}";
}

void handle(sock_t s) {
    std::string req;
    char buf[65536];
    size_t header_end = std::string::npos;
    while (header_end == std::string::npos) {
        const int n = recv(s, buf, sizeof buf, 0);
        if (n <= 0) { close_sock(s); return; }
        req.append(buf, static_cast<size_t>(n));
        header_end = req.find("\r\n\r\n");
        if (req.size() > (1 << 20)) { close_sock(s); return; }
    }
    size_t content_length = 0;
    {
        std::string lower = req.substr(0, header_end);
        for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const auto p = lower.find("content-length:");
        if (p != std::string::npos) content_length = std::strtoul(lower.c_str() + p + 15, nullptr, 10);
    }
    while (req.size() < header_end + 4 + content_length) {
        const int n = recv(s, buf, sizeof buf, 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
    }
    const std::string first = req.substr(0, req.find("\r\n"));
    const std::string body = req.substr(header_end + 4, content_length);

    if (first.rfind("GET / ", 0) == 0 || first.rfind("GET /index.html", 0) == 0) {
        std::string page(reinterpret_cast<const char*>(kGuiHtml), kGuiHtmlLen);
        const std::string flag = "<script>window.SB_NATIVE = true;</script>\n";
        const auto at = page.find("<title>");
        page.insert(at == std::string::npos ? 0 : at, flag);
        reply(s, 200, "text/html; charset=utf-8", page);
    } else if (first.rfind("GET /api/ping", 0) == 0) {
        g_last_ping = now_ms();
        g_pinged = true;
        reply(s, 200, "text/plain", "ok");
    } else if (first.rfind("GET /api/build", 0) == 0) {
        reply(s, 200, "text/plain", std::string("build=") + kBuildId);
    } else if (first.rfind("GET /api/info", 0) == 0) {
        reply(s, 200, "application/json", info_json());
    } else if (first.rfind("POST /api/run", 0) == 0) {
        g_last_ping = now_ms();
        reply(s, 200, "application/json", run_command(first, body));
    } else {
        reply(s, 404, "text/plain", "not found");
    }
    close_sock(s);
}

void open_window(const std::string& url) {
#ifdef _WIN32
    // Edge app window with its own profile folder so it opens as a separate app.
    char appdata[MAX_PATH] = {0};
    std::string profile;
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appdata)))
        profile = std::string(appdata) + "\\SpectacularBid\\edge-profile";
    std::string args = "--app=" + url + " --window-size=1360,900";
    if (!profile.empty()) args += " --user-data-dir=\"" + profile + "\"";
    const auto r = reinterpret_cast<intptr_t>(ShellExecuteA(nullptr, "open", "msedge.exe", args.c_str(), nullptr, SW_SHOWNORMAL));
    if (r <= 32) ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    std::printf("Spectacular Bid is running at %s\n", url.c_str());
    std::fflush(stdout);
#endif
}

}  // namespace

// Folder holding this executable.
std::string exe_dir() {
#ifdef _WIN32
    char buf[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
#else
    char buf[4096] = {0};
    if (readlink("/proc/self/exe", buf, sizeof buf - 1) < 0) return ".";
#endif
    std::string p(buf);
    const auto cut = p.find_last_of("/\\");
    return cut == std::string::npos ? "." : p.substr(0, cut);
}

static bool file_exists(const std::string& path) {
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fclose(f);
        return true;
    }
    return false;
}

// The trained networks, for every version in the exe. A folder from sbtrain next to the exe
// wins (training2\promoted when it has models, then training\promoted), so newly trained
// networks can be tried; otherwise the round 2 networks built into the exe are used, which is
// what VERSIONS.md defines the versions with.
static void load_models() {
    std::string dir;
    if (file_exists(exe_dir() + "/training2/promoted/info.bin")) dir = exe_dir() + "/training2/promoted", g_models_from = "training2\\promoted next to the app";
    else if (file_exists(exe_dir() + "/training/promoted/eval.bin")) dir = exe_dir() + "/training/promoted", g_models_from = "training\\promoted next to the app";
    if (dir.empty()) {
#ifdef _WIN32
        char appdata[MAX_PATH] = {0};
        std::string base = ".";
        if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appdata))) base = std::string(appdata) + "\\SpectacularBid";
        CreateDirectoryA(base.c_str(), nullptr);
        dir = base + "\\models-round2";
        CreateDirectoryA(dir.c_str(), nullptr);
#else
        dir = "/tmp/spectacular-bid-models-" + std::to_string(getuid());
        mkdir(dir.c_str(), 0700);
#endif
        for (const EmbeddedModel& m : kEmbeddedModels) {
            std::ofstream out(dir + "/" + m.name, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(m.data), static_cast<std::streamsize>(m.size));
        }
        g_models_from = "round 2, built into the app";
    }
    uint32_t h = 0x811c9dc5u;  // FNV-1a over the three files, the same sum as the page's own
    bool any = false;
    for (const char* f : {"bid.bin", "eval.bin", "info.bin"}) {
        std::ifstream in(dir + "/" + f, std::ios::binary);
        for (std::istreambuf_iterator<char> it(in), end; it != end; ++it) h = (h ^ static_cast<unsigned char>(*it)) * 0x01000193u, any = true;
    }
    if (any) {
        char hex[16];
        std::snprintf(hex, sizeof hex, "%x", static_cast<unsigned>(h));
        g_models_id = hex;
    }
    for (const EngineVersion& e : kVersions) {
        const std::string sum = e.load(dir);
        if (std::string(e.v) == kDefaultVersion) g_models = sum, g_have_models = e.has();
    }
}

// Build id of the app already listening on the port ("" if it does not say: an older app).
static std::string running_build() {
    sock_t c = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(g_port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    std::string out;
    if (c != INVALID_SOCKET && connect(c, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0) {
        send_all(c, "GET /api/build HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
        char buf[2048];
        for (int n; (n = recv(c, buf, sizeof buf, 0)) > 0;) out.append(buf, static_cast<size_t>(n));
    }
    if (c != INVALID_SOCKET) close_sock(c);
    const size_t at = out.find("build=");
    return at == std::string::npos ? "" : out.substr(at + 6, out.find_first_of("\r\n ", at + 6) - at - 6);
}

int main() {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    if (const char* p = std::getenv("SB_PORT")) g_port = std::atoi(p);
    load_models();
    std::printf("Flightline versions:");
    for (const EngineVersion& e : kVersions) std::printf(" %s", e.v);
    std::printf(" (default %s)\nEngine models: %s (%s)\n", kDefaultVersion, g_models.c_str(), g_models_from.c_str());
    std::fflush(stdout);
    const std::string url = "http://127.0.0.1:" + std::to_string(g_port) + "/";
    sock_t srv = socket(AF_INET, SOCK_STREAM, 0);
#ifndef _WIN32
    int yes = 1;  // allow quick restarts on Linux (the Windows default already does)
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(g_port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // local only
    if (srv == INVALID_SOCKET || bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(srv, 16) != 0) {
        // Already running. If it is this build, just show its window. If it is another build (an
        // older app left open), say so: its page would come up instead of this one.
        if (running_build() != kBuildId) {
            const char* msg = "Another copy of Spectacular Bid (a different build) is still running.\n\n"
                              "Close its window, wait about 20 seconds for it to exit, then start this one again.";
#ifdef _WIN32
            MessageBoxA(nullptr, msg, "Spectacular Bid", MB_OK | MB_ICONINFORMATION);
#else
            std::printf("%s\n", msg);
#endif
            return 1;
        }
        open_window(url);
        return 0;
    }
    open_window(url);
    const bool stay = std::getenv("SB_STAY") != nullptr;  // testing: keep running with no page open

    // Exit once the window has been closed for a while.
    const long long started = now_ms();
    std::thread([started, stay] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            const long long idle = now_ms() - (g_pinged ? g_last_ping.load() : started);
            if (!stay && idle > (g_pinged ? 20000 : 120000)) std::exit(0);
        }
    }).detach();

    for (;;) {
        sock_t c = accept(srv, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        std::thread(handle, c).detach();
    }
}
