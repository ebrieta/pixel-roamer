#include "framed_aac.h"
#include <vector>
#include <fstream>
#include <iterator>
#include <cassert>
#include <algorithm>
#include <cstdio>
class Memory:public AudioFileSource {
    const std::vector<uint8_t>& bytes;size_t pos=0,chunk;
public:
    Memory(const std::vector<uint8_t>& b,size_t n):bytes(b),chunk(n){}
    bool isOpen()override{return true;}
    bool close()override{return true;}
    uint32_t read(void* dst,uint32_t len)override{
        size_t n=std::min({size_t(len),chunk,bytes.size()-pos});
        memcpy(dst,bytes.data()+pos,n);pos+=n;return n;
    }
};
class Sink:public AudioOutput {
    unsigned calls=0;bool stall;
public:
    std::vector<int16_t> samples;bool accept=true;
    Sink(bool s):stall(s){}
    bool begin()override{return accept;}
    bool stop()override{return true;}
    bool ConsumeSample(int16_t s[2])override{
        if(stall&&++calls%3==0)return false;
        samples.push_back(s[0]);samples.push_back(s[1]);return true;
    }
};
int main(int argc,char** argv){
    assert(argc==2);std::ifstream f(argv[1],std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)),{});
    radio::AdtsHeader h;unsigned start=0;
    while(start+7<bytes.size()&&!radio::adtsHeader(bytes.data(),bytes.size(),start,h))start++;
    bytes.erase(bytes.begin(),bytes.begin()+start);
    // Insert junk and ID3v2 at a real frame boundary, after decoding begins.
    assert(radio::adtsHeader(bytes.data(),bytes.size(),0,h)&&h.length<bytes.size());
    auto tagged=bytes;
    tagged.insert(tagged.begin()+h.length,{0x01,0xff,0x7e,'I','D','3',4,0,0,0,0,0,3,0xff,0xf1,0x50});
    std::vector<int16_t> baseline;
    for(unsigned chunk:{4096,1,7,23,512}){
        alignas(8) uint8_t arena[32768];
        radio::FramedAAC decoder(arena,sizeof(arena));Memory source(chunk==4096?bytes:tagged,chunk);Sink sink(chunk!=4096);
        assert(decoder.begin(&source,&sink));unsigned calls=0;
        while(decoder.loop())assert(++calls<1000000);
        decoder.stop();assert(!sink.samples.empty());
        if(chunk==4096)baseline=sink.samples;else assert(sink.samples==baseline);
    }
    alignas(8) uint8_t arena[32768];radio::FramedAAC decoder(arena,sizeof(arena));
    Memory source(bytes,1);Sink failed(false);failed.accept=false;
    assert(!decoder.begin(&source,&failed));
    printf("PASS framed AAC: %zu stereo samples identical after junk/ID3 resync with 1/7/23/512-byte reads and output backpressure; begin failure propagated\n",baseline.size()/2);
}
