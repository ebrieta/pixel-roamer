"""Offline schedule, ICY MP3 and ADTS capture, playback and clip export."""
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from zoneinfo import ZoneInfo

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))

import catalog
import preview_server
from recordings import Recorder, weekly_after
from relay_server_test import json_request, start_server


def aac_fixture(ffmpeg):
    if ffmpeg:
        return subprocess.check_output([ffmpeg, '-v', 'error', '-f', 'lavfi', '-i',
            'sine=frequency=523:sample_rate=44100', '-t', '3', '-c:a', 'aac',
            '-f', 'adts', 'pipe:1'])
    # Valid ADTS framing is sufficient when the external decoder is unavailable.
    return bytes.fromhex('fff150400d1ffc') + bytes(97)


def with_icy(data, interval):
    meta = b"StreamTitle='Fixture track';"
    size = (len(meta) + 15) // 16
    return b''.join(chunk + (bytes([size]) + meta.ljust(size*16,b'\0') if len(chunk)==interval else b'')
                    for chunk in (data[i:i+interval] for i in range(0,len(data),interval)))


def read(url, *, range_value=None, status=200):
    req = Request(url,headers={'Range':range_value} if range_value else {})
    try:
        response = urlopen(req,timeout=5)
    except HTTPError as error:
        response = error
    with response:
        assert response.status == status, (url,response.status)
        return response.headers, response.read()


def test_recurrence():
    zone = ZoneInfo('America/New_York')
    anchor = datetime(2026,3,1,9,30,tzinfo=zone).timestamp()
    next_start = weekly_after(anchor,zone,anchor)
    assert next_start-anchor == 7*86400-3600
    assert datetime.fromtimestamp(next_start,zone).hour == 9
    assert datetime.fromtimestamp(weekly_after(anchor,zone,next_start+14*86400),zone).day == 29


def test_capture(directory):
    ffmpeg = shutil.which('ffmpeg')
    aac = aac_fixture(ffmpeg)
    mp3 = (ROOT/'assets/test-tone.mp3').read_bytes()
    sync_offset, _ = catalog.mp3_sync(mp3)
    mp3 = with_icy(mp3[sync_offset:],1024)
    assert catalog.adts_sync(aac if ffmpeg else aac*20)

    class Mock(BaseHTTPRequestHandler):
        def do_GET(self):
            is_mp3 = self.path == '/station.mp3'
            self.send_response(200)
            self.send_header('Content-Type','audio/mpeg' if is_mp3 else 'audio/aac')
            if is_mp3:
                self.send_header('icy-metaint','1024')
            self.end_headers()
            fixture = mp3 if is_mp3 else aac if ffmpeg else aac*2000
            try:
                for i in range(0,len(fixture),1024):
                    self.wfile.write(fixture[i:i+1024])
                    time.sleep(.025)
            except (BrokenPipeError,ConnectionResetError):
                pass
        def log_message(self,*args):
            pass

    upstream = ThreadingHTTPServer(('127.0.0.1',0),Mock)
    relay = preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':[]}),
                                         allow_private=True,data_dir=directory)
    upstream_url, base = start_server(upstream), start_server(relay)
    try:
        start = time.time()+.3
        common = dict(start=start,duration=2,timezone='UTC')
        for stem in ('mp3','aac'):
            json_request(base,'/api/recordings/schedule',
                         dict(common,name=f'Evening / {stem}',url=f'{upstream_url}/station.{stem}'),status=201)
        weekly = json_request(base,'/api/recordings/schedule',
            dict(common,name='Weekly',url=f'{upstream_url}/station.mp3',start=start+3600,repeat='weekly'),status=201)['job']
        json_request(base,'/api/recordings/schedule',dict(common,name='Invalid',url='file:///tmp/aac'),status=400)
        json_request(base,'/api/recordings/schedule',
                     dict(common,name='Zone',url=upstream_url,timezone='../not-a-zone'),status=400)
        status = {}
        for _ in range(80):
            status = json_request(base,'/api/recordings')
            if len(status['recordings']) == 2 and all(row.get('file') for row in status['recordings']):
                break
            time.sleep(.1)
        assert len(status['recordings']) == 2, status
        assert all(run['status'] in ('complete','partial') and run.get('file') for run in status['recordings']), status
        for run in status['recordings']:
            ext = run['codec'].lower()
            assert f'-evening-{ext}-' in run['file'] and run['file'].endswith('.'+ext)
            path = f"{base}/api/recordings/{run['id']}"
            headers, whole = read(path+'/download')
            assert 'attachment' in headers['Content-Disposition'] and b'StreamTitle=' not in whole
            sync = catalog.mp3_sync if ext=='mp3' else catalog.adts_sync
            assert sync(whole)[0] == 0
            if ffmpeg:
                assert len(run['peaks']) >= 100 and max(run['peaks']) > .01, run
            headers, partial = read(path+'/audio',range_value='bytes=10-99',status=206)
            assert headers['Content-Range'] == f'bytes 10-99/{len(whole)}' and partial == whole[10:100]
            _, suffix = read(path+'/audio',range_value='bytes=-32',status=206)
            assert suffix == whole[-32:]
            read(path+'/audio',range_value='bytes=999999999-',status=416)
            _, clip = read(path+'/clip?start=0.1&end=0.45')
            assert 0 < len(clip) < len(whole) and sync(clip)[0] == 0 and clip in whole
            read(path+'/clip?start=0.4&end=0.1',status=400)
    finally:
        relay.shutdown();relay.server_close()
        upstream.shutdown();upstream.server_close()
    restarted = Recorder(directory)
    try:
        packet = restarted.snapshot()
        assert len(packet['recordings']) == 2 and packet['jobs'] == [weekly]
        restarted.cancel(weekly['id'])
        assert restarted.snapshot()['jobs'] == []
    finally:
        restarted.close()


