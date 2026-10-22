#pragma once
#include <stdint.h>
namespace roamer_audio {
class RouteHealth {
    uint32_t since_=0;unsigned recoveries_=0;
public:
    void reset(uint32_t now){since_=now;recoveries_=0;}
    bool unstable(uint32_t now){
        if(uint32_t(now-since_)>60000){since_=now;recoveries_=0;}
        return ++recoveries_>=3;
    }
};
}
