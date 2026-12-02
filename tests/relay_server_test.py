"""Tests for the buffered companion relay (/relay) and device search/region APIs."""
import http.server
import json
import math
import pathlib
import shutil
import socket
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from unittest import mock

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


def start_server(server):
    threading.Thread(target=server.serve_forever,daemon=True).start()
    return f'http://127.0.0.1:{server.server_port}'


def json_request(base,path,data=None,*,status=200,headers=None):
    request=urllib.request.Request(base+path,
                                  data=None if data is None else json.dumps(data).encode(),
                                  headers={'Content-Type':'application/json',**(headers or {})})
    try:
        response=urllib.request.urlopen(request,timeout=5)
    except urllib.error.HTTPError as error:
        response=error
    with response:
        assert response.status==status,(path,response.status,response.read())
        body=response.read()
        if path.startswith('/api/device/poll') and status==200:assert len(body)<512
        return json.loads(body)


def relay_path(url,extra=''):
    return '/relay?'+urllib.parse.urlencode({'url':url})+extra


def icy_block(title):
    data=b"StreamTitle='"+title.encode('utf-8')+b"';StreamUrl='';"
    blocks=(len(data)+15)//16
    return bytes([blocks])+data.ljust(blocks*16,b'\0')


def test_icy_filter():
    titles=[]
    parser=catalog.IcyFilter(3,titles.append,capture_metadata=True)
    block=icy_block("Björk's  \n曲\u202e "+'a'*150)
    wire=b'abc'+block+b'def\0ghi'+block+b'jkl'+icy_block('Next')
    assert b''.join(parser.feed(wire[i:i+1]) for i in range(len(wire)))==b'abcdefghijkl'
    assert len(titles)==2 and len(titles[0])==120
    assert titles[0].startswith("Björk's 曲 a") and parser.last_title=='Next'
    assert parser.last_metadata.startswith(b"StreamTitle='Next';")
    assert catalog.IcyFilter(0).feed(wire)==wire


