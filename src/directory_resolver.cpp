#include "directory_resolver.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_http_client.h>
#include <atomic>
#include <new>
#include "http_client_read.h"
#include "station_catalog.h"
#include "audio_service.h"
#include "favorites_store.h"
#include <inttypes.h>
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
namespace {
struct StagedCatalog {
    StationText text[favorites::capacity];
    uint16_t clusters[favorites::capacity]={};
    float lon[favorites::capacity]={};
    float lat[favorites::capacity]={};
    bool hasGeo[favorites::capacity]={};
    unsigned bitrate[favorites::capacity]={};
    unsigned routeCount[favorites::capacity]={};
    unsigned count=0;
    unsigned inView=0;
    unsigned total=0;
    float reqLon=0,reqLat=0;
    int reqZoom=1;
    unsigned reqOffset=0;
    unsigned rawCount=0;
    char country[3]={};
};

bool fetchPublicDirectory(const char* country,unsigned offset,StagedCatalog& out,network::CancelCheck cancelled) {
    if(!network::ensureClockSynced(10000,cancelled))return false;
    const char* mirrors[]={"de1.api.radio-browser.info","nl1.api.radio-browser.info"};
    for(auto host:mirrors){
        if(cancelled())return false;
        char url[300];snprintf(url,sizeof(url),"https://%s/json/stations/search?countrycode=%s&hidebroken=true&bitrateMax=128&limit=24&offset=%u&order=clickcount&reverse=true",host,country,offset);
        esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=5000;cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
        auto client=esp_http_client_init(&cfg);if(!client)continue;
        esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.4");
        unsigned n=0,raw=0;
        if(esp_http_client_open(client,0)==ESP_OK&&esp_http_client_fetch_headers(client)>=0&&esp_http_client_get_status_code(client)==200){
            DynamicJsonDocument doc(18000);
            StaticJsonDocument<768> filter;auto f=filter[0];
            for(auto key:{"stationuuid","name","countrycode","codec","lastcheckok","hls","bitrate","url_resolved","url","geo_lat","geo_long","tags"})f[key]=true;
            radio::BoundedHttpStream stream(client,cancelled);
            auto error=deserializeJson(doc,stream,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(8));
            if(!cancelled()&&!error&&doc.is<JsonArray>())for(auto item:doc.as<JsonArray>()){
                if(n>=favorites::capacity)break;
                ++raw;
                unsigned br=item["bitrate"]|0u;
                const char* codec=item["codec"]|"";
                const char* id=item["stationuuid"]|"";
                if((strcmp(codec,"MP3")&&strcmp(codec,"AAC")&&strcmp(codec,"AAC+"))||(item["lastcheckok"]|0)!=1||(item["hls"]|0)||br<32||br>192||!favorites::validId(id))continue;
                bool duplicate=false;
                for(unsigned i=0;i<n;++i)if(favorites::sameId(out.text[i].id,id))duplicate=true;
                if(duplicate)continue;
                const char* urls[]={item["url_resolved"]|"",item["url"]|""};
                const char* name=item["name"]|"RADIO";
                const char* code=item["countrycode"]|"??";
                Station candidate={};
                auto& text=out.text[n];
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
                out.clusters[n]=1;
                out.bitrate[n]=candidate.bitrate;out.routeCount[n]=candidate.routeCount;
                out.lon[n]=candidate.lon;out.lat[n]=candidate.lat;out.hasGeo[n]=candidate.hasGeo;
                ++n;
            }
        }
        esp_http_client_close(client);esp_http_client_cleanup(client);
        if(raw>out.rawCount)out.rawCount=raw;
        if(n){
            strlcpy(out.country,country,sizeof(out.country));
            out.count=n;out.total=n;out.inView=n;out.reqOffset=offset;out.rawCount=raw;
            return true;
        }
    }
    return false;
}

bool fetchCompactRelayToStaged(const char* url,StagedCatalog& out,network::CancelCheck cancelled,bool random=false) {
    out.count=0;out.inView=0;out.total=0;
    if(cancelled&&cancelled())return false;
    esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=1800;
    cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
    auto client=esp_http_client_init(&cfg);if(!client)return false;
    esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.24");
    unsigned n=0;
    if(!(cancelled&&cancelled())&&esp_http_client_open(client,0)==ESP_OK&&
       !(cancelled&&cancelled())&&esp_http_client_fetch_headers(client)>=0&&
       !(cancelled&&cancelled())&&esp_http_client_get_status_code(client)==200){
        DynamicJsonDocument doc(random?3072:18432);
        radio::BoundedHttpStream stream(client,cancelled);
        auto err=deserializeJson(doc,stream,DeserializationOption::NestingLimit(6));
        if(!(cancelled&&cancelled())&&!err&&doc.is<JsonObject>()){
            out.total=doc["total"]|0u;
            out.inView=doc["inView"]|out.total;
            auto add=[&](JsonVariant item){
                if(n>=favorites::capacity)return;
                const char* id=item["id"]|"";
                if(!favorites::validId(id))return;
                unsigned br=item["br"]|128u;
                if(br<32||br>320)br=128;
                auto& text=out.text[n];
                unsigned rc=0;
                if(item["u"].is<JsonArray>()){
                    for(auto u:item["u"].as<JsonArray>()){
                        if(rc>=2)break;
                        const char* route=u|"";
                        if(!radio::validStreamUrl(route))continue;
                        if(rc&&!strcmp(route,text.urls[0]))continue;
                        strcpy(text.urls[rc],route);
                        rc++;
                    }
                }
                if(!rc)return;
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
                out.bitrate[n]=br;
                out.routeCount[n]=rc;
                out.lon[n]=item["lo"]|0.f;
                out.lat[n]=item["la"]|0.f;
                out.hasGeo[n]=(item["geo"]|0)!=0&&favorites::validGeo(out.lon[n],out.lat[n]);
                unsigned cl=item["c"]|1u;
                if(cl>65535u)cl=65535u;
                out.clusters[n]=static_cast<uint16_t>(cl?cl:1u);
                n++;
            };
            if(random){
                add(doc["station"]);
                out.total=out.inView=n;
            } else {
                for(auto item:doc["stations"].as<JsonArray>())add(item);
            }
        }
    }
    esp_http_client_close(client);esp_http_client_cleanup(client);
    out.count=n;
    return n>0;
}

void commitStagedCatalog(const StagedCatalog& staged) {
    for(unsigned i=0;i<staged.count;++i){
        activeText[i]=staged.text[i];
        auto& text=activeText[i];
        Station s={};
        s.id=text.id;
        s.name=text.name;
        s.displayName=text.label;
        s.country=text.country;
        s.genre=text.genre;
        s.lon=staged.lon[i];
        s.lat=staged.lat[i];
        s.hasGeo=staged.hasGeo[i];
        s.bitrate=staged.bitrate[i];
        s.routeCount=staged.routeCount[i];
        for(unsigned r=0;r<s.routeCount;++r)s.urls[r]=text.urls[r];
        activeStations[i]=s;
        activeClusters[i]=staged.clusters[i];
    }
    activeCount=staged.count;
    activeInView=staged.inView;
}

unsigned relayRegionOffset=0;
float relayRegionLon=0,relayRegionLat=0;
int relayRegionZoom=1;

// Background non-blocking viewport explorer so slow/offline relays never freeze input.
SemaphoreHandle_t asyncMutex=nullptr;
TaskHandle_t asyncTaskHandle=nullptr;
std::atomic<uint32_t> asyncLatestGen{0};
std::atomic<uint32_t> asyncActiveGen{0};
std::atomic<bool> asyncReadyFlag{false};
std::atomic<bool> asyncBusyFlag{false};

bool isAsyncExploreCancelled() {
    return asyncLatestGen.load(std::memory_order_relaxed)!=asyncActiveGen.load(std::memory_order_relaxed);
}

enum class DirectoryRequest {RelayRegion,PublicRegion,Search,Random};
bool asyncReqPending=false;
DirectoryRequest asyncReqKind=DirectoryRequest::RelayRegion;
char asyncReqQuery[40]="",asyncReqCountry[3]="";
unsigned asyncReqOffset=0;

char asyncReqBase[192]="";
float asyncReqLon=0,asyncReqLat=0;
int asyncReqZoom=1;
DirectoryPage asyncReqPage=DirectoryPage::First;
uint32_t asyncReqGen=0;

StagedCatalog* asyncReadyCat=nullptr;
uint32_t asyncReadyGen=0;
bool asyncReadyOk=false;
DirectoryRequest asyncReadyKind=DirectoryRequest::RelayRegion;
DirectoryPage asyncReadyPage=DirectoryPage::First;

catalog::RemoteState remoteState{};
catalog::RemoteCommand remotePending{};
char remoteTitle[96]={};
char remoteBase[192]={};
bool remoteEnabled=false;
uint32_t remoteRevision=0;
std::atomic<bool> remoteExploreQueued{false};

bool remoteHttp(const char* url,char* response,size_t responseCap,const char* payload=nullptr) {
    esp_http_client_config_t cfg={};
    cfg.url=url;cfg.timeout_ms=1100;cfg.disable_auto_redirect=true;
    cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=512;cfg.buffer_size_tx=512;
    cfg.method=payload?HTTP_METHOD_POST:HTTP_METHOD_GET;
    auto client=esp_http_client_init(&cfg);
    if(!client)return false;
    const int len=payload?int(strlen(payload)):0;
    if(payload)esp_http_client_set_header(client,"Content-Type","application/json");
    bool ok=false;
    if(esp_http_client_open(client,len)==ESP_OK&&
       (!payload||esp_http_client_write(client,payload,len)==len)){
        const int status=esp_http_client_fetch_headers(client);
        if(status>=0&&esp_http_client_get_status_code(client)==200){
            ok=true;
            if(response&&responseCap>1){
                const int maxRead=int(responseCap-1);
                const int n=esp_http_client_read_response(client,response,maxRead);
                ok=n>0&&n<=maxRead&&esp_http_client_is_complete_data_received(client);
                if(ok)response[n]=0;
            }
        }
    }
    esp_http_client_cleanup(client);
    return ok;
}

catalog::RemoteCommand decodeRemote(JsonVariantConst cmd) {
    using Action=catalog::RemoteAction;
    catalog::RemoteCommand out{};
    const char* name=cmd["cmd"]|"";
    auto value=cmd["value"];
    if(!strcmp(name,"tune")){
        const char* url=cmd["url"]|"";
        if(!radio::validStreamUrl(url))return out;
        out.action=Action::Tune;
        strlcpy(out.url,url,sizeof(out.url));
        strlcpy(out.name,cmd["name"]|"RADIO",sizeof(out.name));
        strlcpy(out.country,cmd["country"]|"",sizeof(out.country));
        out.value=cmd["bitrate"]|128;
    } else if(!strcmp(name,"stop"))out.action=Action::Stop;
    else if(!strcmp(name,"random"))out.action=Action::Random;
    else if(!strcmp(name,"volume")&&value.is<int>()){
        out.action=Action::Volume;out.value=value.as<int>();
    } else if(!strcmp(name,"sleep")&&value.is<int>()){
        out.action=Action::Sleep;out.value=value.as<int>();
    } else if(!strcmp(name,"eq")){
        const char* preset=value|"";
        if(!strcmp(preset,"FLAT"))out.value=0;
        else if(!strcmp(preset,"VOICE"))out.value=1;
        else if(!strcmp(preset,"WARM"))out.value=2;
        else return out;
        out.action=Action::Eq;
    } else if(!strcmp(name,"theme")&&value.is<int>()&&value.as<int>()>=0&&value.as<int>()<4){
        out.action=Action::Theme;out.value=value.as<int>();
    } else if(value.is<int>()&&value.as<int>()>=1&&value.as<int>()<=9&&
              (!strcmp(name,"presetSave")||!strcmp(name,"presetRecall")||!strcmp(name,"presetClear"))){
        if(!strcmp(name,"presetSave"))out.action=Action::PresetSave;
        else if(!strcmp(name,"presetRecall"))out.action=Action::PresetRecall;
        else out.action=Action::PresetClear;
        out.value=value.as<int>()-1;
    } else if(!strcmp(name,"mute")||!strcmp(name,"rec")){
        out.action=!strcmp(name,"mute")?Action::Mute:Action::Record;
        out.value=value.is<bool>()?int(value.as<bool>()):-1;
    }
    return out;
}

// Worker-exclusive scratch buffers kept off the FreeRTOS task stack to avoid
// stack overflow during concurrent esp_http_client + lwIP + ArduinoJson calls.
struct RemoteScratch {
    catalog::RemoteState snapshot{};
    char base[sizeof(remoteBase)]={};
    char url[256]={};
    char ioBuf[1280]={};
    StaticJsonDocument<768> doc;
};
RemoteScratch remoteScratch;

void serviceRemote() {
    static uint64_t lastSeq=0;
    static uint32_t lastPoll=0,lastPost=0,sentRevision=0,pollInterval=3500;
    static char lastBase[sizeof(remoteBase)]={};
    static bool wasEnabled=false,catchUp=false;
    uint32_t revision=0;
    bool pending=false;
    remoteScratch.base[0]=0;
    xSemaphoreTake(asyncMutex,portMAX_DELAY);
    if(remoteEnabled){
        strlcpy(remoteScratch.base,remoteBase,sizeof(remoteScratch.base));
        revision=remoteRevision;
        remoteScratch.snapshot=remoteState;
        pending=remotePending.action!=catalog::RemoteAction::None;
    }
    xSemaphoreGive(asyncMutex);
    if(!remoteScratch.base[0]){wasEnabled=false;return;}
    const uint32_t now=millis();
    if(!wasEnabled||strcmp(lastBase,remoteScratch.base)){
        if(strcmp(lastBase,remoteScratch.base)){
            strlcpy(lastBase,remoteScratch.base,sizeof(lastBase));
            lastSeq=0;catchUp=false;
        }
        lastPoll=now-3500;lastPost=now-3500;sentRevision=0;pollInterval=3500;wasEnabled=true;
    }
    size_t len=strlen(remoteScratch.base);
    while(len&&remoteScratch.base[len-1]=='/')--len;
    if(!pending&&!remoteExploreQueued.load()&&now-lastPoll>=pollInterval){
        lastPoll=now;
        snprintf(remoteScratch.url,sizeof(remoteScratch.url),"%.*s/api/device/poll?since=%" PRIu64,
                 int(len),remoteScratch.base,catchUp?uint64_t{0}:lastSeq);
        if(remoteHttp(remoteScratch.url,remoteScratch.ioBuf,512)){
            pollInterval=3500;
            remoteScratch.doc.clear();
            if(!deserializeJson(remoteScratch.doc,remoteScratch.ioBuf,DeserializationOption::NestingLimit(5))&&
               remoteScratch.doc["seq"].is<uint64_t>()){
                const uint64_t seq=remoteScratch.doc["seq"].as<uint64_t>();
                const bool restarted=seq<lastSeq&&!catchUp;
                if(restarted)sentRevision=0;
                const auto event=(seq!=lastSeq||catchUp)?decodeRemote(remoteScratch.doc["cmd"]):catalog::RemoteCommand{};
                catchUp=restarted&&seq!=0&&event.action==catalog::RemoteAction::None;
                lastSeq=seq;
                xSemaphoreTake(asyncMutex,portMAX_DELAY);
                if(remoteEnabled&&!strcmp(remoteScratch.base,remoteBase)){
                    strlcpy(remoteTitle,remoteScratch.doc["title"]|"",sizeof(remoteTitle));
                    remotePending=event;
                }
                xSemaphoreGive(asyncMutex);
            }
        } else {
            pollInterval=8000;
        }
        // Give a newly queued directory request and any returned command priority.
        return;
    }
    if(revision&&(revision!=sentRevision||now-lastPost>=30000)&&now-lastPost>=500&&!remoteExploreQueued.load()){
        lastPost=now;
        remoteScratch.doc.clear();
        const auto& snap=remoteScratch.snapshot;
        remoteScratch.doc["playing"]=snap.playing;
        remoteScratch.doc["station"]=static_cast<const char*>(snap.station);
        remoteScratch.doc["url"]=static_cast<const char*>(snap.url);
        remoteScratch.doc["vol"]=snap.vol;
        remoteScratch.doc["muted"]=snap.muted;
        remoteScratch.doc["eq"]=snap.eq;
        remoteScratch.doc["sleepMin"]=snap.sleepMin;
        remoteScratch.doc["rec"]=snap.rec;
        remoteScratch.doc["theme"]=snap.theme;
        remoteScratch.doc["buffered"]=snap.buffered;
        remoteScratch.doc["capacity"]=snap.capacity;
        remoteScratch.doc["underruns"]=snap.underruns;
        remoteScratch.doc["reconnects"]=snap.reconnects;
        auto presets=remoteScratch.doc.createNestedArray("presets");
        for(const auto& slot:snap.presets){
            if(*slot)presets.add(static_cast<const char*>(slot));
            else presets.add(nullptr);
        }
        const size_t n=serializeJson(remoteScratch.doc,remoteScratch.ioBuf,sizeof(remoteScratch.ioBuf));
        snprintf(remoteScratch.url,sizeof(remoteScratch.url),"%.*s/api/device/state",int(len),remoteScratch.base);
        if(!remoteScratch.doc.overflowed()&&n<sizeof(remoteScratch.ioBuf)&&remoteHttp(remoteScratch.url,nullptr,0,remoteScratch.ioBuf))sentRevision=revision;
    }
}

void searchUrl(char* url,size_t cap,const char* base,int len,const char* query,unsigned offset) {
    char encoded[3*39+1]={};
    size_t pos=0;
    static constexpr char hex[]="0123456789ABCDEF";
    for(const unsigned char* p=reinterpret_cast<const unsigned char*>(query);*p;++p){
        const unsigned char c=*p;
        if(isalnum(c)||c=='-'||c=='_'||c=='.')encoded[pos++]=char(c);
        else {encoded[pos++]='%';encoded[pos++]=hex[c>>4];encoded[pos++]=hex[c&15];}
    }
    snprintf(url,cap,"%.*s/api/device/search?q=%s&offset=%u",len,base,encoded,offset);
}

void exploreRelayWorker(void*) {
    for(;;){
        ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(100));
        char base[192]="",query[40]="",country[3]="";
        unsigned offset=0;
        DirectoryRequest kind=DirectoryRequest::RelayRegion;
        float lon=0,lat=0;
        int zoom=1;
        DirectoryPage page=DirectoryPage::First;
        uint32_t gen=0;
        unsigned baseOff=0;
        float prevLon=0,prevLat=0;
        int prevZoom=1;
        bool haveReq=false;
        if(xSemaphoreTake(asyncMutex,pdMS_TO_TICKS(50))==pdTRUE){
            if(asyncReqPending){
                strlcpy(base,asyncReqBase,sizeof(base));
                strlcpy(query,asyncReqQuery,sizeof(query));
                kind=asyncReqKind;offset=asyncReqOffset;
                lon=asyncReqLon;lat=asyncReqLat;zoom=asyncReqZoom;
                page=asyncReqPage;gen=asyncReqGen;
                baseOff=relayRegionOffset;prevLon=relayRegionLon;prevLat=relayRegionLat;prevZoom=relayRegionZoom;
                strlcpy(country,asyncReqCountry,sizeof(country));
                asyncReqPending=false;
                remoteExploreQueued=false;
                haveReq=true;
            }
            xSemaphoreGive(asyncMutex);
        }
        if(!haveReq){serviceRemote();continue;}
        asyncBusyFlag.store(true,std::memory_order_release);

        unsigned off=0;
        float qLon=lon,qLat=lat;
        int qZoom=zoom<0?0:zoom>7?7:zoom;
        bool validPage=true;
        if(kind==DirectoryRequest::RelayRegion&&page==DirectoryPage::Previous){
            if(baseOff<24)validPage=false;
            else{off=baseOff-24;qLon=prevLon;qLat=prevLat;qZoom=prevZoom;}
        } else if(kind==DirectoryRequest::RelayRegion&&page==DirectoryPage::Next){
            off=baseOff+24;qLon=prevLon;qLat=prevLat;qZoom=prevZoom;
        }

        StagedCatalog* staged=nullptr;
        bool ok=false;
        asyncActiveGen.store(gen,std::memory_order_relaxed);
        if(validPage&&(base[0]||country[0])){
            staged=new (std::nothrow) StagedCatalog();
            if(staged){
                if(kind==DirectoryRequest::PublicRegion){
                    ok=fetchPublicDirectory(country,offset,*staged,isAsyncExploreCancelled);
                } else {
                    size_t blen=strlen(base);
                    while(blen&&base[blen-1]=='/')--blen;
                    char url[384];
                    if(kind==DirectoryRequest::Search)searchUrl(url,sizeof(url),base,int(blen),query,offset);
                    else if(kind==DirectoryRequest::Random)snprintf(url,sizeof(url),"%.*s/api/device/random",int(blen),base);
                    else snprintf(url,sizeof(url),"%.*s/api/device/region?lon=%.3f&lat=%.3f&zoom=%d&offset=%u&limit=24",
                                  int(blen),base,qLon,qLat,qZoom,off);
                    ok=fetchCompactRelayToStaged(url,*staged,isAsyncExploreCancelled,kind==DirectoryRequest::Random);
                    staged->reqLon=qLon;staged->reqLat=qLat;staged->reqZoom=qZoom;staged->reqOffset=off;
                }
            }
        }

        if(xSemaphoreTake(asyncMutex,portMAX_DELAY)==pdTRUE){
            if(asyncLatestGen.load(std::memory_order_relaxed)==gen){
                if(asyncReadyCat){delete asyncReadyCat;asyncReadyCat=nullptr;}
                if(ok&&staged){
                    asyncReadyCat=staged;staged=nullptr;
                    asyncReadyOk=true;
                } else {
                    asyncReadyOk=false;
                }
                asyncReadyGen=gen;asyncReadyKind=kind;asyncReadyPage=page;
                asyncReadyFlag.store(true,std::memory_order_release);
            }
            if(!asyncReqPending)asyncBusyFlag.store(false,std::memory_order_release);
            xSemaphoreGive(asyncMutex);
        }
        if(staged)delete staged;
    }
}

