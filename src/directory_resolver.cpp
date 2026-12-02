#include "directory_resolver.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_http_client.h>
#include <atomic>
#include <new>
#include <memory>
#include "preset_slots.h"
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
extern Station activeStations[catalog::MAX_ACTIVE];
extern uint16_t activeClusters[catalog::MAX_ACTIVE];
extern unsigned activeCount;
extern unsigned activeInView;
namespace {
struct StationText {
    char id[37],name[32],country[16],label[28],genre[15],urls[2][168];
};
StationText activeText[catalog::MAX_ACTIVE];
std::unique_ptr<char[]> favoriteRoutes[favorites::capacity][2];

// Worker-exclusive HTTP and JSON scratch stays off the FreeRTOS task stack
// and is shared between explore parsing and remote polling (both on roamer-dir).
struct RemoteScratch {
    std::unique_ptr<preset_slots::Table> presets;
    char base[192]={};
    char url[256]={};
    char ioBuf[1664]={};
    StaticJsonDocument<1536> doc;
};
RemoteScratch remoteScratch;
std::atomic<bool> remotePresetsResync{false};

template<size_t N>
void copyUtf8(char (&dest)[N],const char* source){
    size_t length=strnlen(source,N-1);
    while(length&&(static_cast<unsigned char>(source[length])&0xc0)==0x80)--length;
    memcpy(dest,source,length);
    dest[length]=0;
}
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
void clearFavoriteRoutes(){
    for(auto& row:favoriteRoutes)for(auto& route:row)route.reset();
}
void useSeeds(){activeCount=0;activeInView=0;lastCountry[0]=0;priorCount=0;clearFavoriteRoutes();}
bool addFavorite(const favorites::Record& record){
    if(activeCount>=favorites::capacity||!favorites::validRecord(record))return false;
    for(unsigned i=0;i<activeCount;i++)
        if(favorites::sameId(activeStations[i].id,record.id))return false;
    auto& text=activeText[activeCount];
    strcpy(text.id,record.id);
    copyUtf8(text.name,record.displayName);
    strcpy(text.country,record.country);
    strcpy(text.genre,record.genre);
    Station station={text.id,text.name,text.name,text.country,text.genre,record.lon,
                     record.lat,record.hasGeo!=0,record.bitrate,0,{}};
    auto& longRoutes=favoriteRoutes[activeCount];
    for(unsigned i=0;i<record.routeCount;++i){
        const size_t size=strlen(record.urls[i])+1;
        if(size<=sizeof(text.urls[i])){
            strcpy(text.urls[i],record.urls[i]);
            station.urls[station.routeCount++]=text.urls[i];
        } else {
            // Existing NVS favorites can contain routes longer than the live catalog accepts.
            longRoutes[i].reset(new(std::nothrow) char[size]);
            if(!longRoutes[i])continue;
            memcpy(longRoutes[i].get(),record.urls[i],size);
            station.urls[station.routeCount++]=longRoutes[i].get();
        }
    }
    if(!station.routeCount)return false;
    activeClusters[activeCount]=1;
    activeStations[activeCount++]=station;
    activeInView=activeCount;
    return true;
}
namespace {
struct StagedCatalog {
    StationText text[catalog::MAX_ACTIVE];
    uint16_t clusters[catalog::MAX_ACTIVE]={};
    float lon[catalog::MAX_ACTIVE]={};
    float lat[catalog::MAX_ACTIVE]={};
    bool hasGeo[catalog::MAX_ACTIVE]={};
    unsigned bitrate[catalog::MAX_ACTIVE]={};
    unsigned routeCount[catalog::MAX_ACTIVE]={};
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
                if(n>=catalog::MAX_ACTIVE)break;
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
                    if(!radio::validStreamUrl(route)||strlen(route)>=sizeof(text.urls[0])||(candidate.routeCount&&!strcmp(route,text.urls[0])))continue;
                    char* dest=text.urls[candidate.routeCount];
                    strcpy(dest,route);candidate.urls[candidate.routeCount++]=dest;
                }
                if(!candidate.routeCount)continue;
                // JSON parsing has succeeded. Copy only rows that will be published.
                strcpy(text.id,id);
                copyUtf8(text.name,name);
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

bool parseHeaderUint(const char* buf,const char* key,unsigned& outVal) {
    const char* p=strstr(buf,key);
    if(!p)return false;
    p+=strlen(key);
    while(*p==' '||*p==':'||*p=='\t')++p;
    if(*p<'0'||*p>'9')return false;
    outVal=static_cast<unsigned>(strtoul(p,nullptr,10));
    return true;
}

bool fetchCompactRelayToStaged(const char* url,StagedCatalog& out,network::CancelCheck cancelled,bool random=false) {
    if(cancelled&&cancelled())return false;
    esp_http_client_config_t cfg={};cfg.url=url;cfg.timeout_ms=1800;
    cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.buffer_size=1024;cfg.buffer_size_tx=512;
    auto client=esp_http_client_init(&cfg);if(!client)return false;
    esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.26");
    unsigned n=out.count;
    if(!(cancelled&&cancelled())&&esp_http_client_open(client,0)==ESP_OK&&
       !(cancelled&&cancelled())&&esp_http_client_fetch_headers(client)>=0&&
       !(cancelled&&cancelled())&&esp_http_client_get_status_code(client)==200){
        radio::BoundedHttpStream stream(client,cancelled);
        auto add=[&](JsonVariant item){
            if(n>=catalog::MAX_ACTIVE||!item.is<JsonObject>())return;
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
                    if(!radio::validStreamUrl(route)||strlen(route)>=sizeof(text.urls[0]))continue;
                    if(rc&&!strcmp(route,text.urls[0]))continue;
                    strcpy(text.urls[rc],route);
                    rc++;
                }
            }
            if(!rc)return;
            strcpy(text.id,id);
            const char* name=item["n"]|"RADIO";
            copyUtf8(text.name,name);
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
            remoteScratch.doc.clear();
            auto err=deserializeJson(remoteScratch.doc,stream,DeserializationOption::NestingLimit(6));
            if(!(cancelled&&cancelled())&&!err&&remoteScratch.doc.is<JsonObject>()){
                add(remoteScratch.doc["station"]);
                out.total=out.inView=n;
            }
        } else {
            // Stream-parse one station JSON object at a time (0 bytes heap vs 26 KiB DOM!).
            char header[192]={};
            size_t hlen=0;
            bool inArray=false;
            while(!(cancelled&&cancelled())){
                int ch=stream.read();
                if(ch<0)break;
                if(ch=='['){inArray=true;break;}
                if(hlen+1<sizeof(header))header[hlen++]=static_cast<char>(ch);
            }
            header[hlen]=0;
            unsigned parsedTotal=0,parsedInView=0;
            if(parseHeaderUint(header,"\"total\"",parsedTotal))out.total=parsedTotal;
            if(parseHeaderUint(header,"\"inView\"",parsedInView))out.inView=parsedInView;
            else if(out.total)out.inView=out.total;
            while(inArray&&!(cancelled&&cancelled())){
                int ch=stream.peek();
                while(ch==' '||ch=='\t'||ch=='\r'||ch=='\n'||ch==','){
                    stream.read();
                    ch=stream.peek();
                }
                if(ch<0||ch==']')break;
                remoteScratch.doc.clear();
                auto err=deserializeJson(remoteScratch.doc,stream,DeserializationOption::NestingLimit(5));
                if(err)break;
                out.rawCount++;
                add(remoteScratch.doc.as<JsonVariant>());
            }
        }
    }
    esp_http_client_close(client);esp_http_client_cleanup(client);
    out.count=n;
    return n>0;
}

