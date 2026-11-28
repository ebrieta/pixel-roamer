#pragma once
#include "audio_buffer.h"
#include <atomic>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace roamer_audio {
// Abstract sequential-ring backing store (e.g. MicroSD /sd/ROAMER.BUF on ESP32,
// or an in-memory/file mock in host tests). Accessed exclusively by one owner task.
class RingBackingStore {
public:
    virtual ~RingBackingStore()=default;
    virtual bool writeAt(uint32_t offset,const uint8_t* data,size_t length)=0;
    virtual bool readAt(uint32_t offset,uint8_t* data,size_t length)=0;
    virtual void reset() {}
};

// 3-tier lock-free + single-owner SD ring buffer:
//   Producer (networkTask) -> Ingress RAM SPSC (16 KiB)
//   Storage owner (storageTask) -> Optional Backing Ring (1 MiB on MicroSD, 4 KiB blocks)
//   Consumer (decoderTask) <- Egress RAM SPSC (32 KiB)
//
// Guarantees:
// - Neither networkTask nor decoderTask ever blocks on SD SPI I/O.
// - Strictly FIFO byte-exact across RAM bypass, SD spill/fill, AND SD write failures:
//   a failed SD write preserves the entire 4 KiB block in spillHold_, drains any older
//   bytes already on SD first, then flushes spillHold_ to egress before resuming RAM bypass.
// - Explicit storage-owner `drained_` publication eliminates the EOF truncation window
//   between reading from ingress and writing to egress.
template<size_t IngressCap,size_t EgressCap,size_t BackingCap>
class TieredAudioBuffer {
    static_assert(IngressCap>=4096&&EgressCap>=8192,"RAM tiers must hold at least one 4 KiB block");
    static_assert(BackingCap>0&&(BackingCap%4096)==0,"backing capacity must be 4 KiB aligned");
    static constexpr size_t BLOCK=4096;

    SpscBuffer<IngressCap> ingress_;
    SpscBuffer<EgressCap> egress_;
    uint8_t stage_[BLOCK]={};
    uint8_t spillHold_[BLOCK]={};

    // Mutated exclusively by storageTask (or during quiescent reset()).
    RingBackingStore* backing_=nullptr;
    uint32_t backHead_=0,backTail_=0,backUsed_=0;
    size_t spillHoldPos_=0,spillHoldLen_=0;
    bool backingActive_=false;
    std::atomic<uint32_t> backUsedPublished_{0};
    std::atomic<uint32_t> spillHoldPublished_{0};
    std::atomic<bool> backingAvailable_{false};
    std::atomic<bool> backingReadError_{false};
    std::atomic<bool> drained_{false};

    static uint32_t wrapAdvance(uint32_t pos,size_t n) {
        uint32_t next=pos+static_cast<uint32_t>(n);
        return next>=BackingCap?next-static_cast<uint32_t>(BackingCap):next;
    }

    bool fillEgressFromBacking() {
        if(!backUsed_)return false;
        const size_t egFree=egress_.free();
        if(egFree<BLOCK&&egFree<backUsed_)return false;
        size_t want=BLOCK;
        if(want>backUsed_)want=backUsed_;
        if(want>egFree)want=egFree;
        const size_t untilEnd=BackingCap-backTail_;
        if(want>untilEnd)want=untilEnd;
        if(!want)return false;
        if(!backing_||!backing_->readAt(backTail_,stage_,want)){
            // Backing read failed: signal explicit error so audio service can reset & reconnect cleanly.
            backHead_=backTail_=backUsed_=0;
            backUsedPublished_.store(0,std::memory_order_release);
            spillHoldPos_=spillHoldLen_=0;
            spillHoldPublished_.store(0,std::memory_order_release);
            backingActive_=false;
            backingAvailable_.store(false,std::memory_order_release);
            backingReadError_.store(true,std::memory_order_release);
            return false;
        }
        size_t written=egress_.write(stage_,want);
        backTail_=wrapAdvance(backTail_,written);
        backUsed_-=static_cast<uint32_t>(written);
        backUsedPublished_.store(backUsed_,std::memory_order_release);
        return written>0;
    }

