#pragma once
#include <stddef.h>
#include <stdint.h>

namespace roamer_audio {
// Click-free Q16 linear-interpolating micro-rate controller.
// Live radio supplies bytes at ~1.0x real time: after a network hiccup drains
// the ring buffer, normal 1.0x playback can never rebuild safety margin and
// small clock drift gradually empties the buffer. Gently slowing playout by
// 1.2% (or 2.5% when critically low) silently heals buffer margin without
// audible silence, clicks, or ES8311 PLL re-locking.
class AdaptivePlayout {
public:
    static constexpr uint32_t unityQ16=65536u;
    static constexpr uint32_t gentleQ16=64750u; // ~0.988x (-1.2%, ~-21 cents)
    static constexpr uint32_t deepQ16=63898u;   // ~0.975x (-2.5%, ~-44 cents)
    static constexpr uint32_t maxSlewPerBlock=8u;

    void reset() {
        hasPrev_=false;prev_=0;phase_=0;
        stepQ16_=unityQ16;targetQ16_=unityQ16;mode_=0;
    }

    // Call once per PCM DMA block (~5-6 ms) with current ring fill.
    void updateFill(size_t buffered,size_t capacity,bool enabled=true) {
        if(!enabled||!capacity){
            mode_=0;targetQ16_=unityQ16;
        } else {
            const unsigned pct=static_cast<unsigned>(buffered>=capacity?100u:(buffered*100u)/capacity);
            if(mode_==0){
                if(pct<15u)mode_=2;
                else if(pct<38u)mode_=1;
            } else if(mode_==1){
                if(pct<15u)mode_=2;
                else if(pct>=55u)mode_=0;
            } else {
                if(pct>=32u)mode_=1;
            }
            targetQ16_=mode_==0?unityQ16:mode_==1?gentleQ16:deepQ16;
        }
        if(stepQ16_<targetQ16_){
            uint32_t diff=targetQ16_-stepQ16_;
            stepQ16_+=diff<maxSlewPerBlock?diff:maxSlewPerBlock;
        } else if(stepQ16_>targetQ16_){
            uint32_t diff=stepQ16_-targetQ16_;
            stepQ16_-=diff<maxSlewPerBlock?diff:maxSlewPerBlock;
        }
    }

    // Consume one input sample and emit 1 or 2 output samples into out[0..count-1].
    // Bit-exact passthrough when stepQ16_ == 65536 and phase_ == 0.
    unsigned process(int16_t sample,int16_t out[2]) {
        if(!hasPrev_){
            prev_=sample;hasPrev_=true;phase_=0;
            out[0]=sample;return 1;
        }
        if(stepQ16_==unityQ16&&phase_==0){
            prev_=sample;out[0]=sample;return 1;
        }
        unsigned count=0;
        while(phase_<unityQ16&&count<2){
            const int32_t delta=int32_t(sample)-int32_t(prev_);
            const int32_t interp=int32_t(prev_)+static_cast<int32_t>((int64_t(delta)*int64_t(phase_))>>16);
            out[count++]=interp<-32768?-32768:interp>32767?32767:static_cast<int16_t>(interp);
            phase_+=stepQ16_;
        }
        if(phase_>=unityQ16)phase_-=unityQ16;
        prev_=sample;
        return count;
    }

    unsigned permille() const {
        return static_cast<unsigned>((uint64_t(stepQ16_)*1000u+unityQ16/2u)/unityQ16);
    }
    uint8_t mode() const {return mode_;}
    uint32_t stepQ16() const {return stepQ16_;}
private:
    bool hasPrev_=false;
    int16_t prev_=0;
    uint32_t phase_=0;
    uint32_t stepQ16_=unityQ16;
    uint32_t targetQ16_=unityQ16;
    uint8_t mode_=0;
};
}
