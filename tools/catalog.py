"""Bounded Radio Browser client, MP3 and ADTS validation, seed generation and source health.
No audio is saved. Directory health is a hint; real playback checks each route.
"""
import concurrent.futures
import datetime
import http.client
import ipaddress
import json
import math
import pathlib
import re
import socket
import ssl
import threading
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request

ROOT=pathlib.Path(__file__).resolve().parents[1]
MAX_STATIONS=24
MIRRORS=('de1.api.radio-browser.info','nl1.api.radio-browser.info')
try:
    import certifi
    TLS=ssl.create_default_context(cafile=certifi.where())
except ImportError:
    TLS=ssl.create_default_context()

class SourceError(Exception):pass

def valid_url(url):
    if not isinstance(url,str) or len(url)>383 or any(ord(c)<32 for c in url):return False
    try:
        p=urllib.parse.urlsplit(url)
        return p.scheme in ('http','https') and bool(p.hostname) and p.username is None and p.password is None and bool(p.port or 80)
    except ValueError:return False

def ascii_label(s,length=14):
    s=unicodedata.normalize('NFKD',s).encode('ascii','ignore').decode().upper()
    s=re.sub(r'[^A-Z0-9 +./:?<>-]',' ',s)
    return ' '.join(s.split())[:length]

def normalize(records):
    groups={}
    for s in records:
        codec=str(s.get('codec','')).upper()
        if codec not in ('MP3','AAC','AAC+') or s.get('hls') or s.get('lastcheckok')!=1:continue
        bitrate=s.get('bitrate')
        if not isinstance(bitrate,(int,float)) or not 32<=bitrate<=192:continue
        name=str(s.get('name','')).strip();uid=str(s.get('stationuuid',''))
        if not name or not re.fullmatch(r'[0-9a-fA-F-]{36}',uid):continue
        routes=[]
        for url in (s.get('url_resolved'),s.get('url')):
            if valid_url(url) and not re.search(r'\.(m3u8?|pls)(?:[?#]|$)',url,re.I) and url not in routes:routes.append(url)
        if not routes:continue
        country=str(s.get('country','Unknown'));cc=str(s.get('countrycode',''))
        key=(name.casefold(),cc.upper())
        la,lo=s.get('geo_lat'),s.get('geo_long')
        geo=all(isinstance(v,(float,int)) and not isinstance(v,bool) and math.isfinite(v) for v in (la,lo)) and -90<=la<=90 and -180<=lo<=180
        if key in groups:
            old=groups[key]
            for url in routes:
                if url not in old['urls'] and len(old['urls'])<3:old['urls'].append(url)
            if geo and not old['hasGeo']:old.update(hasGeo=True,latitude=la,longitude=lo)
            continue
        groups[key]={'id':uid,'name':name[:160],'displayName':ascii_label(name) or ascii_label(cc+' RADIO'),
                     'country':country[:80],'countryCode':cc[:2], 'displayCountry':ascii_label(country),
                     'genre':ascii_label(str(s.get('tags','')).split(',')[0]) or 'RADIO',
                     'codec':codec,'bitrate':int(bitrate),'hasGeo':bool(geo),
                     'latitude':la if geo else 0,'longitude':lo if geo else 0,'urls':routes,
                     'homepage':s.get('homepage',''),'directoryCheckedAt':s.get('lastcheckoktime_iso8601','')}
    return list(groups.values())

def directory(params,mirrors=MIRRORS):
    failures=[]
    for host in mirrors[:3]:
        try:
            request=urllib.request.Request('https://'+host+'/json/stations/search?'+urllib.parse.urlencode(params),headers={'User-Agent':'PixelRoamer/0.3'})
            with urllib.request.urlopen(request,timeout=8,context=TLS) as response:
                raw=response.read(768*1024+1)
                if len(raw)>768*1024:raise SourceError('directory response too large')
                data=json.loads(raw)
                if not isinstance(data,list):raise SourceError('invalid directory response')
                return data,host
        except Exception as exc:failures.append(type(exc).__name__)
    raise SourceError('directory mirrors unavailable: '+', '.join(failures))