def test_metadata_and_remote():
    interval=2048
    clean=MP3_BYTES[catalog.mp3_sync(MP3_BYTES)[0]:]
    seen_headers=[]
    finish_upstream=threading.Event()
    first='初めての曲'
    second='Björk – Jóga'
    wire=b''.join(clean[i:i+interval]+(icy_block(first) if i==0 else icy_block(second) if i==interval*5 else b'\0')
                  for i in range(0,192*interval,interval))

    class IcyUpstream(http.server.BaseHTTPRequestHandler):
        def log_message(self,*args):pass
        def do_GET(self):
            seen_headers.append(self.headers.get('Icy-MetaData'))
            self.send_response(200)
            self.send_header('Content-Type','audio/mpeg')
            self.send_header('icy-metaint',str(interval))
            self.end_headers()
            try:
                for i in range(0,len(wire),173):
                    self.wfile.write(wire[i:i+173])
                # Keep sending audio without new titles until the assertions finish,
                # so the relay also notices when its test client disconnects.
                silent_metadata_frame=clean[:interval]+b'\0'
                while not finish_upstream.wait(.05):
                    self.wfile.write(silent_metadata_frame)
            except OSError:pass

    upstream=http.server.ThreadingHTTPServer(('127.0.0.1',0),IcyUpstream)
    up_url=start_server(upstream)+'/icy.mp3'
    try:
        for transcode in (0,64) if shutil.which('ffmpeg') else (0,):
            srv=preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':[]}),
                                             allow_private=True,transcode_kbps=transcode)
            base=start_server(srv)
            try:
                with urllib.request.urlopen(base+'/remote',timeout=5) as response:
                    assert response.status==200 and response.headers.get_content_type()=='text/html'
                    assert b'Play on Cardputer' in response.read()
                assert json_request(base,'/api/device/poll?since=0')=={'seq':0,'cmd':None,'title':''}
                for invalid in (
                    {'cmd':'x'},{'cmd':[]},{'cmd':'tune','url':'file:///tmp/radio'},
                    {'cmd':'tune','url':'http://user@example.test/radio'},
                    {'cmd':'tune','url':'http://example.test/radio','bitrate':True},
                    {'cmd':'stop','value':1},{'cmd':'eq','value':'LOUD'},
                    {'cmd':'sleep','value':42},{'cmd':'volume','value':True},
                    {'cmd':'mute','value':1},{'cmd':'rec','value':'true'},
                ):
                    json_request(base,'/api/remote/cmd',invalid,status=400)
                json_request(base,'/api/remote/cmd',{'cmd':'stop'},status=403,
                             headers={'Origin':'http://untrusted.test'})
                tune=dict(cmd='tune',url=up_url,name='Japan FM',country='JP',bitrate=128)
                assert json_request(base,'/api/remote/cmd',tune)=={'ok':True,'seq':1}
                assert json_request(base,'/api/device/poll?since=0')['cmd']==tune
                assert json_request(base,'/api/device/poll?since=1')['cmd'] is None
                assert json_request(base,'/api/device/poll?since=7')['cmd'] is None
                for query in ('-1','1.5','abc','1&since=2',''):
                    json_request(base,'/api/device/poll?since='+query,status=400)

                state=dict(playing=True,station='Japan FM',url=up_url,vol=5,muted=False,
                           eq='WARM',sleepMin=14,rec=False,theme='classic')
                assert json_request(base,'/api/device/state',state)=={'ok':True}
                json_request(base,'/api/device/state',{'playing':1},status=400)
                json_request(base,'/api/device/state',{'vol':101},status=400)
                with urllib.request.urlopen(base+relay_path(up_url),timeout=8) as audio:
                    assert audio.headers.get('icy-metaint') is None
                    body=audio.read(18000)
                    assert b'StreamTitle=' not in body and catalog.mp3_sync(body)
                    if not transcode:assert body==clean[:len(body)]
                    now=json_request(base,'/api/nowplaying')
                    assert now.pop('deviceSeenAt')>0
                    health=now.pop('relay')
                    assert 0<=health['buffered']<=health['capacity']+8192 and health['bitrate']>0
                    assert now==dict(title=second,station='Japan FM',url=up_url,
                                     updatedAt=now['updatedAt'],device=state)
                    assert now['updatedAt']>0 and seen_headers[-1]=='1'
                    tracks=json_request(base,'/api/history')['items']
                    assert [t['title'] for t in tracks]==[second,first],tracks
                    assert all(t['station']=='Japan FM' and t['url']==up_url and t['ts']>0 for t in tracks)
                    long_url='https://example.test/'+'a'*360
                    cmd={'cmd':'tune','url':long_url,'name':'a'*65}
                    assert json_request(base,'/api/remote/cmd',cmd)=={'ok':True,'seq':2}
                    poll=json_request(base,'/api/device/poll?since=1')
                    assert poll['cmd']==cmd and second.startswith(poll['title'])
                    assert json_request(base,'/api/device/poll?since=2')['title']==second
                    queued=(
                        {'cmd':'volume','value':-1},{'cmd':'volume','value':1},
                        {'cmd':'eq','value':'FLAT'},{'cmd':'mute'},{'cmd':'sleep','value':0},
                        {'cmd':'rec'},{'cmd':'random'},{'cmd':'stop'}
                    )
                    for seq,data in enumerate(queued,3):
                        assert json_request(base,'/api/remote/cmd',data)['seq']==seq
                    # Commands must drain strictly in FIFO order, and init=1 must sync without replay.
                    assert json_request(base,'/api/device/poll?since=0&init=1')['cmd'] is None
                    assert json_request(base,'/api/device/poll?since=0&init=1')['seq']==10
                    for expected_seq,expected_cmd in enumerate(queued,3):
                        got=json_request(base,f'/api/device/poll?since={expected_seq-1}')
                        assert got['seq']==expected_seq and got['cmd']==expected_cmd,got
                    assert json_request(base,'/api/device/poll?since=10')['cmd'] is None
                    assert json_request(base,'/api/history/clear',{})=={'ok':True}
                    assert json_request(base,'/api/history')['items']==[]
                    json_request(base,'/api/device/state',{'playing':False})
                    assert json_request(base,'/api/nowplaying')['title']==''
                    assert json_request(base,'/api/device/poll?since=10')['title']==''
                    json_request(base,'/api/device/state',{'playing':True})
                    with urllib.request.urlopen(base+relay_path(up_url+'?preview=1','&preview=1'),timeout=8) as preview:
                        assert preview.headers['Access-Control-Allow-Origin']=='*'
                        assert catalog.mp3_sync(preview.read(18000))
                        assert json_request(base,'/api/nowplaying')['url']==up_url
                        assert json_request(base,'/api/relay/health')['activeRelays']>=2
                        json_request(base,'/api/device/state',{'playing':False})
                        assert json_request(base,'/api/nowplaying')['url']==up_url+'?preview=1'
            finally:
                srv.shutdown();srv.server_close()
    finally:
        finish_upstream.set()
        upstream.shutdown();upstream.server_close()


