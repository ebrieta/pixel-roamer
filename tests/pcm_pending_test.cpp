#include "pcm_pending.h"
#include "recovery_deadline.h"
#include <vector>
#include <cassert>
#include <cstring>
#include <cstdio>
using roamer_audio::PcmPending;
int main(){
    roamer_audio::RecoveryDeadline deadline;
    assert(!deadline.expired(50000));deadline.start(0xfffffff0u);
    assert(!deadline.expired(11983));assert(deadline.expired(11984));
    deadline.reset();assert(!deadline.expired(999999));
    for(size_t step=1;step<=1025;step++){
        PcmPending block;std::vector<int16_t> expected;
        for(int i=0;i<256;i++){int16_t v=(i-128)*255;block.push(v);expected.push_back(v);expected.push_back(v);}
        assert(block.full()&&block.frames()==256);
        std::vector<uint8_t> actual;
        while(block.remaining()){
            size_t left=block.remaining();
            assert(!block.advance(left+1));assert(block.remaining()==left);
            assert(block.advance(0)); // timeout must preserve all data
            size_t n=left<step?left:step;
            actual.insert(actual.end(),block.data(),block.data()+n);
            assert(block.advance(n));
        }
        assert(actual.size()==expected.size()*sizeof(int16_t));
        assert(!memcmp(actual.data(),expected.data(),actual.size()));
        block.reset();assert(block.empty()&&!block.full());
    }
    puts("PASS PCM: 1025 short-write patterns, odd-byte writes, timeouts, no loss/duplication, stereo mono parity");
}