    bool flushSpillHoldToEgress() {
        if(backUsed_!=0||spillHoldPos_>=spillHoldLen_)return false;
        const size_t rem=spillHoldLen_-spillHoldPos_;
        const size_t written=egress_.write(spillHold_+spillHoldPos_,rem);
        if(!written)return false;
        spillHoldPos_+=written;
        if(spillHoldPos_>=spillHoldLen_){
            spillHoldPos_=spillHoldLen_=0;
        }
        spillHoldPublished_.store(static_cast<uint32_t>(spillHoldLen_-spillHoldPos_),std::memory_order_release);
        return true;
    }

    using IngressTap=void (*)(const uint8_t*,size_t);

    bool spillIngressToBacking(bool producerDone,IngressTap tap) {
        if(!backingActive_||!backing_||spillHoldPos_<spillHoldLen_)return false;
        const size_t backFree=BackingCap-backUsed_;
        if(!backFree)return false;
        const size_t inAvail=ingress_.size();
        if(!inAvail)return false;
        // Write full 4 KiB aligned blocks to minimize SD flash wear/latency;
        // flush any partial tail once the producer finishes.
        if(inAvail<BLOCK&&!producerDone)return false;
        size_t want=BLOCK;
        if(want>inAvail)want=inAvail;
        if(want>backFree)want=backFree;
        const size_t untilEnd=BackingCap-backHead_;
        if(want>untilEnd)want=untilEnd;
        if(!want)return false;
        size_t got=ingress_.read(stage_,want);
        if(!got)return false;
        if(tap)tap(stage_,got);
        if(!backing_->writeAt(backHead_,stage_,got)){
            // SD write failed: disable further spills and preserve the ENTIRE block
            // in spillHold_ so zero bytes are lost even when SD has backlog or egress is full.
            backingActive_=false;
            backingAvailable_.store(false,std::memory_order_release);
            memcpy(spillHold_,stage_,got);
            spillHoldPos_=0;
            spillHoldLen_=got;
            spillHoldPublished_.store(static_cast<uint32_t>(got),std::memory_order_release);
            // If no older bytes remain on SD, immediately deliver as much as egress accepts.
            if(backUsed_==0)flushSpillHoldToEgress();
            return true;
        }
        backHead_=wrapAdvance(backHead_,got);
        backUsed_+=static_cast<uint32_t>(got);
        backUsedPublished_.store(backUsed_,std::memory_order_release);
        return true;
    }

    bool bypassIngressToEgress(IngressTap tap) {
        if(backUsed_!=0||spillHoldPos_<spillHoldLen_)return false;
        const size_t inAvail=ingress_.size();
        const size_t egFree=egress_.free();
        if(!inAvail||!egFree)return false;
        size_t want=inAvail<egFree?inAvail:egFree;
        if(want>BLOCK)want=BLOCK;
        size_t got=ingress_.read(stage_,want);
        if(!got)return false;
        // egFree >= want >= got, so egress_.write accepts all `got` bytes without loss.
        egress_.write(stage_,got);
        if(tap)tap(stage_,got);
        return true;
    }
public:
    static constexpr size_t ingressCapacity(){return IngressCap;}
    static constexpr size_t egressCapacity(){return EgressCap;}
    static constexpr size_t backingCapacity(){return BackingCap;}

    void attachBacking(RingBackingStore* store) {
        backing_=store;
        backingActive_=store!=nullptr;
        backingAvailable_.store(backingActive_,std::memory_order_release);
        backingReadError_.store(false,std::memory_order_release);
    }

    // Must be called only when producer, storage owner, and consumer are quiescent.
    void reset() {
        ingress_.reset();
        egress_.reset();
        backHead_=backTail_=backUsed_=0;
        spillHoldPos_=spillHoldLen_=0;
        backUsedPublished_.store(0,std::memory_order_release);
        spillHoldPublished_.store(0,std::memory_order_release);
        backingReadError_.store(false,std::memory_order_release);
        drained_.store(false,std::memory_order_release);
        if(backing_&&backingActive_)backing_->reset();
    }

