#include "directory_resolver.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_http_client.h>
#include "http_client_read.h"
#include "station_catalog.h"
#include "favorites_store.h"
#include "directory_country.h"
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

}
bool resolveStation(const char* uuid,SourceRoutes& routes,unsigned& bitrate,network::CancelCheck cancelled) {
    if(!favorites::validId(uuid)||!network::ensureClockSynced(10000,cancelled))return false;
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
extern Station activeStations[favorites::capacity];
extern uint16_t activeClusters[favorites::capacity];
extern unsigned activeCount;
extern unsigned activeInView;
namespace {
struct StationText {
    char id[37],name[64],country[16],label[28],genre[15],urls[2][384];
};
StationText activeText[favorites::capacity];
char lastCountry[3]="";
unsigned currentOffset=0,nextOffset=0,priorCount=0,priorOffsets[8];

void copyTag(char (&dest)[15],const char* tags){
    strcpy(dest,"RADIO");
    while(*tags){
        const char* end=tags+strcspn(tags,",");
        while(tags<end&&*tags==' ')++tags;
        while(end>tags&&end[-1]==' ')--end;
        bool clean=end>tags;
        for(const char* p=tags;p<end;++p)if(*p<32||*p>126||*p=='|')clean=false;
        if(clean){
            unsigned count=end-tags;
            if(count>=sizeof(dest))count=sizeof(dest)-1;
            for(unsigned i=0;i<count;++i){
                const char c=tags[i];
                dest[i]=c>='a'&&c<='z'?c-32:c;
            }
            dest[count]=0;
            return;
        }
        tags+=strcspn(tags,",");
        if(*tags)++tags;
    }
}


}
void useSeeds(){activeCount=0;activeInView=0;lastCountry[0]=0;priorCount=0;}
bool addFavorite(const favorites::Record& record){
    if(activeCount>=favorites::capacity)return false;
    for(unsigned i=0;i<activeCount;i++)
        if(favorites::sameId(activeStations[i].id,record.id))return false;
    auto& text=activeText[activeCount];
    strcpy(text.id,record.id);
    strcpy(text.name,record.displayName);
    strcpy(text.country,record.country);
    strcpy(text.genre,record.genre);
    Station station={text.id,text.name,text.name,text.country,text.genre,record.lon,
                     record.lat,record.hasGeo!=0,record.bitrate,record.routeCount,{}};
    for(unsigned i=0;i<record.routeCount;++i){
        strcpy(text.urls[i],record.urls[i]);station.urls[i]=text.urls[i];
    }
    activeClusters[activeCount]=1;
    activeStations[activeCount++]=station;
    activeInView=activeCount;
    return true;
}
bool explore(float longitude,float latitude,DirectoryPage page){
    if(page==DirectoryPage::Previous&&!priorCount)return false;
    if(!network::ensureClockSynced(10000))return false;
    const bool continuing=page!=DirectoryPage::First&&lastCountry[0];
    const char* country=continuing?lastCountry:directoryCountry(longitude,latitude);
    if(!country)return false;
    const unsigned offset=page==DirectoryPage::Previous?priorOffsets[priorCount-1]:continuing?nextOffset:0;
    unsigned consumed=0;
    const char* mirrors[]={"de1.api.radio-browser.info","nl1.api.radio-browser.info"};
    for(auto host:mirrors){
        char url[300];snprintf(url,sizeof(url),"https://%s/json/stations/search?countrycode=%s&hidebroken=true&bitrateMax=128&limit=24&offset=%u&order=clickcount&reverse=true",host,country,offset);
        esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=5000;cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
        auto client=esp_http_client_init(&cfg);if(!client)continue;
        esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.4");
        unsigned n=0,raw=0;
        if(esp_http_client_open(client,0)==ESP_OK&&esp_http_client_fetch_headers(client)>=0&&esp_http_client_get_status_code(client)==200){
            DynamicJsonDocument doc(18000);
            StaticJsonDocument<768> filter;auto f=filter[0];
            for(auto key:{"stationuuid","name","countrycode","codec","lastcheckok","hls","bitrate","url_resolved","url","geo_lat","geo_long","tags"})f[key]=true;
            radio::BoundedHttpStream stream(client);
            auto error=deserializeJson(doc,stream,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(8));
            if(!error&&doc.is<JsonArray>())for(auto item:doc.as<JsonArray>()){
                if(n>=favorites::capacity)break;
                ++raw;
                unsigned br=item["bitrate"]|0u;
                const char* codec=item["codec"]|"";
                const char* id=item["stationuuid"]|"";
                if((strcmp(codec,"MP3")&&strcmp(codec,"AAC")&&strcmp(codec,"AAC+"))||(item["lastcheckok"]|0)!=1||(item["hls"]|0)||br<32||br>192||!favorites::validId(id))continue;
                bool duplicate=false;
                for(unsigned i=0;i<n;++i)if(favorites::sameId(activeStations[i].id,id))duplicate=true;
                if(duplicate)continue;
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
                strcpy(text.id,id);
                size_t length=strnlen(name,sizeof(text.name)-1);
                while(length&&((unsigned char)name[length]&0xc0)==0x80)--length;
                memcpy(text.name,name,length);text.name[length]=0;
                strcpy(text.country,strlen(code)==2?code:"??");
                unsigned used=0;
                for(const unsigned char* p=(const unsigned char*)name;*p&&used<sizeof(text.label)-1;p++)
                    if(*p>=32&&*p<127)text.label[used++]=(*p>='a'&&*p<='z')?*p-32:*p;
                text.label[used]=0;
                if(!used)snprintf(text.label,sizeof(text.label),"%s RADIO",country);
                candidate.id=text.id;candidate.name=text.name;candidate.displayName=text.label;
                copyTag(text.genre,item["tags"]|"");
                candidate.country=text.country;candidate.genre=text.genre;candidate.bitrate=br;
                candidate.hasGeo=!item["geo_long"].isNull()&&!item["geo_lat"].isNull();
                candidate.lon=item["geo_long"]|0.f;candidate.lat=item["geo_lat"]|0.f;
                candidate.hasGeo=candidate.hasGeo&&favorites::validGeo(candidate.lon,candidate.lat);
                activeClusters[n]=1;
                activeStations[n++]=candidate;
            }
        }
        esp_http_client_close(client);esp_http_client_cleanup(client);
        if(raw>consumed)consumed=raw;
        if(n){
            if(!continuing){strcpy(lastCountry,country);priorCount=0;}
            else if(page==DirectoryPage::Previous)--priorCount;
            else {
                if(priorCount==sizeof(priorOffsets)/sizeof(*priorOffsets)){
                    memmove(priorOffsets,priorOffsets+1,sizeof(priorOffsets)-sizeof(*priorOffsets));
                    --priorCount;
                }
                priorOffsets[priorCount++]=currentOffset;
            }
            activeCount=n;activeInView=n;currentOffset=offset;nextOffset=offset+raw;
            return true;
        }
    }
    if(continuing&&page==DirectoryPage::Next)nextOffset=offset+consumed;
    return false; // Keep the prior page, including when the next page is empty.
}

namespace {
bool loadCompactRelayCatalog(const char* url,unsigned& totalOut) {
    totalOut=0;
    esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=2500;
    cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
    auto client=esp_http_client_init(&cfg);if(!client)return false;
    esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.21");
    unsigned n=0,inView=0;
    if(esp_http_client_open(client,0)==ESP_OK&&esp_http_client_fetch_headers(client)>=0&&esp_http_client_get_status_code(client)==200){
        DynamicJsonDocument doc(18432);
        radio::BoundedHttpStream stream(client);
        auto err=deserializeJson(doc,stream,DeserializationOption::NestingLimit(6));
        if(!err&&doc.is<JsonObject>()&&doc["stations"].is<JsonArray>()){
            totalOut=doc["total"]|0u;
            inView=doc["inView"]|totalOut;
            for(auto item:doc["stations"].as<JsonArray>()){
                if(n>=favorites::capacity)break;
                const char* id=item["id"]|"";
                if(!favorites::validId(id))continue;
                unsigned br=item["br"]|128u;
                if(br<32||br>320)br=128;
                auto& text=activeText[n];
                Station candidate={};
                if(item["u"].is<JsonArray>()){
                    for(auto u:item["u"].as<JsonArray>()){
                        if(candidate.routeCount>=2)break;
                        const char* route=u|"";
                        if(!radio::validStreamUrl(route))continue;
                        if(candidate.routeCount&&!strcmp(route,text.urls[0]))continue;
                        strcpy(text.urls[candidate.routeCount],route);
                        candidate.urls[candidate.routeCount]=text.urls[candidate.routeCount];
                        candidate.routeCount++;
                    }
                }
                if(!candidate.routeCount)continue;
                strcpy(text.id,id);
                const char* name=item["n"]|"RADIO";
                size_t nlen=strnlen(name,sizeof(text.name)-1);
                memcpy(text.name,name,nlen);text.name[nlen]=0;
                unsigned used=0;
                for(const unsigned char* p=(const unsigned char*)name;*p&&used<sizeof(text.label)-1;p++)
                    if(*p>=32&&*p<127)text.label[used++]=(*p>='a'&&*p<='z')?*p-32:*p;
                text.label[used]=0;
                if(!used)strcpy(text.label,"RADIO");
                const char* cc=item["cc"]|"??";
                strcpy(text.country,strlen(cc)==2?cc:"??");
                copyTag(text.genre,item["g"]|"RADIO");
                candidate.id=text.id;candidate.name=text.name;candidate.displayName=text.label;
                candidate.country=text.country;candidate.genre=text.genre;candidate.bitrate=br;
                candidate.lon=item["lo"]|0.f;candidate.lat=item["la"]|0.f;
                candidate.hasGeo=(item["geo"]|0)!=0&&favorites::validGeo(candidate.lon,candidate.lat);
                unsigned cl=item["c"]|1u;
                if(cl>65535u)cl=65535u;
                activeClusters[n]=static_cast<uint16_t>(cl?cl:1u);
                activeStations[n++]=candidate;
            }
        }
    }
    esp_http_client_close(client);esp_http_client_cleanup(client);
    if(n){activeCount=n;activeInView=inView;return true;}
    return false;
}
unsigned relayRegionOffset=0;
float relayRegionLon=0,relayRegionLat=0;
int relayRegionZoom=1;
}

bool exploreRelay(const char* relayBase,float longitude,float latitude,int zoom,DirectoryPage page) {
    if(!relayBase||!*relayBase)return false;
    if(page==DirectoryPage::Previous){
        if(relayRegionOffset<24)return false;
        relayRegionOffset-=24;
    } else if(page==DirectoryPage::Next){
        relayRegionOffset+=24;
    } else {
        relayRegionOffset=0;relayRegionLon=longitude;relayRegionLat=latitude;
        relayRegionZoom=zoom<0?0:zoom>7?7:zoom;
    }
    size_t blen=strlen(relayBase);
    while(blen>0&&relayBase[blen-1]=='/')blen--;
    char url[256];
    snprintf(url,sizeof(url),"%.*s/api/device/region?lon=%.3f&lat=%.3f&zoom=%d&offset=%u&limit=24",
             int(blen),relayBase,relayRegionLon,relayRegionLat,relayRegionZoom,relayRegionOffset);
    unsigned total=0;
    if(loadCompactRelayCatalog(url,total))return true;
    if(page==DirectoryPage::Next&&relayRegionOffset>=24)relayRegionOffset-=24;
    return false;
}

bool searchRelay(const char* relayBase,const char* query,unsigned offset,unsigned& totalOut) {
    totalOut=0;
    if(!relayBase||!*relayBase)return false;
    size_t blen=strlen(relayBase);
    while(blen>0&&relayBase[blen-1]=='/')blen--;
    char encoded[180]={};size_t pos=0;
    static const char hex[]="0123456789ABCDEF";
    for(const unsigned char* p=(const unsigned char*)(query?query:"");*p&&pos+4<sizeof(encoded);p++){
        unsigned char c=*p;
        if((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'){
            encoded[pos++]=char(c);
        } else {
            encoded[pos++]='%';encoded[pos++]=hex[c>>4];encoded[pos++]=hex[c&15];
        }
    }
    encoded[pos]=0;
    char url[320];
    snprintf(url,sizeof(url),"%.*s/api/device/search?q=%s&offset=%u",int(blen),relayBase,encoded,offset);
    return loadCompactRelayCatalog(url,totalOut);
}

bool randomRelay(const char* relayBase,float& lonOut,float& latOut) {
    if(!relayBase||!*relayBase)return false;
    size_t blen=strlen(relayBase);
    while(blen>0&&relayBase[blen-1]=='/')blen--;
    char url[240];
    snprintf(url,sizeof(url),"%.*s/api/device/random",int(blen),relayBase);
    esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=2500;
    cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
    auto client=esp_http_client_init(&cfg);if(!client)return false;
    esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.22");
    bool ok=false;
    if(esp_http_client_open(client,0)==ESP_OK&&esp_http_client_fetch_headers(client)>=0&&esp_http_client_get_status_code(client)==200){
        DynamicJsonDocument doc(2048);
        radio::BoundedHttpStream stream(client);
        auto err=deserializeJson(doc,stream,DeserializationOption::NestingLimit(6));
        if(!err&&doc.is<JsonObject>()&&doc["station"].is<JsonObject>()){
            auto item=doc["station"];
            const char* id=item["id"]|"";
            if(favorites::validId(id)){
                auto& text=activeText[0];
                Station candidate={};
                if(item["u"].is<JsonArray>()){
                    for(auto u:item["u"].as<JsonArray>()){
                        if(candidate.routeCount>=2)break;
                        const char* route=u|"";
                        if(!radio::validStreamUrl(route))continue;
                        if(candidate.routeCount&&!strcmp(route,text.urls[0]))continue;
                        strcpy(text.urls[candidate.routeCount],route);
                        candidate.urls[candidate.routeCount]=text.urls[candidate.routeCount];
                        candidate.routeCount++;
                    }
                }
                if(candidate.routeCount){
                    strcpy(text.id,id);
                    const char* name=item["n"]|"RADIO";
                    size_t nlen=strnlen(name,sizeof(text.name)-1);
                    memcpy(text.name,name,nlen);text.name[nlen]=0;
                    unsigned used=0;
                    for(const unsigned char* p=(const unsigned char*)name;*p&&used<sizeof(text.label)-1;p++)
                        if(*p>=32&&*p<127)text.label[used++]=(*p>='a'&&*p<='z')?*p-32:*p;
                    text.label[used]=0;
                    if(!used)strcpy(text.label,"RADIO");
                    const char* cc=item["cc"]|"??";
                    strcpy(text.country,strlen(cc)==2?cc:"??");
                    copyTag(text.genre,item["g"]|"RADIO");
                    unsigned br=item["br"]|128u;
                    if(br<32||br>320)br=128;
                    candidate.id=text.id;candidate.name=text.name;candidate.displayName=text.label;
                    candidate.country=text.country;candidate.genre=text.genre;candidate.bitrate=br;
                    candidate.lon=item["lo"]|0.f;candidate.lat=item["la"]|0.f;
                    candidate.hasGeo=(item["geo"]|0)!=0&&favorites::validGeo(candidate.lon,candidate.lat);
                    activeClusters[0]=1;
                    activeStations[0]=candidate;
                    activeCount=1;activeInView=1;
                    lonOut=candidate.lon;latOut=candidate.lat;
                    ok=true;
                }
            }
        }
    }
    esp_http_client_close(client);esp_http_client_cleanup(client);
    return ok;
}
}
