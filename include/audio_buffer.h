#pragma once
#include <atomic>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace roamer_audio {
constexpr size_t BUFFER_CAPACITY=64*1024;
// One producer + one consumer. No mutex, heap allocation, or copying under
// an interrupt lock. reset() requires BOTH tasks to be quiescent.
template<size_t Capacity> class SpscBuffer {
    static_assert(Capacity && !(Capacity&(Capacity-1)),"capacity must be a power of two");
    static_assert(Capacity<(1u<<31),"sequence subtraction must be unambiguous");
    uint8_t data_[Capacity];
    std::atomic<uint32_t> head_{0},tail_{0};
public:
    size_t write(const uint8_t* source,size_t length) {
        uint32_t head=head_.load(std::memory_order_relaxed);
        uint32_t tail=tail_.load(std::memory_order_acquire);
        size_t space=Capacity-(uint32_t)(head-tail);
        if(length>space)length=space;
        size_t offset=head&(Capacity-1),first=Capacity-offset;
        if(first>length)first=length;
        memcpy(data_+offset,source,first);memcpy(data_,source+first,length-first);
        head_.store(head+(uint32_t)length,std::memory_order_release);
        return length;
    }
    size_t read(uint8_t* target,size_t length) {
        uint32_t tail=tail_.load(std::memory_order_relaxed);
        uint32_t head=head_.load(std::memory_order_acquire);
        size_t available=(uint32_t)(head-tail);
        if(length>available)length=available;
        size_t offset=tail&(Capacity-1),first=Capacity-offset;
        if(first>length)first=length;
        memcpy(target,data_+offset,first);memcpy(target+first,data_,length-first);
        tail_.store(tail+(uint32_t)length,std::memory_order_release);
        return length;
    }
    size_t size() const {
        uint32_t tail=tail_.load(std::memory_order_acquire);
        uint32_t head=head_.load(std::memory_order_acquire);
        size_t n=(uint32_t)(head-tail);
        // Observers may sample across an entire producer/consumer cycle.
        return n>Capacity?Capacity:n;
    }
    size_t free() const {return Capacity-size();}
    void reset(){head_.store(0);tail_.store(0);}
};

struct BufferPolicy {
    static constexpr unsigned graceMs=30;
    static constexpr unsigned startupMs=2500;
    static constexpr unsigned recoveryMs=3000;
    static constexpr unsigned renderGuardMs=700;
    static size_t bytesForMs(unsigned kbps,unsigned ms) {
        if(kbps<32)kbps=32;
        if(kbps>320)kbps=320;
        return (size_t)kbps*ms/8;
    }
    static size_t target(unsigned kbps,bool recovery,size_t capacity=BUFFER_CAPACITY) {
        size_t n=bytesForMs(kbps,recovery?recoveryMs:startupMs);
        // Low-rate streams use the available memory for additional coverage,
        // rather than resuming with only 18 KiB for a 48 kbps stream.
        size_t floor=recovery?56*1024:48*1024;
        if(n<floor)n=floor;
        // Leave space for an in-flight network read; high rates cannot
        // reserve 3 s in 64 KiB, so actual coverage is explicitly bounded.
        return n>capacity*7/8?capacity*7/8:n;
    }
    static size_t renderGuard(unsigned kbps) {
        return bytesForMs(kbps,renderGuardMs);
    }
};

class StarvationGate {
public:
    enum Result {Ready,Wait,EnterRecovery,Resumed};
    explicit StarvationGate(uint32_t now,size_t capacity=BUFFER_CAPACITY):started_(now),capacity_(capacity){}
    void reset(uint32_t now){started_=now;recovering_=below_=false;watchRate_=0;}
    Result poll(size_t bytes,bool finished,unsigned kbps,uint32_t now,
                uint32_t pcmFrames=0,unsigned sampleRate=0) {
        if(finished)return Ready;
        if(recovering_) {
            if(bytes>=BufferPolicy::target(kbps,true,capacity_)){
                recovering_=below_=false;watchRate_=0;return Resumed;
            }
            return Wait;
        }
        // A small but steadily replenished queue still feeds the decoder.
        // Start the grace timer only when a read actually has nothing to take.
        // A trickle may never stay empty for 30 ms yet deliver too little
        // PCM to sustain the hardware clock. Measure output only while the
        // input stays low; isolated short reads do not force a refill.
        if(bytes>=BufferPolicy::bytesForMs(kbps,64)||!sampleRate){
            watchRate_=0;
        }else if(watchRate_!=sampleRate){
            watchRate_=sampleRate;watchStart_=now;watchFrames_=pcmFrames;
        }else if(uint32_t(now-watchStart_)>=1000){
            uint32_t elapsed=now-watchStart_,produced=pcmFrames-watchFrames_;
            if(uint64_t(produced)*1000 < uint64_t(sampleRate)*elapsed*9/10){
                recovering_=true;return EnterRecovery;
            }
            watchStart_=now;watchFrames_=pcmFrames;
        }
        if(bytes){below_=false;return Ready;}
        if(!below_){started_=now;below_=true;}
        if(uint32_t(now-started_)>=BufferPolicy::graceMs){
            recovering_=true;return EnterRecovery;
        }
        return Wait;
    }
    bool recovering() const {return recovering_;}
private:
    uint32_t watchStart_=0,watchFrames_=0;
    unsigned watchRate_=0;
    uint32_t started_;
    size_t capacity_;
    bool recovering_=false,below_=false;
};

// HTTP transfer decoding happens in esp_http_client. This layer removes
// ICY metadata even when its length byte and payload cross network reads.
class IcyStripper {
    uint32_t interval_=0,audioLeft_=0,metadataLeft_=0;
    bool lengthByte_=false;
public:
    void reset(uint32_t interval) {
        interval_=audioLeft_=interval;metadataLeft_=0;lengthByte_=false;
    }
    size_t process(const uint8_t* input,size_t length,uint8_t* output) {
        if(!interval_){memcpy(output,input,length);return length;}
        size_t used=0;
        for(size_t i=0;i<length;i++) {
            if(metadataLeft_) {
                if(--metadataLeft_==0)audioLeft_=interval_;
            } else if(lengthByte_) {
                metadataLeft_=(uint32_t)input[i]*16;
                lengthByte_=false;
                if(!metadataLeft_)audioLeft_=interval_;
            } else {
                output[used++]=input[i];
                if(--audioLeft_==0)lengthByte_=true;
            }
        }
        return used;
    }
};
}
