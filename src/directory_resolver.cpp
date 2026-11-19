#include "directory_resolver.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_http_client.h>
#include <time.h>
#include "station_catalog.h"
#include "directory_density.h"
#include <math.h>
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);
namespace radio {
namespace {
class BoundedHttpStream:public Stream {
    esp_http_client_handle_t client_;uint8_t buffer_[512];int pos_=0,count_=0;
    unsigned total_=0;uint32_t started_=millis();
    bool fill(){
        if(pos_<count_)return true;
        if(total_>=65536||millis()-started_>8000)return false;
        count_=esp_http_client_read(client_,(char*)buffer_,sizeof(buffer_));pos_=0;
        if(count_<=0)return false;
        total_+=count_;return true;
    }
public:
    explicit BoundedHttpStream(esp_http_client_handle_t c):client_(c){setTimeout(1500);}
    int available()override{return count_-pos_;}
    int read()override{return fill()?buffer_[pos_++]:-1;}
    int peek()override{return fill()?buffer_[pos_]:-1;}
    void flush()override{}
    size_t write(uint8_t)override{return 0;}
};
bool validId(const char* id){
    if(!id||strlen(id)!=36)return false;
    for(unsigned i=0;i<36;i++)if(!((id[i]>='0'&&id[i]<='9')||(id[i]>='a'&&id[i]<='f')||id[i]=='-'))return false;
    return true;
}
}
bool resolveStation(const char* uuid,SourceRoutes& routes,unsigned& bitrate) {
    if(!validId(uuid)||time(nullptr)<1700000000)return false;
    const char* mirrors[]={"de1.api.radio-browser.info","nl1.api.radio-browser.info"};
    for(auto host:mirrors){
        char url[160];snprintf(url,sizeof(url),"https://%s/json/stations/byuuid/%s",host,uuid);
        esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=5000;
        cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
        auto client=esp_http_client_init(&cfg);if(!client)continue;
        esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.3");
        bool success=false;
        if(esp_http_client_open(client,0)==ESP_OK&&esp_http_client_fetch_headers(client)>=0&&esp_http_client_get_status_code(client)==200){
            esp_http_client_set_timeout_ms(client,1500);
            StaticJsonDocument<256> filter;
            auto f=filter[0];f["url_resolved"]=true;f["url"]=true;f["codec"]=true;
            f["lastcheckok"]=true;f["hls"]=true;f["bitrate"]=true;
            DynamicJsonDocument doc(3072);BoundedHttpStream stream(client);
            auto result=deserializeJson(doc,stream,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(8));
            if(!result&&doc.is<JsonArray>()&&doc.size()==1){
                auto s=doc[0];const char* codec=s["codec"]|"";unsigned br=s["bitrate"]|0u;
                if((!strcmp(codec,"MP3")||!strcmp(codec,"AAC")||!strcmp(codec,"AAC+"))&&(s["lastcheckok"]|0)==1&&!(s["hls"]|0)&&br>=32&&br<=192){
                    SourceRoutes fresh;
                    if(routes.count)fresh.add(routes.at(0),routes.hints[0]);
                    bool found=fresh.add(s["url_resolved"]|"",br);
                    found=fresh.add(s["url"]|"",br)||found;
                    if(found){
                        for(unsigned i=1;i<routes.count;i++)fresh.add(routes.urls[i],routes.hints[i]);
                        routes=fresh;bitrate=br;success=true;
                    }
                }
            }
        }
        esp_http_client_close(client);esp_http_client_cleanup(client);
        if(success)return true;
    }
    return false; // Cached, previously checked seed routes remain available.
}
}