bool ensureAsyncExplorer() {
    if(!asyncMutex)asyncMutex=xSemaphoreCreateMutex();
    if(!asyncMutex)return false;
    if(!asyncTaskHandle){
        if(xTaskCreatePinnedToCore(exploreRelayWorker,"roamer-dir",8192,nullptr,1,&asyncTaskHandle,0)!=pdPASS){
            asyncTaskHandle=nullptr;
            return false;
        }
    }
    return true;
}
}

static uint32_t startDirectoryRequest(DirectoryRequest kind,const char* relayBase,float longitude,float latitude,
                                      int zoom,DirectoryPage page,const char* query="",unsigned offset=0) {
    if((kind!=DirectoryRequest::PublicRegion&&(!relayBase||!*relayBase))||!ensureAsyncExplorer())return 0;
    const char* country="";
    if(kind==DirectoryRequest::PublicRegion){
        const bool continuing=page!=DirectoryPage::First&&lastCountry[0];
        country=continuing?lastCountry:directoryCountry(longitude,latitude);
        if(!country||!*country||(page==DirectoryPage::Previous&&!priorCount))return 0;
        offset=page==DirectoryPage::Previous?priorOffsets[priorCount-1]:continuing?nextOffset:0;
    }
    uint32_t gen=asyncLatestGen.fetch_add(1,std::memory_order_acq_rel)+1;
    if(gen==0)gen=asyncLatestGen.fetch_add(1,std::memory_order_acq_rel)+1;
    if(xSemaphoreTake(asyncMutex,pdMS_TO_TICKS(50))==pdTRUE){
        if(asyncReadyCat){delete asyncReadyCat;asyncReadyCat=nullptr;}
        asyncReadyFlag.store(false,std::memory_order_release);
        strlcpy(asyncReqBase,relayBase?relayBase:"",sizeof(asyncReqBase));
        strlcpy(asyncReqQuery,query,sizeof(asyncReqQuery));
        strlcpy(asyncReqCountry,country,sizeof(asyncReqCountry));
        asyncReqKind=kind;asyncReqOffset=offset;remoteExploreQueued=true;
        asyncReqLon=longitude;asyncReqLat=latitude;asyncReqZoom=zoom;
        asyncReqPage=page;asyncReqGen=gen;
        asyncReqPending=true;
        asyncBusyFlag.store(true,std::memory_order_release);
        xSemaphoreGive(asyncMutex);
        xTaskNotifyGive(asyncTaskHandle);
        return gen;
    }
    return 0;
}