def test_device_search_and_region_pagination():
    template=dict(name='Test Radio',countryCode='US',hasGeo=True,bitrate=128,
                  urls=['https://example.test/radio'])
    coords=[(x,y) for x in range(-60,61,10) for y in range(-40,41,10)]
    coords.extend([(0,0),(77,0),(79,0),(180,0),(0,89)])
    stations=[dict(template,id=str(i),longitude=lon,latitude=lat)
              for i,(lon,lat) in enumerate(coords)]
    # Keep the fixture isolated from the curated stations merged into global catalogs.
    with mock.patch.object(preview_server,'CURATED_STATIONS',[]):
        store=preview_server.Store({'stations':stations})
    srv=preview_server.create_server(('127.0.0.1',0),store)
    base=start_server(srv)
    try:
        search='/api/device/search?q=test&full=1'
        default=json_request(base,search)
        assert default['total']==len(stations) and len(default['stations'])==12
        page=json_request(base,search+'&limit=24')
        assert page['stations'][:12]==default['stations'] and len(page['stations'])==24
        assert json_request(base,search+'&limit=99')==page
        assert json_request(base,search+'&limit=-1')['stations']==page['stations'][:1]
        next_page=json_request(base,search+'&limit=24&offset=24')
        assert next_page['offset']==24 and len(next_page['stations'])==24
        assert not {row['id'] for row in page['stations']} & {row['id'] for row in next_page['stations']}
        json_request(base,search+'&limit=invalid',status=400)
        for zoom,cone in enumerate((78,72,50,30,16,8,4,2)):
            route=f'/api/device/region?lon=0&lat=0&zoom={zoom}&limit=24'
            expected={s['id'] for s in stations if
                      math.cos(math.radians(s['longitude']))*math.cos(math.radians(s['latitude']))
                      >= math.cos(math.radians(cone))}
            seen=[]
            for offset in range(0,len(expected)+1,24):
                page=json_request(base,route+f'&offset={offset}')
                assert page['total']==page['inView']==len(expected)
                assert page['offset']==offset
                seen.extend(station['id'] for station in page['stations'])
                if offset==0 and zoom<=2:assert len(page['stations'])==24
            assert len(seen)==len(expected) and set(seen)==expected
        assert not json_request(base,'/api/device/region?lon=150&lat=-75&zoom=7')['stations']
    finally:
        srv.shutdown();srv.server_close()


def read_event(response, wanted):
    event=None
    data=None
    while line:=response.readline():
        if line.startswith(b'event: '):event=line[7:].strip().decode()
        elif line.startswith(b'data: '):data=json.loads(line[6:])
        elif line==b'\n':
            if event==wanted:return data
            event=data=None
    raise AssertionError(f'SSE disconnected before {wanted}')


