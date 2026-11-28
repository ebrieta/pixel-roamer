"""Build and run standalone C++17, Python and Node host tests."""
import argparse
import filecmp
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT/'tests'
CORE = ['src/roamer.cpp', 'src/station_catalog.cpp']
AAC_FIXTURE_TESTS = {'aac_native_test', 'framed_aac_test'}


def run(*args, **options):
    subprocess.run(args, cwd=ROOT, check=True, **options)


def find_node():
    code_app = Path('/Applications/Visual Studio Code.app/Contents')
    candidates = [
        os.environ.get('NODE'), shutil.which('node'), shutil.which('nodejs'),
        code_app/'Resources/app/node', code_app/'Resources/app/bin/node',
        '/usr/share/code/resources/app/node', '/usr/share/code/resources/app/bin/node',
        *Path.home().glob('.vscode-server/bin/*/node'),
        *Path.home().glob('.vscode-server/cli/servers/*/server/node'),
        *ROOT.glob('build/*/node-*/bin/node'),
        code_app/'MacOS/Electron',
        code_app/'Frameworks/Code Helper.app/Contents/MacOS/Code Helper',
        '/usr/share/code/code',
    ]
    for item in candidates:
        if not item:
            continue
        executable = shutil.which(str(item))
        if executable:
            env = os.environ.copy()
            if Path(executable).name in ('Electron', 'Code Helper', 'code'):
                env['ELECTRON_RUN_AS_NODE'] = '1'
            try:
                result = subprocess.run(
                    [executable, '-p', 'process.versions.node'], env=env,
                    capture_output=True, text=True, timeout=5,
                )
            except (OSError, subprocess.TimeoutExpired):
                continue
            if result.returncode == 0 and result.stdout.strip().partition('.')[0].isdigit():
                return executable, env
    return None, None


def find_m5gfx():
    candidates = [
        os.environ.get('M5GFX_SRC'),
        *ROOT.glob('.pio/libdeps/*/M5GFX/src'),
        *ROOT.glob('build/*/M5GFX*/src'),
    ]
    for src in candidates:
        if src and (Path(src)/'lgfx/v1/misc/colortype.hpp').is_file():
            return Path(src).resolve()
    raise SystemExit('display_color_test requires pinned M5GFX headers. Install the PlatformIO dependencies or set M5GFX_SRC to M5GFX/src.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--ubsan', action='store_true', help='Enable fail-fast UndefinedBehaviorSanitizer in C++ tests.')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    flags = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread', '-Iinclude']
    if args.ubsan:
        flags += ['-fsanitize=undefined', '-fno-sanitize-recover=undefined']
    cpp_count = 0
    traces = []
    build = ROOT/'build'
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='host-tests-', dir=build) as temp:
        compiler_env = {**os.environ, 'TMPDIR': temp}
        # Standalone tests, including v025_modules_test.cpp, are registered by filename.
        for test in sorted(TESTS.glob('*_test.cpp')):
            if test.stem in AAC_FIXTURE_TESTS:
                continue
            variants = ('plain', 'packed') if test.stem in ('core_test', 'framebuffer_parity_test') else ('plain',)
            for variant in variants:
                name = test.stem+'-'+variant
                executable = Path(temp)/name
                print(f'== {name} ==', flush=True)
                extra, sources, inputs = [], [], []
                if variant == 'packed':
                    extra += ['-DROAMER_PACKED_FRAMEBUFFER=1']
                if test.stem in ('core_test', 'framebuffer_parity_test', 'display_color_test'):
                    sources += CORE
                if test.stem == 'preset_banks_test':
                    sources += ['src/station_catalog.cpp']
                if test.stem == 'display_color_test':
                    extra += ['-isystem', str(find_m5gfx())]
                if test.stem == 'source_routes_test':
                    inputs += ['assets/test-tone.mp3']
                if test.stem == 'framebuffer_parity_test':
                    trace = executable.with_suffix('.trace')
                    traces.append(trace)
                    inputs.append(str(trace))
                run(*compiler, *flags, *extra, str(test), *sources, '-o', str(executable), env=compiler_env)
                run(str(executable), *inputs)
                cpp_count += 1
        if not filecmp.cmp(traces[0], traces[1], shallow=False):
            raise SystemExit('Plain and packed framebuffer traces differ.')
        print('PASS plain and packed framebuffer traces match', flush=True)
    py_tests = sorted(TESTS.glob('*_test.py'))
    for test in py_tests:
        print(f'== {test.name} ==', flush=True)
        run(sys.executable, '-B', str(test))
    node, env = find_node()
    js_tests = sorted(TESTS.glob('*.mjs'))
    if node:
        for test in js_tests:
            print(f'== {test.name} ==', flush=True)
            run(node, str(test), env=env)
    else:
        print(f'SKIP {len(js_tests)} Node suites. Install Node.js or set NODE to its executable.')
    print(f'PASS {cpp_count} C++ runs, {len(py_tests)} Python suites, and {len(js_tests) if node else 0} Node suites.')
    print('The two Helix fixture tests use tools/test_aac_host.py with ADTS recordings.')


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(f'Test command failed ({error.returncode}): {shlex.join(map(str,error.cmd))}')
