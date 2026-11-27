"""Local live-radio preview. Run: python3 tools/preview_server.py
Binds to 127.0.0.1. Audio is relayed in memory, never saved to disk.
"""
import argparse
import collections
import copy
import http.server
import json
import os
import pathlib
import shutil
import subprocess
import threading
import time
import urllib.parse
import catalog
import math
import large_catalog
import concurrent.futures

TIMEZONE_PATH=pathlib.Path(__file__).resolve().parents[1]/'assets/station-timezones.json'
TIMEZONES=json.loads(TIMEZONE_PATH.read_text()) if TIMEZONE_PATH.exists() else {}
def station_timezone(station):
    meta=TIMEZONES.get(station.get('id'),{})
    return meta.get('timezone','') if station.get('hasGeo') and meta.get('longitude')==station.get('longitude') and meta.get('latitude')==station.get('latitude') else ''

class Store:
    def __init__(self,data):
        self.lock=threading.Lock();self.data=data;self.health={};self.failed={};self.checks={};self.pending=set();self.probes=concurrent.futures.ThreadPoolExecutor(max_workers=2)
    def snapshot(self):
        with self.lock:return copy.deepcopy(self.data)
    def station(self,uid):
        with self.lock:
            return next((copy.deepcopy(s) for s in self.data['stations'] if s['id']==uid),None)
    def refresh(self):
        fresh=large_catalog.fetch()
        with self.lock:
            old={s['id']:s for s in self.data['stations']}
            for station in fresh['stations']:
                if station['id'] in old:
                    station['urls']=list(dict.fromkeys(station['urls']+old[station['id']]['urls']))[:3]
            self.data=fresh
        return self.snapshot()
    def check_station(self,station):
        ok=False
        for url in station['urls'][:2]:
            response=None
            try:
                response,_,_,_=catalog.verified_stream(url,3)
                ok=True;break
            except Exception:pass
            finally:
                if response:response.close()
        with self.lock:
            self.checks[station['id']]={'ok':ok,'expires':time.monotonic()+(900 if ok else 120)}
            self.pending.discard(station['id'])
    def device_search(self,query='',offset=0,limit=12):
        q=query.strip().casefold()
        with self.lock:
            all_stations=self.data['stations']
            if q:
                terms=q.split()
                matches=[s for s in all_stations if all(
                    t in (s.get('name','')+' '+s.get('country','')+' '+s.get('countryCode','')+' '+s.get('genre','')).casefold()
                    for t in terms)]
            else:
                matches=list(all_stations)
            matches.sort(key=lambda s:(
                not any(u.startswith('https://') for u in s.get('urls',[])),
                not s.get('hasGeo',False),
                not (48<=s.get('bitrate',0)<=128),
                len(s.get('name',''))
            ))
            total=len(matches)
            page=matches[offset:offset+limit]
            return {'total':total,'offset':offset,'stations':[self._compact(s) for s in page]}
    def device_region(self,longitude,latitude,offset=0,limit=12):
        a=math.radians(latitude);sa,ca=math.sin(a),math.cos(a)
        def score(s):
            c,d=math.radians(s['latitude']),math.radians(s['longitude']-longitude)
            return math.sin(c)*sa+math.cos(c)*ca*math.cos(d)
        with self.lock:
            matches=[s for s in self.data['stations'] if s.get('hasGeo')]
            matches.sort(key=lambda s:(-score(s),s['id']))
            total=len(matches)
            page=matches[offset:offset+limit]
            return {'total':total,'offset':offset,'stations':[self._compact(s) for s in page]}
    @staticmethod
    def _compact(s):
        raw=(s.get('name') or '').strip()
        ascii_name=''.join(c for c in raw if 32<=ord(c)<127).strip()
        label=(ascii_name if len(ascii_name)>=3 else (s.get('displayName') or raw or 'RADIO'))[:27]
        return {
            'id':s['id'],
            'n':label,
            'cc':(s.get('countryCode') or '??')[:2].upper(),
            'g':(s.get('genre') or 'RADIO')[:14].upper(),
            'lo':round(float(s.get('longitude',0)),4),
            'la':round(float(s.get('latitude',0)),4),
            'geo':1 if s.get('hasGeo') else 0,
            'br':int(s.get('bitrate',128)),
            'u':s.get('urls',[])[:2],
        }
    def explore(self,query='',offset=0,longitude=0,latitude=0,zoom=None,verify=False):
        with self.lock:
            all_stations=self.data['stations'];now=time.monotonic()
            checks={uid:c for uid,c in self.checks.items() if c['expires']>now}
            matches=[s for s in all_stations if query.casefold() in (s['name']+' '+s['country']+' '+s['genre']).casefold() and checks.get(s['id'],{}).get('ok',True)]
            radius=[39,60,100,160,256,410,656,1050][zoom or 0]
            a,b=map(math.radians,(latitude,longitude));sa,ca=math.sin(a),math.cos(a)
            def projection(s):
                c,d=map(math.radians,(s['latitude'],s['longitude']-longitude))
                z=math.cos(c)*math.cos(d);y=math.sin(c)*ca-z*sa
                return math.cos(c)*math.sin(d)*radius,-y*radius,math.sin(c)*sa+z*ca
            def distance(s):return projection(s)[2] if s['hasGeo'] else -2
            mapped=sum(s['hasGeo'] for s in matches);bins=[0]*648
            for s in matches:
                if s['hasGeo']:
                    x=min(35,int((s['longitude']+180)/10));y=min(17,int((s['latitude']+90)/10));bins[y*36+x]+=1
            if zoom is not None and not query:
                matches=[s for s in matches if s['hasGeo'] and (lambda p:p[2]>0 and -67<=p[0]<=67 and -67<=p[1]<=67)(projection(s))]
            matches.sort(key=lambda s:(not checks.get(s['id'],{}).get('ok',False),-distance(s),s['id']))
            closest=min(matches,key=lambda s:-distance(s),default=None) if zoom is not None and not query else None
            # Round-robin screen cells: spread candidates across the view before filling dense cities.
            if zoom is not None and not query:
                cells={}
                for station in matches:
                    x,y,_=projection(station);cells.setdefault((int((x+67)//22),int((y+67)//22)),[]).append(station)
                matches=[]
                while cells:
                    for key in list(cells):
                        matches.append(cells[key].pop(0))
                        if not cells[key]:del cells[key]
            if closest:
                matches.remove(closest);matches.insert(0,closest)
            page=matches[offset:offset+24]
            selected=copy.deepcopy(page)
            for station in selected:
                station['timezone']=station_timezone(station)
                check=checks.get(station['id']);station['availability']='verified' if check and check['ok'] else 'candidate'
            if verify:
                for station in selected:
                    uid=station['id']
                    if uid not in checks and uid not in self.pending and len(self.pending)<8:
                        self.pending.add(uid);self.probes.submit(self.check_station,station)
            return dict(version=5,stations=selected,total=len(all_stations),matched=len(matches),offset=offset,
                        mapped=mapped,density=bins,verified=sum(s['availability']=='verified' for s in selected),
                        checking=sum(s['id'] in self.pending for s in selected),fetchedAt=self.data.get('fetchedAt'))
    def set_health(self,uid,**values):
        with self.lock:self.health.setdefault(uid,{}).update(values)
    def promote(self,uid,url):
        with self.lock:
            self.failed.pop(url,None)
            self.checks[uid]={'ok':True,'expires':time.monotonic()+900}
            for station in self.data['stations']:
                if station['id']==uid:station['urls']=list(dict.fromkeys([url]+station['urls']))[:3]
    def status(self,uid):
        with self.lock:return dict(self.health.get(uid,{'state':'idle'}))
    def routes(self,station):
        urls=station['urls'][:3]
        with self.lock:
            ready=[u for u in urls if self.failed.get(u,0)<time.monotonic()]
        # All failed: an explicit new play is still allowed to retry once.
        return ready or urls
    def failed_route(self,uid,url,reason):
        with self.lock:
            self.failed[url]=time.monotonic()+60
            h=self.health.setdefault(uid,{})
            h.update(state='switching',reason=str(reason)[:180],failures=h.get('failures',0)+1)

def stream(store,station,allow_private=False,on_format=None):
    uid=station['id'];last='no routes';received=0
    routes=store.routes(station);refreshed=False;codec=None
    for attempt,url in enumerate(routes):
        response=None
        try:
            store.set_health(uid,state='connecting',route=attempt+1,routeCount=len(routes))
            response,parser,prefix,bitrate=catalog.verified_stream(url,10,allow_private)
            if codec and parser.codec!=codec:
                raise catalog.SourceError('audio format changed during relay')
            if not codec:
                codec=parser.codec
                if on_format:on_format(codec)
            # Independent read timeout after the slower DNS/TLS/header phase.
            try:response.fp.raw._sock.settimeout(12)
            except AttributeError:pass
            store.promote(uid,url)
            store.set_health(uid,state='receiving',source=url,bitrate=bitrate,codec=codec,readTimeoutSeconds=12)
            received+=len(prefix);store.set_health(uid,bytes=received)
            yield prefix
            while True:
                raw=response.read1(4096)
                if not raw:raise catalog.SourceError('live stream disconnected')
                audio=parser.feed(raw)
                if audio:
                    received+=len(audio);store.set_health(uid,bytes=received)
                    yield audio
        except Exception as exc:
            last=str(exc);store.failed_route(uid,url,last)
            if attempt==len(routes)-1 and not refreshed and not allow_private:
                refreshed=True
                store.set_health(uid,state='switching',reason='Refreshing station URLs from directory')
                try:
                    latest=catalog.refreshed_routes(station)
                    for u in latest:
                        if u not in routes and len(routes)<6:routes.append(u)
                except Exception:pass
        finally:
            if response:response.close()
    store.set_health(uid,state='error',reason=last)
    raise catalog.SourceError('all compatible routes failed')

class _FrameAligner:
    """Buffers trailing incomplete MP3/ADTS frames so upstream drops never emit
    truncated half-frames before a silent reconnect splices the next frame."""
    def __init__(self,codec):
        self.codec=codec
        self.buf=bytearray()
    def reset(self):
        self.buf.clear()
    def feed(self,data):
        if not data:return b''
        self.buf.extend(data)
        pos=0;n=len(self.buf)
        parse=catalog.adts_header if self.codec=='AAC' else catalog.mp3_header
        min_hdr=7 if self.codec=='AAC' else 4
        out=bytearray()
        while pos+min_hdr<=n:
            h=parse(self.buf,pos)
            if h is None:
                pos+=1
                continue
            flen=h[0]
            if pos+flen>n:
                break
            out.extend(self.buf[pos:pos+flen])
            pos+=flen
        if out:
            del self.buf[:pos]
            return bytes(out)
        if pos>0:
            # Trim confirmed non-sync junk before an incomplete frame or tail
            del self.buf[:pos]
        if len(self.buf)>8192:
            raw=bytes(self.buf);self.buf.clear();return raw
        return b''


class BufferedRelay:
    """Server-side buffered audio relay for constrained clients (e.g. Cardputer ADV).

    Keeps a large in-memory FIFO (default 512 KiB: ~87 s @ 48 kbps, ~32 s @ 128 kbps)
    and silently reconnects upstream on clean frame boundaries if the public broadcaster
    drops, shielding the ESP32-S3 from TLS RAM pressure and cross-border TCP jitter.
    """
    def __init__(self,url,allow_private=False,buffer_bytes=512*1024,transcode_kbps=0):
        self.url=url
        self.allow_private=allow_private
        self.buffer_bytes=max(32*1024,int(buffer_bytes))
        self.transcode_kbps=max(0,int(transcode_kbps))
        self._lock=threading.Lock()
        self._cond=threading.Condition(self._lock)
        self._chunks=collections.deque()
        self._queued=0
        self._stop=threading.Event()
        self._ready=threading.Event()
        self._done=False
        self.error=None
        self.content_type='audio/mpeg'
        self.bitrate=128
        self._proc=None
        self._thread=threading.Thread(target=self._run,daemon=True)

    def start(self,wait_timeout=12.0):
        self._thread.start()
        self._ready.wait(wait_timeout)
        if not self._ready.is_set():
            self.close()
            raise catalog.SourceError('relay upstream timed out before audio frames arrived')
        if self.error and self._queued==0:
            self.close()
            raise catalog.SourceError(self.error)
        return self.content_type,self.bitrate

    def _push(self,data):
        if not data:return
        with self._cond:
            while self._queued>=self.buffer_bytes and not self._stop.is_set():
                self._cond.wait(timeout=0.1)
            if self._stop.is_set():return
            self._chunks.append(data)
            self._queued+=len(data)
            self._cond.notify_all()

    def _run_transcode(self):
        ffmpeg=shutil.which('ffmpeg')
        if not ffmpeg:return False
        catalog.public_address(self.url,self.allow_private)
        cmd=[
            ffmpeg,'-nostdin','-hide_banner','-loglevel','error',
            '-reconnect','1','-reconnect_streamed','1','-reconnect_delay_max','4',
            '-i',self.url,'-vn','-ac','1','-ar','44100',
            '-c:a','libmp3lame','-b:a',f'{self.transcode_kbps}k','-f','mp3','pipe:1',
        ]
        self.content_type='audio/mpeg'
        self.bitrate=self.transcode_kbps
        proc=subprocess.Popen(cmd,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
        self._proc=proc
        try:
            first=proc.stdout.read(4096)
            if not first:
                raise catalog.SourceError('ffmpeg relay produced no audio')
            self._push(first)
            self._ready.set()
            while not self._stop.is_set():
                chunk=proc.stdout.read(4096)
                if not chunk:break
                self._push(chunk)
        finally:
            try:proc.terminate()
            except OSError:pass
            try:proc.wait(timeout=2)
            except Exception:
                try:proc.kill()
                except OSError:pass
            self._proc=None
        return True

    def _run(self):
        try:
            if self.transcode_kbps and self._run_transcode():
                return
            codec=None;aligner=None
            failures=0;reconnects=0
            while not self._stop.is_set() and failures<6:
                response=None
                t0=time.monotonic()
                try:
                    response,parser,prefix,br=catalog.verified_stream(self.url,10,self.allow_private)
                    if codec and parser.codec!=codec:
                        raise catalog.SourceError('upstream codec changed during relay reconnect')
                    if not codec:
                        codec=parser.codec
                        aligner=_FrameAligner(codec)
                        self.content_type='audio/aac' if codec=='AAC' else 'audio/mpeg'
                        self.bitrate=br or 128
                        self._ready.set()
                    else:
                        aligner.reset()
                        reconnects+=1
                        print(f'[relay] upstream reconnected #{reconnects} in {time.monotonic()-t0:.2f}s ({codec} {self.bitrate}k)',flush=True)
                    try:response.fp.raw._sock.settimeout(12)
                    except AttributeError:pass
                    failures=0
                    aligned=aligner.feed(prefix)
                    if aligned:self._push(aligned)
                    last_rx=time.monotonic()
                    while not self._stop.is_set():
                        raw=response.read1(4096)
                        now=time.monotonic()
                        if now-last_rx>3.0:
                            print(f'[relay] upstream stall {now-last_rx:.1f}s (queued={self._queued//1024}KiB)',flush=True)
                        last_rx=now
                        if not raw:raise catalog.SourceError('upstream closed')
                        clean=parser.feed(raw)
                        if clean:
                            aligned=aligner.feed(clean)
                            if aligned:self._push(aligned)
                except Exception as exc:
                    failures+=1
                    if not self._ready.is_set():
                        self.error=str(exc)
                        break
                    if not self._stop.is_set():
                        print(f'[relay] upstream drop ({exc}); reconnecting (attempt {failures}/6, queued={self._queued//1024}KiB)',flush=True)
                    self._stop.wait(min(0.5*failures,2.0))
                finally:
                    if response:
                        try:response.close()
                        except Exception:pass
        except Exception as exc:
            self.error=str(exc)
        finally:
            self._ready.set()
            with self._cond:
                self._done=True
                self._cond.notify_all()

    def iter_chunks(self):
        while True:
            with self._cond:
                while not self._chunks and not self._done and not self._stop.is_set():
                    self._cond.wait(timeout=0.25)
                if self._chunks:
                    chunk=self._chunks.popleft()
                    self._queued-=len(chunk)
                    self._cond.notify_all()
                elif self._done or self._stop.is_set():
                    return
                else:
                    continue
            yield chunk

    def close(self):
        self._stop.set()
        proc=self._proc
        if proc:
            try:proc.terminate()
            except OSError:pass
        with self._cond:
            self._cond.notify_all()
        if self._thread.is_alive() and threading.current_thread() is not self._thread:
            self._thread.join(timeout=2.0)

def create_server(address,store,allow_private=False,relay_buffer_kb=512,transcode_kbps=0):
    class Handler(http.server.SimpleHTTPRequestHandler):
        def __init__(self,*args,**kwargs):super().__init__(*args,directory=str(catalog.ROOT/'simulator'),**kwargs)
        def json(self,data,status=200):
            body=json.dumps(data,ensure_ascii=False).encode()
            self.send_response(status);self.send_header('Content-Type','application/json; charset=utf-8')
            self.send_header('Cache-Control','no-store');self.send_header('Content-Length',str(len(body)))
            self.end_headers();self.wfile.write(body)
        def do_GET(self):
            path=urllib.parse.urlsplit(self.path)
            if path.path=='/api/device/search':
                try:
                    q=urllib.parse.parse_qs(path.query)
                    query=(q.get('q') or [''])[0][:80]
                    offset=max(0,min(60000,int((q.get('offset') or ['0'])[0])))
                    self.json(store.device_search(query,offset,12))
                except ValueError:self.json({'error':'Invalid query'},400)
                return
            if path.path=='/api/device/region':
                try:
                    q=urllib.parse.parse_qs(path.query)
                    lon=float((q.get('lon') or ['0'])[0]);lat=float((q.get('lat') or ['0'])[0])
                    offset=max(0,min(60000,int((q.get('offset') or ['0'])[0])))
                    if not math.isfinite(lon+lat) or not -180<=lon<=180 or not -90<=lat<=90:raise ValueError()
                    self.json(store.device_region(lon,lat,offset,12))
                except ValueError:self.json({'error':'Invalid coordinates'},400)
                return
            if path.path=='/relay':
                q=urllib.parse.parse_qs(path.query)
                target=(q.get('url') or [''])[0]
                if not catalog.valid_url(target):
                    self.json({'error':'Invalid stream URL'},400);return
                relay=BufferedRelay(target,allow_private=allow_private,
                                    buffer_bytes=relay_buffer_kb*1024,
                                    transcode_kbps=transcode_kbps)
                try:
                    content_type,bitrate=relay.start()
                except Exception as exc:
                    self.json({'error':str(exc)[:180]},502);return
                self.send_response(200)
                self.send_header('Content-Type',content_type)
                self.send_header('icy-br',str(bitrate))
                self.send_header('X-Roamer-Relay','1')
                self.send_header('Cache-Control','no-store')
                self.send_header('Connection','close')
                self.end_headers()
                self.close_connection=True
                try:
                    for chunk in relay.iter_chunks():
                        self.wfile.write(chunk);self.wfile.flush()
                except (BrokenPipeError,ConnectionResetError,OSError):pass
                finally:relay.close()
                return
            if path.path=='/api/explore':
                try:
                    q=urllib.parse.parse_qs(path.query)
                    lon=float(q.get('lon',['0'])[0]);lat=float(q.get('lat',['0'])[0])
                    offset=max(0,min(60000,int(q.get('offset',['0'])[0])))
                    if not math.isfinite(lon+lat) or not -180<=lon<=180 or not -90<=lat<=90:raise ValueError()
                    zoom=int(q['zoom'][0]) if 'zoom' in q else None
                    if zoom is not None and not 0<=zoom<=7:raise ValueError()
                    self.json(store.explore(q.get('q',[''])[0][:160],offset,lon,lat,zoom,q.get('verify')==['1']))
                except ValueError:self.json({'error':'Invalid coordinates or page'},400)
                return
            if path.path=='/api/catalog':
                if urllib.parse.parse_qs(path.query).get('refresh')==['1']:
                    try:
                        data=store.refresh();self.json({'total':len(data['stations'])})
                    except Exception:self.json({'error':'目录刷新失败，保留已缓存的电台。'},503)
                else:
                    data=store.snapshot();data['total']=len(data['stations']);data['stations']=data['stations'][:24];self.json(data)
                return
            if path.path.startswith('/api/health/'):
                self.json(store.status(path.path.rsplit('/',1)[-1]));return
            if path.path.startswith('/stream/'):
                station=store.station(path.path.rsplit('/',1)[-1])
                if station is None:self.json({'error':'Unknown station'},404);return
                content_type='audio/mpeg'
                def set_format(codec):
                    nonlocal content_type
                    content_type='audio/aac' if codec=='AAC' else 'audio/mpeg'
                generator=stream(store,station,allow_private,set_format)
                try:first=next(generator)
                except Exception:self.json({'error':'当前电台的所有兼容线路均连接失败，请重试或换台。'},502);return
                self.send_response(200);self.send_header('Content-Type',content_type)
                self.send_header('Cache-Control','no-store');self.send_header('Connection','close');self.end_headers()
                self.close_connection=True
                try:
                    self.wfile.write(first);self.wfile.flush()
                    for chunk in generator:self.wfile.write(chunk);self.wfile.flush()
                except (BrokenPipeError,ConnectionResetError,catalog.SourceError):pass
                finally:generator.close()
                return
            super().do_GET()
    return http.server.ThreadingHTTPServer(address,Handler)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bind',default='127.0.0.1',help='Bind address (use 0.0.0.0 for LAN Cardputer relay)')
    p.add_argument('--port',type=int,default=8765)
    p.add_argument('--relay-buffer-kb',type=int,default=512,help='In-memory server ring buffer per /relay client (KiB)')
    p.add_argument('--transcode-kbps',type=int,default=0,help='Optional ffmpeg MP3 transcode bitrate (e.g. 64; 0=passthrough)')
    p.add_argument('--proxy',default='',help='Optional upstream HTTP/HTTPS proxy URL (e.g. http://192.168.10.2:7890)')
    a=p.parse_args()
    if a.proxy:
        os.environ['HTTP_PROXY']=a.proxy;os.environ['HTTPS_PROXY']=a.proxy
        os.environ['http_proxy']=a.proxy;os.environ['https_proxy']=a.proxy
    path=catalog.ROOT/'assets/global-catalog.json'
    data=json.loads((path if path.exists() else catalog.ROOT/'assets/catalog.json').read_text())
    server=create_server((a.bind,a.port),Store(data),relay_buffer_kb=a.relay_buffer_kb,transcode_kbps=a.transcode_kbps)
    print(f'Pixel Roamer: http://{a.bind}:{a.port}/index.html  (relay: /relay?url=... buffer={a.relay_buffer_kb}KiB catalog={len(data["stations"])} stations)',flush=True)
    try:server.serve_forever()
    except KeyboardInterrupt:pass
    finally:server.server_close()