uint32_t startExploreRelayAsync(const char* base,float lon,float lat,int zoom,DirectoryPage page) {
    return startDirectoryRequest(DirectoryRequest::RelayRegion,base,lon,lat,zoom,page);
}
uint32_t startExploreAsync(float lon,float lat,DirectoryPage page) {
    return startDirectoryRequest(DirectoryRequest::PublicRegion,nullptr,lon,lat,0,page);
}
uint32_t startSearchRelayAsync(const char* base,const char* query,unsigned offset) {
    return startDirectoryRequest(DirectoryRequest::Search,base,0,0,0,DirectoryPage::First,query,offset);
}
uint32_t startRandomRelayAsync(const char* base) {
    return startDirectoryRequest(DirectoryRequest::Random,base,0,0,0,DirectoryPage::First);
}

AsyncExploreStatus pollExploreRelayAsync(uint32_t expectedGeneration,unsigned* total) {
    if(!expectedGeneration||!asyncMutex)return AsyncExploreStatus::Idle;
    if(!asyncReadyFlag.load(std::memory_order_acquire)){
        return (asyncBusyFlag.load(std::memory_order_acquire)&&
                asyncLatestGen.load(std::memory_order_relaxed)==expectedGeneration)
               ?AsyncExploreStatus::Pending:AsyncExploreStatus::Idle;
    }
    StagedCatalog* cat=nullptr;
    uint32_t gen=0;
    bool ok=false;
    DirectoryRequest kind=DirectoryRequest::RelayRegion;
    DirectoryPage page=DirectoryPage::First;
    if(xSemaphoreTake(asyncMutex,0)==pdTRUE){
        if(asyncReadyFlag.load(std::memory_order_relaxed)){
            cat=asyncReadyCat;asyncReadyCat=nullptr;
            gen=asyncReadyGen;ok=asyncReadyOk;kind=asyncReadyKind;page=asyncReadyPage;
            asyncReadyFlag.store(false,std::memory_order_release);
        }
        xSemaphoreGive(asyncMutex);
    } else return AsyncExploreStatus::Pending;
    if(gen!=expectedGeneration){
        if(cat)delete cat;
        return AsyncExploreStatus::Idle;
    }
    if(!ok||!cat){
        if(cat)delete cat;
        return AsyncExploreStatus::Failed;
    }
    commitStagedCatalog(*cat);
    if(kind==DirectoryRequest::RelayRegion){
        relayRegionLon=cat->reqLon;relayRegionLat=cat->reqLat;
        relayRegionZoom=cat->reqZoom;relayRegionOffset=cat->reqOffset;
    } else if(kind==DirectoryRequest::PublicRegion){
        if(page==DirectoryPage::First||!lastCountry[0]){strcpy(lastCountry,cat->country);priorCount=0;}
        else if(page==DirectoryPage::Previous&&priorCount)--priorCount;
        else {
            if(priorCount==sizeof(priorOffsets)/sizeof(*priorOffsets)){
                memmove(priorOffsets,priorOffsets+1,sizeof(priorOffsets)-sizeof(*priorOffsets));
                --priorCount;
            }
            priorOffsets[priorCount++]=currentOffset;
        }
        currentOffset=cat->reqOffset;nextOffset=cat->reqOffset+cat->rawCount;
    }
    if(total)*total=cat->total;
    delete cat;
    return AsyncExploreStatus::Applied;
}