def test_scheduler_restart(directory):
    clock = [1_800_000_000.]
    recorder = Recorder(directory,clock=lambda:clock[0])
    job = recorder.add(dict(name='Missed',url='https://example.test/aac',
                            start=clock[0]+60,duration=10))
    recorder.close()
    clock[0] += 80
    recorder = Recorder(directory,clock=lambda:clock[0])
    try:
        recorder.tick()
        packet = recorder.snapshot()
        assert packet['jobs'] == [] and len(packet['recordings']) == 1
        assert packet['recordings'][0]['status'] == 'missed' and packet['recordings'][0]['job'] == job['id']
        recorder.tick()
        assert len(recorder.snapshot()['recordings']) == 1
    finally:
        recorder.close()

    path = directory/'schedule.json'
    state = json.loads(path.read_text())
    run = next(iter(state['recordings'].values()))
    run['status'] = 'recording'
    partial = directory/'recordings'/(run['stem']+'.mp3.part')
    source = (ROOT/'assets/test-tone.mp3').read_bytes()
    offset, _ = catalog.mp3_sync(source)
    partial.write_bytes(source[offset:offset+6000]+b'broken')
    path.write_text(json.dumps(state))
    recorder = Recorder(directory,clock=lambda:clock[0])
    try:
        recovered = recorder.snapshot()['recordings'][0]
        assert recovered['status'] == 'interrupted' and recovered['bytes'] < 6000
        assert recorder.get(recovered['id'])[1].is_file() and not partial.exists()
    finally:
        recorder.close()


def test_unrecovered_drop_marks_partial(directory):
    """If an upstream drops inside the recording window and fails to reconnect before
    the deadline, the captured clip must be reported as partial rather than complete."""
    source = (ROOT/'assets/test-tone.mp3').read_bytes()
    offset, _ = catalog.mp3_sync(source)
    short_chunk = source[offset:offset+4096]
    attempts = [0]

    import threading
    class DropHandler(BaseHTTPRequestHandler):
        def do_GET(self):
            attempts[0] += 1
            if attempts[0] == 1:
                self.send_response(200)
                self.send_header('Content-Type', 'audio/mpeg')
                self.end_headers()
                self.wfile.write(short_chunk)
                self.wfile.flush()
            else:
                self.send_response(503)
                self.end_headers()
        def log_message(self, *args): pass

    upstream = ThreadingHTTPServer(('127.0.0.1', 0), DropHandler)
    threading.Thread(target=upstream.serve_forever, daemon=True).start()
    recorder = Recorder(directory, allow_private=True)
    try:
        job = recorder.add(dict(
            name='Drop Test',
            url=f'http://127.0.0.1:{upstream.server_port}/drop.mp3',
            start=time.time() - 0.1,
            duration=1,
        ))
        recorder.tick()
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            snap = recorder.snapshot()
            if snap['recordings'] and snap['recordings'][0]['status'] != 'recording':
                break
            time.sleep(0.05)
        rec = recorder.snapshot()['recordings'][0]
        assert rec['status'] == 'partial', f"expected partial after unrecovered drop, got {rec}"
        assert rec['error'] and rec['bytes'] > 0
        assert recorder.get(rec['id'])[1].is_file()
    finally:
        recorder.close()
        upstream.shutdown(); upstream.server_close()


if __name__ == '__main__':
    test_recurrence()
    with tempfile.TemporaryDirectory() as directory:
        test_capture(Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_scheduler_restart(Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_unrecovered_drop_marks_partial(Path(directory))
    print('PASS weekly DST, restart recovery, partial drop guard, ICY MP3 and ADTS recording, waveform, HTTP range and clips')
