"""Start deterministic local sources and a real v0.26 relay for Chrome."""
import json
from pathlib import Path
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))

import audit_catalog
import jitter_server
import preview_server

with tempfile.TemporaryDirectory(prefix='roamer-chrome-') as temp:
    directory = Path(temp)
    tone = (ROOT/'assets/test-tone.mp3').read_bytes()
    source = jitter_server.create_server(('127.0.0.1',0),
        jitter_server.Config(tone,chunked=True,icy_metaint=4096,stall_seconds=0,duration=25))
    source_thread = threading.Thread(target=source.serve_forever,daemon=True)
    source_thread.start()
    url = f'http://127.0.0.1:{source.server_port}/stream.mp3'
    station = dict(id='offline-tokyo-jazz',name='Tokyo Jazz Fixture',city='Tokyo',
                   country='Japan',countryCode='JP',genre='Jazz',longitude=139.69,
                   latitude=35.69,hasGeo=True,bitrate=128,urls=[url])
    catalog = json.loads((ROOT/'assets/global-catalog.json').read_text())
    catalog['stations'].insert(0,station)
    relay = preview_server.create_server(('127.0.0.1',0),preview_server.Store(catalog),
                                         allow_private=True,data_dir=directory)
    relay_thread = threading.Thread(target=relay.serve_forever,daemon=True)
    relay_thread.start()
    try:
        report = audit_catalog.audit([station],rate=10,host_rate=10,allow_private=True)
        audit_catalog.write_outputs(directory/'audit',report,audit_catalog.curate([station],report,1))
        relay.recorder.add(dict(name='Tokyo Jazz Archive',url=url,start=time.time(),duration=3))
        print(json.dumps({'base':f'http://127.0.0.1:{relay.server_port}','source':url}),flush=True)
        sys.stdin.read()
    finally:
        relay.shutdown()
        relay.server_close()
        source.shutdown()
        source.server_close()
