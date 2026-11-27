#include "tiered_buffer.h"
#include <algorithm>
#include <assert.h>
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

using namespace roamer_audio;

static uint8_t pattern(uint32_t i){return static_cast<uint8_t>(i^(i>>8)^(i>>16)^(i>>24));}

class MemoryBacking final : public RingBackingStore {
    std::vector<uint8_t> mem_;
public:
    bool failWrites=false;
    size_t writeOps=0,readOps=0;
    explicit MemoryBacking(size_t cap):mem_(cap,0){}
    bool writeAt(uint32_t offset,const uint8_t* data,size_t length) override {
        if(failWrites||offset+length>mem_.size())return false;
        memcpy(mem_.data()+offset,data,length);
        writeOps++;return true;
    }
    bool readAt(uint32_t offset,uint8_t* data,size_t length) override {
        if(offset+length>mem_.size())return false;
        memcpy(data,mem_.data()+offset,length);
        readOps++;return true;
    }
    void reset() override {std::fill(mem_.begin(),mem_.end(),0);}
};

static void testSpillAndDrainExactFifo() {
    // Small capacities to force multiple backing wrap-arounds.
    TieredAudioBuffer<8192,16384,65536> buf;
    MemoryBacking disk(65536);
    buf.attachBacking(&disk);
    assert(buf.backingEnabled()&&buf.totalCapacity()==8192+16384+65536);

    // Push 70 KiB burst before consumer reads a single byte: must fill egress (16 KiB)
    // and spill >50 KiB onto backing store cleanly.
    constexpr uint32_t burst=70000;
    uint32_t written=0;
    uint8_t tmp[1000];
    while(written<burst){
        uint32_t chunk=std::min<uint32_t>(sizeof(tmp),burst-written);
        for(uint32_t i=0;i<chunk;i++)tmp[i]=pattern(written+i);
        size_t w=buf.writeIngress(tmp,chunk);
        written+=static_cast<uint32_t>(w);
        while(buf.pump(false)){}
    }
    assert(buf.backingBuffered()>=48000&&disk.writeOps>0);
    assert(buf.totalBuffered()==burst);

    // Now push another 120 KiB while consuming steadily, wrapping the 64 KiB backing twice.
    constexpr uint32_t total=190000;
    uint32_t readPos=0;
    uint8_t out[777];
    while(readPos<total){
        if(written<total){
            uint32_t chunk=std::min<uint32_t>(sizeof(tmp),total-written);
            for(uint32_t i=0;i<chunk;i++)tmp[i]=pattern(written+i);
            written+=static_cast<uint32_t>(buf.writeIngress(tmp,chunk));
        }
        buf.pump(written==total);
        size_t got=buf.readEgress(out,sizeof(out));
        for(size_t i=0;i<got;i++)assert(out[i]==pattern(readPos+static_cast<uint32_t>(i)));
        readPos+=static_cast<uint32_t>(got);
    }
    assert(buf.consumerFinished(true)&&buf.totalBuffered()==0&&buf.backingBuffered()==0);
    assert(disk.readOps>0);
    printf("PASS tiered spill/drain FIFO: %u bytes exact, sd_writes=%zu sd_reads=%zu\n",total,disk.writeOps,disk.readOps);
}

static void testThreeThreadConcurrentStress() {
    TieredAudioBuffer<16384,32768,131072> buf;
    MemoryBacking disk(131072);
    buf.attachBacking(&disk);
    constexpr uint32_t total=6*1024*1024;
    std::atomic<bool> producerDone{false};
    std::atomic<bool> consumerDone{false};

    std::thread producer([&]{
        uint32_t pos=0;
        while(pos<total){
            uint8_t* dst=nullptr;
            size_t span=buf.writeIngressSpan(dst);
            if(!span){std::this_thread::yield();continue;}
            size_t take=std::min<size_t>(span,std::min<uint32_t>(1399,total-pos));
            for(size_t i=0;i<take;i++)dst[i]=pattern(pos+static_cast<uint32_t>(i));
            buf.commitIngress(take);
            pos+=static_cast<uint32_t>(take);
        }
        producerDone.store(true,std::memory_order_release);
    });

    std::thread storage([&]{
        while(!consumerDone.load(std::memory_order_acquire)){
            if(!buf.pump(producerDone.load(std::memory_order_acquire))){
                std::this_thread::yield();
            }
        }
    });

    uint32_t pos=0;
    uint8_t out[613];
    while(pos<total){
        size_t n=buf.readEgress(out,sizeof(out));
        if(!n){std::this_thread::yield();continue;}
        for(size_t i=0;i<n;i++)assert(out[i]==pattern(pos+static_cast<uint32_t>(i)));
        pos+=static_cast<uint32_t>(n);
    }
    consumerDone.store(true,std::memory_order_release);
    producer.join();
    storage.join();
    assert(buf.totalBuffered()==0&&buf.consumerFinished(true));
    printf("PASS 3-thread tiered stress: 6 MiB byte-exact across RAM+backing (writes=%zu reads=%zu)\n",disk.writeOps,disk.readOps);
}

static void testRamOnlyFallbackAndErrorDegrade() {
    TieredAudioBuffer<8192,16384,65536> buf;
    assert(!buf.backingEnabled()&&buf.totalCapacity()==8192+16384);
    uint32_t total=100000,wPos=0,rPos=0;
    uint8_t in[511],out[389];
    while(rPos<total){
        if(wPos<total){
            uint32_t take=std::min<uint32_t>(sizeof(in),total-wPos);
            for(uint32_t i=0;i<take;i++)in[i]=pattern(wPos+i);
            wPos+=static_cast<uint32_t>(buf.writeIngress(in,take));
        }
        buf.pump(wPos==total);
        size_t n=buf.readEgress(out,sizeof(out));
        for(size_t i=0;i<n;i++)assert(out[i]==pattern(rPos+static_cast<uint32_t>(i)));
        rPos+=static_cast<uint32_t>(n);
    }
    assert(buf.consumerFinished(true));

    // Failing backing store cleanly degrades to RAM-only mode.
    MemoryBacking badDisk(65536);
    badDisk.failWrites=true;
    buf.reset();
    buf.attachBacking(&badDisk);
    assert(buf.backingEnabled());
    // Fill egress completely (16 KiB) + 4 KiB ingress to trigger spill attempt.
    uint8_t block[4096]={};
    for(int k=0;k<5;k++){
        buf.writeIngress(block,sizeof(block));
        while(buf.pump(false)){}
    }
    assert(!buf.backingEnabled());
    puts("PASS tiered RAM-only fallback and SD write-failure graceful degradation");
}

int main() {
    testSpillAndDrainExactFifo();
    testThreeThreadConcurrentStress();
    testRamOnlyFallbackAndErrorDegrade();
    return 0;
}