def fetch_catalog(limit=12):
    global_records,host=directory({'hidebroken':'true','has_geo_info':'true','bitrateMax':192,'limit':100,'order':'clickcount','reverse':'true'})
    # Keep the user's original station in the catalogue even if coordinates are unknown.
    try:original,_=directory({'name':'AutoLife Radio Azerbaijan','nameExact':'true','hidebroken':'true','limit':5})
    except SourceError:original=[]
    try:soma,_=directory({'name':'Groove Salad','hidebroken':'true','bitrateMax':192,'limit':20})
    except SourceError:soma=[]
    stations=normalize(original+soma+global_records)
    for station in stations:
        if any('/groovesalad-128-mp3' in u for u in station['urls']):
            station['urls']=list(dict.fromkeys(['https://ice5.somafm.com/groovesalad-128-mp3','https://ice2.somafm.com/groovesalad-128-mp3']+station['urls']))[:3]
            station['routeSource']='https://somafm.com/groovesalad/directstreamlinks.html'
    selected=[];countries={}
    for station in stations:
        cc=station['countryCode']
        if countries.get(cc,0)>=2:continue
        selected.append(station);countries[cc]=countries.get(cc,0)+1
        if len(selected)>=min(limit,MAX_STATIONS):break
    if not selected:raise SourceError('no compatible MP3 or AAC stations')
    return {'version':3,'fetchedAt':datetime.datetime.now(datetime.timezone.utc).isoformat(),'provider':'Radio Browser','mirror':host,'stations':selected}

def refreshed_routes(station):
    records,_=directory({'name':station['name'],'nameExact':'true','countrycode':station['countryCode'],'hidebroken':'true','bitrateMax':192,'limit':8})
    variants=normalize(records)
    urls=[]
    for item in variants:
        for url in item['urls']:
            if url not in urls:urls.append(url)
    return list(dict.fromkeys(urls+station['urls']))[:3]

class SafeRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self,req,fp,code,msg,headers,newurl):
        if not valid_url(newurl):raise SourceError('unsupported redirect URL')
        if urllib.parse.urlsplit(req.full_url).scheme=='https' and urllib.parse.urlsplit(newurl).scheme!='https':raise SourceError('HTTPS downgrade redirect')
        self.check(newurl)
        return super().redirect_request(req,fp,code,msg,headers,newurl)
    def __init__(self,check):self.check=check

def public_address(url,allow_private=False,*,allow_fake_ip=True):
    if not valid_url(url):raise SourceError('unsupported URL')
    if allow_private:return
    p=urllib.parse.urlsplit(url)
    addresses=socket.getaddrinfo(p.hostname,p.port or (443 if p.scheme=='https' else 80),type=socket.SOCK_STREAM)
    if not addresses:raise SourceError('no stream address')
    for entry in addresses:
        address=ipaddress.ip_address(entry[4][0])
        # Local TUN/Fake-IP DNS proxies map PUBLIC hostnames into this benchmark range.
        # Keep private/LAN destinations blocked, including literal benchmark addresses.
        try:ipaddress.ip_address(p.hostname);literal=True
        except ValueError:literal=False
        fake_ip=allow_fake_ip and address.version==4 and address in ipaddress.ip_network('198.18.0.0/15') and not literal
        if (not address.is_global or address.is_multicast) and not fake_ip:raise SourceError('non-public stream address')
    return addresses

