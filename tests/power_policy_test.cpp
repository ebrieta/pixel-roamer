#include "power_policy.h"
#include <cassert>
#include <cstdint>
#include <cstdio>

int main(){
    using namespace power;
    assert(decide(0,false).brightness==ACTIVE_BRIGHTNESS);
    assert(!decide(WIFI_DOZE_AFTER_MS-1,false).wifiDoze);
    assert(decide(WIFI_DOZE_AFTER_MS,false).wifiDoze);
    assert(!decide(WIFI_DOZE_AFTER_MS,true).wifiDoze);
    assert(decide(DIM_AFTER_MS,false).brightness==DIM_BRIGHTNESS);
    assert(decide(DIM_AFTER_MS,true).brightness==DIM_BRIGHTNESS);
    assert(decide(SCREEN_OFF_AFTER_MS-1,true).brightness==DIM_BRIGHTNESS);
    assert(decide(SCREEN_OFF_AFTER_MS,true).screenOff);
    assert(!decide(0,true).screenOff);
    // millis() rollover still yields the intended elapsed interval.
    uint32_t started=UINT32_MAX-5000,now=25'000;
    assert(decide(now-started,false).wifiDoze);
    std::puts("PASS power policy: idle stages, playback network guard, wake reset, timer wrap");
}
