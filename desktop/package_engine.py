#!/usr/bin/env python3
"""Package the engine alone (sbcli, the trained networks, a short guide) for people to download.

    pip install ziglang==0.13.0
    python desktop/package_engine.py                    newest version tag, Windows and Linux
    python desktop/package_engine.py --ref v6           that version
    python desktop/package_engine.py --targets windows-x64,linux-x64,macos-arm64,macos-x64

It writes one archive a platform into build/release (or --out):
    Flightline-v6-windows-x64.zip, Flightline-v6-linux-x64.tar.gz, SHA256SUMS.txt

Everything in a package comes from the git ref, never from the working tree: the source
(src/ and tools/sbcli.cpp), the networks (models/round2-read when the ref has it, else
models/round2) and the notation guides. Only the guide (desktop/engine-package/README.txt)
and the launchers are taken from where this script is. The compiler and its flags are the
ones desktop/build_windows.sh uses for desktop/versions/<v>/sbcli.exe (the same build, though
the two files are not byte for byte the same). The Linux program is static (musl) and stripped.

The GitHub workflow "Engine release" runs this and attaches the archives to a release.
"""
import argparse, hashlib, io, os, re, subprocess, sys, tarfile, tempfile, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TARGETS = {
    # name: (zig target, program name, archive kind)
    "windows-x64": ("x86_64-windows-gnu", "sbcli.exe", "zip"),
    "linux-x64": ("x86_64-linux-musl", "sbcli", "tar.gz"),      # static: runs on any 64-bit Linux
    "macos-arm64": ("aarch64-macos", "sbcli", "tar.gz"),        # builds; nobody has run it yet
    "macos-x64": ("x86_64-macos", "sbcli", "tar.gz"),           # builds; nobody has run it yet
}
FLAGS = ["-std=c++20", "-O2", "-DSB_TRAIN_THREADS", "-DNDEBUG"]
MODEL_FILES = ("eval.bin", "bid.bin", "info.bin", "read.bin", "met.txt")


def git(*args, binary=False):
    out = subprocess.run(["git", "-C", ROOT, *args], check=True, stdout=subprocess.PIPE).stdout
    return out if binary else out.decode().strip()


def newest_tag():
    tags = [t for t in git("tag", "--list", "v*").split() if re.fullmatch(r"v\d+(\.\d+)*", t)]
    if not tags:
        sys.exit("no version tag (v1, v2, ...) in this repo; give --ref")
    return max(tags, key=lambda t: [int(n) for n in t[1:].split(".")])