def open_stream(url,timeout=10,allow_private=False,icy_metadata=False,*,direct=False,observer=None):
    pinned = direct and not allow_private
    def check(target):
        if observer:observer.before_request(target)
        # The direct handlers resolve and validate once at connect time.
        if not pinned:public_address(target,allow_private)
    if not valid_url(url):raise SourceError('unsupported URL')
    check(url)
    class Redirect(SafeRedirect):
        def http_error_302(self,req,fp,code,msg,headers):
            location = headers.get('Location') or headers.get('URI')
            if observer and location:
                observer.redirect(req.full_url,code,urllib.parse.urljoin(req.full_url,location))
            return super().http_error_302(req,fp,code,msg,headers)

        http_error_301 = http_error_303 = http_error_307 = http_error_308 = http_error_302
    redirect=Redirect(check);redirect.max_redirections=3;redirect.max_repeats=1
    handlers=[_HlsHTTP(),_HlsHTTPS()] if pinned else [urllib.request.HTTPSHandler(context=TLS)]
    if direct:handlers.append(urllib.request.ProxyHandler({}))
    opener=urllib.request.build_opener(redirect,*handlers)
    req=urllib.request.Request(url,headers={'User-Agent':'PixelRoamer/0.3','Icy-MetaData':'1' if icy_metadata else '0','Accept':'audio/mpeg, audio/aac, audio/aacp, application/octet-stream'})
    try:
        response=opener.open(req,timeout=timeout)
    except urllib.error.HTTPError as exc:
        if observer:observer.response(exc)
        exc.close()
        raise
    if observer:observer.response(response)
    content=response.headers.get_content_type()
    if response.status!=200 or not response.headers.get('Content-Type') or content not in ('audio/mpeg','audio/mp3','audio/aac','audio/aacp','application/octet-stream'):
        response.close();raise SourceError('unsupported audio content type')
    return response

HLS_PLAYLIST_LIMIT=256*1024
HLS_SEGMENT_LIMIT=8*1024*1024


def _hls_addresses(url):
    return public_address(url,allow_fake_ip=False)


def _connect_hls(addresses,timeout):
    for family,kind,protocol,_,address in addresses:
        sock=socket.socket(family,kind,protocol)
        try:
            sock.settimeout(timeout)
            sock.connect(address)
            return sock
        except OSError as exc:
            error=exc
            sock.close()
    raise error


def _hls_connection(connection_type,url,host,**kwargs):
    # Use the very addresses checked by public_address, preserving the hostname
    # for the Host header, TLS SNI and certificate validation.
    addresses=_hls_addresses(url)
    conn=connection_type(host,**kwargs)
    conn._create_connection=lambda _address,timeout,_source: _connect_hls(addresses,timeout)
    return conn


class _HlsHTTP(urllib.request.HTTPHandler):
    def http_open(self,req):
        return self.do_open(lambda host,**kw:_hls_connection(http.client.HTTPConnection,req.full_url,host,**kw),req)


class _HlsHTTPS(urllib.request.HTTPSHandler):
    def https_open(self,req):
        return self.do_open(lambda host,**kw:_hls_connection(http.client.HTTPSConnection,req.full_url,host,**kw),
                            req,context=TLS)


def _hls_url(base,uri):
    url=urllib.parse.urljoin(base,uri)
    if not valid_url(url) or (urllib.parse.urlsplit(base).scheme=='https' and urllib.parse.urlsplit(url).scheme!='https'):
        raise SourceError('unsupported HLS URL')
    return url


def _read_hls(opener,url,limit):
    req=urllib.request.Request(url,headers={'User-Agent':'PixelRoamer/0.3'})
    with opener.open(req,timeout=8) as response:
        if response.status!=200:raise SourceError('unsupported HLS response')
        data=bytearray()
        deadline=time.monotonic()+12
        while len(data)<=limit and time.monotonic()<deadline:
            chunk=response.read1(min(65536,limit+1-len(data)))
            if not chunk:return response.url,bytes(data)
            data.extend(chunk)
        raise SourceError('HLS response exceeded size or time limit')


