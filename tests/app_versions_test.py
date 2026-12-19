"""Does each version and bot in the app answer exactly as that version built alone?

The app (tools/desktop.cpp) links every tagged Flightline version into one program. This test
starts it, sends the same positions to every version as N-, N and N+, and compares each reply,
character for character, with a program built from that tag alone (the tag's own tools/sbcli.cpp).
It also sends a mix of versions and bots at the same time, which is what the page does when the
eval bar and a move search run together.

    python3 desktop/build_app.py --target linux --single-thread --out build/app-test
    python3 tests/app_versions_test.py

The single-thread build is used because a multithreaded search does not repeat itself exactly
(node counts, and sometimes values, change from run to run).
"""
import json, os, pathlib, signal, subprocess, sys, time, urllib.request
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parent.parent
APP = ROOT / "build" / "app-test" / "SpectacularBid"
MODELS = ROOT / "models" / "round2"
PORT = 47990
BOTS = {"nminus": "N-", "n": "N", "nplus": "N+"}


def reference(tag):
    """sbcli built from the tag alone, one thread."""
    src = ROOT / "build" / "versions" / tag / "src"
    exe = ROOT / "build" / "versions" / tag / "sbcli-ref"
    if not exe.exists():
        main = ROOT / "build" / "versions" / tag / "sbcli.cpp"
        text = subprocess.run(["git", "show", f"{tag}:tools/sbcli.cpp"], cwd=ROOT, capture_output=True, text=True, check=True).stdout
        main.write_text(text.replace('"../src/', '"'))
        subprocess.run(["g++", "-std=c++20", "-O2", "-DNDEBUG", f"-I{src}", *map(str, sorted(src.glob("*.cpp"))), str(main), "-o", str(exe)], check=True)
    return exe


def ask_reference(exe, bot, log, cmd):
    args = [str(exe)] + ([str(MODELS)] if bot != "N-" else []) + ["--bot", bot]
    out = subprocess.run(args, input="\n".join(log + [cmd]) + "\n", capture_output=True, text=True).stdout
    return out.strip().split("\n")[-1]


def ask_app(v, bot, log, cmd):
    req = urllib.request.Request(f"http://127.0.0.1:{PORT}/api/run?v={v}&bot={bot}", data=(cmd + "\n" + "\n".join(log)).encode(), method="POST")
    return urllib.request.urlopen(req, timeout=300).read().decode()


def game_log(exe):
    """A bot vs bot game dealt by the engine, played quickly: positions to ask about."""
    p = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def c(x):
        p.stdin.write(x + "\n")
        p.stdin.flush()
        return json.loads(p.stdout.readline())

    log, st, bids = ["arena 5"], c("arena 5"), []
    while st.get("phase") != "gameover" and len(bids) < 2:
        if st["phase"] == "handover":
            st = c("next")
            log.append("next")
            continue
        if st["phase"] == "bidding" and (not bids or len(log) > bids[-1] + 6):
            bids.append(len(log))
        mv = c("botchoice 2 300 1")["move"]
        st = c("move " + mv)
        log.append("move " + mv)
    p.stdin.close()
    return log, bids


def main():
    if not APP.exists():
        sys.exit(f"build the app first: python3 desktop/build_app.py --target linux --single-thread --out {APP.parent.relative_to(ROOT)}")
    versions = json.loads((ROOT / "versions.json").read_text())["versions"]
    refs = {v["v"]: reference(v["tag"]) for v in versions}
    log, bids = game_log(refs[versions[-1]["v"]])
    cases = [
        ("a play early in the first hand", log[:6], "analyze 16 4000 1"),
        ("the bot's move in the first hand", log[:12], "botchoice 16 4000 7"),
        ("the first auction", log[:bids[0]], "analyze 16 4000 1"),
        ("the bot's bid", log[:bids[0]], "botchoice 16 4000 9"),
        ("a graded decision in the second hand", log[:bids[0] + 5], "review 8 2000 1"),
    ]
    app = subprocess.Popen([str(APP)], env=dict(os.environ, SB_PORT=str(PORT), SB_STAY="1"), stdout=subprocess.DEVNULL)
    time.sleep(1.5)
    bad = total = 0
    try:
        want = {}
        for name, lg, cmd in cases:
            for v in versions:
                for bot, flag in BOTS.items():
                    want[(name, v["v"], bot)] = ask_reference(refs[v["v"]], flag, lg, cmd)
                    total += 1
                    if ask_app(v["v"], bot, lg, cmd) != want[(name, v["v"], bot)]:
                        bad += 1
                        print(f"DIFFERENT: {name}, version {v['v']} {flag}")
        print(f"one at a time: {total - bad} of {total} replies identical to the version built alone")
        jobs = [(n, v["v"], b, lg, cmd) for n, lg, cmd in cases[:3] for v in versions for b in BOTS] * 2
        with ThreadPoolExecutor(8) as ex:
            got = list(ex.map(lambda j: ask_app(j[1], j[2], j[3], j[4]), jobs))
        mixed = sum(g != want[(j[0], j[1], j[2])] for g, j in zip(got, jobs))
        print(f"eight at a time, versions and bots mixed: {len(jobs) - mixed} of {len(jobs)} identical")
        bad += mixed
    finally:
        app.send_signal(signal.SIGTERM)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
