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
const char* label(const Station& station);
unsigned bankCount();
unsigned bankIndex();
const char* bankName(unsigned index);
void selectBank(unsigned index);
bool isDirectory();
#ifdef ARDUINO
void showDirectory();
bool explore(float longitude,float latitude,bool nextPage);
#endif
}
