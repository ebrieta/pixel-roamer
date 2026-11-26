#pragma once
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
#ifdef ARDUINO
enum class DirectoryPage {First,Next,Previous};
bool explore(float longitude,float latitude,DirectoryPage page);
void useSeeds();
bool addFavorite(const favorites::Record& record);
#endif
}