void commitStagedCatalog(const StagedCatalog& staged) {
    clearFavoriteRoutes();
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

// Static staging buffer avoids ~13 KiB contiguous heap allocation during playback
// (when I2S DMA + lwIP keep largest free heap block around 8–11 KiB).
StagedCatalog stagedCatalog{};
uint32_t asyncReadyGen=0;
bool asyncReadyOk=false;
DirectoryRequest asyncReadyKind=DirectoryRequest::RelayRegion;
DirectoryPage asyncReadyPage=DirectoryPage::First;

catalog::RemoteState remoteState{};
catalog::RemoteCommand remotePending{};
char remoteTitle[96]={};
char remoteBase[192]={};
bool remoteEnabled=false,remoteInteracting=false;
uint32_t remoteRevision=0,remoteSession=0,remoteEndpoint=0;
std::unique_ptr<preset_slots::Table> queuedPresets;
std::atomic<bool> remoteExploreQueued{false};

void buildPresetRow(unsigned index,const preset_slots::Slot& slot) {
    auto& doc=remoteScratch.doc;
    doc.clear();
    doc["slot"]=index+1;
    doc["occupied"]=slot.occupied;
    doc["id"]=slot.id;
    doc["name"]=slot.name;
    doc["country"]=slot.country;
    doc["url"]=slot.url;
    doc["bitrate"]=slot.bitrate;
}

constexpr char presetsPrefix[]="{\"slots\":[";
constexpr char presetsSuffix[]="]}";

size_t measurePresets(const preset_slots::Table& table) {
    size_t length=sizeof(presetsPrefix)-1+sizeof(presetsSuffix)-1+table.capacity-1;
    for(unsigned i=0;i<table.capacity;++i){
        buildPresetRow(i,*table.get(i));
        length+=measureJson(remoteScratch.doc);
    }
    return length;
}

bool writeRemoteBody(esp_http_client_handle_t client,const char* data,size_t length) {
    while(length){
        const int sent=esp_http_client_write(client,data,length);
        if(sent<=0)return false;
        data+=sent;
        length-=sent;
    }
    return true;
}

bool writePresets(esp_http_client_handle_t client,const preset_slots::Table& table) {
    if(!writeRemoteBody(client,presetsPrefix,sizeof(presetsPrefix)-1))return false;
    for(unsigned i=0;i<table.capacity;++i){
        buildPresetRow(i,*table.get(i));
        const size_t length=serializeJson(remoteScratch.doc,remoteScratch.ioBuf,sizeof(remoteScratch.ioBuf));
        if(length>=sizeof(remoteScratch.ioBuf)||remoteScratch.doc.overflowed()||
           (i&&!writeRemoteBody(client,",",1))||!writeRemoteBody(client,remoteScratch.ioBuf,length))return false;
    }
    return writeRemoteBody(client,presetsSuffix,sizeof(presetsSuffix)-1);
}

bool remoteHttp(const char* url,char* response,size_t responseCap,const char* payload=nullptr,
                const preset_slots::Table* presets=nullptr) {
    esp_http_client_config_t cfg={};
    cfg.url=url;cfg.timeout_ms=1800;cfg.disable_auto_redirect=true;
    if(strncmp(url,"https://",8)==0)cfg.crt_bundle_attach=esp_crt_bundle_attach;
    cfg.buffer_size=512;cfg.buffer_size_tx=512;
    const bool post=payload||presets;
    cfg.method=post?HTTP_METHOD_POST:HTTP_METHOD_GET;
    auto client=esp_http_client_init(&cfg);
    if(!client)return false;
    const size_t len=presets?measurePresets(*presets):payload?strlen(payload):0;
    if(post)esp_http_client_set_header(client,"Content-Type","application/json");
    bool ok=false;
    if(esp_http_client_open(client,len)==ESP_OK&&
       (!payload||writeRemoteBody(client,payload,len))&&(!presets||writePresets(client,*presets))){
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

void decodeRemote(JsonVariantConst cmd,catalog::RemoteCommand& out) {
    using Action=catalog::RemoteAction;
    out.action=Action::None;
    const char* name=cmd["cmd"]|"";
    auto value=cmd["value"];
    if(!strcmp(name,"tune")){
        const char* url=cmd["url"]|"";
        if(!radio::validStreamUrl(url))return;
        out.action=Action::Tune;
        strlcpy(out.url,url,sizeof(out.url));
        copyUtf8(out.name,cmd["name"]|"RADIO");
        copyUtf8(out.country,cmd["country"]|"");
        out.bitrate=cmd["bitrate"]|128u;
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
        else return;
        out.action=Action::Eq;
    } else if(!strcmp(name,"theme")&&value.is<int>()&&value.as<int>()>=-1&&value.as<int>()<4){
        out.action=Action::Theme;out.value=value.as<int>();
    } else if(!strcmp(name,"focus")){
        const auto lon=cmd["lon"],lat=cmd["lat"],zoom=cmd["zoom"];
        if(!lon.is<float>()||!lat.is<float>()||!zoom.is<int>())return;
        out.lon=lon.as<float>();out.lat=lat.as<float>();out.zoom=zoom.as<int>();
        if(favorites::validGeo(out.lon,out.lat)&&out.zoom>=0&&out.zoom<=7)out.action=Action::Focus;
    } else if(!strcmp(name,"save_preset")||!strcmp(name,"clear_preset")){
        const auto slot=cmd["slot"];
        if(!slot.is<unsigned>()||slot.as<unsigned>()<1||slot.as<unsigned>()>preset_slots::Table::capacity)return;
        out.value=slot.as<unsigned>()-1;
        if(!strcmp(name,"clear_preset")){
            out.action=Action::ClearPreset;
        } else {
            const char* url=cmd["url"]|"";
            if(!radio::validStreamUrl(url))return;
            out.action=Action::SavePreset;
            strcpy(out.url,url);
            copyUtf8(out.name,cmd["name"]|"RADIO");
            copyUtf8(out.country,cmd["country"]|"");
            out.bitrate=cmd["bitrate"]|128u;
        }
    } else if(!strcmp(name,"mute")||!strcmp(name,"rec")){
        out.action=!strcmp(name,"mute")?Action::Mute:Action::Record;
        out.value=value.is<bool>()?int(value.as<bool>()):-1;
    } else if(value.is<unsigned>()&&value.as<unsigned>()>=1&&value.as<unsigned>()<=preset_slots::Table::capacity){
        if(!strcmp(name,"preset")||!strcmp(name,"presetRecall"))out.action=Action::Preset;
        else if(!strcmp(name,"presetSave"))out.action=Action::SaveCurrentPreset;
        else if(!strcmp(name,"presetClear"))out.action=Action::ClearPreset;
        out.value=value.as<unsigned>()-1;
    }
}

bool serializeRemoteState(uint32_t session,uint32_t& revision) {
    xSemaphoreTake(asyncMutex,portMAX_DELAY);
    if(!remoteEnabled||remoteSession!=session||!remoteRevision){
        xSemaphoreGive(asyncMutex);
        return false;
    }
    revision=remoteRevision;
    remoteScratch.doc.clear();
    const auto& snap=remoteState;
    remoteScratch.doc["playing"]=snap.playing;
    remoteScratch.doc["station"]=static_cast<const char*>(snap.station);
    remoteScratch.doc["url"]=static_cast<const char*>(snap.url);
    remoteScratch.doc["vol"]=snap.vol;
    remoteScratch.doc["muted"]=snap.muted;
    remoteScratch.doc["eq"]=snap.eq;
    remoteScratch.doc["sleepMin"]=snap.sleepMin;
    remoteScratch.doc["rec"]=snap.rec;
    remoteScratch.doc["theme"]=snap.theme;
    remoteScratch.doc["lon"]=snap.lon;
    remoteScratch.doc["lat"]=snap.lat;
    remoteScratch.doc["zoom"]=snap.zoom;
    remoteScratch.doc["bufPct"]=snap.bufPct;
    remoteScratch.doc["sd"]=snap.sd;
    remoteScratch.doc["rssi"]=snap.rssi;
    remoteScratch.doc["view"]=snap.view;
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
    const bool complete=!remoteScratch.doc.overflowed()&&n<sizeof(remoteScratch.ioBuf);
    xSemaphoreGive(asyncMutex);
    return complete;
}

void serviceRemote() {
    static uint64_t lastSeq=0;
    static uint32_t lastPoll=0,lastPost=0,sentRevision=0,lastPresetPost=0,session=0,lastCommandAt=0;
    static uint32_t endpoint=0;
    static bool pollFailed=false,catchUp=false,commandSeen=false,presetsDirty=false,synced=false,drainQueue=false;
    uint32_t revision=0,currentSession=0,currentEndpoint=0;
    bool pending=false,interacting=false;
    remoteScratch.base[0]=0;
    xSemaphoreTake(asyncMutex,portMAX_DELAY);
    if(remoteEnabled){
        strlcpy(remoteScratch.base,remoteBase,sizeof(remoteScratch.base));
        revision=remoteRevision;
        currentSession=remoteSession;
        currentEndpoint=remoteEndpoint;
        pending=remotePending.action!=catalog::RemoteAction::None;
        interacting=remoteInteracting;
        if(queuedPresets){
            remoteScratch.presets=std::move(queuedPresets);
            presetsDirty=true;
        }
    }
    xSemaphoreGive(asyncMutex);
    if(!remoteScratch.base[0]){remoteScratch.presets.reset();return;}
    const uint32_t now=millis();
    if(session!=currentSession){
        if(endpoint!=currentEndpoint){
            endpoint=currentEndpoint;
            lastSeq=0;catchUp=false;commandSeen=false;synced=false;drainQueue=false;
        }
        session=currentSession;
        lastPoll=now-3500;lastPost=now-3500;lastPresetPost=now-1500;
        sentRevision=0;pollFailed=false;presetsDirty=true;
    }
    const auto st=radio::stats();
    const bool streaming=st.state==radio::State::Playing&&!st.localFile;
    // Give the stream time to build its buffer before opening background HTTP connections.
    // Scale threshold to the active tier (40 KiB with SD ring, 75% of RAM capacity without SD).
    const uint32_t minBuf=st.sdActive?40u*1024u:(st.bufferCapacity*3u/4u);
    if(st.state==radio::State::Connecting||st.state==radio::State::Prebuffer||
       st.state==radio::State::Rebuffer||st.state==radio::State::Retry||
       (streaming&&st.buffered<minBuf))return;
    size_t len=strlen(remoteScratch.base);
    while(len&&remoteScratch.base[len-1]=='/')--len;
    const bool active=interacting||(commandSeen&&now-lastCommandAt<15000);
    const uint32_t pollInterval=drainQueue?250u:
        (streaming?(pollFailed?10000u:active?3000u:8000u)
                  :(pollFailed?8000u:active?2500u:4500u));
    if(!pending&&!remoteExploreQueued.load()&&now-lastPoll>=pollInterval){
        lastPoll=now;
        if(!synced){
            snprintf(remoteScratch.url,sizeof(remoteScratch.url),"%.*s/api/device/poll?since=0&init=1",
                     int(len),remoteScratch.base);
        } else {
            snprintf(remoteScratch.url,sizeof(remoteScratch.url),"%.*s/api/device/poll?since=%" PRIu64,
                     int(len),remoteScratch.base,catchUp?uint64_t{0}:lastSeq);
        }
        remoteScratch.doc.clear();
        pollFailed=!remoteHttp(remoteScratch.url,remoteScratch.ioBuf,sizeof(remoteScratch.ioBuf))||
            deserializeJson(remoteScratch.doc,remoteScratch.ioBuf,DeserializationOption::NestingLimit(5))||
            !remoteScratch.doc["seq"].is<uint64_t>();
        if(!pollFailed){
            const uint64_t seq=remoteScratch.doc["seq"].as<uint64_t>();
            xSemaphoreTake(asyncMutex,portMAX_DELAY);
            if(remoteEnabled&&remoteSession==session){
                if(!synced){
                    synced=true;
                    catchUp=false;
                    drainQueue=false;
                    lastSeq=seq;
                    remotePending.action=catalog::RemoteAction::None;
                } else {
                    const bool restarted=seq<lastSeq&&!catchUp;
                    if(restarted){sentRevision=0;presetsDirty=true;remotePresetsResync.store(true,std::memory_order_release);}
                    if(seq!=lastSeq||catchUp)decodeRemote(remoteScratch.doc["cmd"],remotePending);
                    else remotePending.action=catalog::RemoteAction::None;
                    const bool haveCommand=remotePending.action!=catalog::RemoteAction::None;
                    catchUp=restarted&&seq!=0&&!haveCommand;
                    drainQueue=haveCommand;
                    lastSeq=seq;
                    if(haveCommand){lastCommandAt=now;commandSeen=true;}
                }
                strlcpy(remoteTitle,remoteScratch.doc["title"]|"",sizeof(remoteTitle));
            }
            xSemaphoreGive(asyncMutex);
        } else {
            drainQueue=false;
        }
        return;
    }
    if(pending||remoteExploreQueued.load())return;
    if(presetsDirty&&remoteScratch.presets&&now-lastPresetPost>=1500){
        lastPresetPost=now;
        snprintf(remoteScratch.url,sizeof(remoteScratch.url),"%.*s/api/device/presets",int(len),remoteScratch.base);
        if(remoteHttp(remoteScratch.url,nullptr,0,nullptr,remoteScratch.presets.get())){
            presetsDirty=false;
            remoteScratch.presets.reset(); // Reclaim ~4.2 KiB heap immediately after sync.
        }
        return;
    }
    const uint32_t postInterval=streaming?2000u:500u;
    if(revision&&(revision!=sentRevision||now-lastPost>=30000)&&now-lastPost>=postInterval){
        lastPost=now;
        if(!serializeRemoteState(session,revision))return;
        snprintf(remoteScratch.url,sizeof(remoteScratch.url),"%.*s/api/device/state",int(len),remoteScratch.base);
        if(remoteHttp(remoteScratch.url,nullptr,0,remoteScratch.ioBuf))sentRevision=revision;
    }
}

void searchUrl(char* url,size_t cap,const char* base,int len,const char* query,unsigned offset,unsigned limit) {
    char encoded[3*39+1]={};
    size_t pos=0;
    static constexpr char hex[]="0123456789ABCDEF";
    for(const unsigned char* p=reinterpret_cast<const unsigned char*>(query);*p;++p){
        const unsigned char c=*p;
        if(isalnum(c)||c=='-'||c=='_'||c=='.')encoded[pos++]=char(c);
        else {encoded[pos++]='%';encoded[pos++]=hex[c>>4];encoded[pos++]=hex[c&15];}
    }
    snprintf(url,cap,"%.*s/api/device/search?q=%s&offset=%u&limit=%u",len,base,encoded,offset,limit);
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
            if(baseOff<MAX_ACTIVE)validPage=false;
            else{off=baseOff-MAX_ACTIVE;qLon=prevLon;qLat=prevLat;qZoom=prevZoom;}
        } else if(kind==DirectoryRequest::RelayRegion&&page==DirectoryPage::Next){
            off=baseOff+MAX_ACTIVE;qLon=prevLon;qLat=prevLat;qZoom=prevZoom;
        }

        bool ok=false;
        asyncActiveGen.store(gen,std::memory_order_relaxed);
        if(validPage&&(base[0]||country[0])){
            stagedCatalog={};
            if(kind==DirectoryRequest::PublicRegion){
                ok=fetchPublicDirectory(country,offset,stagedCatalog,isAsyncExploreCancelled);
            } else {
                size_t blen=strlen(base);
                while(blen&&base[blen-1]=='/')--blen;
                char url[384];
                if(kind==DirectoryRequest::Search)searchUrl(url,sizeof(url),base,int(blen),query,offset,MAX_ACTIVE);
                else if(kind==DirectoryRequest::Random)snprintf(url,sizeof(url),"%.*s/api/device/random",int(blen),base);
                else snprintf(url,sizeof(url),"%.*s/api/device/region?lon=%.3f&lat=%.3f&zoom=%d&offset=%u&limit=24",
                              int(blen),base,qLon,qLat,qZoom,off);
                ok=fetchCompactRelayToStaged(url,stagedCatalog,isAsyncExploreCancelled,kind==DirectoryRequest::Random);
                // If paging past the last page of a region, wrap cleanly back to page 1.
                if(!ok&&kind==DirectoryRequest::RelayRegion&&page==DirectoryPage::Next&&off>0&&!isAsyncExploreCancelled()){
                    off=0;
                    stagedCatalog={};
                    snprintf(url,sizeof(url),"%.*s/api/device/region?lon=%.3f&lat=%.3f&zoom=%d&offset=0&limit=24",
                             int(blen),base,qLon,qLat,qZoom);
                    ok=fetchCompactRelayToStaged(url,stagedCatalog,isAsyncExploreCancelled,false);
                }
                // Legacy relays ignore the search limit and return 12 rows per request.
                if(kind==DirectoryRequest::Search&&stagedCatalog.rawCount&&stagedCatalog.rawCount<MAX_ACTIVE&&
                   offset+stagedCatalog.rawCount<stagedCatalog.total){
                    searchUrl(url,sizeof(url),base,int(blen),query,offset+stagedCatalog.rawCount,MAX_ACTIVE-stagedCatalog.rawCount);
                    ok=fetchCompactRelayToStaged(url,stagedCatalog,isAsyncExploreCancelled)||ok;
                }
                stagedCatalog.reqLon=qLon;stagedCatalog.reqLat=qLat;stagedCatalog.reqZoom=qZoom;stagedCatalog.reqOffset=off;
            }
        }

        if(xSemaphoreTake(asyncMutex,portMAX_DELAY)==pdTRUE){
            if(asyncLatestGen.load(std::memory_order_relaxed)==gen&&!asyncReqPending){
                asyncReadyOk=ok;
                asyncReadyGen=gen;asyncReadyKind=kind;asyncReadyPage=page;
                asyncReadyFlag.store(true,std::memory_order_release);
            }
            if(!asyncReqPending)asyncBusyFlag.store(false,std::memory_order_release);
            xSemaphoreGive(asyncMutex);
        }
    }
}

bool ensureAsyncExplorer() {
    if(!asyncMutex)asyncMutex=xSemaphoreCreateMutex();
    if(!asyncMutex)return false;
    if(!asyncTaskHandle){
        if(xTaskCreatePinnedToCore(exploreRelayWorker,"roamer-dir",6144,nullptr,1,&asyncTaskHandle,0)!=pdPASS){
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

AsyncExploreStatus pollExploreRelayAsync(uint32_t expectedGeneration,unsigned* total,unsigned* rows) {
    if(!expectedGeneration||!asyncMutex)return AsyncExploreStatus::Idle;
    if(!asyncReadyFlag.load(std::memory_order_acquire)){
        return (asyncBusyFlag.load(std::memory_order_acquire)&&
                asyncLatestGen.load(std::memory_order_relaxed)==expectedGeneration)
               ?AsyncExploreStatus::Pending:AsyncExploreStatus::Idle;
    }
    AsyncExploreStatus result=AsyncExploreStatus::Pending;
    if(xSemaphoreTake(asyncMutex,0)==pdTRUE){
        if(asyncReadyFlag.load(std::memory_order_relaxed)){
            const uint32_t gen=asyncReadyGen;
            const bool ok=asyncReadyOk;
            const DirectoryRequest kind=asyncReadyKind;
            const DirectoryPage page=asyncReadyPage;
            asyncReadyFlag.store(false,std::memory_order_release);
            if(gen!=expectedGeneration){
                result=AsyncExploreStatus::Idle;
            } else if(!ok){
                result=AsyncExploreStatus::Failed;
            } else {
                commitStagedCatalog(stagedCatalog);
                if(kind==DirectoryRequest::RelayRegion){
                    relayRegionLon=stagedCatalog.reqLon;relayRegionLat=stagedCatalog.reqLat;
                    relayRegionZoom=stagedCatalog.reqZoom;relayRegionOffset=stagedCatalog.reqOffset;
                } else if(kind==DirectoryRequest::PublicRegion){
                    if(page==DirectoryPage::First||!lastCountry[0]){strcpy(lastCountry,stagedCatalog.country);priorCount=0;}
                    else if(page==DirectoryPage::Previous&&priorCount)--priorCount;
                    else {
                        if(priorCount==sizeof(priorOffsets)/sizeof(*priorOffsets)){
                            memmove(priorOffsets,priorOffsets+1,sizeof(priorOffsets)-sizeof(*priorOffsets));
                            --priorCount;
                        }
                        priorOffsets[priorCount++]=currentOffset;
                    }
                    currentOffset=stagedCatalog.reqOffset;nextOffset=stagedCatalog.reqOffset+stagedCatalog.rawCount;
                }
                if(total)*total=stagedCatalog.total;
                if(rows)*rows=stagedCatalog.rawCount;
                result=AsyncExploreStatus::Applied;
            }
        }
        xSemaphoreGive(asyncMutex);
    }
    return result;
}

void cancelExploreRelayAsync() {
    asyncLatestGen.fetch_add(1,std::memory_order_acq_rel);
    if(asyncMutex&&xSemaphoreTake(asyncMutex,pdMS_TO_TICKS(20))==pdTRUE){
        asyncReqPending=false;remoteExploreQueued=false;
        asyncReadyFlag.store(false,std::memory_order_release);
        xSemaphoreGive(asyncMutex);
    }
}

void configureRemote(const char* base,bool enabled,bool interacting) {
    if(!asyncTaskHandle&&(!enabled||!ensureAsyncExplorer()))return;
    if(xSemaphoreTake(asyncMutex,0)!=pdTRUE)return;
    const bool changed=remoteEnabled!=enabled||(enabled&&strcmp(base,remoteBase));
    remoteInteracting=interacting;
    if(changed){
        ++remoteSession;
        remoteEnabled=enabled;
        if(enabled&&strcmp(base,remoteBase)){
            ++remoteEndpoint;
            strlcpy(remoteBase,base,sizeof(remoteBase));
        }
        remoteTitle[0]=0;remotePending.action=catalog::RemoteAction::None;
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

bool publishRemotePresets(const preset_slots::Table& presets) {
    if(!asyncMutex)return false;
    std::unique_ptr<preset_slots::Table> snapshot(new(std::nothrow) preset_slots::Table(presets));
    if(!snapshot||xSemaphoreTake(asyncMutex,0)!=pdTRUE)return false;
    queuedPresets.swap(snapshot);
    xSemaphoreGive(asyncMutex);
    xTaskNotifyGive(asyncTaskHandle);
    return true;
}

bool consumeRemotePresetsResync() {
    return remotePresetsResync.exchange(false,std::memory_order_acq_rel);
}

catalog::RemoteCommand takeRemoteCommand(char* title,size_t cap) {
    catalog::RemoteCommand result{};
    if(asyncMutex&&xSemaphoreTake(asyncMutex,0)==pdTRUE){
        strlcpy(title,remoteTitle,cap);
        result=remotePending;remotePending.action=catalog::RemoteAction::None;
        xSemaphoreGive(asyncMutex);
    }
    return result;
}
}
