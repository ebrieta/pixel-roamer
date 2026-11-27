#pragma once
#include <stdint.h>
namespace favorites {struct Record;}
namespace catalog {
struct Station {
    const char* id;
    const char* name;
    const char* displayName;
    const char* country;
    const char* genre;
    float lon,lat;
    bool hasGeo;
    unsigned bitrate,routeCount;
    const char* urls[3];
};
extern const Station STATIONS[];
extern const unsigned COUNT;
const Station& get(unsigned index);
unsigned count();
unsigned bankCount();
const char* bankName(unsigned bank);
unsigned bankSize(unsigned bank);
const Station& bankStation(unsigned bank,unsigned index);
unsigned currentBank();
void useBank(unsigned bank);
bool findPreset(const char* id,unsigned& bankOut,unsigned& indexOut);
unsigned searchLocal(const char* query,unsigned maxResults=12);
unsigned loadNearbyLocal(float longitude,float latitude,unsigned maxResults=24);
unsigned totalBuiltIn();
unsigned stationCluster(unsigned index);
unsigned regionInView();
#ifdef ARDUINO
enum class DirectoryPage {First,Next,Previous};
enum class AsyncExploreStatus : uint8_t {Idle,Pending,Applied,Failed};
bool explore(float longitude,float latitude,DirectoryPage page);
bool exploreRelay(const char* relayBase,float longitude,float latitude,int zoom,DirectoryPage page);
uint32_t startExploreRelayAsync(const char* relayBase,float longitude,float latitude,int zoom,DirectoryPage page);
AsyncExploreStatus pollExploreRelayAsync(uint32_t expectedGeneration);
void cancelExploreRelayAsync();
bool searchRelay(const char* relayBase,const char* query,unsigned offset,unsigned& totalOut);
bool randomRelay(const char* relayBase,float& lonOut,float& latOut);
void useSeeds();
bool addFavorite(const favorites::Record& record);
#endif
}
