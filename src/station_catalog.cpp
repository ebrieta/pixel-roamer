#include "stations_data.h"
#include <math.h>
#include <string.h>

namespace catalog {
namespace {
struct Bank {
    const char* name;
    const Station* stations;
    unsigned count;
};
#include "preset_banks.inc"
constexpr unsigned BANK_COUNT=sizeof(banks)/sizeof(banks[0]);
unsigned selectedBank=0;
const Station* localSearchResults[MAX_ACTIVE]={};
unsigned localSearchCount=0;

bool containsIgnoreCase(const char* hay,const char* needle) {
    if(!needle||!*needle)return true;
    if(!hay)return false;
    for(const char* p=hay;*p;p++){
        const char* a=p,*b=needle;
        while(*a&&*b){
            char ca=*a,cb=*b;
            if(ca>='A'&&ca<='Z')ca=char(ca+32);
            if(cb>='A'&&cb<='Z')cb=char(cb+32);
            if(ca!=cb)break;
            a++;b++;
        }
        if(!*b)return true;
    }
    return false;
}
bool equalsIgnoreCase(const char* a,const char* b) {
    if(!a||!b)return false;
    while(*a&&*b){
        char ca=*a++,cb=*b++;
        if(ca>='A'&&ca<='Z')ca=char(ca+32);
        if(cb>='A'&&cb<='Z')cb=char(cb+32);
        if(ca!=cb)return false;
    }
    return *a==0&&*b==0;
}
}

#ifdef ARDUINO
Station activeStations[catalog::MAX_ACTIVE];
uint16_t activeClusters[catalog::MAX_ACTIVE]={};
unsigned activeCount=0;
unsigned activeInView=0;
void clearFavoriteRoutes();
#endif

unsigned bankCount(){return BANK_COUNT;}
const char* bankName(unsigned bank){return banks[bank%BANK_COUNT].name;}
unsigned bankSize(unsigned bank){return banks[bank%BANK_COUNT].count;}
const Station& bankStation(unsigned bank,unsigned index){
    const auto& b=banks[bank%BANK_COUNT];
    return b.stations[index%b.count];
}
unsigned currentBank(){return selectedBank;}
unsigned totalBuiltIn(){
    unsigned n=0;
    for(unsigned b=0;b<BANK_COUNT;b++)n+=banks[b].count;
    return n;
}
unsigned stationCluster(unsigned index){
#ifdef ARDUINO
    if(activeCount)return activeClusters[index%activeCount]?activeClusters[index%activeCount]:1u;
#endif
    (void)index;
    return 1u;
}
unsigned regionInView(){
#ifdef ARDUINO
    if(activeCount)return activeInView;
#endif
    return count();
}
void useBank(unsigned bank){
    selectedBank=bank%BANK_COUNT;
    localSearchCount=0;
#ifdef ARDUINO
    activeCount=0;
    activeInView=0;
    clearFavoriteRoutes();
#endif
}
bool findPreset(const char* id,unsigned& bankOut,unsigned& indexOut){
    if(!id||!*id)return false;
    for(unsigned b=0;b<BANK_COUNT;b++){
        for(unsigned i=0;i<banks[b].count;i++){
            if(equalsIgnoreCase(banks[b].stations[i].id,id)){
                bankOut=b;indexOut=i;return true;
            }
        }
    }
    return false;
}
unsigned searchLocal(const char* query,unsigned maxResults){
    if(maxResults>MAX_ACTIVE)maxResults=MAX_ACTIVE;
    localSearchCount=0;
    for(unsigned b=0;b<BANK_COUNT&&localSearchCount<maxResults;b++){
        for(unsigned i=0;i<banks[b].count&&localSearchCount<maxResults;i++){
            const Station& s=banks[b].stations[i];
            if(containsIgnoreCase(s.displayName,query)||containsIgnoreCase(s.name,query)
               ||containsIgnoreCase(s.country,query)||containsIgnoreCase(s.genre,query)
               ||containsIgnoreCase(banks[b].name,query)){
                localSearchResults[localSearchCount++]=&s;
            }
        }
    }
#ifdef ARDUINO
    if(localSearchCount){activeCount=0;activeInView=localSearchCount;clearFavoriteRoutes();}
#endif
    return localSearchCount;
}
unsigned loadNearbyLocal(float longitude,float latitude,unsigned maxResults){
    if(!maxResults)return 0;
    if(maxResults>MAX_ACTIVE)maxResults=MAX_ACTIVE;
    constexpr float RAD=0.01745329252f;
    const float sa=sinf(latitude*RAD),ca=cosf(latitude*RAD);
    const Station* bestPtr[MAX_ACTIVE]={};
    float bestScore[MAX_ACTIVE];
    unsigned found=0;
    for(unsigned b=0;b<BANK_COUNT;b++){
        for(unsigned i=0;i<banks[b].count;i++){
            const Station& s=banks[b].stations[i];
            if(!s.hasGeo)continue;
            float sc=sinf(s.lat*RAD)*sa+cosf(s.lat*RAD)*ca*cosf((s.lon-longitude)*RAD);
            // Insert sorted descending by cosine similarity (closest first)
            unsigned pos=found;
            if(found<maxResults){
                found++;
            } else if(sc<=bestScore[maxResults-1]){
                continue;
            } else {
                pos=maxResults-1;
            }
            while(pos>0&&sc>bestScore[pos-1]){
                bestScore[pos]=bestScore[pos-1];
                bestPtr[pos]=bestPtr[pos-1];
                --pos;
            }
            bestScore[pos]=sc;
            bestPtr[pos]=&s;
        }
    }
    localSearchCount=found;
    for(unsigned i=0;i<found;i++)localSearchResults[i]=bestPtr[i];
#ifdef ARDUINO
    if(localSearchCount){activeCount=0;activeInView=localSearchCount;clearFavoriteRoutes();}
#endif
    return localSearchCount;
}
unsigned count(){
#ifdef ARDUINO
    if(activeCount)return activeCount;
#endif
    if(localSearchCount)return localSearchCount;
    return banks[selectedBank].count;
}
const Station& get(unsigned i){
#ifdef ARDUINO
    if(activeCount)return activeStations[i%activeCount];
#endif
    if(localSearchCount)return *localSearchResults[i%localSearchCount];
    const auto& b=banks[selectedBank];
    return b.stations[i%b.count];
}
}
