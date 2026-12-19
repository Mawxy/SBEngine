"""Assemble the GUI: embed the WebAssembly engine and the HaviEngine bundles into the template.

usage: python gui/build.py <sbengine.wasm> <arena-dir> <out.html> [--standalone | --artifact]
                           [--versions versions.json] [--wasm-dir DIR] [--models DIR]

<sbengine.wasm> is the page's own engine: the referee that keeps the game and reads records.
--versions lists the Flightline versions the page offers. With --wasm-dir (which holds
<tag>/sbengine.wasm for each one) every version's engine goes into the page, for the browser;
without it the page has only the referee and expects the desktop app to do the searching.
--models is the folder with eval.bin, bid.bin and info.bin (the trained networks).
Engines and networks are stored gzipped, base64.
"""
import base64, datetime, gzip, json, pathlib, sys

here = pathlib.Path(__file__).parent
args = sys.argv[1:]


def opt(name):
    if name in args:
        i = args.index(name)
        v = args[i + 1]
        del args[i:i + 2]
        return v
    return None


versions_file, wasm_dir, models_dir = opt("--versions"), opt("--wasm-dir"), opt("--models")
standalone = "--standalone" in args
if standalone:
    args.remove("--standalone")
artifact = "--artifact" in args  # a whole document for publishing as a claude.ai artifact
if artifact:
    args.remove("--artifact")
wasm = pathlib.Path(args[0]).read_bytes()
arena = pathlib.Path(args[1])
out = pathlib.Path(args[2])

# Two adapters (old 3a45a1c bot, current bot), each wrapped so their helpers don't collide.
pack = ""
for name, f in (("AdapterOld", "havi_adapter.js"), ("AdapterNew", "havi_adapter_v2.js")):
    pack += (f"\nconst {name} = (function () {{\n" + (arena / f).read_text(encoding="utf-8")
             + "\nreturn { haviChoose, haviInit: typeof haviInit === 'function' ? haviInit : null };\n})();\n")
for name, f in (("HaviCurrent", "havi-bundle-5d092f9.js"), ("HaviShipped", "havi-bundle.js"), ("HaviFixed", "havi-bundle-signfix.js")):
    pack += f"\nconst {name} = (function () {{\n" + (arena / f).read_text(encoding="utf-8") + "\nreturn HaviEngine;\n})();\n"
assert "</script" not in pack


def z(data):
    return base64.b64encode(gzip.compress(data, 9, mtime=0)).decode()


cfg = json.loads(pathlib.Path(versions_file).read_text(encoding="utf-8")) if versions_file else {"default": "", "versions": []}
data = {
    "built": datetime.date.today().isoformat(),
    "default": cfg["default"],
    "versions": [{"v": v["v"], "tag": v["tag"], "what": v["what"]} for v in cfg["versions"]],
    "wasm": {"ref": z(wasm)},
    "models": {},
}
if wasm_dir:
    for v in cfg["versions"]:
        data["wasm"][v["v"]] = z((pathlib.Path(wasm_dir) / v["tag"] / "sbengine.wasm").read_bytes())
    if models_dir:
        for f in ("eval.bin", "bid.bin", "info.bin"):
            p = pathlib.Path(models_dir) / f
            if p.exists():
                data["models"][f] = z(p.read_bytes())

page = (here / "index.template.html").read_text(encoding="utf-8")
page = page.replace("__SB_DATA__", json.dumps(data, separators=(",", ":"))).replace("__HAVI_PACK__", pack)
if artifact:
    # No viewport-fit=cover: the page does not pad for the phone's safe areas itself.
    page = ('<!DOCTYPE html>\n<html lang="en">\n<meta charset="utf-8">\n'
            '<meta name="viewport" content="width=device-width, initial-scale=1">\n') + page
elif standalone:
    page = ('<!doctype html>\n<html lang="en">\n<meta charset="utf-8">\n'
            '<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">\n') + page
out.write_text(page, encoding="utf-8")
print(f"wrote {out} ({len(page) // 1024} KB; engines: {', '.join(data['wasm'])}; networks: {'yes' if data['models'] else 'no'})")
