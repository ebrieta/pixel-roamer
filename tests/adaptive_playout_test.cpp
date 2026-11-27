#include "adaptive_playout.h"
#include "audio_buffer.h"
#include <assert.h>
#include <cmath>
#include <cstdio>

using namespace roamer_audio;

static void testBitExactBypass() {
    AdaptivePlayout p;
    p.reset();
    p.updateFill(60000,BUFFER_CAPACITY,true);
    assert(p.permille()==1000&&p.mode()==0);
    for(int i=-32768;i<=32767;i+=137){
        int16_t in=static_cast<int16_t>(i),out[2]={};
        unsigned n=p.process(in,out);
        assert(n==1&&out[0]==in);
    }
    puts("PASS adaptive playout: 1.000x bit-exact bypass");
}

static void testHysteresisAndSmoothness() {
    AdaptivePlayout p;
    p.reset();
    // Stay normal down to 38%.
    p.updateFill(38*1024,100*1024,true);
    assert(p.mode()==0);
    // Drop below 38% -> gentle heal (mode 1).
    for(int b=0;b<200;b++)p.updateFill(30*1024,100*1024,true);
    assert(p.mode()==1&&p.stepQ16()==AdaptivePlayout::gentleQ16&&p.permille()==988);
    // Hysteresis: rising to 50% keeps mode 1 until >= 55%.
    p.updateFill(50*1024,100*1024,true);
    assert(p.mode()==1);
    // Drop below 15% -> deep heal (mode 2).
    for(int b=0;b<200;b++)p.updateFill(10*1024,100*1024,true);
    assert(p.mode()==2&&p.stepQ16()==AdaptivePlayout::deepQ16&&p.permille()==975);

    // Feed a 440 Hz sine wave through deep heal and check no clicks/jumps.
    double prev=0;
    size_t emittedTotal=0;
    const size_t inputCount=48000;
    for(size_t i=0;i<inputCount;i++){
        int16_t s=static_cast<int16_t>(24000.0*std::sin(2.0*3.141592653589793*440.0*i/48000.0));
        int16_t out[2]={};
        unsigned n=p.process(s,out);
        assert(n==1||n==2);
        for(unsigned k=0;k<n;k++){
            if(emittedTotal>0){
                double jump=std::fabs(double(out[k])-prev);
                // Max step of 24000*sin(2*pi*440/48000) is ~1382; interpolation must not spike.
                assert(jump<1600.0);
            }
            prev=out[k];
            emittedTotal++;
        }
    }
    // At 0.975x step, 48000 input samples should stretch to ~49230 output samples (~+2.56%).
    assert(emittedTotal>49000&&emittedTotal<49400);

    // Rising above 55% smoothly returns to 1.000x.
    for(int b=0;b<300;b++)p.updateFill(60*1024,100*1024,true);
    assert(p.mode()==0&&p.stepQ16()==AdaptivePlayout::unityQ16&&p.permille()==1000);
    puts("PASS adaptive playout: hysteresis, smooth sine stretch, zero clicks");
}

static unsigned simulateMultiStallLive(bool adaptive) {
    // 64 kbps live stream (strictly 1.0x supply rate = 8 bytes/ms!), 80 KiB ring,
    // repeated 3-second stalls every 180 seconds over 12 minutes.
    // Without adaptive playout, each 3 s stall permanently drains 24 KiB and the
    // third stall hits 0 (rebuffer). With adaptive playout, buffer heals between stalls!
    constexpr size_t cap=BUFFER_CAPACITY;
    constexpr unsigned kbps=64;
    constexpr unsigned bytesPerMs=kbps/8;
    double buffered=48*1024;
    AdaptivePlayout p;
    p.reset();
    unsigned rebuffers=0;
    for(unsigned sec=0;sec<720;sec++){
        const bool stall=(sec==60||sec==61||sec==62||sec==240||sec==241||sec==242||sec==420||sec==421||sec==422||sec==600||sec==601||sec==602);
        for(unsigned b=0;b<187;b++){ // ~187 blocks/sec of 256 frames
            p.updateFill(static_cast<size_t>(buffered<0?0:buffered),cap,adaptive);
        }
        const double supply=stall?0.0:double(bytesPerMs)*1000.0;
        const double consume=double(bytesPerMs)*1000.0*(double(p.stepQ16())/double(AdaptivePlayout::unityQ16));
        buffered+=supply-consume;
        if(buffered>double(cap))buffered=double(cap);
        if(buffered<=0.0){
            rebuffers++;
            buffered=double(BufferPolicy::target(kbps,true,cap));
        }
    }
    return rebuffers;
}

int main() {
    testBitExactBypass();
    testHysteresisAndSmoothness();
    unsigned withoutAdaptive=simulateMultiStallLive(false);
    unsigned withAdaptive=simulateMultiStallLive(true);
    assert(withoutAdaptive>=2);
    assert(withAdaptive==0);
    printf("PASS live multi-stall healing: without adaptive=%u rebuffers, with adaptive=%u rebuffers\n",
           withoutAdaptive,withAdaptive);
    return 0;
}
