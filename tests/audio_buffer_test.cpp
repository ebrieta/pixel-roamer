#include "audio_buffer.h"
#include "recovery_deadline.h"
#include <algorithm>
#include <assert.h>
#include <cstdio>
#include <thread>
#include <vector>
#include <memory>

using namespace roamer_audio;
uint8_t pattern(uint32_t i){return (uint8_t)(i^(i>>8)^(i>>16));}

void concurrentTest() {
    SpscBuffer<4096> buffer;
    constexpr uint32_t total=8*1024*1024;
    std::thread producer([&]{
        uint8_t data[257];uint32_t position=0;
        while(position<total) {
            size_t count=std::min<uint32_t>(sizeof(data),total-position);
            for(size_t j=0;j<count;j++)data[j]=pattern(position+j);
            size_t n=buffer.write(data,count);
            position+=n;if(!n)std::this_thread::yield();
        }
    });
    uint8_t data[513];uint32_t position=0;
    while(position<total) {
        size_t n=buffer.read(data,sizeof(data));
        for(size_t j=0;j<n;j++)assert(data[j]==pattern(position+j));
        position+=n;if(!n)std::this_thread::yield();
    }
    producer.join();assert(buffer.size()==0);
    printf("PASS concurrent SPSC: 8 MiB byte-accurate, wrapping, backpressure\n");
}

void metadataTest() {
    std::vector<uint8_t> input,expected;
    for(int block=0;block<100;block++){
        for(int j=0;j<7;j++){uint8_t x=pattern(block*7+j);input.push_back(x);expected.push_back(x);}
        int units=block%3;input.push_back(units);
        for(int j=0;j<units*16;j++)input.push_back((uint8_t)(j+block));
    }
    for(size_t chunk=1;chunk<65;chunk++) {
        IcyStripper parser,inPlace;parser.reset(7);inPlace.reset(7);
        std::vector<uint8_t> actual;uint8_t output[64];
        for(size_t pos=0;pos<input.size();pos+=chunk){
            uint8_t overlapping[64];
            const size_t length=std::min(chunk,input.size()-pos);
            memcpy(overlapping,input.data()+pos,length);
            size_t n=parser.process(input.data()+pos,length,output);
            assert(inPlace.process(overlapping,length,overlapping)==n);
            assert(!memcmp(output,overlapping,n));
            actual.insert(actual.end(),output,output+n);
        }
        assert(actual==expected);
    }
    IcyStripper pass;pass.reset(0);
    uint8_t output[4],data[]={0,255,7,1};
    assert(pass.process(data,4,output)==4&&memcmp(data,output,4)==0);
    assert(pass.process(data,4,data)==4&&memcmp(data,output,4)==0);
    printf("PASS in-place and out-of-place ICY metadata: 64 packet sizes, split length/payload, zero-length blocks\n");
}

void gateTest() {
    StarvationGate gate(100);
    assert(gate.poll(0,false,128,100)==StarvationGate::Wait);
    assert(gate.poll(0,false,128,129)==StarvationGate::Wait);
    assert(gate.poll(0,false,128,130)==StarvationGate::EnterRecovery);
    assert(gate.poll(16000,false,128,500)==StarvationGate::Wait);
    assert(gate.poll(57343,false,128,800)==StarvationGate::Wait);
    assert(gate.poll(57344,false,128,900)==StarvationGate::Resumed);
    assert(BufferPolicy::target(48,false)==49152);
    // A five-second live refill at 48 kbps leaves room for the stall itself.
    assert(BufferPolicy::target(48,true)==30000);
    StarvationGate shortGap(0);
    assert(shortGap.poll(10,false,128,7)==StarvationGate::Ready);
    assert(!shortGap.recovering());
    StarvationGate eof(0);
    assert(eof.poll(0,true,128,0)==StarvationGate::Ready);
    StarvationGate wrap(0xfffffff0u);
    assert(wrap.poll(0,false,128,0xfffffff0u)==StarvationGate::Wait);
    assert(wrap.poll(0,false,128,14)==StarvationGate::EnterRecovery);
    assert(BufferPolicy::target(320,true)==57344);
    assert(BufferPolicy::target(128,false)==49152);
    StarvationGate packetGap(0);
    assert(packetGap.poll(1000,false,128,0)==StarvationGate::Ready);
    assert(packetGap.poll(1100,false,128,29)==StarvationGate::Ready);
    assert(!packetGap.recovering());
    printf("PASS recovery gate: grace, hysteresis, EOF, clock wrap, bounded thresholds\n");
}

