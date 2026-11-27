#pragma once
#include "directory_density.h"
#include <math.h>

inline const char* directoryCountry(float longitude,float latitude){
    constexpr float rad=0.01745329252f;
    const float latitudeSin=sinf(latitude*rad),latitudeCos=cosf(latitude*rad);
    const char* country=nullptr;
    float best=-2;
    for(const auto& region:DIRECTORY_REGIONS){
        const float score=latitudeSin*sinf(region.lat*rad)+
            latitudeCos*cosf(region.lat*rad)*cosf((longitude-region.lon)*rad);
        if(score>best){best=score;country=region.code;}
    }
    return country;
}
