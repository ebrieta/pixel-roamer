#pragma once
#include "source_routes.h"
namespace radio {
// Explicit same-program routes published by broadcasters; never synthesize
// lower-rate URLs by substituting arbitrary bitrate strings.
inline void preferEconomy(const char* uuid,SourceRoutes& routes){
    SourceRoutes preferred;
    if(!strcmp(uuid,"1c3e8be2-5b14-4933-bad3-87cbc227cba4")){
        preferred.add("https://st01.sslstream.dlf.de/dlf/01/low/aac/stream.aac?aggregator=web",48);
    }else if(!strcmp(uuid,"960cf833-0601-11e8-ae97-52543be04c81")){
        preferred.add("https://ice6.somafm.com/groovesalad-64-aac",64);
        preferred.add("https://ice2.somafm.com/groovesalad-64-aac",64);
    }else return;
    for(unsigned i=0;i<routes.count;i++)preferred.add(routes.urls[i],routes.hints[i]);
    routes=preferred;
}
}
