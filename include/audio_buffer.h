#pragma once
#include <atomic>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace roamer_audio {
// 80 KiB compressed ring buffer (non-power-of-two): +25% jitter capacity over 64 KiB
// while staying within Cardputer ADV's no-PSRAM internal SRAM budget.
constexpr size_t BUFFER_CAPACITY=80*1024;

// One producer + one consumer. Lock-free, zero heap allocation, arbitrary capacity
// (no power-of-two cliff). Uses [0, 2*Capacity) indices to avoid division/modulo
// and 32-bit wrap discontinuity. reset() requires BOTH tasks to be quiescent.
template<size_t Capacity> class SpscBuffer {
    static_assert(Capacity>0,"capacity must be positive");
    static_assert(Capacity<(1u<<30),"2*Capacity must fit in uint32_t");
    static constexpr uint32_t Cap=static_cast<uint32_t>(Capacity);
    static constexpr uint32_t Mod=Cap*2u;
    uint8_t data_[Capacity];
    std::atomic<uint32_t> head_{0},tail_{0};
    static uint32_t distance(uint32_t head,uint32_t tail) {
        return head>=tail?(head-tail):(Mod-tail+head);
    }
    static uint32_t advance(uint32_t index,uint32_t count) {
        uint32_t next=index+count;
        return next>=Mod?next-Mod:next;
    }
    static size_t offsetOf(uint32_t index) {
        return index>=Cap?size_t(index-Cap):size_t(index);
    }
public:
    static constexpr size_t capacity(){return Capacity;}

    // Zero-copy producer span: returns contiguous writable slice inside data_.
    size_t writeSpan(uint8_t*& destination) {
        uint32_t head=head_.load(std::memory_order_relaxed);
        uint32_t tail=tail_.load(std::memory_order_acquire);
        size_t space=Capacity-distance(head,tail);
        size_t offset=offsetOf(head);
        size_t contiguous=Capacity-offset;
        if(contiguous>space)contiguous=space;
        destination=data_+offset;
        return contiguous;
    }
    void commitWrite(size_t length) {
        if(!length)return;
        uint32_t head=head_.load(std::memory_order_relaxed);
        head_.store(advance(head,static_cast<uint32_t>(length)),std::memory_order_release);
    }
    size_t write(const uint8_t* source,size_t length) {
        uint32_t head=head_.load(std::memory_order_relaxed);
        uint32_t tail=tail_.load(std::memory_order_acquire);
        size_t space=Capacity-distance(head,tail);
        if(length>space)length=space;
        if(!length)return 0;
        size_t offset=offsetOf(head),first=Capacity-offset;
        if(first>length)first=length;
        memcpy(data_+offset,source,first);
        if(length>first)memcpy(data_,source+first,length-first);
        head_.store(advance(head,static_cast<uint32_t>(length)),std::memory_order_release);
        return length;
    }
    size_t read(uint8_t* target,size_t length) {
        uint32_t tail=tail_.load(std::memory_order_relaxed);
        uint32_t head=head_.load(std::memory_order_acquire);
        size_t available=distance(head,tail);
        if(length>available)length=available;
        if(!length)return 0;
        size_t offset=offsetOf(tail),first=Capacity-offset;
        if(first>length)first=length;
        memcpy(target,data_+offset,first);
        if(length>first)memcpy(target+first,data_,length-first);
        tail_.store(advance(tail,static_cast<uint32_t>(length)),std::memory_order_release);
        return length;
    }
    size_t size() const {
        uint32_t tail=tail_.load(std::memory_order_acquire);
        uint32_t head=head_.load(std::memory_order_acquire);
        size_t n=distance(head,tail);
        // Observers may sample across an entire producer/consumer cycle.
        return n>Capacity?Capacity:n;
    }
    size_t free() const {return Capacity-size();}
    void reset(){head_.store(0);tail_.store(0);}
};

