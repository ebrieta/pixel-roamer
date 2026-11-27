#include "volume_control.h"
#include <assert.h>
#include <stdio.h>

using namespace roamer_audio;

int main(){
    static_assert(VolumeSetting{}.target()==256);
    static_assert(VolumeSetting{0,false}.target()==0);
    static_assert(VolumeSetting{255,false}.target()==768);
    static_assert(VolumeSlew::scale(-32768,1024)==-32768);
    static_assert(VolumeSlew::scale(32767,1024)==32767);
    static_assert(VolumeSlew::scale(32768,1024)==32767);
    static_assert(VolumeSlew::scale(-32769,1024)==-32768);
    static_assert(VolumeSlew::scale(INT32_MIN,UINT16_MAX)==-32768);
    static_assert(VolumeSlew::scale(INT32_MAX,UINT16_MAX)==32767);
    for(uint8_t step=1;step<=maxVolume;++step)
        assert(volumeGain[step]>volumeGain[step-1]);

    VolumeSlew slew;
    VolumeSetting setting{7,false};
    const unsigned target=setting.target();
    for(unsigned i=1;i<=target;++i)assert(slew.slewTowards(setting)==i);
    assert(slew.slewTowards(setting)==target);
    setting.muted=true;
    for(unsigned i=target;i>0;--i)assert(slew.slewTowards(setting)==i-1);
    assert(slew.apply(32767,setting)==0&&setting.step==7);
    setting.muted=false;
    for(unsigned i=1;i<=target;++i)assert(slew.slewTowards(setting)==i);
    setting.step=5;
    for(unsigned i=target;i>256;--i)assert(slew.slewTowards(setting)==i-1);
    assert(slew.apply(-32768,setting)==-8192);
    slew.reset();
    assert(slew.apply(-32768,setting)==-32);
    puts("PASS volume curve, saturation, bounded slew, mute round-trip and fade reset");
}
