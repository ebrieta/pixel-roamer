"""Verify test-fixture wire framing; this is not an ESP32 network/audio test."""
import http.client
import pathlib
import sys
import threading
import time
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]/"tools"))
from jitter_server import Config,create_server

fixture=bytes(i%251 for i in range(4096))
for chunked in (False,True):
    config=Config(fixture,supply_multiplier=2,stall_at=.03,stall_seconds=.08,
                  icy_metaint=37,chunked=chunked,duration=.25)
    server=create_server(("127.0.0.1",0),config)
    thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
    conn=http.client.HTTPConnection("127.0.0.1",server.server_port,timeout=3)
    started=time.monotonic()
    conn.request("GET","/stream.mp3")
    response=conn.getresponse()
    assert response.status==200 and response.getheader("icy-metaint")=="37"
    raw=response.read()  # http.client removes HTTP chunk framing.
    assert time.monotonic()-started>=.08
    audio=bytearray();pos=0
    while pos<len(raw):
        count=min(37,len(raw)-pos);audio+=raw[pos:pos+count];pos+=count
        if count<37 or pos==len(raw):break
        units=raw[pos];pos+=1+units*16
    expected=(fixture*((len(audio)//len(fixture))+1))[:len(audio)]
    assert audio==expected
    conn.close();server.shutdown();server.server_close();thread.join()
    print(f"PASS fixture HTTP chunked={chunked}, ICY stripping, injected stall, {len(audio)} audio bytes")