namespace catalog {
Station activeStations[12];unsigned activeCount=0;
namespace {
DynamicJsonDocument* activeDocument=nullptr;
char lastCountry[3]="";unsigned lastOffset=0;
char activeLabels[12][15]={};
}
void releaseDirectory(){
    // Playback commands own their URLs and UUID, so releasing the old page
    // also returns its JSON arena to the TLS heap while browsing presets.
    activeCount=0;delete activeDocument;activeDocument=nullptr;
}
bool explore(float longitude,float latitude,bool nextPage){
    if(time(nullptr)<1700000000)return false;
    const char* country=nullptr;float best=-2;
    const float rad=0.01745329252f;
    for(const auto& region:DIRECTORY_REGIONS){
        float score=sinf(latitude*rad)*sinf(region.lat*rad)+cosf(latitude*rad)*cosf(region.lat*rad)*cosf((longitude-region.lon)*rad);
        if(score>best){best=score;country=region.code;}
    }
    if(!country)return false;
    unsigned offset=nextPage&&!strcmp(lastCountry,country)?lastOffset+12:0;
    const char* mirrors[]={"de1.api.radio-browser.info","nl1.api.radio-browser.info"};
    for(auto host:mirrors){
        char url[300];snprintf(url,sizeof(url),"https://%s/json/stations/search?countrycode=%s&hidebroken=true&bitrateMax=128&limit=12&offset=%u&order=name",host,country,offset);
        esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=5000;cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
        auto client=esp_http_client_init(&cfg);if(!client)continue;
        esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.4");
        auto doc=new(std::nothrow) DynamicJsonDocument(18000);
        bool ok=false;Station candidates[12]={};unsigned n=0;
        if(doc&&doc->capacity()&&esp_http_client_open(client,0)==ESP_OK&&esp_http_client_fetch_headers(client)>=0&&esp_http_client_get_status_code(client)==200){
            esp_http_client_set_timeout_ms(client,1500);
            StaticJsonDocument<768> filter;auto f=filter[0];
            for(auto key:{"stationuuid","name","countrycode","codec","lastcheckok","hls","bitrate","url_resolved","url","geo_lat","geo_long"})f[key]=true;
            radio::BoundedHttpStream stream(client);
            auto error=deserializeJson(*doc,stream,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(8));
            if(!error&&doc->is<JsonArray>())for(auto item:doc->as<JsonArray>()){
                if(n>=12)break;
                unsigned br=item["bitrate"]|0u;
                const char* codec=item["codec"]|"";
                if((strcmp(codec,"MP3")&&strcmp(codec,"AAC")&&strcmp(codec,"AAC+"))||(item["lastcheckok"]|0)!=1||(item["hls"]|0)||br<32||br>192||!radio::validId(item["stationuuid"]|""))continue;
                radio::SourceRoutes routes;const char* primary=item["url_resolved"]|"";const char* alternate=item["url"]|"";
                routes.add(primary);routes.add(alternate);if(!routes.count)continue;
                Station& s=candidates[n++];s.id=item["stationuuid"];s.name=item["name"]|"RADIO";s.displayName=s.name;s.country=item["countrycode"]|"??";s.genre="RADIO";s.bitrate=br;
                s.hasGeo=!item["geo_long"].isNull()&&!item["geo_lat"].isNull();s.lon=item["geo_long"]|0.f;s.lat=item["geo_lat"]|0.f;
                s.routeCount=routes.count;
                for(unsigned i=0;i<routes.count;i++)s.urls[i]=!strcmp(routes.urls[i],primary)?primary:alternate;
            }
            ok=n>0;
        }
        esp_http_client_close(client);esp_http_client_cleanup(client);
        if(ok){delete activeDocument;activeDocument=doc;activeCount=n;memcpy(activeStations,candidates,sizeof(candidates));
            for(unsigned i=0;i<n;i++){
                unsigned used=0;for(const unsigned char* p=(const unsigned char*)activeStations[i].name;*p&&used<14;p++)if(*p>=32&&*p<127)activeLabels[i][used++]=(*p>='a'&&*p<='z')?*p-32:*p;
                activeLabels[i][used]=0;if(!used)snprintf(activeLabels[i],15,"%s RADIO",country);
                activeStations[i].displayName=activeLabels[i];
            }
            strncpy(lastCountry,country,3);lastOffset=offset;showDirectory();return true;}
        delete doc;
    }
    return false; // Keep the prior page, including when the next page is empty.
}
}
