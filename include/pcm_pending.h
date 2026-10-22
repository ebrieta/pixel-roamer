#pragma once
#include <stddef.h>
#include <stdint.h>
namespace roamer_audio {
// Preserve unwritten bytes across short DMA writes, including odd byte counts.
class PcmPending {
    int16_t samples_[512];
    size_t used_=0,sent_=0;
public:
    void reset(){used_=sent_=0;}
    bool full()const{return used_==512;}
    bool empty()const{return used_==0;}
    void push(int16_t mono){samples_[used_++]=mono;samples_[used_++]=mono;}
    const uint8_t* data()const{return reinterpret_cast<const uint8_t*>(samples_)+sent_;}
    size_t remaining()const{return used_*sizeof(int16_t)-sent_;}
    size_t frames()const{return used_/2;}
    bool advance(size_t bytes){if(bytes>remaining())return false;sent_+=bytes;return true;}
};
}
