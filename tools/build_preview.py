"""Compile the firmware renderer to WebAssembly and embed it offline.
Usage: WASI_SDK_PATH=/path/to/wasi-sdk python tools/build_preview.py
Live playback uses the standalone local preview server.
"""
import argparse
import base64
import os
import json
import pathlib
import subprocess

parser=argparse.ArgumentParser()
parser.add_argument("--inline",type=pathlib.Path)
args=parser.parse_args()
root=pathlib.Path(__file__).resolve().parents[1]
sdk=pathlib.Path(os.environ["WASI_SDK_PATH"])
compiler=sdk/"bin/clang"
if not compiler.exists(): compiler=sdk/"bin/clang-23"
dest=root/"simulator/roamer.wasm"
functions=[
    "station_info","target","pick_target","zoom_level","density_set","catalog_begin","station_set","scratch","has_geo","audio_status","init","render","input","orbit","zoom","select","set_favorites","favorites",
    "selected","mode","count","longitude","latitude","pixels","palette","name","city","project"
]
command=[
    str(compiler),"--target=wasm32","-std=c++17","-O2","-nostdlib",
    "-fno-exceptions","-fno-rtti","-fno-builtin",
    "-I"+str(root/"include"),str(root/"src/roamer.cpp"),str(root/"src/station_catalog.cpp"),
    "-Wl,--no-entry","-Wl,--allow-undefined","-Wl,--export-memory",
    "-Wl,--initial-memory=262144","-Wl,--max-memory=262144",
    "-Wl,-z,stack-size=32768",
    *["-Wl,--export=roamer_"+f for f in functions],"-o",str(dest)
]
subprocess.run(command,check=True)
fragment=(root/"simulator/template.html").read_text().replace("__CATALOG_JSON__",(root/"assets/catalog.json").read_text().replace("<", "\\u003c")).replace(
    "__WASM_BASE64__",base64.b64encode(dest.read_bytes()).decode())
(root/"simulator/index.html").write_text(
    '<!doctype html><html lang="zh-CN"><meta charset="utf-8">'
    '<meta name="viewport" content="width=device-width,initial-scale=1">'
    '<title>Pixel Roamer · Cardputer simulator</title>'
    '<style>body{margin:0;background:#e9e9e3;min-height:100vh;display:grid;align-items:center}</style>'
    '<body>'+fragment+"</body></html>")
if args.inline:
    raise SystemExit("Live radio preview is a standalone app; open simulator/index.html or tools/preview_server.py")
print(f"WASM: {dest.stat().st_size} bytes; preview: {len(fragment.encode())} bytes")