struct BufferPolicy {
    static constexpr unsigned graceMs=30;
    static constexpr unsigned startupMs=2500;
    static constexpr unsigned recoveryMs=5000;
    static constexpr unsigned renderGuardMs=700;
    static size_t bytesForMs(unsigned kbps,unsigned ms) {
        if(kbps<32)kbps=32;
        if(kbps>320)kbps=320;
        return (size_t)kbps*ms/8;
    }
    static size_t target(unsigned kbps,bool recovery,size_t capacity=BUFFER_CAPACITY) {
        size_t n=bytesForMs(kbps,recovery?recoveryMs:startupMs);
        // Startup reserves deep jitter cushion; recovery leaves time for a
        // live-rate refill within the 12 s RecoveryDeadline across 32-320 kbps.
        size_t floor=recovery?16*1024:48*1024;
        if(n<floor)n=floor;
        size_t cap=capacity*7/8;
        return n>cap?cap:n;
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
        // Start the dry-grace timer only when a read actually has 0 bytes.
        // While input remains below 64 ms, monitor PCM output rate over 1 s so
        // an under-rate trickle still triggers recovery instead of micro-stutters.
        size_t low=BufferPolicy::bytesForMs(kbps,64);
        if(low>capacity_/4)low=capacity_/4;
        if(bytes>=low||!sampleRate){
            watchRate_=0;
        }else if(watchRate_!=sampleRate){
            watchRate_=sampleRate;watchStart_=now;watchFrames_=pcmFrames;
        }else if(uint32_t(now-watchStart_)>=1000){
            uint32_t elapsed=now-watchStart_,produced=pcmFrames-watchFrames_;
            if(uint64_t(produced)*1000 < uint64_t(sampleRate)*elapsed*9/10){
                recovering_=true;watchRate_=0;return EnterRecovery;
            }
            watchStart_=now;watchFrames_=pcmFrames;
        }
        if(bytes){below_=false;return Ready;}
        if(!below_){started_=now;below_=true;}
        if(uint32_t(now-started_)>=BufferPolicy::graceMs){
            recovering_=true;watchRate_=0;return EnterRecovery;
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

// Removes ICY metadata in-place or out-of-place even when its length byte and
// payload cross network read boundaries.
class IcyStripper {
    uint32_t interval_=0,audioLeft_=0,metadataLeft_=0;
    bool lengthByte_=false;
    char metaBuf_[256];
    char title_[96]={};
    size_t metaLen_=0;
    uint32_t titleRev_=0;
    bool metaQuote_=false,metaTitleReady_=false;

    void appendMetadata(char byte) {
        if(metaLen_<sizeof(metaBuf_))metaBuf_[metaLen_++]=byte;
    }
    static char printable(char byte) {
        return byte>=' '&&byte<='~'?byte:' ';
    }
    void captureMetadata(char byte) {
        if(metaTitleReady_)return;
        if(metaQuote_&&byte==';') {
            // The pending quote is the field delimiter. Beyond the buffer
            // limit, still look for it so we can publish a truncated title.
            constexpr char prefix[]="StreamTitle='";
            size_t start=0;
            while(start<metaLen_&&printable(metaBuf_[start])==' ')++start;
            if(metaLen_-start>=sizeof(prefix)-1&&
               memcmp(metaBuf_+start,prefix,sizeof(prefix)-1)==0) {
                start+=sizeof(prefix)-1;
                while(start<metaLen_&&printable(metaBuf_[start])==' ')++start;
                size_t len=0;
                while(start<metaLen_&&len+1<sizeof(title_)) {
                    metaBuf_[len++]=printable(metaBuf_[start++]);
                }
                while(len&&metaBuf_[len-1]==' ')--len;
                metaTitleReady_=len!=0;
                metaLen_=len;
            }
            if(!metaTitleReady_)metaLen_=0;
            metaQuote_=false;
            return;
        }
        if(metaQuote_)appendMetadata('\'');
        metaQuote_=byte=='\'';
        if(!metaQuote_)appendMetadata(byte);
    }
    void finishMetadata() {
        if(metaTitleReady_) {
            memcpy(title_,metaBuf_,metaLen_);
            title_[metaLen_]='\0';
            ++titleRev_;
        }
        metaLen_=0;
        metaQuote_=metaTitleReady_=false;
    }
public:
    void reset(uint32_t interval) {
        interval_=audioLeft_=interval;metadataLeft_=0;lengthByte_=false;
        metaLen_=0;
        metaQuote_=metaTitleReady_=false;
        clearTitle();
    }
    const char* streamTitle() const {return title_;}
    uint32_t titleRevision() const {return titleRev_;}
    void clearTitle() {
        if(!title_[0])return;
        title_[0]='\0';
        ++titleRev_;
    }
    size_t process(const uint8_t* input,size_t length,uint8_t* output) {
        if(!interval_){if(output!=input&&length)memcpy(output,input,length);return length;}
        size_t used=0;
        for(size_t i=0;i<length;i++) {
            if(metadataLeft_) {
                captureMetadata(static_cast<char>(input[i]));
                if(--metadataLeft_==0) {
                    finishMetadata();
                    audioLeft_=interval_;
                }
            } else if(lengthByte_) {
                metadataLeft_=(uint32_t)input[i]*16;
                lengthByte_=false;
                if(!metadataLeft_)audioLeft_=interval_;
            } else {
                // Every output byte comes from this position or an earlier one.
                output[used++]=input[i];
                if(--audioLeft_==0)lengthByte_=true;
            }
        }
        return used;
    }
};
}
