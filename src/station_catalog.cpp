#include "stations_data.h"
#ifdef ARDUINO
#include "favorites_store.h"
#endif
namespace catalog {
#ifdef ARDUINO
Station activeStations[favorites::capacity];
unsigned activeCount=0;
#endif
unsigned count(){
#ifdef ARDUINO
    if(activeCount)return activeCount;
#endif
    return COUNT;
}
const Station& get(unsigned i){
#ifdef ARDUINO
    if(activeCount)return activeStations[i%activeCount];
#endif
    return STATIONS[i%COUNT];
}
}