def _hls_manifest(opener,url):
    url,data=_read_hls(opener,url,HLS_PLAYLIST_LIMIT)
    lines=[line.strip() for line in data.decode('utf-8-sig').splitlines() if line.strip()]
    if not lines or lines[0]!='#EXTM3U':raise SourceError('invalid HLS playlist')
    return url,lines[1:]


def hls_audio(url,stop):
    """Fetch HLS in Python. The decoder receives only bytes through its pipe."""
    redirect=SafeRedirect(_hls_addresses)
    redirect.max_redirections=3;redirect.max_repeats=1
    # A forward proxy could resolve a different address, so HLS uses pinned
    # direct connections for every manifest, init file, segment and redirect.
    opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),redirect,_HlsHTTP(),_HlsHTTPS())
    for _ in range(4):
        url,lines=_hls_manifest(opener,url)
        variants=[line for prev,line in zip(lines,lines[1:])
                  if prev.startswith('#EXT-X-STREAM-INF:') and not line.startswith('#')]
        if not variants:break
        audio=next((m[1] for line in lines if line.startswith('#EXT-X-MEDIA:')
                    and re.search(r'(?:^|[:,])TYPE=AUDIO(?:,|$)',line)
                    and (m:=re.search(r'(?:^|[:,])URI="([^"]+)"',line))),None)
        url=_hls_url(url,audio or variants[0])
    else:raise SourceError('too many nested HLS playlists')

    next_sequence=None
    last_init=None
    while not stop.is_set():
        sequence=0;duration=6;end=False;init=None;segments=[]
        for line in lines:
            tag,_,value=line.partition(':')
            if tag=='#EXT-X-MEDIA-SEQUENCE':
                sequence=int(value)
                if sequence<0:raise SourceError('invalid HLS media sequence')
            elif tag=='#EXT-X-TARGETDURATION':duration=max(1,min(30,int(value)))
            elif tag=='#EXT-X-ENDLIST':end=True
            elif tag=='#EXT-X-BYTERANGE' or (tag=='#EXT-X-KEY' and value!='METHOD=NONE'):
                raise SourceError('encrypted and byte-range HLS are unsupported')
            elif tag=='#EXT-X-MAP':
                match=re.fullmatch(r'URI="([^"]+)"',value)
                if not match:raise SourceError('unsupported HLS initialization map')
                init=_hls_url(url,match[1])
            elif not line.startswith('#'):segments.append((_hls_url(url,line),init))
        if next_sequence is None and not end:
            next_sequence=sequence+max(0,len(segments)-3)
        elif segments and next_sequence is not None and sequence+len(segments)<next_sequence:
            # Upstream live stream restarted and rolled back its media sequence (e.g. 300 -> 0).
            next_sequence=sequence+max(0,len(segments)-3)
            last_init=None
        for n,(segment,init) in enumerate(segments,sequence):
            if stop.is_set():return
            if next_sequence is not None and n<next_sequence:continue
            if init and init!=last_init:
                yield _read_hls(opener,init,HLS_SEGMENT_LIMIT)[1]
                last_init=init
            yield _read_hls(opener,segment,HLS_SEGMENT_LIMIT)[1]
            next_sequence=n+1
        if end or stop.wait(duration/2):return
        url,lines=_hls_manifest(opener,url)


