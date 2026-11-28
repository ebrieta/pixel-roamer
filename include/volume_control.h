#pragma once
#include <stdint.h>

namespace roamer_audio {
inline constexpr uint8_t defaultVolume=5, maxVolume=10;
// Rounded (128*step*step + 640*step)/25 in Q10.
inline constexpr uint16_t volumeGain[] = {0,31,72,123,184,256,338,430,532,645,768};

struct VolumeSetting {
    uint8_t step=defaultVolume;
    bool muted=false;

    static constexpr uint8_t clampStep(uint8_t step){return step>maxVolume?maxVolume:step;}
    constexpr unsigned target() const {return muted?0:volumeGain[clampStep(step)];}
};

class VolumeSlew {
    unsigned gain_=0;
public:
    void reset(){gain_=0;}
    unsigned slewTowards(VolumeSetting setting){
        return slewTowardsGain(setting.target());
    }
    unsigned slewTowardsGain(unsigned target){
        if(gain_<target)++gain_;
        else if(gain_>target)--gain_;
        return gain_;
    }
    static constexpr int16_t scale(int32_t sample,uint16_t gain){
        const int64_t scaled=int64_t(sample)*gain/1024;
        return scaled< -32768?-32768:scaled>32767?32767:static_cast<int16_t>(scaled);
    }
    int16_t apply(int16_t sample,VolumeSetting setting){
        return scale(sample,slewTowards(setting));
    }
};
}
