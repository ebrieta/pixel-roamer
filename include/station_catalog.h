#pragma once
#include <stdint.h>
#include <stddef.h>
namespace favorites {struct Record;}
namespace preset_slots {class Table;}
namespace catalog {
constexpr unsigned MAX_ACTIVE = 24;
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
unsigned loadNearbyLocal(float longitude,float latitude,unsigned maxResults=MAX_ACTIVE);
unsigned totalBuiltIn();
unsigned stationCluster(unsigned index);
unsigned regionInView();
#ifdef ARDUINO
enum class DirectoryPage {First,Next,Previous};
enum class AsyncExploreStatus : uint8_t {Idle,Pending,Applied,Failed};
uint32_t startExploreAsync(float longitude,float latitude,DirectoryPage page);
uint32_t startExploreRelayAsync(const char* relayBase,float longitude,float latitude,int zoom,DirectoryPage page);
AsyncExploreStatus pollExploreRelayAsync(uint32_t expectedGeneration,unsigned* total=nullptr,unsigned* rows=nullptr);
void cancelExploreRelayAsync();
uint32_t startSearchRelayAsync(const char* base,const char* query,unsigned offset);
uint32_t startRandomRelayAsync(const char* base);
enum class RemoteAction : uint8_t {
    None,Tune,Stop,Volume,Mute,Eq,Sleep,Record,Random,Theme,Preset,SavePreset,ClearPreset,Focus,SaveCurrentPreset
};
struct RemoteCommand {
    RemoteAction action;
    int value;
    float lon,lat;
    int zoom;
    unsigned bitrate;
    char url[384],name[32],country[16];
};
struct RemoteState {
    char station[32],url[384];
    unsigned vol,eq,sleepMin,theme;
    uint32_t buffered,capacity,underruns,reconnects;
    float lon,lat;
    int zoom,rssi;
    unsigned bufPct,view;
    char presets[9][24];
    bool playing,muted,rec,sd;
};
void configureRemote(const char* base,bool enabled,bool interacting);
bool publishRemoteState(const RemoteState& snapshot);
bool publishRemotePresets(const preset_slots::Table& presets);
bool consumeRemotePresetsResync();
RemoteCommand takeRemoteCommand(char* title,size_t cap);
void useSeeds();
bool addFavorite(const favorites::Record& record);
#endif
}
