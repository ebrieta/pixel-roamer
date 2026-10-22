#pragma once
#include <stdint.h>
namespace roamer_audio {
// A trickle of bytes must not keep a failed stream in recovery forever.
class RecoveryDeadline {
    uint32_t since_=0;bool active_=false;
public:
    void reset(){active_=false;}
    void start(uint32_t now){since_=now;active_=true;}
    bool expired(uint32_t now)const{return active_&&uint32_t(now-since_)>=12000;}
};
}
