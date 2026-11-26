#include "directory_resolver.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_http_client.h>
#include "http_client_read.h"
#include "station_catalog.h"
#include "directory_density.h"
#include <math.h>
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);
namespace radio {
namespace {
class BoundedHttpStream:public Stream {
    esp_http_client_handle_t client_;uint8_t buffer_[512];int pos_=0,count_=0;
    network::CancelCheck cancelled_;
    unsigned total_=0;uint32_t started_=millis();
    bool fill(){
        if(cancelled_&&cancelled_())return false;
        if(pos_<count_)return true;
        while(total_<65536&&millis()-started_<8000&&!(cancelled_&&cancelled_())){
            unsigned remaining=65536-total_;
            int want=remaining<sizeof(buffer_)?remaining:sizeof(buffer_);
            int n=esp_http_client_read(client_,(char*)buffer_,want);
            if(cancelled_&&cancelled_())return false;
            if(n>0){pos_=0;count_=n;total_+=n;return true;}
            auto result=roamer_audio::httpClientReadResult(client_,n);
            if(result.kind!=roamer_audio::HttpRead::Timeout)break;
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        return false;
    }
public:
    explicit BoundedHttpStream(esp_http_client_handle_t c,network::CancelCheck cancelled=nullptr):
        client_(c),cancelled_(cancelled){esp_http_client_set_timeout_ms(c,450);}
    int available()override{return count_-pos_;}
    int read()override{return fill()?buffer_[pos_++]:-1;}
    int peek()override{return fill()?buffer_[pos_]:-1;}
    size_t readBytes(char* dest,size_t length)override{
        // ArduinoJson uses readBytes. Keep its reads under the same cancel/deadline checks.
        size_t copied=0;
        while(copied<length&&fill()){
            size_t available=count_-pos_;
            size_t chunk=available<length-copied?available:length-copied;
            memcpy(dest+copied,buffer_+pos_,chunk);pos_+=chunk;copied+=chunk;
        }
        return copied;
    }
    void flush()override{}
    size_t write(uint8_t)override{return 0;}
};
bool validId(const char* id){
    if(!id||strlen(id)!=36)return false;
    for(unsigned i=0;i<36;i++)if(!((id[i]>='0'&&id[i]<='9')||(id[i]>='a'&&id[i]<='f')||id[i]=='-'))return false;
    return true;
}
}
bool resolveStation(const char* uuid,SourceRoutes& routes,unsigned& bitrate,network::CancelCheck cancelled) {
    if(!validId(uuid)||!network::ensureClockSynced(10000,cancelled))return false;
    const char* mirrors[]={"de1.api.radio-browser.info","nl1.api.radio-browser.info"};
    for(auto host:mirrors){
        if(cancelled&&cancelled())return false;
        char url[160];snprintf(url,sizeof(url),"https://%s/json/stations/byuuid/%s",host,uuid);
        esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=2000;
        cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
        auto client=esp_http_client_init(&cfg);if(!client)continue;
        esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.3");
        bool success=false;
        if(!(cancelled&&cancelled())&&esp_http_client_open(client,0)==ESP_OK&&
           !(cancelled&&cancelled())&&esp_http_client_fetch_headers(client)>=0&&
           !(cancelled&&cancelled())&&esp_http_client_get_status_code(client)==200){
            StaticJsonDocument<256> filter;
            auto f=filter[0];f["url_resolved"]=true;f["url"]=true;f["codec"]=true;
            f["lastcheckok"]=true;f["hls"]=true;f["bitrate"]=true;
            DynamicJsonDocument doc(3072);BoundedHttpStream stream(client,cancelled);
            auto result=deserializeJson(doc,stream,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(8));
            if(!(cancelled&&cancelled())&&!result&&doc.is<JsonArray>()&&doc.size()==1){
                auto s=doc[0];const char* codec=s["codec"]|"";unsigned br=s["bitrate"]|0u;
                if((!strcmp(codec,"MP3")||!strcmp(codec,"AAC")||!strcmp(codec,"AAC+"))&&(s["lastcheckok"]|0)==1&&!(s["hls"]|0)&&br>=32&&br<=192){
                    SourceRoutes fresh;fresh.add(s["url_resolved"]|"");fresh.add(s["url"]|"");
                    if(fresh.count){for(unsigned i=0;i<routes.count;i++)fresh.add(routes.urls[i],routes.hints[i]);routes=fresh;bitrate=br;success=true;}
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
struct StationText {
    char id[37],name[96],country[3],label[15],urls[2][384];
};
StationText activeText[12];
char lastCountry[3]="";unsigned lastOffset=0;

void copyName(char (&dest)[96],const char* name){
    size_t len=strnlen(name,sizeof(dest));
    if(len==sizeof(dest)){
        len=sizeof(dest)-1;
        while(len&&((unsigned char)name[len]&0xc0)==0x80)len--;
    }
    memcpy(dest,name,len);dest[len]=0;
}
}
bool explore(float longitude,float latitude,bool nextPage){
    if(!network::ensureClockSynced(10000))return false;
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
        unsigned n=0;
        if(esp_http_client_open(client,0)==ESP_OK&&esp_http_client_fetch_headers(client)>=0&&esp_http_client_get_status_code(client)==200){
            DynamicJsonDocument doc(18000);
            StaticJsonDocument<768> filter;auto f=filter[0];
            for(auto key:{"stationuuid","name","countrycode","codec","lastcheckok","hls","bitrate","url_resolved","url","geo_lat","geo_long"})f[key]=true;
            radio::BoundedHttpStream stream(client);
            auto error=deserializeJson(doc,stream,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(8));
            if(!error&&doc.is<JsonArray>())for(auto item:doc.as<JsonArray>()){
                if(n>=12)break;
                unsigned br=item["bitrate"]|0u;
                const char* codec=item["codec"]|"";
                const char* id=item["stationuuid"]|"";
                if((strcmp(codec,"MP3")&&strcmp(codec,"AAC")&&strcmp(codec,"AAC+"))||(item["lastcheckok"]|0)!=1||(item["hls"]|0)||br<32||br>192||!radio::validId(id))continue;
                const char* urls[]={item["url_resolved"]|"",item["url"]|""};
                const char* name=item["name"]|"RADIO";
                const char* code=item["countrycode"]|"??";
                Station candidate={};
                auto& text=activeText[n];
                for(const char* route:urls){
                    if(!radio::validStreamUrl(route)||(candidate.routeCount&&!strcmp(route,text.urls[0])))continue;
                    char* dest=text.urls[candidate.routeCount];
                    strcpy(dest,route);candidate.urls[candidate.routeCount++]=dest;
                }
                if(!candidate.routeCount)continue;
                // JSON parsing has succeeded. Copy only rows that will be published.
                strcpy(text.id,id);copyName(text.name,name);
                strcpy(text.country,strlen(code)==2?code:"??");
                unsigned used=0;
                for(const unsigned char* p=(const unsigned char*)name;*p&&used<14;p++)
                    if(*p>=32&&*p<127)text.label[used++]=(*p>='a'&&*p<='z')?*p-32:*p;
                text.label[used]=0;
                if(!used)snprintf(text.label,sizeof(text.label),"%s RADIO",country);
                candidate.id=text.id;candidate.name=text.name;candidate.displayName=text.label;
                candidate.country=text.country;candidate.genre="RADIO";candidate.bitrate=br;
                candidate.hasGeo=!item["geo_long"].isNull()&&!item["geo_lat"].isNull();
                candidate.lon=item["geo_long"]|0.f;candidate.lat=item["geo_lat"]|0.f;
                activeStations[n++]=candidate;
            }
        }
        esp_http_client_close(client);esp_http_client_cleanup(client);
        if(n){activeCount=n;strcpy(lastCountry,country);lastOffset=offset;return true;}
    }
    return false; // Keep the prior page, including when the next page is empty.
}
}
