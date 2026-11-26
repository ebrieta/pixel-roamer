#include "adts_header.h"
#include "mp3_probe.h"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace radio;

constexpr uint8_t adts[]={0xff,0xf1,0x50,0x80,0x02,0x9f,0xfc}; // 20 bytes, 44.1 kHz stereo.

void headerTest() {
    auto locate=[](const std::vector<uint8_t>& bytes,size_t& pos){
        uint8_t out[7];AdtsHeader h;
        auto read=[&](uint8_t* dest,unsigned count){
            if(count>bytes.size()-pos)return false;
            memcpy(dest,bytes.data()+pos,count);pos+=count;return true;
        };
        bool found=readAdtsHeader(out,h,read);
        if(found){
            assert(h.length==20&&h.rate==44100&&h.channels==2);
            assert(!memcmp(out,adts,sizeof(adts)));
        }
        return found;
    };
    // An apparent frame inside a valid tag is skipped with its payload and footer.
    std::vector<uint8_t> tagged={0x12,0xff,0x01,'I','D','3',4,0,0x10,0,0,0,7};
    tagged.insert(tagged.end(),adts,adts+7);
    tagged.insert(tagged.end(),10,0);
    tagged.insert(tagged.end(),adts,adts+7);
    tagged.push_back(0x42);
    size_t pos=0;
    assert(locate(tagged,pos)&&pos==tagged.size()-1);

    // A malformed size may overlap a valid header in the lookahead.
    std::vector<uint8_t> malformed={'I','D','3',4,0,0,0};
    malformed.insert(malformed.end(),adts,adts+7);
    pos=0;assert(locate(malformed,pos)&&pos==malformed.size());

    std::vector<uint8_t> junk(4096,0);
    junk.insert(junk.end(),adts,adts+7);
    pos=0;assert(locate(junk,pos)&&pos==junk.size());
    junk.insert(junk.begin(),0);
    pos=0;assert(!locate(junk,pos));
    tagged.resize(23);
    pos=0;assert(!locate(tagged,pos));
    std::vector<uint8_t> oversized={'I','D','3',4,0,0,0,0,32,0};
    pos=0;assert(!locate(oversized,pos)&&pos==10);
}

void probeBoundaryTest() {
    uint8_t junk[512]={};Mp3Probe probe(true);
    for(unsigned i=0;i<127;i++)assert(probe.feed(junk,sizeof(junk))==0);
    assert(probe.feed(junk,sizeof(junk)-47)==0);
    uint8_t chunk[64]={};
    for(unsigned i=0;i<3;i++)memcpy(chunk+20*i,adts,7);
    memset(chunk+47,0x42,sizeof(chunk)-47);
    size_t consumed=0;
    assert(probe.feed(chunk,sizeof(chunk),consumed)==1&&probe.aac());
    assert(consumed==47&&probe.size()==47);
    std::vector<uint8_t> recovered(probe.data(),probe.data()+probe.size());
    recovered.insert(recovered.end(),chunk+consumed,chunk+sizeof(chunk));
    assert(recovered.size()==sizeof(chunk)&&!memcmp(recovered.data(),chunk,sizeof(chunk)));
}

int main() {
    headerTest();probeBoundaryTest();
    puts("PASS ADTS: bounded junk and ID3 resync, EOF, and probe boundary tail preservation");
}
