"""Tests for the buffered companion relay endpoint (/relay?url=...)."""
import http.server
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
    upstream,up_state=start_flaky_upstream()
    up_url=f'http://127.0.0.1:{upstream.server_port}/live.mp3'

    # 1. Public-only relay blocks private/loopback upstream (SSRF guard)
    public_relay=preview_server.create_server(('127.0.0.1',0),preview_server.Store({'stations':[]}),allow_private=False)
    pt=threading.Thread(target=public_relay.serve_forever,daemon=True);pt.start()
    try:
        try:
            urllib.request.urlopen(f'http://127.0.0.1:{public_relay.server_port}/relay?url={urllib.parse.quote(up_url,safe="")}',timeout=5)
            raise AssertionError('Expected private upstream to be rejected')
        except urllib.error.HTTPError as err:
            assert err.code==502,err.code
        try:
            urllib.request.urlopen(f'http://127.0.0.1:{public_relay.server_port}/relay?url=ftp://example.com/x',timeout=5)
            raise AssertionError('Expected invalid scheme to be rejected')
        except urllib.error.HTTPError as err:
            assert err.code==400,err.code
    finally:
        public_relay.shutdown();public_relay.server_close()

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