def test_digital_twin():
    with tempfile.TemporaryDirectory() as tmp:
        path=pathlib.Path(tmp)/'catalog.json'
        initial={'stations':[], 'fetchedAt':'before-refresh'}
        station={'id':'fresh','name':'Fresh Radio','urls':['https://example.test/radio']}
        fresh={'stations':[station], 'fetchedAt':'after-refresh'}
        store=preview_server.Store(initial)
        srv=preview_server.create_server(('127.0.0.1',0),store,catalog_path=path)
        base=start_server(srv)
        try:
            for suffix,content_type in (
                ('','text/html'),('/remote.js','text/javascript'),('/remote.css','text/css'),
            ):
                with urllib.request.urlopen(base+'/remote'+suffix,timeout=5) as resp:
                    assert resp.headers.get_content_type()==content_type and resp.read()
            with urllib.request.urlopen(urllib.request.Request(base+'/remote',method='HEAD'),timeout=5) as resp:
                assert resp.status==200 and int(resp.headers['Content-Length'])>0 and not resp.read()
            with urllib.request.urlopen(base+'/api/geo/land',timeout=5) as resp:
                assert resp.headers['Cache-Control']=='max-age=86400'
                assert json.load(resp)['features']
            lights=json_request(base,'/api/geo/lights')
            assert len(lights['points'])==1600 and lights['scale']==32767
            assert all(len(row)==4 and 1<=row[-1]<=3 for row in lights['points'])
            # Exercise the in-container path without removing the firmware include.
            geo_store=preview_server.Store({'stations':[dict(station,hasGeo=True,longitude=10,latitude=20)]})
            with mock.patch.object(pathlib.Path,'read_text',side_effect=FileNotFoundError):
                fallback=preview_server._light_data(geo_store)
            assert len(fallback['points'])==1 and len(fallback['points'][0])==4
            banks=json_request(base,'/api/banks')
            assert len(banks)==9 and sum(len(bank['stations']) for bank in banks)==108
            assert banks[0]['name']=='Featured'
            assert all(row['urls'] for bank in banks for row in bank['stations'])
            health=dict(catalogCount=0,catalogUpdatedAt='before-refresh',activeRelays=0,bufferedBytes=0,
                        bufferCapacity=0,reconnects=0,transcodeKbps=0,refreshHours=0)
            assert json_request(base,'/api/relay/health')==health

            with urllib.request.urlopen(base+'/api/events',timeout=5) as events:
                assert events.headers.get_content_type()=='text/event-stream'
                assert events.headers['Cache-Control']=='no-cache'
                snapshot=read_event(events,'state')
                assert set(snapshot)=={'nowplaying','device','presets','historyCount','relay'}
                assert snapshot['device']=={'lastSeenAt':0} and snapshot['relay']==health
                assert len(snapshot['presets'])==9 and snapshot['historyCount']==0
                assert json_request(base,'/api/device/presets')=={'slots':snapshot['presets'],'rev':0}
                state=dict(lon=116.4,lat=39.9,zoom=7,bufPct=53,sd=True,rssi=-61,view=5,theme=2)
                started=time.monotonic()
                json_request(base,'/api/device/state',state)
                snapshot=read_event(events,'state')
                assert time.monotonic()-started<1
                assert snapshot['device']==dict(state,lastSeenAt=snapshot['device']['lastSeenAt'])
                assert snapshot['device']['lastSeenAt']>0
                for invalid in (
                    {'lon':181},{'lat':-91},{'zoom':8},{'bufPct':101},{'sd':1},{'rssi':1},{'view':6},
                ):
                    json_request(base,'/api/device/state',invalid,status=400)
                commands=[
                    {'cmd':'theme','value':-1},{'cmd':'preset','value':9},
                    {'cmd':'focus','lon':-179.3,'lat':42.4,'zoom':7},
                    dict(cmd='save_preset',slot=3,url=station['urls'][0],name='Fresh Radio',country='US',bitrate=128),
                    {'cmd':'clear_preset','slot':3},
                ]
                for seq,command in enumerate(commands,1):
                    assert json_request(base,'/api/remote/cmd',command)['seq']==seq
                    assert json_request(base,f'/api/device/poll?since={seq-1}')['cmd']==command
                    assert read_event(events,'state')['device']['zoom']==7
                    if seq>=4:
                        packet=read_event(events,'presets')
                        assert packet==json_request(base,'/api/device/presets')
                        assert packet['rev']==seq-3
                        slots=packet['slots']
                        assert slots[2]['occupied']==(seq==4)
                        if seq==4:assert slots[2]['url']==command['url']
                for invalid in (
                    {'cmd':'theme','value':4},{'cmd':'preset','value':0},
                    {'cmd':'focus','lon':0,'lat':0,'zoom':True},
                    {'cmd':'save_preset','slot':1,'url':'file:///tmp/radio'},
                    {'cmd':'clear_preset','slot':10},
                ):
                    json_request(base,'/api/remote/cmd',invalid,status=400)
                row={key:value for key,value in commands[3].items() if key!='cmd'}
                row.update(slot=9,occupied=True,id='fresh')
                # The firmware sends a full snapshot in the slots envelope.
                firmware_slots=[{'slot':slot,'occupied':False} for slot in range(1,9)]+[row]
                packet=json_request(base,'/api/device/presets',{'slots':firmware_slots})
                slots=packet['slots']
                assert set(packet)=={'slots','rev'} and packet['rev']==3
                assert len(slots)==9 and slots[-1]==row
                assert read_event(events,'presets')==packet
                assert json_request(base,'/api/device/presets')==packet
                assert json_request(base,'/api/device/presets',{'presets':firmware_slots})==packet
                assert json.loads(path.with_name('presets.json').read_text())==packet
                json_request(base,'/api/device/presets',{'presets':[row,row]},status=400)
                with mock.patch.object(preview_server.large_catalog,'fetch',return_value=fresh):
                    result=json_request(base,'/api/catalog/refresh',{},status=202)
                    assert result=={'ok':True,'started':True}
                    snapshot=read_event(events,'state')
                    assert snapshot['relay']['catalogCount']==1
                    assert snapshot['relay']['catalogUpdatedAt']=='after-refresh'
            restored=preview_server.NowPlayingState(presets_path=path.with_name('presets.json'))
            assert restored.presets()==packet
            legacy_path=path.with_name('old-presets.json')
            legacy_path.write_text(json.dumps({'presets':slots}))
            assert preview_server.NowPlayingState(presets_path=legacy_path).presets()=={'slots':slots,'rev':0}
            unwritable=preview_server.NowPlayingState(presets_path=path/'missing'/'presets.json')
            assert unwritable.update_presets(row)['slots'][-1]==row
        finally:
            srv.shutdown();srv.server_close()


