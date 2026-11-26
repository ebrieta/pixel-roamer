#pragma once
#include "source_routes.h"
#include "station_catalog.h"
#include <math.h>

namespace favorites {
inline constexpr unsigned capacity=12;

inline bool validId(const char* id){
    if(!id||strlen(id)!=36)return false;
    for(unsigned i=0;i<36;i++){
        const char c=id[i];
        if(i==8||i==13||i==18||i==23){if(c!='-')return false;}
        else if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false;
    }
    return true;
}
inline bool sameId(const char* a,const char* b){
    for(;*a&&*b;++a,++b){
        const char left=*a>='A'&&*a<='F'?*a+32:*a;
        const char right=*b>='A'&&*b<='F'?*b+32:*b;
        if(left!=right)return false;
    }
    return *a==*b;
}

// Fixed, versioned records keep reads bounded and avoid heap allocation.
struct Record {
    uint32_t version;
    float lon,lat;
    uint16_t bitrate;
    uint8_t hasGeo,routeCount;
    char id[37],displayName[64],country[16],genre[15],urls[2][384];
};
static_assert(sizeof(Record)==916,"Changing the stored layout requires a format version");

template<size_t N>
void copyLabel(char (&out)[N],const char* label){
    if(!label)return;
    for(size_t i=0;i<N-1&&label[i];++i){
        const unsigned char c=label[i];
        out[i]=(c<32||c==127||c=='|')?' ':c;
    }
}

template<size_t N>
bool cleanLabel(const char (&label)[N]){
    if(!memchr(label,0,N)||!label[0])return false;
    for(const unsigned char* p=reinterpret_cast<const unsigned char*>(label);*p;++p)
        if(*p<32||*p==127||*p=='|')return false;
    return true;
}
inline bool validGeo(float lon,float lat){
    return isfinite(lon)&&isfinite(lat)&&lon>=-180&&lon<=180&&lat>=-90&&lat<=90;
}
inline bool validRecord(const Record& record){
    if(record.version!=1||!memchr(record.id,0,sizeof(record.id))||!validId(record.id)||
       !cleanLabel(record.displayName)||!cleanLabel(record.country)||!cleanLabel(record.genre)||
       record.hasGeo>1||!validGeo(record.lon,record.lat)||record.bitrate<32||record.bitrate>320||
       !record.routeCount||record.routeCount>2)return false;
    for(unsigned i=0;i<record.routeCount;i++)
        if(!memchr(record.urls[i],0,sizeof(record.urls[i]))||!radio::validStreamUrl(record.urls[i]))return false;
    return record.routeCount==1||strcmp(record.urls[0],record.urls[1])!=0;
}

enum class Result {Added,Removed,Full,Invalid,WriteFailed};

// The adapter reads, writes and erases slots and gets or sets the count key.
// The caller owns the adapter and all destination storage.
template<class Adapter>
class Store {
    Adapter& kv_;
public:
    explicit Store(Adapter& kv):kv_(kv){}
    unsigned slots()const{const unsigned n=kv_.count();return n<=capacity?n:0;}
    bool read(unsigned slot,Record& record)const{
        return slot<slots()&&kv_.read(slot,record)&&validRecord(record);
    }
    int find(const char* id)const{
        Record record;
        for(unsigned i=0,n=slots();i<n;i++)
            if(read(i,record)&&sameId(id,record.id))return i;
        return -1;
    }
    Result toggle(const catalog::Station& station){
        if(!validId(station.id))return Result::Invalid;
        Record record;
        const unsigned n=slots();
        unsigned free=n;
        if(find(station.id)>=0){
            unsigned used=0;
            for(unsigned i=0;i<n;i++){
                if(!read(i,record)||sameId(station.id,record.id))continue;
                if(used!=i&&!kv_.write(used,record))return Result::WriteFailed;
                ++used;
            }
            if(!kv_.setCount(used))return Result::WriteFailed;
            for(unsigned i=used;i<n;++i)kv_.erase(i);
            return Result::Removed;
        }
        for(unsigned i=0;i<n;i++)if(!read(i,record)){free=i;break;}
        if(free==capacity)return Result::Full;
        record={};
        record.version=1;strcpy(record.id,station.id);
        copyLabel(record.displayName,station.displayName);
        copyLabel(record.country,station.country);
        copyLabel(record.genre,station.genre);
        record.hasGeo=station.hasGeo&&validGeo(station.lon,station.lat);
        if(record.hasGeo){record.lon=station.lon;record.lat=station.lat;}
        if(station.bitrate>320)return Result::Invalid;
        record.bitrate=station.bitrate;
        for(unsigned i=0;i<station.routeCount&&i<3&&record.routeCount<2;++i){
            const char* url=station.urls[i];
            if(radio::validStreamUrl(url)&&(!record.routeCount||strcmp(url,record.urls[0])))
                strcpy(record.urls[record.routeCount++],url);
        }
        if(!validRecord(record))return Result::Invalid;
        return kv_.write(free,record)&&(free<n||kv_.setCount(n+1))?Result::Added:Result::WriteFailed;
    }
};
}
