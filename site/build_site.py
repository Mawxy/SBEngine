#!/usr/bin/env python3
"""Put the public site together: one page a game, with a game chooser in each page's top bar.

    python site/build_site.py            writes _site/
    python site/build_site.py --out DIR

    _site/index.html               Spectacular Bid      (gui/spectacular-bid.html)
    _site/partnership/index.html   Latin Partnership    (partnership/gui/partnership-dominoes.html)

The chooser is added here and only here. The two pages stay as they are, because the same
files are the Windows apps' pages and the claude.ai artifacts, where a link to the other game
would lead nowhere. Each page is found by one line of its own HTML (in GAMES below); if a page
changes so that the line is gone, this stops instead of publishing a site without the chooser.

The GitHub workflow "Analysis page" runs this and deploys _site to https://mawxy.github.io/SBEngine/
"""
import argparse, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# (key, name in the chooser, source page, folder in the site, the line the chooser goes next to, before or after it)
GAMES = [
    ("sb", "Spectacular Bid", "gui/spectacular-bid.html", "", '<header class="top">', "after"),
    ("pd", "Latin Partnership", "partnership/gui/partnership-dominoes.html", "partnership", "<h1>Partnership dominoes</h1>", "before"),
]

# The Partnership page is written without a doctype or a <head>; opened as it is, a browser lays it
# out in its old "quirks" way. This is the shell the claude.ai artifact puts around it, so the site
# shows the page exactly as the artifact does. A page that starts with a doctype is left alone.
SHELL = (
    '<!doctype html><html><head><meta charset=utf8><meta name=viewport content="width=device-width,initial-scale=1,viewport-fit=cover"><style>:root{color-scheme:light;box-sizing:border-box;padding-top:env(safe-area-inset-top,0px);padding-bottom:env(safe-area-inset-bottom,0px)}html{scroll-padding-top:env(safe-area-inset-top,0px)}body{margin:0;padding:0;font:14px -apple-system,BlinkMacSystemFont,sans-serif;background:#fff;color:#000}img{max-width:100%}[hidden]:not([hidden=until-found i]){display:none!important}</style></head><body>\n',
    '\n</body></html>',
)

STYLE = """<style>
/* The game chooser, added by site/build_site.py */
.site-game { display: inline-flex; align-items: center; gap: 6px; font-size: 13px; font-weight: 600; white-space: nowrap; }
.site-game span { opacity: .65; }
.site-game select { font: inherit; color: inherit; background: transparent; cursor: pointer; padding: 6px 8px;
  border: 1px solid color-mix(in srgb, currentColor 28%, transparent); border-radius: 8px; }
.site-game select:focus-visible { outline: 2px solid currentColor; outline-offset: 2px; }
.site-game option { color: initial; background: initial; }
@PLACE@
</style>"""

# Where the chooser sits in each page.
PLACE = {
    "sb": ".top .brand { order: -2; } .top .site-game { order: -1; margin-right: 6px; }   /* right after the name in the top bar */",
    "pd": ".site-game { margin-bottom: 4px; }   /* above the title */",
}


def chooser(here, prefix):
    opts = "".join(
        f'<option value="{(prefix + (folder + "/" if folder else "")) or "./"}"{" selected" if key == here else ""}>{name}</option>'
        for key, name, _, folder, _, _ in GAMES)
    return (f'<label class="site-game"><span>Game</span>'
            f'<select aria-label="Game" onchange="location.href=this.value">{opts}</select></label>')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(ROOT, "_site"))
    a = ap.parse_args()
    for key, name, src, folder, anchor, where in GAMES:
        with open(os.path.join(ROOT, src), encoding="utf-8", newline="") as f:
            page = f.read()
        if page.count(anchor) != 1:
            sys.exit(f"{src}: expected the line {anchor!r} once, found {page.count(anchor)}. "
                     "The page changed: fix its line in GAMES in site/build_site.py.")
        if not page.lstrip()[:9].lower().startswith("<!doctype"):
            page = SHELL[0] + page + SHELL[1]
        box = STYLE.replace("@PLACE@", PLACE[key]) + chooser(key, "../" if folder else "")
        page = page.replace(anchor, anchor + box if where == "after" else box + anchor)
        d = os.path.join(a.out, folder)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "index.html"), "w", encoding="utf-8", newline="") as f:
            f.write(page)
        print(f"{name}: {os.path.join(d, 'index.html')} ({len(page.encode()):,} bytes)")
    open(os.path.join(a.out, ".nojekyll"), "w").close()


if __name__ == "__main__":
    main()
