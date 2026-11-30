"""Mock network checks for catalog pacing, health reports and firmware export."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))

import audit_catalog as audit
import catalog
import preview_server
from recordings_test import aac_fixture
from relay_server_test import start_server


def test_rate_limit():
    clock = [30.]
    def advance(duration):
        clock[0] += duration
    limiter = audit.RateLimit(5, 2, clock=lambda:clock[0], sleep=advance)
    starts = []
    for url in ('http://one.test:80/1','http://two.test/2','https://one.test:3443/3','http://two.test/4'):
        limiter.wait(url)
        starts.append(round(clock[0]-30,3))
    assert starts == [0., .2, .5, .7]


def test_directory_inputs():
    paths = [ROOT/'assets/catalog.json',ROOT/'assets/global-catalog.json']
    stations = audit.load_stations(paths)
    assert len(stations)>=28000
    urls = list(audit.ordered_routes(stations))
    assert len(urls)>25000 and len(set(urls)) == len(urls)
    assert len(urls)<sum(len(station['urls']) for station in stations)
    assert audit.canonical_url('HTTPS://EXAMPLE.TEST:443/live?q=1#anchor') == 'https://example.test/live?q=1'
    assert audit.canonical_url('https://token@example.test/live') is None
    assert audit.canonical_url('http://[2001:db8::1]:8080/live') == 'http://[2001:db8::1]:8080/live'


def test_http_and_reports(output):
    mp3 = (ROOT/'assets/test-tone.mp3').read_bytes()
    sync = catalog.mp3_sync(mp3)[0]
    mp3 = mp3[sync:sync+10000]
    ffmpeg = shutil.which('ffmpeg')
    aac = aac_fixture(ffmpeg)
    if not ffmpeg:
        aac *= 120
    starts = []
    in_flight = maximum = 0
    lock = threading.Lock()

    class Radio(BaseHTTPRequestHandler):
        def do_GET(self):
            nonlocal in_flight, maximum
            with lock:
                in_flight += 1
                maximum = max(maximum,in_flight)
                starts.append((time.monotonic(),self.headers['Host'].split(':')[0],self.path))
            try:
                if self.path=='/redirect':
                    self.send_response(302)
                    self.send_header('Location','/station')
                    self.end_headers()
                    return
                if self.path=='/blocked':
                    self.send_response(302)
                    self.send_header('Location','file:///tmp/private')
                    self.end_headers()
                    return
                status = 404 if self.path=='/missing' else 200
                content = 'text/html' if self.path in ('/wrong','/missing') else (
                    'audio/aac' if self.path=='/aac' else 'audio/mpeg')
                self.send_response(status)
                self.send_header('Content-Type',content)
                self.send_header('icy-name','Fixture')
                self.send_header('icy-br','not-a-number' if self.path=='/hint' else '128')
                if self.path=='/bad-icy':
                    self.send_header('icy-metaint','9999999')
                self.end_headers()
                time.sleep(.12)
                if self.path=='/stall':
                    time.sleep(.7)
                data = aac if self.path=='/aac' else mp3
                self.wfile.write(b'<html>fake audio</html>' if self.path=='/fake' else data)
            except (BrokenPipeError,ConnectionResetError):
                pass
            finally:
                with lock:
                    in_flight -= 1
        def log_message(self,*args):
            pass

    upstream = ThreadingHTTPServer(('127.0.0.1',0),Radio)
    base = start_server(upstream)
    localhost = base.replace('127.0.0.1','localhost')
    initial = dict(countryCode='US',country='United States',genre='Jazz',hasGeo=True,
                   latitude=38,longitude=-100,displayName='',displayCountry='US')
    stations = [
        dict(initial,id='a',name='Jazz 🎷 </script><script>alert(1)</script>',
             urls=[base+'/redirect',base+'/station']),
        dict(initial,id='b',name='Duplicate route',urls=[base+'/station']),
        dict(initial,id='c',name='AAC',urls=[localhost+'/aac']),
        dict(initial,id='d',name='Failures',urls=[base+'/wrong',base+'/blocked',base+'/missing',
             localhost+'/fake',localhost+'/bad-icy',localhost+'/stall']),
        dict(initial,id='e',name='ICY hint',urls=[localhost+'/hint']),
    ]
    try:
        denied = audit.probe(base+'/station',audit.RateLimit(1000,1000),.5)
        assert not denied['ok'] and 'non-public' in denied['error']
        report = audit.audit(stations, workers=4, rate=20, host_rate=8, timeout=.4, allow_private=True)
    finally:
        upstream.shutdown();upstream.server_close()
    assert 1 < maximum <= 4, (maximum,starts)
    for before,after in zip(starts,starts[1:]):
        assert after[0]-before[0]>=.025, starts
    for host in ('127.0.0.1','localhost'):
        local = [ts for ts,h,_ in starts if h==host]
        assert all(b-a>=.095 for a,b in zip(local,local[1:])), local
    by_path = {route['url'].rsplit('/',1)[1]:route for route in report['routes']}
    assert report['summary']['routes']==10 and report['summary']['healthyStations']==4, report['summary']
    assert by_path['redirect']['status']==200 and by_path['redirect']['redirects'][0]['status']==302
    assert by_path['redirect']['finalUrl']==base+'/station'
    assert 70 <= by_path['station']['firstPacketMs'] < 500, by_path['station']
    assert by_path['aac']['codec']=='AAC' and by_path['station']['codec']=='MP3'
    assert by_path['missing']['status']==404 and by_path['wrong']['contentType']=='text/html'
    assert by_path['blocked']['redirects'][0]['to']=='file:///tmp/private'
    assert 'Invalid icy-metaint' in by_path['bad-icy']['warnings']
    assert 'Invalid icy-br' in by_path['hint']['warnings']
    assert not by_path['fake']['ok'] and not by_path['stall']['ok']
    curated = audit.curate(stations,report,12)
    assert len(curated['stations']) == 3
    assert sum(base+'/station' in s['urls'] for s in curated['stations'])==1
    assert all(s['id']!='c' for s in audit.curate(stations,report,12,excluded_ids=['c'])['stations'])
    # Force the non-BMP catalog name into the header format check regardless of ranking jitter.
    only = audit.curate(stations[:1],report,1)
    assert only['stations'][0]['urls']==[base+'/station']
    report_path = output/'audit'
    audit.write_outputs(report_path,report,only)
    assert json.loads((report_path/'health.json').read_text())==report
    document = (report_path/'health.html').read_text()
    assert '\\u003c/script>\\u003cscript>alert(1)' in document
    header = report_path/'firmware/stations_data.h'
    assert header.is_file()
    source = output/'pack.cpp'
    source.write_text('#include "stations_data.h"\nint main(){return catalog::COUNT!=1;}\n')
    subprocess.run(['c++','-std=c++17','-I',str(header.parent),'-I',str(ROOT/'include'),
                    str(source),'-o',str(output/'pack')],check=True)
    subprocess.run([str(output/'pack')],check=True)
    server = preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':[]}),
                                          data_dir=output)
    url = start_server(server)
    try:
        with urlopen(url+'/audit') as response:
            assert response.headers.get_content_type()=='text/html' and response.read()==document.encode()
        with urlopen(url+'/audit/health.json') as response:
            assert json.load(response)==report
    finally:
        server.shutdown();server.server_close()


if __name__ == '__main__':
    test_rate_limit()
    test_directory_inputs()
    with tempfile.TemporaryDirectory() as path:
        test_http_and_reports(Path(path))
    print('PASS 28k+ inputs, concurrent global/per-host pacing, HTTP/ICY/AAC/MP3 and firmware-ready reports')
