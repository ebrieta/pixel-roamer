"""Test real Helix framing/PCM integrity using caller-supplied ADTS recordings."""
from pathlib import Path
import subprocess
import sys
import tempfile
root = Path(__file__).resolve().parents[1]
lib = root / '.pio/libdeps/cardputer_adv_net/ESP8266Audio/src'
inputs = [str(Path(arg).resolve(strict=True)) for arg in sys.argv[1:]]
if not inputs:
    raise SystemExit('Usage: python3 tools/test_aac_host.py input.aac [input2.aac]')
flags = ['-O2', '-DARDUINO', '-DROAMER_AAC_NO_SBR=1', '-Wno-unknown-pragmas',
         '-I'+str(root/'tests/host'), '-I'+str(root/'include'), '-I'+str(lib), '-I'+str(lib/'libhelix-aac')]
with tempfile.TemporaryDirectory(prefix='roamer-aac-') as temp:
    objects = []
    for source in sorted((lib/'libhelix-aac').glob('*.c')):
        obj = str(Path(temp)/(source.stem+'.o'))
        subprocess.run(['cc', *flags, '-c', str(source), '-o', obj], check=True)
        objects.append(obj)
    for test in ['aac_native_test', 'framed_aac_test']:
        exe = str(Path(temp)/test)
        extra = [] if test == 'aac_native_test' else [str(lib/'AudioGeneratorAAC.cpp'), str(lib/'AudioLogger.cpp')]
        subprocess.run(['c++', '-std=c++17', *flags, str(root/'tests'/(test+'.cpp')), *extra, *objects, '-o', exe], check=True)
        if test == 'aac_native_test':
            subprocess.run([exe, *inputs], check=True)
        else:
            for recording in inputs:
                subprocess.run([exe, recording], check=True)
