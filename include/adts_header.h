#pragma once
#include <stdint.h>
#include <stddef.h>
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
}
