"""Local live-radio preview. Run: python3 tools/preview_server.py
Binds to 127.0.0.1. Audio is relayed in memory, never saved to disk.
"""
import argparse
import copy
import http.server
import json
import pathlib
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

def create_server(address,store,allow_private=False):
    class Handler(http.server.SimpleHTTPRequestHandler):
        def __init__(self,*args,**kwargs):super().__init__(*args,directory=str(catalog.ROOT/'simulator'),**kwargs)
        def json(self,data,status=200):
            body=json.dumps(data,ensure_ascii=False).encode()
            self.send_response(status);self.send_header('Content-Type','application/json; charset=utf-8')
            self.send_header('Cache-Control','no-store');self.send_header('Content-Length',str(len(body)))
            self.end_headers();self.wfile.write(body)
        def do_GET(self):
            path=urllib.parse.urlsplit(self.path)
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
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--port',type=int,default=8765);a=p.parse_args()
    path=catalog.ROOT/'assets/global-catalog.json'
    data=json.loads((path if path.exists() else catalog.ROOT/'assets/catalog.json').read_text())
    server=create_server(('127.0.0.1',a.port),Store(data))
    print(f'Pixel Roamer: http://127.0.0.1:{a.port}/index.html',flush=True)
    try:server.serve_forever()
    except KeyboardInterrupt:pass
    finally:server.server_close()