def test_state_bounds():
    state=preview_server.NowPlayingState()
    token=state.begin('http://example.test/one','One')
    for i in range(110):state.title(token,str(i))
    tracks=state.tracks()['items']
    assert len(tracks)==100 and tracks[0]['title']=='109' and tracks[-1]['title']=='10'
    new_token=state.begin('http://example.test/two','Two')
    state.title(token,'stale')
    assert not state.now()['title']
    state.title(new_token,'current')
    state.title(new_token,'current')
    assert [t['title'] for t in state.tracks()['items'][:2]]==['current','109']
    for i in range(20):state.submit({'cmd':'volume','value':i})
    assert len(state.commands)==16 and state.commands[0][0]==5


def test_stop_invalidates_relay_metadata():
    state=preview_server.NowPlayingState()
    primary='http://example.test/primary'
    fallback='http://example.test/fallback'
    state.report({'playing':True,'url':primary})
    old_generation=state.relay_generation
    token=state.begin(fallback,'Fallback')
    state.title(token,'Before stop')
    assert state.now()['title']=='Before stop'
    state.report({'playing':False})
    state.title(token,'After reconnect')
    late_token=state.begin(fallback,'Fallback',generation=old_generation)
    state.title(late_token,'Late handshake')
    assert state.now()['title']==state.poll(0)['title']==''
    assert [entry['title'] for entry in state.tracks()['items']]==['Before stop']

    new_token=state.begin(primary,'Station',generation=state.relay_generation)
    state.title(new_token,'New track')
    state.report({'playing':False})
    assert state.now()['title']==state.poll(0)['title']==''
    state.report({'playing':True})
    state.title(late_token,'Still stale')
    assert state.now()['title']==state.poll(0)['title']=='New track'


def test_scheduled_refresh():
    initial={'id':'on','name':'Old name','countryCode':'US','urls':['https://example.test/old']}
    fresh={'id':'on','name':'New name','countryCode':'US','urls':['https://example.test/new']}
    failed=threading.Event()
    continue_fetch=threading.Event()
    refreshed=threading.Event()
    calls=0
    def fetch():
        nonlocal calls
        calls+=1
        if calls==1:
            failed.set()
            raise catalog.SourceError('fixture failure')
        if calls==2:
            assert continue_fetch.wait(3)
            return {'stations':[fresh]}
        refreshed.set()
        raise catalog.SourceError('fixture finished')

    store=preview_server.Store({'stations':[initial]})
    with tempfile.TemporaryDirectory() as tmp, mock.patch.object(preview_server.large_catalog,'fetch',fetch):
        path=pathlib.Path(tmp)/'global-catalog.json'
        path.write_text(json.dumps(store.snapshot()))
        srv=preview_server.create_server(('127.0.0.1',0),store,refresh_hours=.00001,catalog_path=path)
        try:
            assert failed.wait(3)
            assert store.station('on')['name']=='Old name'
            assert json.loads(path.read_text())['stations']==[initial]
            continue_fetch.set()
            assert refreshed.wait(3)
            assert store.device_search('new')['total']==1
            assert store.station('on')['urls']==['https://example.test/new','https://example.test/old']
            assert json.loads(path.read_text())==store.snapshot()
            assert not path.with_suffix('.tmp').exists()
        finally:
            continue_fetch.set();srv.server_close()


