#pragma once
#include "audio_buffer.h"
#include <atomic>
#include <stddef.h>
#include <stdint.h>

namespace roamer_audio {
// Abstract sequential-ring backing store (e.g. MicroSD /sd/roamer.buf on ESP32,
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
// Properties:
// - Neither networkTask nor decoderTask ever blocks on SD SPI I/O.
// - Strictly FIFO byte-exact across RAM bypass and SD spill/fill transitions.
// - Total SRAM footprint is only Ingress + Egress + 4 KiB staging (52 KiB),
//   freeing ~32 KiB internal DRAM for Wi-Fi dynamic RX buffers & mbedTLS while
//   delivering >1 MiB local jitter capacity when a MicroSD card is present.
template<size_t IngressCap,size_t EgressCap,size_t BackingCap>
class TieredAudioBuffer {
    static_assert(IngressCap>=4096&&EgressCap>=8192,"RAM tiers must hold at least one 4 KiB block");
    static_assert(BackingCap>0&&(BackingCap%4096)==0,"backing capacity must be 4 KiB aligned");
    static constexpr size_t BLOCK=4096;

    SpscBuffer<IngressCap> ingress_;
    SpscBuffer<EgressCap> egress_;
    uint8_t stage_[BLOCK]={};

    // Mutated exclusively by storageTask (or during quiescent reset()).
    RingBackingStore* backing_=nullptr;
    uint32_t backHead_=0,backTail_=0,backUsed_=0;
    bool backingActive_=false;
    std::atomic<uint32_t> backUsedPublished_{0};
    std::atomic<bool> backingAvailable_{false};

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
            // Backing read failed: drop unreadable backing data and fall back to RAM-only.
            backHead_=backTail_=backUsed_=0;
            backUsedPublished_.store(0,std::memory_order_release);
            backingActive_=false;
            backingAvailable_.store(false,std::memory_order_release);
            return false;
        }
        size_t written=egress_.write(stage_,want);
        backTail_=wrapAdvance(backTail_,written);
        backUsed_-=static_cast<uint32_t>(written);
        backUsedPublished_.store(backUsed_,std::memory_order_release);
        return written>0;
    }

    bool spillIngressToBacking(bool producerDone) {
        if(!backingActive_||!backing_)return false;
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
        if(!backing_->writeAt(backHead_,stage_,got)){
            // SD write error: disable further spills and deliver this chunk to RAM if empty.
            backingActive_=false;
            backingAvailable_.store(false,std::memory_order_release);
            if(backUsed_==0){
                size_t pos=0;
                while(pos<got){
                    size_t w=egress_.write(stage_+pos,got-pos);
                    if(!w)break;
                    pos+=w;
                }
            }
            return false;
        }
        backHead_=wrapAdvance(backHead_,got);
        backUsed_+=static_cast<uint32_t>(got);
        backUsedPublished_.store(backUsed_,std::memory_order_release);
        return true;
    }

    bool bypassIngressToEgress() {
        if(backUsed_!=0)return false;
        const size_t inAvail=ingress_.size();
        const size_t egFree=egress_.free();
        if(!inAvail||!egFree)return false;
        size_t want=inAvail<egFree?inAvail:egFree;
        if(want>BLOCK)want=BLOCK;
        size_t got=ingress_.read(stage_,want);
        if(!got)return false;
        egress_.write(stage_,got);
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
    }

    // Must be called only when producer, storage owner, and consumer are quiescent.
    void reset() {
        ingress_.reset();
        egress_.reset();
        backHead_=backTail_=backUsed_=0;
        backUsedPublished_.store(0,std::memory_order_release);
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
    bool consumerFinished(bool producerDone)const {
        return producerDone&&ingress_.size()==0&&backUsedPublished_.load(std::memory_order_acquire)==0;
    }

    // Storage owner pump step (storageTask). Returns true if any bytes moved.
    bool pump(bool producerDone) {
        bool progressed=false;
        // 1. Prioritize keeping egress topped up so the decoder never starves.
        if(backUsed_>0&&egress_.size()<EgressCap/2){
            if(fillEgressFromBacking())return true;
        }
        // 2. Fast RAM bypass when backing ring is empty and egress can absorb bytes.
        if(backUsed_==0){
            if(egress_.free()>=BLOCK||(!backingActive_&&egress_.free()>0)){
                if(bypassIngressToEgress())return true;
            }
            if(egress_.free()>0&&ingress_.size()>0&&(ingress_.size()<BLOCK||!backingActive_)){
                if(bypassIngressToEgress())return true;
            }
        }
        // 3. Spill ingress to backing SD ring when egress is full or backing already holds earlier bytes.
        if(backingActive_&&(backUsed_>0||egress_.free()<BLOCK)){
            if(spillIngressToBacking(producerDone))progressed=true;
        }
        // 4. Top up remaining egress space from backing ring.
        if(backUsed_>0&&egress_.free()>=BLOCK){
            if(fillEgressFromBacking())progressed=true;
        } else if(backUsed_>0&&backUsed_<BLOCK&&egress_.free()>=backUsed_){
            if(fillEgressFromBacking())progressed=true;
        }
        return progressed;
    }

    // Telemetry / policy queries (lock-free, safe from UI or decoder).
    bool backingEnabled()const{return backingAvailable_.load(std::memory_order_acquire);}
    uint32_t backingBuffered()const{return backUsedPublished_.load(std::memory_order_acquire);}
    size_t totalBuffered()const {
        return ingress_.size()+backingBuffered()+egress_.size();
    }
    size_t totalCapacity()const {
        return IngressCap+EgressCap+(backingEnabled()?BackingCap:0);
    }
};
}
