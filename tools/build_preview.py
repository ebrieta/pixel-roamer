"""Generate a local preview page; optionally rebuild the shared WASM renderer."""
import argparse
import base64
import json
import os
import pathlib
import subprocess
from preset_banks import generate, load_banks

root=pathlib.Path(__file__).resolve().parents[1]
dest=root/"simulator/roamer.wasm"


def build_wasm():
    generate()
    sdk=pathlib.Path(os.environ["WASI_SDK_PATH"])
    compiler=sdk/"bin/clang"
    if not compiler.exists(): compiler=sdk/"bin/clang-23"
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


def render_page():
    catalog=json.loads((root/"assets/catalog.json").read_text())
    catalog["banks"]=load_banks()
    fragment=(root/"simulator/template.html").read_text().replace("__CATALOG_JSON__",json.dumps(catalog,ensure_ascii=False).replace("<", "\\u003c")).replace(
        "__WASM_BASE64__",base64.b64encode(dest.read_bytes()).decode())
    return (
        '<!doctype html><html lang="zh-CN"><meta charset="utf-8">'
        '<meta name="viewport" content="width=device-width,initial-scale=1">'
        '<title>Pixel Roamer · Cardputer simulator</title>'
        '<style>body{margin:0;background:#e9e9e3;min-height:100vh;display:grid;align-items:center}</style>'
        '<body>'+fragment+"</body></html>")


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--html-only",action="store_true",help="reuse the included WASM renderer")
    args=parser.parse_args()
    if not args.html_only:
        build_wasm()
    (root/"simulator/index.html").write_text(render_page())
    print("Local preview generated at simulator/index.html")
