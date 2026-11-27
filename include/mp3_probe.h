#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "adts_header.h"
namespace radio {
struct Mp3Header {unsigned length,rate,version,bitrate;};
inline bool mp3Header(const uint8_t* data,size_t n,size_t p,Mp3Header& result) {
    if(p+4>n)return false;
    uint32_t h=((uint32_t)data[p]<<24)|((uint32_t)data[p+1]<<16)|((uint32_t)data[p+2]<<8)|data[p+3];
    unsigned v=(h>>19)&3,layer=(h>>17)&3,b=(h>>12)&15,s=(h>>10)&3;
    if((h>>21)!=2047||v==1||layer!=1||b==0||b==15||s==3)return false;
    static const unsigned rates1[]={0,32,40,48,56,64,80,96,112,128,160,192,224,256,320};
    static const unsigned rates2[]={0,8,16,24,32,40,48,56,64,80,96,112,128,144,160};
    static const unsigned sample[]={44100,48000,32000};
    unsigned bitrate=(v==3?rates1:rates2)[b];unsigned hz=sample[s]/(v==3?1:v==2?2:4);
    result={(v==3?144u:72u)*bitrate*1000/hz+((h>>9)&1),hz,v,bitrate};return true;
}
class Mp3Probe {
    uint8_t data_[4096];size_t used_=0,total_=0,start_=0;unsigned bitrate_=0;
    bool allowAac_=false,aac_=false;
public:
    explicit Mp3Probe(bool allowAac=false):allowAac_(allowAac){}
    bool aac()const{return aac_;}
    void reset(){used_=total_=start_=0;bitrate_=0;aac_=false;}
    // 1=verified, 0=need more bytes, -1=rejected after bounded inspection.
    // On success, bytes after consumed still belong to the stream.
    int feed(const uint8_t* data,size_t count,size_t& consumed) {
        consumed=0;
        if(total_>=65536)return -1;
        if(count>65536-total_)count=65536-total_;
        consumed=count;total_+=count;
        if(count>=sizeof(data_)){data+=count-sizeof(data_);count=sizeof(data_);used_=0;}
        if(used_+count>sizeof(data_)) {
            size_t discard=used_+count-sizeof(data_);memmove(data_,data_+discard,used_-discard);used_-=discard;
        }
        memcpy(data_+used_,data,count);used_+=count;
        for(size_t p=0;p+4<=used_;p++) {
            Mp3Header a,b,c;
            if(mp3Header(data_,used_,p,a)&&mp3Header(data_,used_,p+a.length,b)&&
               mp3Header(data_,used_,p+a.length+b.length,c)&&a.rate==b.rate&&b.rate==c.rate&&
               a.version==b.version&&b.version==c.version){start_=p;bitrate_=a.bitrate;return 1;}
        }
        if(allowAac_)for(size_t p=0;p+7<=used_;p++){
            AdtsHeader a,b,c;
            if(adtsHeader(data_,used_,p,a)&&adtsHeader(data_,used_,p+a.length,b)&&
               adtsHeader(data_,used_,p+a.length+b.length,c)&&a.rate==b.rate&&b.rate==c.rate&&
               a.channels==b.channels&&b.channels==c.channels){
                start_=p;aac_=true;
                bitrate_=(uint64_t)(a.length+b.length+c.length)*8*a.rate/(3*1024*1000);
                if(bitrate_<32)bitrate_=32;
                return 1;
            }
        }
        return total_>=65536?-1:0;
    }
    int feed(const uint8_t* data,size_t count) {
        size_t consumed;return feed(data,count,consumed);
    }
    const uint8_t* data()const{return data_+start_;}
    size_t size()const{return used_-start_;}
    unsigned bitrate()const{return bitrate_;}
};
}
