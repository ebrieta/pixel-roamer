#pragma once
#include "source_routes.h"
namespace radio {
struct EconomyRoute {
    const char* url;
    unsigned bitrate;
};
struct EconomyRoutes {
    const EconomyRoute* entries;
    unsigned count;
};
// Explicit same-program routes published by broadcasters.
inline EconomyRoutes economyRoutes(const char* uuid){
    static constexpr EconomyRoute dlf[]={
        {"https://st01.sslstream.dlf.de/dlf/01/low/aac/stream.aac?aggregator=web",48},
    };
    static constexpr EconomyRoute soma[]={
        {"https://ice6.somafm.com/groovesalad-64-aac",64},
        {"https://ice2.somafm.com/groovesalad-64-aac",64},
    };
    if(!strcmp(uuid,"1c3e8be2-5b14-4933-bad3-87cbc227cba4"))return {dlf,1};
    if(!strcmp(uuid,"960cf833-0601-11e8-ae97-52543be04c81"))return {soma,2};
    return {nullptr,0};
}
}
