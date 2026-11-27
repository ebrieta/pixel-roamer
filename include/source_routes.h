#pragma once
#include <stdint.h>
#include <string.h>
namespace radio {
inline bool validStreamUrl(const char* url) {
    if(!url||strlen(url)>383)return false;
    unsigned scheme=!strncmp(url,"http://",7)?7:!strncmp(url,"https://",8)?8:0;
    if(!scheme||!url[scheme]||url[scheme]=='/'||url[scheme]=='?'||url[scheme]=='#')return false;
    for(const char* p=url;*p;p++)if((unsigned char)*p<32||*p==' ')return false;
    const char* path=strchr(url+scheme,'/');
    for(const char* p=url+scheme;*p&&(!path||p<path);p++)if(*p=='@')return false;
    const char* end=url+strcspn(url,"?#");
    if(end-url>=4&&(!strncmp(end-4,".pls",4)||!strncmp(end-4,".m3u",4)))return false;
    if(end-url>=5&&!strncmp(end-5,".m3u8",5))return false;
    return true;
}
inline bool isHttps(const char* url){return !strncmp(url,"https://",8);}

inline int checkStreamRedirect(const char* url,bool& usedHttps) {
    if(!validStreamUrl(url))return -7;
    bool https=isHttps(url);
    if(usedHttps&&!https)return -8;
    usedHttps|=https;
    return 0;
}

inline constexpr bool shouldResolveStation(unsigned attempt,unsigned initialRouteCount,bool alreadyResolved){
    return !alreadyResolved&&attempt>=initialRouteCount;
}

struct SourceRoutes {
    char urls[3][384]={};unsigned hints[3]={};unsigned count=0;
    bool add(const char* url,unsigned hint=0) {
        if(!validStreamUrl(url))return false;
        for(unsigned i=0;i<count;i++)if(!strcmp(urls[i],url))return true;
        if(count>=3)return false;
        hints[count]=hint;strcpy(urls[count++],url);return true;
    }
    const char* at(unsigned attempt)const{return count?urls[attempt%count]:"";}
};
}
