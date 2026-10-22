#include "mp3_probe.h"
#include "economy_routes.h"
#include "route_health.h"
extern "C" {
#include "aacdec.h"
}
#include <vector>
#include <cstdio>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>
int main(int argc,char** argv){
    assert(argc>=2);
    roamer_audio::RouteHealth health;health.reset(0xfffffff0u);
    assert(!health.unstable(2));assert(!health.unstable(5000));assert(health.unstable(20000));
    assert(!health.unstable(70000));
    radio::SourceRoutes routes;routes.add("https://example.org/original.mp3",128);
    radio::preferEconomy("unknown",routes);assert(routes.count==1);
    radio::preferEconomy("1c3e8be2-5b14-4933-bad3-87cbc227cba4",routes);
    assert(routes.count==2&&routes.hints[0]==48&&routes.hints[1]==128);
    for(int arg=1;arg<argc;arg++){
        std::ifstream f(argv[arg],std::ios::binary);assert(f.good());
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)),{});
        unsigned start=0,rate=0;
        for(unsigned chunk=1;chunk<=2048;chunk*=2){
            radio::Mp3Probe p(true);int result=0;
            for(size_t pos=0;pos<bytes.size()&&!result;pos+=chunk){
                size_t n=bytes.size()-pos;if(n>chunk)n=chunk;
                result=p.feed(bytes.data()+pos,n);
            }
            assert(result==1&&p.aac());rate=p.bitrate();
        }
        radio::AdtsHeader h;
        while(start+7<bytes.size()&&!radio::adtsHeader(bytes.data(),bytes.size(),start,h))start++;
        // Same 32 KiB budget as firmware, reserving input+output first.
        alignas(8) uint8_t arena[32768+16];memset(arena,0xa5,sizeof(arena));
        auto handle=AACInitDecoderPre(arena+5696,32768-5696);assert(handle);
        int16_t samples[2048];unsigned frames=0,errors=0,hz=0;bool nonzero=false;
        size_t pos=start;
        while(radio::adtsHeader(bytes.data(),bytes.size(),pos,h)&&pos+h.length<=bytes.size()){
            unsigned char* packet=bytes.data()+pos;int remaining=h.length;
            int error=AACDecode(handle,&packet,&remaining,samples);
            if(error)errors++;
            else {
                AACFrameInfo info;AACGetLastFrameInfo(handle,&info);
                assert(info.outputSamps>0&&info.outputSamps<=2048&&info.nChans<=2);
                hz=info.sampRateOut;frames++;
                for(int i=0;i<info.outputSamps;i++)if(samples[i])nonzero=true;
            }
            pos+=h.length;
        }
        for(unsigned i=32768;i<sizeof(arena);i++)assert(arena[i]==0xa5);
        assert(frames>20&&errors==0&&nonzero);
        printf("PASS AAC %s: %u frames, %u errors, %u Hz, probe %u kbps; shared arena canary intact\n",argv[arg],frames,errors,hz,rate);
    }
}