void recoveryDeadlineTest() {
    for(unsigned kbps:{32,48,64,128,320}){
        for(unsigned mode:{0,1,2}){
            StarvationGate gate(0);
            RecoveryDeadline deadline;
            bool resumed=false,expired=false;
            for(uint32_t now=0;now<=13000;now++){
                unsigned refillMs=now>4000?now-4000:0;
                // Mode 0 refills at live rate, mode 1 is dead, mode 2 trickles.
                size_t available=(size_t)refillMs*(mode==0?kbps:mode==1?0:1)/8;
                auto decision=gate.poll(available,false,kbps,now);
                if(decision==StarvationGate::EnterRecovery)deadline.start(now);
                if(decision==StarvationGate::Resumed){
                    assert(!deadline.expired(now)&&now<=9000);
                    resumed=true;break;
                }
                if(deadline.expired(now)){assert(now==12030);expired=true;break;}
            }
            assert(resumed==(mode==0)&&expired==(mode!=0));
        }
    }
    puts("PASS live recovery: 32/48/64/128/320 kbps resume after a 4 s stall; dead and trickling routes expire");
}

struct Result {unsigned capacity,kbps,stallMs,startupMs,gaps,pausedMs;};
template<size_t Capacity>
Result simulate(unsigned kbps,unsigned stallMs,bool jitter=false,unsigned supplyKbps=0) {
    SpscBuffer<Capacity> buffer;
    uint8_t bytes[128]={},sink[128];
    bool started=false;
    unsigned startup=0,gaps=0,paused=0;
    StarvationGate gate(0,Capacity);
    unsigned networkKbps=supplyKbps?supplyKbps:kbps*2;
    // Deterministic 40 s experiment. Stalls begin after the buffer is full.
    for(unsigned now=0;now<40000;now++) {
        bool stall=now>=15000&&now<15000+stallMs;
        if(jitter&&now%1100<180)stall=true;
        if(!stall) {
            size_t supply=networkKbps/8;
            while(supply){size_t n=std::min(supply,sizeof(bytes));buffer.write(bytes,n);supply-=n;}
        }
        if(!started) {
            if(buffer.size()>=BufferPolicy::target(kbps,false,Capacity)){started=true;startup=now;}
            else continue;
        }
        auto decision=gate.poll(buffer.size(),false,kbps,now);
        if(decision==StarvationGate::EnterRecovery)gaps++;
        if(decision==StarvationGate::Wait||decision==StarvationGate::EnterRecovery){paused++;continue;}
        size_t consumed=buffer.read(sink,kbps/8);
        if(consumed<kbps/8)paused++;
    }
    return {(unsigned)Capacity,kbps,stallMs,startup,gaps,paused};
}
int main() {
    concurrentTest();metadataTest();gateTest();recoveryDeadlineTest();
    auto small=simulate<4096>(128,3000);
    auto normal=simulate<65536>(128,3000);
    auto longGap=simulate<65536>(128,6000);
    auto highRate=simulate<65536>(192,3000);
    auto maxRate=simulate<65536>(320,2000);
    auto jitter=simulate<65536>(128,500,true);
    auto low48=simulate<65536>(48,6000);
    auto low64=simulate<65536>(64,6000);
    assert(low48.gaps==0&&low64.gaps==0);
    auto live48=simulate<65536>(48,6000,false,48);
    auto live64=simulate<65536>(64,6000,false,64);
    assert(live48.gaps==0&&live64.gaps==0);
    auto insufficient=simulate<65536>(128,0,false,96);
    assert(small.gaps>0);assert(normal.gaps==0);assert(longGap.gaps==1);
    assert(highRate.gaps==1);assert(maxRate.gaps==1);assert(jitter.gaps==0);
    assert(insufficient.gaps>0);
    printf("\nSIMULATED, not measured audible dropouts. 40 s run; supply normally 2x bitrate.\n");
    printf("capacity_bytes,kbps,stall_ms,startup_ms,rebuffer_events,input_paused_ms\n");
    for(auto r:{small,normal,longGap,highRate,maxRate,jitter,low48,low64,live48,live64,insufficient})
        printf("%u,%u,%u,%u,%u,%u\n",r.capacity,r.kbps,r.stallMs,r.startupMs,r.gaps,r.pausedMs);
}
