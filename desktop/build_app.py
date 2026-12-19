"""Build the app and the browser page with every Flightline version in versions.json.

    python3 desktop/build_app.py                    the browser page and the Windows app
    python3 desktop/build_app.py --target linux     the app for Linux (testing)
    python3 desktop/build_app.py --page-only        only the browser page
    python3 desktop/build_app.py --out FOLDER       where the app goes (default desktop/)
    python3 desktop/build_app.py --target linux --single-thread --out FOLDER
                                                    for tests/app_versions_test.py

What it makes:
    gui/spectacular-bid.html    the browser page: every version as WebAssembly, the round 2
                                networks, and the bot and version choice
    build/artifact/index.html   the same page, as the document to publish as the claude.ai artifact
    wasm/sbengine.wasm          the working tree's engine (the page's referee and record reader)
    <out>/SpectacularBid.exe    the app: the same page, with every version compiled in natively

Each version is built from its git tag, never from the working tree: the tag's src/ is unpacked
into build/versions/<tag>/ and compiled with -Dsb=sb_<tag>, so the versions keep separate
namespaces and link into one program. Objects are kept, so only a new version compiles again.

Needs: git, python3, pip install ziglang==0.13.0 (the Windows app), and for the page clang with
WASI_SYSROOT and WASI_RESOURCE set (see wasm/build_wasm.sh). Without those two the page step is
skipped and the app is built around the page already in gui/.
"""
import argparse, datetime, json, os, pathlib, shlex, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"


def sh(cmd, **kw):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, **kw)
    if r.returncode:
        sys.exit("FAILED: " + " ".join(shlex.quote(str(c)) for c in cmd) + "\n" + r.stdout + r.stderr)
    return r.stdout


def unpack_tag(tag):
    """src/ as it was at the tag, in build/versions/<tag>/src."""
    dest = BUILD / "versions" / tag
    if not (dest / "src" / "session.h").exists():
        dest.mkdir(parents=True, exist_ok=True)
        tar = subprocess.run(["git", "archive", tag, "src"], cwd=ROOT, capture_output=True)
        if tar.returncode:
            sys.exit(f"no git tag {tag}: {tar.stderr.decode()}")
        subprocess.run(["tar", "-x", "-C", str(dest)], input=tar.stdout, check=True)
    return dest / "src"


def build_wasm(src, out):
    sysroot, resource = os.environ["WASI_SYSROOT"], os.environ["WASI_RESOURCE"]
    out.parent.mkdir(parents=True, exist_ok=True)
    sh(["clang++", "--target=wasm32-wasip1", f"--sysroot={sysroot}", "-resource-dir", resource, "-std=c++20", "-O3",
        "-fno-exceptions", "-DNDEBUG", "-mexec-model=reactor", f"-I{src}", *sorted(str(p) for p in src.glob("*.cpp")),
        "wasm/wasm_api.cpp", "-o", str(out), "-Wl,--strip-all"])


