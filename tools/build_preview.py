"""Compile the firmware renderer to WebAssembly and embed it offline.

Set WASI_SDK_PATH to use a specific WASI SDK. With no WASM compiler,
regenerate the HTML using the checked-in module.
"""
import argparse
import base64
import os
import pathlib
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
FUNCTIONS = """
station_info target pick_target zoom_level density_set catalog_begin station_set scratch
has_geo audio_status init render input orbit zoom select set_favorites favorites selected
mode count longitude latitude pixels palette name city project volume audio_codec
network_status directory_notice pixel_at dirty_x
""".split()


def find_compiler():
    sdk = os.environ.get('WASI_SDK_PATH')
    if sdk:
        candidates = [pathlib.Path(sdk)/'bin'/name for name in ('clang', 'clang-23')]
        for compiler in candidates:
            if compiler.is_file():
                return str(compiler), False
        raise SystemExit(f'WASI_SDK_PATH has no clang: {sdk}')
    if shutil.which('emcc'):
        return shutil.which('emcc'), True
    for name in ('clang-wasm', 'clang'):
        compiler = shutil.which(name)
        if compiler and shutil.which('wasm-ld'):
            targets = subprocess.check_output([compiler, '--print-targets'], text=True)
            if 'wasm32' in targets:
                return compiler, False
    return None, False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--inline', type=pathlib.Path)
    args = parser.parse_args()
    dest = ROOT/'simulator/roamer.wasm'
    compiler, emcc = find_compiler()
    if compiler:
        with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
            out = pathlib.Path(temp)/dest.name
            emcc_flags = [
                '--no-entry', '-sSTANDALONE_WASM', '-sERROR_ON_UNDEFINED_SYMBOLS=0',
                '-sSTACK_SIZE=32768', '-sINITIAL_MEMORY=262144', '-sMAXIMUM_MEMORY=262144',
            ] if emcc else []
            subprocess.run([
                compiler, '--target=wasm32', '-std=c++17', '-O2', '-nostdlib',
                '-fno-exceptions', '-fno-rtti', '-fno-builtin', '-mbulk-memory', *emcc_flags,
                '-I'+str(ROOT/'include'), str(ROOT/'src/roamer.cpp'), str(ROOT/'src/station_catalog.cpp'),
                '-Wl,--no-entry', '-Wl,--allow-undefined', '-Wl,--export-memory',
                '-Wl,--initial-memory=262144', '-Wl,--max-memory=262144', '-Wl,-z,stack-size=32768',
                *['-Wl,--export=roamer_'+f for f in FUNCTIONS], '-o', str(out),
            ], check=True)
            out.chmod(0o644)
            out.replace(dest)
    else:
        print('No WASM compiler found. Using simulator/roamer.wasm.')
    fragment = (ROOT/'simulator/template.html').read_text().replace(
        '__CATALOG_JSON__', (ROOT/'assets/catalog.json').read_text().replace('<', '\\u003c')).replace(
        '__WASM_BASE64__', base64.b64encode(dest.read_bytes()).decode())
    (ROOT/'simulator/index.html').write_text(
        '<!doctype html><html lang="zh-CN"><meta charset="utf-8">'
        '<meta name="viewport" content="width=device-width,initial-scale=1">'
        '<title>Pixel Roamer · Cardputer simulator</title>'
        '<style>body{margin:0;background:#e9e9e3;min-height:100vh;display:grid;align-items:center}</style>'
        '<body>'+fragment+'</body></html>')
    if args.inline:
        raise SystemExit('Live radio preview is a standalone app; open simulator/index.html or tools/preview_server.py')
    print(f'WASM: {dest.stat().st_size} bytes; preview: {len(fragment.encode())} bytes')


if __name__ == '__main__':
    main()
