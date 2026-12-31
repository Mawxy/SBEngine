"""Embed the WebAssembly engine into the page: gui/index.template.html -> gui/partnership-dominoes.html"""
import base64, os, sys
here = os.path.dirname(os.path.abspath(__file__))
tpl = open(os.path.join(here, 'index.template.html'), encoding='utf-8').read()
wasm = open(os.path.join(here, 'pd_engine.wasm'), 'rb').read()
out = tpl.replace('/*PD_WASM_B64*/', base64.b64encode(wasm).decode())
dst = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, 'partnership-dominoes.html')
open(dst, 'w', encoding='utf-8', newline='\n').write(out)
print(dst, len(out))
