"""Tests for the buffered companion relay (/relay) and device search/region APIs."""
import http.server
import json
import pathlib
import sys
import threading
import urllib.error
import urllib.parse
import urllib.request

ROOT=pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import catalog
import preview_server

MP3_BYTES=(ROOT/'assets/test-tone.mp3').read_bytes()
assert len(MP3_BYTES)>32768


def make_adts_frame(payload_len=64):
    total=7+payload_len
    # Sync 0xFFF, MPEG-4, layer 0, no CRC (1), profile AAC-LC (1), 44.1kHz (4), stereo (2)
    b0=0xFF
    b1=0xF1
    b2=(1<<6)|(4<<2)|0
    b3=(2<<6)|((total>>11)&0x03)
    b4=(total>>3)&0xFF
    b5=((total&0x07)<<5)|0x1F
    b6=0xFC
    return bytes([b0,b1,b2,b3,b4,b5,b6])+bytes([0x5A]*payload_len)


def test_frame_aligner():
    # MP3: feed 2 full frames + half of 3rd (handles 417/418 padding-bit frames)
    sync_info=catalog.mp3_sync(MP3_BYTES)
    assert sync_info is not None
    sync=sync_info[0]
    flen1=catalog.mp3_header(MP3_BYTES,sync)[0]
    flen2=catalog.mp3_header(MP3_BYTES,sync+flen1)[0]
    flen3=catalog.mp3_header(MP3_BYTES,sync+flen1+flen2)[0]
    two_and_half=MP3_BYTES[sync:sync+flen1+flen2+flen3//2]
    aligner=preview_server._FrameAligner('MP3')
    out1=aligner.feed(two_and_half)
    assert len(out1)==flen1+flen2,f'expected {flen1+flen2}, got {len(out1)}'
    assert len(aligner.buf)==flen3//2
    # Resetting on reconnect discards the incomplete half-frame cleanly
    aligner.reset()
    assert len(aligner.buf)==0
    out2=aligner.feed(MP3_BYTES[sync:sync+flen1])
    assert len(out2)==flen1

    # ADTS: feed 2.5 frames, then remainder
    f1=make_adts_frame(40)
    f2=make_adts_frame(52)
    f3=make_adts_frame(36)
    a=preview_server._FrameAligner('AAC')
    part=a.feed(f1+f2+f3[:15])
    assert part==f1+f2
    rest=a.feed(f3[15:])
    assert rest==f3


def test_device_catalog_endpoints():
    stations=[
        {'id':'bj-1','name':'Beijing Classical FM','displayName':'BEIJING CLASSICAL','country':'China','countryCode':'CN','genre':'CLASSICAL','longitude':116.4,'latitude':39.9,'hasGeo':True,'bitrate':128,'urls':['https://example.com/bj.mp3']},
        {'id':'tk-1','name':'Tokyo Smooth Jazz','displayName':'TOKYO JAZZ','country':'Japan','countryCode':'JP','genre':'JAZZ','longitude':139.7,'latitude':35.7,'hasGeo':True,'bitrate':96,'urls':['https://example.com/tk.mp3']},
        {'id':'ny-1','name':'New York Jazz Club','displayName':'NYC JAZZ','country':'United States','countryCode':'US','genre':'JAZZ','longitude':-74.0,'latitude':40.7,'hasGeo':True,'bitrate':64,'urls':['http://example.com/ny.mp3']},
        {'id':'ld-1','name':'London News Radio','displayName':'LONDON NEWS','country':'United Kingdom','countryCode':'GB','genre':'NEWS','longitude':-0.1,'latitude':51.5,'hasGeo':True,'bitrate':128,'urls':['https://example.com/ld.mp3']},
    ]
    srv=preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':stations}),allow_private=True)
    t=threading.Thread(target=srv.serve_forever,daemon=True);t.start()
    try:
        base=f'http://127.0.0.1:{srv.server_port}'
        with urllib.request.urlopen(f'{base}/api/device/search?q=jazz&offset=0',timeout=5) as resp:
            data=json.loads(resp.read().decode())
        assert data['total']==2
        assert len(data['stations'])==2
        # HTTPS station sorts before HTTP station
        assert data['stations'][0]['id']=='tk-1'
        assert data['stations'][1]['id']=='ny-1'
        assert data['stations'][0]['cc']=='JP'

        with urllib.request.urlopen(f'{base}/api/device/search?q=jazz&offset=1',timeout=5) as resp:
            page2=json.loads(resp.read().decode())
        assert page2['total']==2 and len(page2['stations'])==1 and page2['stations'][0]['id']=='ny-1'

        # Nearest to Beijing (116.4, 39.9): Beijing -> Tokyo -> London -> New York
        with urllib.request.urlopen(f'{base}/api/device/region?lon=116.4&lat=39.9&offset=0',timeout=5) as resp:
            reg=json.loads(resp.read().decode())
        assert reg['total']==4
        assert [s['id'] for s in reg['stations']]==['bj-1','tk-1','ld-1','ny-1']

        # Zoom-aware viewport clustering + city geocoding + CJK transliteration + random + bad-URL downrank
        stations_extra=stations+[
            {'id':'sh-1','name':'上海经典947','displayName':'CN RADIO','country':'China','countryCode':'CN','genre':'CLASSICAL','longitude':0,'latitude':0,'hasGeo':False,'bitrate':128,'urls':['https://example.com/sh.mp3']},
            {'id':'bj-2','name':'北京音乐广播 FM97.4','displayName':'CN RADIO','country':'China','countryCode':'CN','genre':'POP','longitude':0,'latitude':0,'hasGeo':False,'bitrate':96,'urls':['https://example.com/bj2.mp3']},
        ]
        st2=preview_server.Store({'stations':stations_extra})
        srv2=preview_server.create_server(('127.0.0.1',0),st2,allow_private=True)
        t2=threading.Thread(target=srv2.serve_forever,daemon=True);t2.start()
        try:
            b2=f'http://127.0.0.1:{srv2.server_port}'
            with urllib.request.urlopen(f'{b2}/api/device/region?lon=116.4&lat=39.9&zoom=2&limit=24',timeout=5) as resp:
                z2=json.loads(resp.read().decode())
            assert z2['inView']>=3,z2
            ids=[s['id'] for s in z2['stations']]
            assert 'bj-1' in ids and 'sh-1' in ids and 'bj-2' in ids
            # Verify CJK transliteration turned pure Chinese titles into readable ASCII callsigns
            sh_entry=next(s for s in z2['stations'] if s['id']=='sh-1')
            assert 'SHANGHAI' in sh_entry['n'] and 'CLASSIC' in sh_entry['n'],sh_entry['n']
            bj2_entry=next(s for s in z2['stations'] if s['id']=='bj-2')
            assert 'BEIJING' in bj2_entry['n'] and 'MUSIC' in bj2_entry['n'],bj2_entry['n']
            # Beijing cluster should report cluster count >= 2 at continental zoom
            bj_entry=next(s for s in z2['stations'] if s['id'] in ('bj-1','bj-2') and s['c']>=2)
            assert bj_entry['c']>=2
            # Marking bj-1 URL as bad pushes bj-2 ahead of bj-1 in the Beijing cell
            st2.mark_bad_url('https://example.com/bj.mp3')
            with urllib.request.urlopen(f'{b2}/api/device/region?lon=116.4&lat=39.9&zoom=2&limit=24',timeout=5) as resp:
                z2b=json.loads(resp.read().decode())
            assert z2b['stations'][0]['id']=='bj-2',z2b['stations'][0]
            # Random endpoint returns a valid compact station
            with urllib.request.urlopen(f'{b2}/api/device/random',timeout=5) as resp:
                rnd=json.loads(resp.read().decode())
            assert rnd['station'] and rnd['station']['id'] in {s['id'] for s in stations_extra}
            try:
                urllib.request.urlopen(f'{b2}/api/device/region?lon=116.4&lat=39.9&zoom=9',timeout=5)
                raise AssertionError('Expected 400 for invalid zoom')
            except urllib.error.HTTPError as err:
                assert err.code==400
        finally:
            srv2.shutdown();srv2.server_close()

        # Invalid coordinates rejected with 400
        try:
            urllib.request.urlopen(f'{base}/api/device/region?lon=999&lat=0',timeout=5)
            raise AssertionError('Expected 400 for out-of-range longitude')
        except urllib.error.HTTPError as err:
            assert err.code==400
    finally:
        srv.shutdown();srv.server_close()


def start_flaky_upstream():
    """Serves 12 KiB of valid MP3 per connection then closes, forcing reconnect."""
    state={'connections':0}
    lock=threading.Lock()
    class Upstream(http.server.BaseHTTPRequestHandler):
        def log_message(self,*args):pass
        def do_GET(self):
            with lock:
                state['connections']+=1
            self.send_response(200)
            self.send_header('Content-Type','audio/mpeg')
            self.send_header('icy-br','128')
            self.end_headers()
            # Drop TCP cleanly after 12 KiB so BufferedRelay must silently reconnect.
            try:
                self.wfile.write(MP3_BYTES[:12288])
                self.wfile.flush()
            except OSError:
                pass
    srv=http.server.ThreadingHTTPServer(('127.0.0.1',0),Upstream)
    t=threading.Thread(target=srv.serve_forever,daemon=True)
    t.start()
    return srv,state


def main():
    test_frame_aligner()
    test_device_catalog_endpoints()
    upstream,up_state=start_flaky_upstream()
    up_url=f'http://127.0.0.1:{upstream.server_port}/live.mp3'

    # 1. Public-only relay blocks private/loopback upstream (SSRF guard) in BOTH passthrough and transcode modes
    for transcode in (0,64):
        public_relay=preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':[]}),allow_private=False,transcode_kbps=transcode)
        pt=threading.Thread(target=public_relay.serve_forever,daemon=True);pt.start()
        try:
            try:
                urllib.request.urlopen(f'http://127.0.0.1:{public_relay.server_port}/relay?url={urllib.parse.quote(up_url,safe="")}',timeout=5)
                raise AssertionError(f'Expected private upstream to be rejected (transcode={transcode})')
            except urllib.error.HTTPError as err:
                assert err.code==502,err.code
            try:
                urllib.request.urlopen(f'http://127.0.0.1:{public_relay.server_port}/relay?url=ftp://example.com/x',timeout=5)
                raise AssertionError(f'Expected invalid scheme to be rejected (transcode={transcode})')
            except urllib.error.HTTPError as err:
                assert err.code==400,err.code
        finally:
            public_relay.shutdown();public_relay.server_close()

    # 1b. Verify _run_transcode NEVER passes raw URL directly to ffmpeg (always pipes via verified_stream -> pipe:0)
    src_code=(ROOT/'tools/preview_server.py').read_text()
    idx_tc=src_code.index('def _run_transcode(')
    tc_body=src_code[idx_tc:idx_tc+1400]
    assert "'pipe:0'" in tc_body and "'-i',self.url" not in tc_body and "'-i', self.url" not in tc_body
    assert 'catalog.verified_stream' in tc_body

    # 2. Relay transparently survives upstream drops without breaking client HTTP stream
    relay=preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':[]}),allow_private=True,relay_buffer_kb=128)
    rt=threading.Thread(target=relay.serve_forever,daemon=True);rt.start()
    try:
        req_url=f'http://127.0.0.1:{relay.server_port}/relay?url={urllib.parse.quote(up_url,safe="")}'
        with urllib.request.urlopen(req_url,timeout=10) as resp:
            assert resp.status==200
            assert resp.headers.get_content_type()=='audio/mpeg'
            assert resp.headers.get('X-Roamer-Relay')=='1'
            got=bytearray()
            while len(got)<28000:
                chunk=resp.read(4096)
                assert chunk,'relay broke stream prematurely'
                got.extend(chunk)
        assert catalog.mp3_sync(got) is not None
        assert up_state['connections']>=3,f"expected seamless upstream reconnects, got {up_state['connections']}"
    finally:
        relay.shutdown();relay.server_close()
        upstream.shutdown();upstream.server_close()

    print(f"PASS companion relay: SSRF guard, MP3 framing, seamless reconnect across {up_state['connections']} upstream drops")


if __name__=='__main__':
    main()
