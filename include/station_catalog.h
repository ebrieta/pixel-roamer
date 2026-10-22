#pragma once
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
#ifdef ARDUINO
bool explore(float longitude,float latitude,bool nextPage);
#endif
}