def tree(ref, path):
    try:
        return git("ls-tree", "--name-only", f"{ref}:{path}").split()
    except subprocess.CalledProcessError:
        return []


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ref", help="git tag or commit to package (default: the newest v* tag)")
    ap.add_argument("--targets", default="windows-x64,linux-x64", help="comma list of: " + ", ".join(TARGETS))
    ap.add_argument("--models", help="models folder in the ref (default: models/round2-read, else models/round2)")
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "release"))
    ap.add_argument("--name", help="version name in the file names (default: the ref)")
    ap.add_argument("--quiet", action="store_true", help="hide the compiler's warnings (errors still stop the build)")
    a = ap.parse_args()

    ref = a.ref or newest_tag()
    commit = git("rev-parse", "--short", f"{ref}^{{commit}}")
    name = a.name or ref
    targets = [t.strip() for t in a.targets.split(",") if t.strip()]
    for t in targets:
        if t not in TARGETS:
            sys.exit(f"unknown target {t}; use " + ", ".join(TARGETS))
    models = a.models or next((m for m in ("models/round2-read", "models/round2") if "eval.bin" in tree(ref, m)), None)
    if not models or "eval.bin" not in tree(ref, models):
        sys.exit(f"{ref} has no trained networks at {models or 'models/round2-read or models/round2'}")
    model_files = [f for f in MODEL_FILES if f in tree(ref, models)]
    guide = open(os.path.join(ROOT, "desktop", "engine-package", "README.txt"), encoding="utf-8").read()
    os.makedirs(a.out, exist_ok=True)

    with tempfile.TemporaryDirectory() as work:
        # The ref's files, straight from git.
        paths = ["src", "tools/sbcli.cpp", models] + [d for d in ("docs/NOTATION.md", "docs/SBG_FORMAT.md")
                                                      if os.path.basename(d) in tree(ref, "docs")]
        with tarfile.open(fileobj=io.BytesIO(git("archive", "--format=tar", ref, *paths, binary=True))) as tf:
            tf.extractall(work)
        sources = sorted(os.path.join("src", f) for f in os.listdir(os.path.join(work, "src")) if f.endswith(".cpp"))
        sums = []
        for t in targets:
            zig_target, prog, kind = TARGETS[t]
            exe = os.path.join(work, f"{t}-{prog}")
            print(f"{t}: compiling {ref} ({commit}) for {zig_target}", flush=True)
            strip = ["-s"] if "linux" in t else []      # the static Linux program is 12 MB with its symbols
            cc = subprocess.run([sys.executable, "-m", "ziglang", "c++", "-target", zig_target, *FLAGS, *strip, "-Isrc",
                                 *sources, "tools/sbcli.cpp", "-o", exe], cwd=work, stderr=subprocess.PIPE if a.quiet else None)
            if cc.returncode:
                sys.exit((cc.stderr or b"").decode(errors="replace") + f"\n{t}: the compiler failed")
            windows = t.startswith("windows")
            top = f"Flightline-{name}-{t}"
            text = guide
            for token, value in (("@VERSION@", name), ("@COMMIT@", commit), ("@MODELS@", models), ("@PROGNAME@", prog),
                                 ("@RUN@", "Double-click Flightline.bat" if windows else "./flightline.sh"),
                                 ("@PROG@", prog if windows else "./" + prog)):
                text = text.replace(token, value)
            files = [(prog, open(exe, "rb").read(), True)]
            files += [(f"models/{f}", open(os.path.join(work, models, f), "rb").read(), False) for f in model_files]
            for d in paths:
                if d.startswith("docs/"):
                    files.append((os.path.basename(d), open(os.path.join(work, d), "rb").read(), False))
            if windows:
                files.append(("README.txt", text.replace("\n", "\r\n").encode(), False))
                files.append(("Flightline.bat", b'@echo off\r\nrem Flightline N+ (trained networks, plays by game equity). One command a line; quit ends it.\r\n"%~dp0sbcli.exe" "%~dp0models" --bot N+ %*\r\n', False))
            else:
                files.append(("README.txt", text.encode(), False))
                files.append(("flightline.sh", b'#!/bin/sh\n# Flightline N+ (trained networks, plays by game equity). One command a line; quit ends it.\nd="$(dirname "$0")"\nexec "$d/sbcli" "$d/models" --bot N+ "$@"\n', True))
            archive = os.path.join(a.out, f"{top}.{kind}")
            if kind == "zip":
                with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as z:
                    for rel, data, run in files:
                        info = zipfile.ZipInfo(f"{top}/{rel}", date_time=(2026, 1, 1, 0, 0, 0))
                        info.compress_type = zipfile.ZIP_DEFLATED
                        info.external_attr = (0o755 if run else 0o644) << 16
                        z.writestr(info, data)
            else:
                with tarfile.open(archive, "w:gz") as tf:
                    for rel, data, run in files:
                        info = tarfile.TarInfo(f"{top}/{rel}")
                        info.size, info.mode = len(data), (0o755 if run else 0o644)
                        tf.addfile(info, io.BytesIO(data))
            digest = hashlib.sha256(open(archive, "rb").read()).hexdigest()
            sums.append(f"{digest}  {os.path.basename(archive)}")
            print(f"  {archive} ({os.path.getsize(archive):,} bytes)")
    with open(os.path.join(a.out, "SHA256SUMS.txt"), "w", newline="\n") as f:
        f.write("\n".join(sums) + "\n")
    print("\n".join(sums))


if __name__ == "__main__":
    main()
