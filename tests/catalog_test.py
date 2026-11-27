import contextlib
import copy
import http.client
import http.server
import io
import json
import pathlib
import sys
import threading
import time
import unittest
from unittest.mock import patch
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]/'tools'))
import catalog
import preview_server

UID='00000000-0000-0000-0000-000000000001'
def record(**kw):
    r=dict(stationuuid=UID,name='Real Radio',country='France',countrycode='FR',codec='MP3',hls=0,lastcheckok=1,bitrate=128,url_resolved='https://example.org/live',url='https://example.org/live',geo_lat=0.,geo_long=0.,tags='jazz')
    r.update(kw);return r

class CatalogTests(unittest.TestCase):
    def test_filters_and_coordinates(self):
        good=catalog.normalize([record()]);self.assertEqual(len(good),1);self.assertTrue(good[0]['hasGeo'])
        for change in [dict(codec='FLAC'),dict(hls=1),dict(lastcheckok=0),dict(bitrate=320),dict(bitrate=0),dict(stationuuid='bad'),dict(url_resolved='file:///private',url='ftp://host/live')]:
            self.assertEqual(catalog.normalize([record(**change)]),[])
        for change in [dict(geo_lat=None),dict(geo_lat=float('nan')),dict(geo_long=181)]:
            self.assertFalse(catalog.normalize([record(**change)])[0]['hasGeo'])
    def test_adts_checks(self):
        self.assertEqual(catalog.normalize([record(codec='AAC+')])[0]['codec'],'AAC+')
        frame=bytes.fromhex('fff15080101ffc')+bytes(121)
        self.assertEqual(catalog.adts_header(frame,0),(128,44100,2))
        self.assertEqual(catalog.adts_sync(b'junk'+frame*3),(4,44))
        self.assertIsNone(catalog.adts_sync(frame*2))
        for offset,mask in [(1,2),(2,0x80),(3,0x80),(6,1)]:
            bad=bytearray(frame);bad[offset]^=mask
            self.assertIsNone(catalog.adts_sync(bad*3))

    def test_dedup_and_bounded_routes(self):
        data=catalog.normalize([record(),record(url_resolved='https://example.org/backup'),record(url_resolved='https://example.org/third'),record(url_resolved='https://example.org/fourth')])
        self.assertEqual(len(data),1);self.assertEqual(len(data[0]['urls']),3)
        self.assertEqual(catalog.normalize([record(url='https://example.org/list.pls')])[0]['urls'],['https://example.org/live'])
        with self.assertRaises(catalog.SourceError):catalog.write_catalog({'stations':[]})
    def test_mirror_failover(self):
        def opening(request,**kw):
            if 'bad.invalid' in request.full_url:raise TimeoutError('fixture timeout')
            return contextlib.closing(io.BytesIO(json.dumps([record()]).encode()))
        with patch.object(catalog.urllib.request,'urlopen',side_effect=opening):
            data,host=catalog.directory({},('bad.invalid','good.invalid'))
        self.assertEqual(host,'good.invalid');self.assertEqual(data[0]['stationuuid'],UID)

class RelayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tone=(catalog.ROOT/'assets/test-tone.mp3').read_bytes()[:32768]
        cls.adts=(bytes.fromhex('fff15080101ffc')+bytes(121))*40
        class Source(http.server.BaseHTTPRequestHandler):
            def log_message(self,*args):pass
            def do_GET(self):
                if self.path=='/bad':self.send_error(404);return
                if self.path=='/slow':time.sleep(.2)
                content='audio/mpeg'
                if self.path in ('/aac','/aacp','/generic'):
                    data=cls.adts
                    content={'/aac':'audio/aac','/aacp':'audio/aacp','/generic':'application/octet-stream'}[self.path]
                elif self.path in ('/good','/slow'):data=cls.tone
                else:
                    data=b'<html>Not audio</html>'
                    if self.path=='/bad-aac':content='audio/aac'
                self.send_response(200);self.send_header('Content-Type',content);self.send_header('Content-Length',str(len(data)));self.end_headers()
                try:self.wfile.write(data)
                except (BrokenPipeError,ConnectionResetError):pass
        cls.server=http.server.ThreadingHTTPServer(('127.0.0.1',0),Source)
        cls.thread=threading.Thread(target=cls.server.serve_forever,daemon=True);cls.thread.start()
        cls.base='http://127.0.0.1:'+str(cls.server.server_port)
    @classmethod
    def tearDownClass(cls):cls.server.shutdown();cls.server.server_close();cls.thread.join()
    def station(self):
        s=catalog.normalize([record()])[0];s['urls']=[self.base+'/bad',self.base+'/fake',self.base+'/good'];return s
    def test_three_routes_validate_before_output(self):
        s=self.station();store=preview_server.Store({'stations':[s]})
        generator=preview_server.stream(store,s,allow_private=True)
        first=next(generator)
        self.assertIsNotNone(catalog.mp3_sync(first))
        health=store.status(UID);self.assertEqual(health['route'],3);self.assertEqual(health['failures'],2)
        generator.close()
    def test_adts_probe_and_relay(self):
        for path in ('/aac','/aacp','/generic'):
            with self.subTest(path=path):
                result=catalog.probe(self.base+path,allow_private=True)
                self.assertTrue(result['ok'])
                self.assertEqual(result['codec'],'AAC')
                self.assertEqual(result['bitrate'],44)
        with self.assertRaises(catalog.SourceError):catalog.verified_stream(self.base+'/bad-aac',1,True)

    def test_timeout_and_unknown_format(self):
        with self.assertRaises(Exception):catalog.verified_stream(self.base+'/slow',.05,True)
        with self.assertRaises(catalog.SourceError):catalog.verified_stream(self.base+'/fake',1,True)
        with self.assertRaises(catalog.SourceError):catalog.public_address(self.base)
    def test_http_api_and_relay_and_stale_cache(self):
        s=self.station();store=preview_server.Store({'version':3,'stations':[s]})
        server=preview_server.create_server(('127.0.0.1',0),store,allow_private=True)
        thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
        def request(path):
            connection=http.client.HTTPConnection('127.0.0.1',server.server_port,timeout=3)
            connection.request('GET',path);response=connection.getresponse();return connection,response
        try:
            connection,response=request('/api/catalog');self.assertEqual(json.loads(response.read())['stations'][0]['id'],UID);connection.close()
            connection,response=request('/stream/'+UID);self.assertEqual(response.status,200);data=response.read(8192);self.assertIsNotNone(catalog.mp3_sync(data));connection.close()
            s['urls']=[self.base+'/aacp']
            connection,response=request('/stream/'+UID)
            self.assertEqual(response.getheader('Content-Type'),'audio/aac')
            self.assertIsNotNone(catalog.adts_sync(response.read()))
            self.assertEqual(store.status(UID)['codec'],'AAC')
            connection.close()
            with patch.object(preview_server.large_catalog,'fetch',side_effect=catalog.SourceError('offline')):
                connection,response=request('/api/catalog?refresh=1');self.assertEqual(response.status,503);response.read();connection.close()
            self.assertEqual(store.snapshot()['stations'][0]['id'],UID)
            connection,response=request('/stream/not-a-station');self.assertEqual(response.status,404);response.read();connection.close()
        finally:server.shutdown();server.server_close();thread.join()

if __name__=='__main__':unittest.main(verbosity=2)
