"""Local MP3 test stream with repeatable network stalls, chunking and ICY metadata.

Default bind is loopback. On the device's LAN, explicitly use --bind 0.0.0.0.
No third-party audio or network service is used.
"""
import argparse
import http.server
import pathlib
import random
import time
from dataclasses import dataclass

@dataclass
class Config:
    audio: bytes
    kbps: int = 128
    supply_multiplier: float = 2
    stall_at: float = 15
    stall_seconds: float = 3
    jitter_ms: float = 0
    chunked: bool = False
    icy_metaint: int = 0
    duration: float = 60

def create_server(address, config):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version="HTTP/1.1"
        def do_GET(self):
            if self.path!="/stream.mp3":
                self.send_error(404);return
            self.send_response(200)
            self.send_header("Content-Type","audio/mpeg")
            self.send_header("icy-br",str(config.kbps))
            if config.chunked:self.send_header("Transfer-Encoding","chunked")
            if config.icy_metaint:self.send_header("icy-metaint",str(config.icy_metaint))
            self.send_header("Connection","close")
            self.end_headers()
            started=time.monotonic();stalled=False;position=0
            metadata_left=config.icy_metaint
            rng=random.Random(42)
            def emit(data):
                if config.chunked:
                    self.wfile.write(f"{len(data):X}\r\n".encode()+data+b"\r\n")
                else:self.wfile.write(data)
                self.wfile.flush()
            try:
                while time.monotonic()-started<config.duration:
                    elapsed=time.monotonic()-started
                    if not stalled and elapsed>=config.stall_at:
                        print(f"stall {config.stall_seconds:.3f}s at {elapsed:.3f}s",flush=True)
                        time.sleep(config.stall_seconds);stalled=True
                    size=min(1024,len(config.audio)-position)
                    if config.icy_metaint:size=min(size,metadata_left)
                    payload=config.audio[position:position+size]
                    emit(payload)
                    position=(position+size)%len(config.audio)
                    if config.icy_metaint:
                        metadata_left-=size
                        if not metadata_left:
                            title=b"StreamTitle='Synthetic test tone';"
                            units=(len(title)+15)//16
                            emit(bytes([units])+title.ljust(units*16,b"\0"))
                            metadata_left=config.icy_metaint
                    time.sleep(size/(config.kbps*125*config.supply_multiplier))
                    if config.jitter_ms and rng.random()<.06:
                        time.sleep(rng.uniform(0,config.jitter_ms)/1000)
                if config.chunked:self.wfile.write(b"0\r\n\r\n")
            except (BrokenPipeError,ConnectionResetError):
                pass
            finally:self.close_connection=True
    return http.server.ThreadingHTTPServer(address,Handler)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--file",type=pathlib.Path,default=pathlib.Path(__file__).resolve().parents[1]/"assets/test-tone.mp3")
    p.add_argument("--bind",default="127.0.0.1")
    p.add_argument("--port",type=int,default=8766)
    p.add_argument("--kbps",type=int,default=128)
    p.add_argument("--supply-multiplier",type=float,default=2)
    p.add_argument("--stall-at",type=float,default=15)
    p.add_argument("--stall-seconds",type=float,default=3)
    p.add_argument("--jitter-ms",type=float,default=0)
    p.add_argument("--chunked",action="store_true")
    p.add_argument("--icy-metaint",type=int,default=0)
    p.add_argument("--duration",type=float,default=60)
    a=p.parse_args()
    if not 32<=a.kbps<=320 or a.supply_multiplier<=0 or min(a.stall_at,a.stall_seconds,a.jitter_ms,a.icy_metaint)<0 or a.duration<=0:
        p.error("invalid timing, rate or metadata interval")
    audio=a.file.read_bytes()
    if not audio:p.error("empty MP3 file")
    config=Config(audio,a.kbps,a.supply_multiplier,a.stall_at,a.stall_seconds,a.jitter_ms,a.chunked,a.icy_metaint,a.duration)
    server=create_server((a.bind,a.port),config)
    print(f"MP3 test stream: http://{a.bind}:{a.port}/stream.mp3",flush=True)
    try:server.serve_forever()
    except KeyboardInterrupt:pass
    finally:server.server_close()
if __name__=="__main__":main()
