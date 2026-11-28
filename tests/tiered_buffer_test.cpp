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
    bool failReads=false;
    int failWriteAfter=-1; // If >=0, fail once writeOps reaches this count
    size_t writeOps=0,readOps=0;
    explicit MemoryBacking(size_t cap):mem_(cap,0){}
    bool writeAt(uint32_t offset,const uint8_t* data,size_t length) override {
        if(failWrites||(failWriteAfter>=0&&static_cast<int>(writeOps)>=failWriteAfter)||offset+length>mem_.size())
            return false;
        memcpy(mem_.data()+offset,data,length);
        writeOps++;return true;
    }
    bool readAt(uint32_t offset,uint8_t* data,size_t length) override {
        if(failReads||offset+length>mem_.size())return false;
        memcpy(data,mem_.data()+offset,length);
        readOps++;return true;
    }
    void reset() override {std::fill(mem_.begin(),mem_.end(),0);}
};

static void testSpillAndDrainExactFifo() {
    TieredAudioBuffer<8192,16384,65536> buf;
    MemoryBacking disk(65536);
    buf.attachBacking(&disk);
    assert(buf.backingEnabled()&&buf.totalCapacity()==8192+16384+65536);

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
    while(!buf.consumerFinished(true))buf.pump(true);
    assert(buf.totalBuffered()==0&&buf.backingBuffered()==0);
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
    while(true){
        const bool drained=buf.storageDrained();
        size_t n=buf.readEgress(out,sizeof(out));
        if(n){
            for(size_t i=0;i<n;i++)assert(out[i]==pattern(pos+static_cast<uint32_t>(i)));
            pos+=static_cast<uint32_t>(n);
            continue;
        }
        if(drained)break;
        std::this_thread::yield();
    }
    assert(pos==total);
    consumerDone.store(true,std::memory_order_release);
    producer.join();
    storage.join();
    assert(buf.totalBuffered()==0&&buf.consumerFinished(true));
    printf("PASS 3-thread tiered stress: 6 MiB byte-exact across RAM+backing (writes=%zu reads=%zu)\n",disk.writeOps,disk.readOps);
}

static void testSdWriteFailureByteConservation() {
    // Case 1: SD already holds backlog (3 x 4 KiB = 12 KiB) + egress full (16 KiB),
    // then the 4th SD write fails. ZERO bytes may be lost, and strict FIFO order must hold!
    TieredAudioBuffer<8192,16384,65536> buf;
    MemoryBacking disk(65536);
    disk.failWriteAfter=3;
    buf.attachBacking(&disk);

    static uint32_t recorded=0;
    recorded=0;
    const auto record=[](const uint8_t* data,size_t count){
        for(size_t i=0;i<count;++i)assert(data[i]==pattern(recorded++));
    };
    uint32_t written=0;
    uint8_t blk[4096];
    // Push 8 x 4 KiB = 32 KiB (16 KiB fills egress, 12 KiB spills to SD, 4th SD spill FAILS!)
    for(int k=0;k<8;k++){
        for(uint32_t i=0;i<sizeof(blk);i++)blk[i]=pattern(written+i);
        size_t w=buf.writeIngress(blk,sizeof(blk));
        assert(w==sizeof(blk));
        written+=static_cast<uint32_t>(w);
        while(buf.pump(false,record)){}
    }
    assert(!buf.backingEnabled());
    assert(buf.backingBuffered()==12288);
    assert(buf.spillHoldBuffered()==4096);
    assert(buf.totalBuffered()==written); // Exact 32,768 bytes conserved!

    // Continue pushing another 20 KiB while draining in RAM-only degraded mode.
    constexpr uint32_t targetTotal=53249;
    uint32_t readPos=0;
    uint8_t out[509];
    while(true){
        if(written<targetTotal){
            uint32_t take=std::min<uint32_t>(sizeof(blk),targetTotal-written);
            for(uint32_t i=0;i<take;i++)blk[i]=pattern(written+i);
            written+=static_cast<uint32_t>(buf.writeIngress(blk,take));
        }
        buf.pump(written==targetTotal,record);
        size_t got=buf.readEgress(out,sizeof(out));
        for(size_t i=0;i<got;i++)assert(out[i]==pattern(readPos+static_cast<uint32_t>(i)));
        readPos+=static_cast<uint32_t>(got);
        if(!got&&buf.consumerFinished(written==targetTotal))break;
    }
    assert(readPos==targetTotal&&buf.totalBuffered()==0);
    assert(recorded==targetTotal);

    // Case 2: SD empty (backUsed == 0) AND egress completely full (0 bytes free),
    // first SD write fails -> failing 4 KiB block must stay intact in spillHold_!
    buf.reset();
    MemoryBacking badDisk(65536);
    badDisk.failWrites=true;
    buf.attachBacking(&badDisk);
    written=0;
    for(int k=0;k<5;k++){
        for(uint32_t i=0;i<sizeof(blk);i++)blk[i]=pattern(written+i);
        size_t w=buf.writeIngress(blk,sizeof(blk));
        assert(w==sizeof(blk));
        written+=static_cast<uint32_t>(w);
        while(buf.pump(false)){}
    }
    assert(!buf.backingEnabled());
    assert(buf.totalBuffered()==written); // Exact 20,480 bytes conserved!
    readPos=0;
    while(true){
        buf.pump(true);
        size_t got=buf.readEgress(out,sizeof(out));
        for(size_t i=0;i<got;i++)assert(out[i]==pattern(readPos+static_cast<uint32_t>(i)));
        readPos+=static_cast<uint32_t>(got);
        if(!got&&buf.consumerFinished(true))break;
    }
    assert(readPos==written&&buf.totalBuffered()==0);

    // Case 3: SD read failure explicitly flags backingReadFailed() so decoder resets cleanly.
    buf.reset();
    MemoryBacking corruptDisk(65536);
    buf.attachBacking(&corruptDisk);
    for(int k=0;k<6;k++){
        buf.writeIngress(blk,sizeof(blk));
        while(buf.pump(false)){}
    }
    assert(buf.backingBuffered()>0&&!buf.backingReadFailed());
    corruptDisk.failReads=true;
    // Drain egress below half to trigger backing read
    uint8_t discard[12000];
    buf.readEgress(discard,sizeof(discard));
    buf.pump(false);
    assert(buf.backingReadFailed()&&!buf.backingEnabled());

    puts("PASS SD write-fail byte conservation (backlog & full-egress) + read-fail error signal; recording tap preserved exact FIFO");
}

