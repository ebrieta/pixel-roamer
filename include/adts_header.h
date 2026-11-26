#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
namespace radio {
struct AdtsHeader {unsigned length,rate,channels;};
inline bool adtsHeader(const uint8_t* data,size_t size,size_t p,AdtsHeader& h){
    if(p>size||size-p<7)return false;
    const uint8_t* d=data+p;
    // ADTS, LC core, one raw-data block, mono/stereo, supported sample rate.
    if(d[0]!=255||(d[1]&0xf6)!=0xf0||(d[2]>>6)!=1||(d[6]&3))return false;
    static const unsigned rates[]={96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000};
    unsigned index=(d[2]>>2)&15;if(index>=12||rates[index]>48000)return false;
    unsigned channels=((d[2]&1)<<2)|(d[3]>>6);
    unsigned length=((d[3]&3)<<11)|(d[4]<<3)|(d[5]>>5);
    unsigned header=(d[1]&1)?7:9;
    if(!channels||channels>2||length<header||length>1600)return false;
    h={length,rates[index],channels};return true;
}
// Consume one header, allowing bounded junk or ID3v2 between ADTS frames.
// readExact advances the source only by the number of bytes requested.
template<class ReadExact>
bool readAdtsHeader(uint8_t* out,AdtsHeader& header,ReadExact readExact) {
    constexpr unsigned budget=4096;
    uint8_t window[10];
    if(!readExact(window,7))return false;
    unsigned skipped=0;
    while(!adtsHeader(window,7,0,header)){
        if(skipped==budget)return false;
        if(!memcmp(window,"ID3",3)&&window[3]>=2&&window[3]<=4&&window[4]!=255){
            if(budget-skipped<3||!readExact(window+7,3))return false;
            if(!((window[6]|window[7]|window[8]|window[9])&0x80)){
                unsigned tagBytes=10+((unsigned)window[6]<<21)+((unsigned)window[7]<<14)
                    +((unsigned)window[8]<<7)+window[9];
                if(window[3]==4&&(window[5]&0x10))tagBytes+=10;
                if(tagBytes>budget-skipped)return false;
                for(unsigned remaining=tagBytes-10;remaining;){
                    unsigned chunk=remaining>sizeof(window)?sizeof(window):remaining;
                    if(!readExact(window,chunk))return false;
                    remaining-=chunk;
                }
                skipped+=tagBytes;
                if(!readExact(window,7))return false;
            } else {
                // Neither 'D' nor '3' can start a header. Keep all lookahead.
                memmove(window,window+3,7);skipped+=3;
            }
        } else {
            memmove(window,window+1,6);skipped++;
            if(!readExact(window+6,1))return false;
        }
    }
    memcpy(out,window,7);return true;
}
}