def test_hls():
    hits=[]
    class HlsUpstream(http.server.BaseHTTPRequestHandler):
        def log_message(self,*args):pass
        def do_GET(self):
            hits.append(self.path)
            private=f'http://127.0.0.1:{self.server.server_port}/trap'
            if self.path=='/redirect':
                self.send_response(302)
                self.send_header('Location',private)
                self.end_headers()
                return
            routes={
                '/master.m3u8':b'#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=128000\nmedia.m3u8\n',
                '/media.m3u8':b'#EXTM3U\n#EXTINF:2,\nsegment.mp3\n#EXT-X-ENDLIST\n',
                '/segment.mp3':MP3_BYTES[:32768],
                '/private.m3u8':('#EXTM3U\n#EXTINF:2,\n'+private+'\n#EXT-X-ENDLIST\n').encode(),
                '/redirect.m3u8':b'#EXTM3U\n#EXTINF:2,\nredirect\n#EXT-X-ENDLIST\n',
                '/bad.m3u8':b'#EXTM3U\n#EXTINF:2,\nfile:///etc/passwd\n#EXT-X-ENDLIST\n',
            }
            data=routes.get(self.path,b'blocked')
            self.send_response(200)
            self.send_header('Content-Length',str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    upstream=http.server.ThreadingHTTPServer(('127.0.0.1',0),HlsUpstream)
    local=start_server(upstream)
    local_address=f'http://fixture.example.test:{upstream.server_port}'
    srv=preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':[]}),allow_private=True)
    base=start_server(srv)
    try:
        # Even the existing local-test escape hatch cannot enable private HLS.
        json_request(base,relay_path(local+'/master.m3u8'),status=502)
        json_request(base,relay_path(local+'/master','&hls=1'),status=502)
        assert not hits
        original=catalog.public_address
        def addresses(url,*args,**kwargs):
            if urllib.parse.urlsplit(url).hostname=='fixture.example.test':
                return [(socket.AF_INET,socket.SOCK_STREAM,6,'',('127.0.0.1',upstream.server_port))]
            return original(url,*args,**kwargs)
        with mock.patch.object(catalog,'public_address',addresses):
            stop=threading.Event()
            assert list(catalog.hls_audio(local_address+'/master.m3u8',stop))==[MP3_BYTES[:32768]]
            for name in ('private.m3u8','redirect.m3u8','bad.m3u8'):
                try:list(catalog.hls_audio(local_address+'/'+name,stop))
                except catalog.SourceError:pass
                else:raise AssertionError(f'{name} bypassed HLS validation')
            if shutil.which('ffmpeg'):
                with urllib.request.urlopen(base+relay_path(local_address+'/master.m3u8'),timeout=10) as response:
                    assert response.headers['icy-br']=='64'
                    assert catalog.mp3_sync(response.read(8192))
        assert '/trap' not in hits
    finally:
        srv.shutdown();srv.server_close()
        upstream.shutdown();upstream.server_close()


def main():
    test_icy_filter()
    test_metadata_and_remote()
    test_state_bounds()
    test_stop_invalidates_relay_metadata()
    test_scheduled_refresh()
    test_hls()
    test_frame_aligner()
    test_device_catalog_endpoints()
    test_device_search_and_region_pagination()
    test_digital_twin()
    print("PASS digital twin: visible cone pagination, assets, SSE, ADV commands, persisted presets, catalog refresh")
    print("PASS companion APIs: ICY titles, history, phone remote, bounded poll, refresh, HLS validation")
    upstream,up_state=start_flaky_upstream()
    up_url=f'http://127.0.0.1:{upstream.server_port}/live.mp3'

    # 1. Public-only relay blocks private/loopback upstream (SSRF guard) in BOTH passthrough and transcode modes
    for transcode in (0,64):
        public_relay=preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':[]}),allow_private=False,transcode_kbps=transcode)
        pt=threading.Thread(target=public_relay.serve_forever,daemon=True);pt.start()
        try:
            for mode in ('','&preview=1'):
                json_request(f'http://127.0.0.1:{public_relay.server_port}',relay_path(up_url,mode),status=502)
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