def embed_bytes(name, data):
    rows = [",".join(str(b) for b in data[i:i + 24]) for i in range(0, len(data), 24)]
    return f"static const unsigned char {name}[] = {{\n" + ",\n".join(rows) + "\n};\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", choices=["windows", "linux"], default="windows")
    ap.add_argument("--out", default="desktop")
    ap.add_argument("--page-only", action="store_true")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    ap.add_argument("--single-thread", action="store_true",
                    help="testing: searches on one thread, so the same request always gives the same answer")
    a = ap.parse_args()

    cfg = json.loads((ROOT / "versions.json").read_text(encoding="utf-8"))
    versions = cfg["versions"]
    srcs = {v["tag"]: unpack_tag(v["tag"]) for v in versions}
    models_dir = ROOT / "models" / "round2"

    # ---- the page
    if os.environ.get("WASI_SYSROOT") and os.environ.get("WASI_RESOURCE"):
        print("WebAssembly: working tree (referee)", flush=True)
        build_wasm(ROOT / "src", ROOT / "wasm" / "sbengine.wasm")
        todo = [v["tag"] for v in versions if not (BUILD / "versions" / v["tag"] / "sbengine.wasm").exists()]
        if todo:
            print("WebAssembly: " + ", ".join(todo), flush=True)
            with ThreadPoolExecutor(a.jobs) as ex:
                list(ex.map(lambda t: build_wasm(srcs[t], BUILD / "versions" / t / "sbengine.wasm"), todo))
        page_args = ["--versions", "versions.json", "--wasm-dir", str(BUILD / "versions"), "--models", str(models_dir)]
        print(sh([sys.executable, "gui/build.py", "wasm/sbengine.wasm", "arena", "gui/spectacular-bid.html", "--standalone"] + page_args).strip())
        # The same page as a document to publish as the claude.ai artifact.
        print(sh([sys.executable, "gui/build.py", "wasm/sbengine.wasm", "arena", str(BUILD / "artifact" / "index.html"), "--artifact"] + page_args).strip())
    else:
        print("WASI_SYSROOT / WASI_RESOURCE not set: the browser page is not rebuilt")
    if a.page_only:
        return

    # ---- the app's own page: the referee engine only, searches go to the native versions
    app_page = BUILD / "app-page.html"
    BUILD.mkdir(exist_ok=True)
    print(sh([sys.executable, "gui/build.py", "wasm/sbengine.wasm", "arena", str(app_page), "--standalone",
              "--versions", "versions.json"]).strip())
    sh([sys.executable, "desktop/embed.py", str(app_page), "tools/gui_html.h"])

    # ---- generated headers
    files = [f for f in ("eval.bin", "bid.bin", "info.bin") if (models_dir / f).exists()]
    h = "// Generated by desktop/build_app.py from models/round2. Do not edit.\n#pragma once\n#include <cstddef>\n"
    for f in files:
        h += embed_bytes("kModel_" + f.split(".")[0], (models_dir / f).read_bytes())
    h += "struct EmbeddedModel { const char* name; const unsigned char* data; size_t size; };\n"
    h += "static const EmbeddedModel kEmbeddedModels[] = {\n"
    h += "".join(f'    {{"{f}", kModel_{f.split(".")[0]}, sizeof kModel_{f.split(".")[0]}}},\n' for f in files) + "};\n"
    (ROOT / "tools" / "models_embed.h").write_text(h)

    head = sh(["git", "rev-parse", "--short", "HEAD"]).strip()
    build_id = datetime.datetime.now().strftime("%Y%m%d-%H%M%S") + "-" + head
    c = lambda s: json.dumps(s)
    h = "// Generated by desktop/build_app.py from versions.json. Do not edit.\n#pragma once\n#include <string>\n"
    for v in versions:
        h += (f"namespace sb_{v['tag']} {{ std::string app_load_models(const std::string&); bool app_has_models(); "
              f"std::string app_run(int, const std::string&); }}\n")
    h += ("struct EngineVersion {\n    const char* v;\n    const char* tag;\n    const char* what;\n"
          "    std::string (*load)(const std::string&);\n    bool (*has)();\n    std::string (*run)(int, const std::string&);\n};\n"
          "static const EngineVersion kVersions[] = {\n")
    for v in versions:
        ns = "sb_" + v["tag"]
        h += f"    {{{c(v['v'])}, {c(v['tag'])}, {c(v['what'])}, &{ns}::app_load_models, &{ns}::app_has_models, &{ns}::app_run}},\n"
    h += f"}};\nstatic const char* const kDefaultVersion = {c(cfg['default'])};\nstatic const char* const kBuildId = {c(build_id)};\n"
    (ROOT / "tools" / "versions_gen.h").write_text(h)

    # ---- compile: every version's engine in its own namespace, then one program
    if a.target == "windows":
        cxx = [os.environ.get("PYTHON", sys.executable), "-m", "ziglang", "c++", "-target", "x86_64-windows-gnu"]
        link = ["-lws2_32", "-lshell32", "-Wl,--subsystem,windows"]
        exe = "SpectacularBid.exe"
    else:
        cxx = [os.environ.get("CXX", "g++"), "-pthread"]
        link = []
        exe = "SpectacularBid"
    flags = ["-std=c++20", "-O2", "-DNDEBUG"] + ([] if a.single_thread else ["-DSB_THREADS"])
    objdir = BUILD / "app" / (a.target + ("-single-thread" if a.single_thread else ""))
    jobs, objs = [], []
    for v in versions:
        tag, src = v["tag"], srcs[v["tag"]]
        odir = objdir / tag
        odir.mkdir(parents=True, exist_ok=True)
        for cpp in sorted(src.glob("*.cpp")) + [ROOT / "tools" / "engine_entry.cpp"]:
            o = odir / (cpp.stem + ".o")
            objs.append(o)
            fresh = o.exists() and o.stat().st_mtime > cpp.stat().st_mtime
            if not fresh:
                jobs.append((f"{tag}/{cpp.name}", cxx + flags + [f"-Dsb=sb_{tag}", f"-I{src}", "-c", str(cpp), "-o", str(o)]))
    main_o = objdir / "desktop.o"
    objs.append(main_o)
    jobs.append(("desktop.cpp", cxx + flags + ["-c", "tools/desktop.cpp", "-o", str(main_o)]))
    print(f"compiling {len(jobs)} files for {a.target} ({len(versions)} versions)", flush=True)

    def run(job):
        sh(job[1])
        return job[0]

    with ThreadPoolExecutor(a.jobs) as ex:
        for n, name in enumerate(ex.map(run, jobs), 1):
            print(f"  {n}/{len(jobs)} {name}", flush=True)
    out = ROOT / a.out
    out.mkdir(parents=True, exist_ok=True)
    sh(cxx + [str(o) for o in objs] + ["-o", str(out / exe)] + link)
    for junk in list(out.glob("*.pdb")) + list(out.glob("*.lib")) + list(ROOT.glob("*.pdb")) + list(ROOT.glob("*.lib")):
        junk.unlink()
    print(f"built {out / exe} ({(out / exe).stat().st_size // 1024} KB): versions "
          + ", ".join(v["v"] for v in versions) + f", default {cfg['default']}, build {build_id}")


if __name__ == "__main__":
    main()
