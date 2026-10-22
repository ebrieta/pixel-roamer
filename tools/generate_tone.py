"""Build-only: pip install lameenc. Creates an original 60 s, 128kbps MP3 fixture."""
import array
import math
import pathlib
import sys
import lameenc

rate=44100
encoder=lameenc.Encoder()
encoder.set_bit_rate(128)
encoder.set_in_sample_rate(rate)
encoder.set_channels(2)
encoder.set_quality(2)
dest=pathlib.Path(__file__).resolve().parents[1]/"assets/test-tone.mp3"
with dest.open("wb") as output:
    for second in range(60):
        pcm=array.array("h")
        for i in range(rate):
            t=second+i/rate
            envelope=min(1,t/.05,(60-t)/.05)
            sample=int(envelope*6000*(math.sin(2*math.pi*220*t)+.3*math.sin(2*math.pi*440*t)))
            pcm.extend((sample,sample))
        if sys.byteorder!="little":pcm.byteswap()
        output.write(encoder.encode(pcm.tobytes()))
    output.write(encoder.flush())
print(dest)
