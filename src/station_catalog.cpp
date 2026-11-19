#include "stations_data.h"
#ifndef __wasm__
#include <string.h>
#endif

namespace catalog {
namespace {
struct Bank {
    const char* name;
    const Station* stations;
    unsigned count;
};
#include "preset_banks.inc"
unsigned selectedBank = 0;
bool directoryPage = false;
}

const char* label(const Station& station) {
#ifndef __wasm__
    if (!strcmp(station.id,"960cf833-0601-11e8-ae97-52543be04c81")) return "GROOVE SALAD";
    if (!strcmp(station.id,"252e57f0-8ab5-45fe-be7e-9c7ebec06db8")) return "GROOVE CLASSIC";
#endif
    return station.displayName;
}

unsigned bankCount() { return sizeof(banks) / sizeof(banks[0]); }
const char* bankName(unsigned index) { return banks[index % bankCount()].name; }
unsigned bankIndex() { return selectedBank; }
#ifdef ARDUINO
void releaseDirectory();
#endif
void selectBank(unsigned index) {
#ifdef ARDUINO
    if(directoryPage)releaseDirectory();
#endif
    selectedBank = index % bankCount();
    directoryPage = false;
}
#ifdef ARDUINO
extern Station activeStations[12];
extern unsigned activeCount;
void showDirectory() { directoryPage = true; }
#endif
bool isDirectory() { return directoryPage; }
unsigned count() {
#ifdef ARDUINO
    if (directoryPage) return activeCount;
#endif
    return banks[selectedBank].count;
}
const Station& get(unsigned i) {
#ifdef ARDUINO
    if (directoryPage) return activeStations[i % activeCount];
#endif
    const Bank& bank = banks[selectedBank];
    return bank.stations[i % bank.count];
}
}