    // Producer-side API (networkTask).
    size_t writeIngressSpan(uint8_t*& dst){return ingress_.writeSpan(dst);}
    void commitIngress(size_t n){ingress_.commitWrite(n);}
    size_t writeIngress(const uint8_t* src,size_t n){return ingress_.write(src,n);}
    size_t ingressFree()const{return ingress_.free();}
    size_t ingressSize()const{return ingress_.size();}

    // Consumer-side API (decoderTask).
    size_t readEgress(uint8_t* dst,size_t n){return egress_.read(dst,n);}
    size_t egressSize()const{return egress_.size();}
    // True once storageTask has moved every byte (including the final tail) into egress_.
    // Happens-before synchronized via release/acquire with the final egress_.write().
    bool storageDrained()const{return drained_.load(std::memory_order_acquire);}
    bool consumerFinished(bool producerDone=true)const {
        return producerDone&&drained_.load(std::memory_order_acquire)&&egress_.size()==0;
    }
    bool backingReadFailed()const{return backingReadError_.load(std::memory_order_acquire);}

    // Storage owner pump step (storageTask). Returns true if any bytes moved.
    bool pump(bool producerDone,IngressTap tap=nullptr) {
        bool progressed=false;
        // 1. Prioritize draining older SD bytes into egress so decoder never starves.
        if(backUsed_>0&&egress_.size()<EgressCap/2){
            if(fillEgressFromBacking())progressed=true;
        }
        // 2. Once SD is empty, flush any preserved write-failure block in strict FIFO order.
        if(backUsed_==0&&spillHoldPos_<spillHoldLen_){
            if(flushSpillHoldToEgress())progressed=true;
        }
        // 3. Fast RAM bypass when SD and spillHold are both empty.
        if(backUsed_==0&&spillHoldPos_==spillHoldLen_){
            if(egress_.free()>=BLOCK||(!backingActive_&&egress_.free()>0)){
                if(bypassIngressToEgress(tap))progressed=true;
            } else if(egress_.free()>0&&ingress_.size()>0&&(ingress_.size()<BLOCK||!backingActive_)){
                if(bypassIngressToEgress(tap))progressed=true;
            }
        }
        // 4. Spill ingress to backing SD ring when egress is full or backing already holds earlier bytes.
        if(backingActive_&&spillHoldPos_==spillHoldLen_&&(backUsed_>0||egress_.free()<BLOCK)){
            if(spillIngressToBacking(producerDone,tap))progressed=true;
        }
        // 5. Top up remaining egress space from backing ring (or flush newly preserved spillHold).
        if(backUsed_>0&&egress_.free()>=BLOCK){
            if(fillEgressFromBacking())progressed=true;
        } else if(backUsed_>0&&backUsed_<BLOCK&&egress_.free()>=backUsed_){
            if(fillEgressFromBacking())progressed=true;
        }
        if(backUsed_==0&&spillHoldPos_<spillHoldLen_){
            if(flushSpillHoldToEgress())progressed=true;
        }
        // 6. Publish drained_ ONLY after every byte from ingress/SD/spillHold is committed to egress_.
        if(producerDone&&ingress_.size()==0&&backUsed_==0&&spillHoldPos_==spillHoldLen_){
            drained_.store(true,std::memory_order_release);
        }
        return progressed;
    }

    // Telemetry / policy queries (lock-free, safe from UI or decoder).
    bool backingEnabled()const{return backingAvailable_.load(std::memory_order_acquire);}
    uint32_t backingBuffered()const{return backUsedPublished_.load(std::memory_order_acquire);}
    uint32_t spillHoldBuffered()const{return spillHoldPublished_.load(std::memory_order_acquire);}
    size_t totalBuffered()const {
        return ingress_.size()+backingBuffered()+spillHoldBuffered()+egress_.size();
    }
    size_t totalCapacity()const {
        return IngressCap+EgressCap+(backingEnabled()?BackingCap:0);
    }
};
}
