#include "stations_data.h"
namespace catalog {
#ifdef ARDUINO
extern Station activeStations[12];
extern unsigned activeCount;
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