class IcyFilter:
    def __init__(self,interval,on_title=None,*,capture_metadata=False):
        if not 0<=interval<=1048576:raise SourceError('invalid ICY interval')
        self.interval=interval;self.left=interval;self.metadata=0;self.length=False
        self.on_title=on_title
        self.last_title=''
        self.last_metadata=None
        self._block=bytearray() if capture_metadata or on_title else None

    def feed(self,data):
        if not self.interval:return data
        out=bytearray()
        pos=0
        while pos<len(data):
            if self.metadata:
                end=min(pos+self.metadata,len(data))
                if self._block is not None:self._block.extend(data[pos:end])
                self.metadata-=end-pos;pos=end
                if not self.metadata:
                    self.left=self.interval
                    if self._block is not None:self._finish_block()
            elif self.length:
                self.metadata=data[pos]*16;pos+=1;self.length=False
                if not self.metadata:self.left=self.interval
            else:
                end=min(pos+self.left,len(data))
                out.extend(data[pos:end]);self.left-=end-pos;pos=end
                self.length=not self.left
        return bytes(out)

    def _finish_block(self):
        self.last_metadata=bytes(self._block)
        self._block.clear()
        match=re.search(rb"(?:^|;)\s*StreamTitle='(.*?)';",self.last_metadata,re.DOTALL)
        if not match:return
        decoded=match[1].decode('utf-8','replace')
        title=' '.join(''.join(c if c.isprintable() else ' ' for c in decoded).split())[:120]
        if title!=self.last_title:
            self.last_title=title
            if self.on_title:self.on_title(title)