void cancelExploreRelayAsync() {
    asyncLatestGen.fetch_add(1,std::memory_order_acq_rel);
    if(asyncMutex&&xSemaphoreTake(asyncMutex,pdMS_TO_TICKS(20))==pdTRUE){
        asyncReqPending=false;remoteExploreQueued=false;
        if(asyncReadyCat){delete asyncReadyCat;asyncReadyCat=nullptr;}
        asyncReadyFlag.store(false,std::memory_order_release);
        xSemaphoreGive(asyncMutex);
    }
}

void configureRemote(const char* base,bool enabled) {
    if(!asyncTaskHandle&&(!enabled||!ensureAsyncExplorer()))return;
    if(xSemaphoreTake(asyncMutex,0)!=pdTRUE)return;
    const bool changed=remoteEnabled!=enabled||(enabled&&strcmp(base,remoteBase));
    if(changed){
        remoteEnabled=enabled;
        if(enabled)strlcpy(remoteBase,base,sizeof(remoteBase));
        remoteTitle[0]=0;remotePending={};
    }
    xSemaphoreGive(asyncMutex);
    if(changed)xTaskNotifyGive(asyncTaskHandle);
}

bool publishRemoteState(const catalog::RemoteState& snapshot) {
    if(!asyncMutex||xSemaphoreTake(asyncMutex,0)!=pdTRUE)return false;
    remoteState=snapshot;
    ++remoteRevision;
    xSemaphoreGive(asyncMutex);
    xTaskNotifyGive(asyncTaskHandle);
    return true;
}

catalog::RemoteCommand takeRemoteCommand(char* title,size_t cap) {
    catalog::RemoteCommand result{};
    if(asyncMutex&&xSemaphoreTake(asyncMutex,0)==pdTRUE){
        strlcpy(title,remoteTitle,cap);
        result=remotePending;remotePending={};
        xSemaphoreGive(asyncMutex);
    }
    return result;
}
}