static void testDrainedEofNoTailTruncation() {
    // 1. Verify consumerFinished(true) stays false while unread bytes remain in egress or ingress.
    TieredAudioBuffer<8192,16384,65536> buf;
    uint8_t src[5000];
    for(uint32_t i=0;i<sizeof(src);i++)src[i]=pattern(i);
    assert(buf.writeIngress(src,sizeof(src))==sizeof(src));
    assert(!buf.storageDrained()&&!buf.consumerFinished(true));
    while(buf.pump(true)){}
    assert(buf.storageDrained());
    assert(!buf.consumerFinished(true)); // Egress still holds 5000 unread bytes!
    uint8_t dst[5000];
    size_t got=buf.readEgress(dst,sizeof(dst));
    assert(got==sizeof(src)&&memcmp(src,dst,sizeof(src))==0);
    assert(buf.consumerFinished(true));

    // 2. 200 concurrent short streams with tight EOF timing: zero tail truncation allowed!
    for(uint32_t run=0;run<200;run++){
        buf.reset();
        const uint32_t len=1+((run*197)%7999);
        std::atomic<bool> pDone{false},cDone{false};
        std::thread prod([&]{
            uint32_t w=0;
            uint8_t chunk[257];
            while(w<len){
                uint32_t n=std::min<uint32_t>(sizeof(chunk),len-w);
                for(uint32_t i=0;i<n;i++)chunk[i]=pattern(run*10000+w+i);
                w+=static_cast<uint32_t>(buf.writeIngress(chunk,n));
            }
            pDone.store(true,std::memory_order_release);
        });
        std::thread stor([&]{
            while(!cDone.load(std::memory_order_acquire)){
                buf.pump(pDone.load(std::memory_order_acquire));
                std::this_thread::yield();
            }
        });
        uint32_t r=0;
        uint8_t out[131];
        while(true){
            const bool drained=buf.storageDrained();
            size_t n=buf.readEgress(out,sizeof(out));
            if(n){
                for(size_t i=0;i<n;i++)assert(out[i]==pattern(run*10000+r+static_cast<uint32_t>(i)));
                r+=static_cast<uint32_t>(n);
                continue;
            }
            if(drained)break;
            std::this_thread::yield();
        }
        assert(r==len);
        cDone.store(true,std::memory_order_release);
        prod.join();
        stor.join();
    }
    puts("PASS drained EOF synchronization: 200 tight-tail concurrent streams, zero truncation");
}

int main() {
    testSpillAndDrainExactFifo();
    testThreeThreadConcurrentStress();
    testSdWriteFailureByteConservation();
    testDrainedEofNoTailTruncation();
    return 0;
}