def mp3_header(data,p):
    if p+4>len(data):return None
    h=int.from_bytes(data[p:p+4],'big');v=(h>>19)&3;layer=(h>>17)&3;br=(h>>12)&15;sr=(h>>10)&3
    if h>>21!=2047 or v==1 or layer!=1 or br in (0,15) or sr==3:return None
    rates=[0,32,40,48,56,64,80,96,112,128,160,192,224,256,320] if v==3 else [0,8,16,24,32,40,48,56,64,80,96,112,128,144,160]
    hz=[44100,48000,32000][sr]//(1 if v==3 else 2 if v==2 else 4)
    return ((144 if v==3 else 72)*rates[br]*1000//hz+((h>>9)&1),rates[br],hz,v)

def mp3_sync(data):
    for p in range(max(0,len(data)-3)):
        a=mp3_header(data,p)
        if a:
            b=mp3_header(data,p+a[0]);c=mp3_header(data,p+a[0]+b[0]) if b else None
            if b and c and a[2:]==b[2:]==c[2:]:return p,a[1]
    return None

ADTS_RATES=(96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000)

def adts_header(data,p):
    # Keep the same LC, channel, rate, frame-size and raw-block limits as firmware.
    if p+7>len(data):return None
    if data[p]!=255 or data[p+1]&0xf6!=0xf0 or data[p+2]>>6!=1 or data[p+6]&3:return None
    index=(data[p+2]>>2)&15
    channels=((data[p+2]&1)<<2)|(data[p+3]>>6)
    length=((data[p+3]&3)<<11)|(data[p+4]<<3)|(data[p+5]>>5)
    header=7 if data[p+1]&1 else 9
    if not 3<=index<len(ADTS_RATES) or not 1<=channels<=2 or not header<=length<=1600:return None
    return length,ADTS_RATES[index],channels

def adts_sync(data):
    for p in range(max(0,len(data)-6)):
        if data[p]!=255:continue
        a=adts_header(data,p)
        if a:
            b=adts_header(data,p+a[0])
            c=adts_header(data,p+a[0]+b[0]) if b else None
            if b and c and a[1:]==b[1:]==c[1:]:
                return p,max(32,(a[0]+b[0]+c[0])*8*a[1]//3072000)
    return None

def verified_stream(url,timeout=10,allow_private=False,icy_metadata=False,*,direct=False,observer=None):
    response=open_stream(url,timeout,allow_private,icy_metadata,direct=direct,observer=observer)
    deadline=time.monotonic()+timeout
    try:
        initial_titles=[]
        parser=IcyFilter(int(response.headers.get('icy-metaint','0')),
                         on_title=initial_titles.append if icy_metadata else None)
        content=response.headers.get_content_type()
        formats=(('AAC',adts_sync),) if content in ('audio/aac','audio/aacp') else (('MP3',mp3_sync),)
        if content=='application/octet-stream':formats+=(('AAC',adts_sync),)
        prefix=bytearray();total=0;raw_total=0
        first=True
        while total<65536 and (not icy_metadata or raw_total<262144):
            remaining=deadline-time.monotonic()
            if remaining<=0:raise TimeoutError('audio validation timed out')
            try:response.fp.raw._sock.settimeout(remaining)
            except AttributeError:pass
            raw=response.read1(min(2048,65536-total))
            if first and raw and observer:observer.first_packet()
            first=False
            if not raw:raise SourceError('stream ended before audio validation')
            clean=parser.feed(raw);total+=len(clean);raw_total+=len(raw);prefix.extend(clean)
            if len(prefix)>8192:del prefix[:-8192]
            for codec,sync in formats:
                valid=sync(prefix)
                if valid:
                    parser.codec=codec
                    parser.initial_titles=initial_titles
                    parser.on_title=None
                    return response,parser,bytes(prefix[valid[0]:]),valid[1]
        raise SourceError('no valid MP3 or ADTS frames in first 64 KiB')
    except Exception:
        response.close();raise

def probe(url,allow_private=False):
    started=time.monotonic()
    try:
        response,parser,prefix,bitrate=verified_stream(url,8,allow_private)
        final=response.url;response.close()
        return {'ok':True,'url':url,'finalUrl':final,'bitrate':bitrate,'codec':parser.codec,'seconds':round(time.monotonic()-started,3),'audioBytes':len(prefix)}
    except Exception as exc:return {'ok':False,'url':url,'reason':str(exc)[:180],'seconds':round(time.monotonic()-started,3)}

def render_catalog_header(data):
    if not data.get('stations'):raise SourceError('refusing to generate an empty firmware catalogue')
    def lit(text):
        # Octal bytes also handle non-BMP station names in portable C++.
        def literal_byte(byte):
            if byte in (34,92):return chr(92)+chr(byte)
            return chr(byte) if 32<=byte<=126 else chr(92)+format(byte,'03o')
        return '"'+''.join(map(literal_byte,text.encode('utf-8')))+'"'
    lines=['// Generated from assets/catalog.json by tools/catalog.py.','// Names/coordinates are directory metadata, not invented city positions.','#pragma once','#include "station_catalog.h"','namespace catalog {','const Station STATIONS[] = {']
    for s in data['stations']:
        routes=s['urls'][:3]+['']*(3-len(s['urls'][:3]))
        fields=[s['id'],s['name'],s['displayName'],s['displayCountry'],s['genre']]
        lines.append('  {'+','.join(lit(x) for x in fields)+',%.6ff,%.6ff,%s,%d,%d,{%s}},'%(s['longitude'],s['latitude'],'true' if s['hasGeo'] else 'false',s['bitrate'],len(s['urls'][:3]),','.join(lit(u) for u in routes)))
    lines+=['};','const unsigned COUNT=sizeof(STATIONS)/sizeof(STATIONS[0]);','}']
    return '\n'.join(lines)+'\n'

def write_catalog(data):
    header=render_catalog_header(data)
    (ROOT/'assets/catalog.json').write_text(json.dumps(data,ensure_ascii=False,indent=2)+'\n')
    (ROOT/'include/stations_data.h').write_text(header)

if __name__=='__main__':
    import argparse
    p=argparse.ArgumentParser();p.add_argument('--verify',action='store_true');p.add_argument('--limit',type=int,default=12);a=p.parse_args()
    data=fetch_catalog(a.limit)
    if a.verify:
        jobs=[(s,u) for s in data['stations'] for u in s['urls']]
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            results=list(pool.map(lambda j:probe(j[1]),jobs))
        for s in data['stations']:
            checks=[r for r in results if r['url'] in s['urls']];s['probe']=checks
            s['urls']=[r['url'] for r in checks if r['ok']]
        data['stations']=[s for s in data['stations'] if s['urls']]
        if not data['stations']:raise SystemExit('No streams passed checks; seed not overwritten')
    write_catalog(data);print('Saved',len(data['stations']),'real stations')
