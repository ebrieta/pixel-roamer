#include <M5Cardputer.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <time.h>
#include <memory>
#include <new>
#include "preset_slots.h"
#include "sleep_timer.h"
#include "roamer.h"
#include "audio_service.h"
#include "audio_buffer.h"
#include "station_catalog.h"
#include "directory_country.h"
#include "power_policy.h"
#include "wifi_settings.h"
#include "network_tuning.h"
#include "control_key.h"
#include "favorites_store.h"
#include "volume_control.h"
#include "lab_stream.h"
#include "ui_screens.h"
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif
#ifndef ROAMER_RELAY_URL
#define ROAMER_RELAY_URL ""
#endif

Preferences prefs;
M5Canvas screenBuf(&M5Cardputer.Display);
bool canvasReady=false;
uint8_t currentTheme=ui::THEME_CLASSIC;
bool dirty=true,globeNeedsPush=true;
uint32_t lastRepeat=0;
uint64_t previousKeys=0;
uint32_t lastFrame=0,lastStats=0;
uint32_t lastInteraction=0;
uint8_t currentBrightness=power::ACTIVE_BRIGHTNESS;
bool wifiDozing=false,screenOff=false;
bool audioConfigured=false,audioRequested=false;
bool audioReady=false;
unsigned receiveKbps=0,pcmPerSecond=0;
bool manualMode=false,economyMode=true,relayPreferred=false;
int lastReportedRadioState=-1;
uint8_t eqPhase=0;

// Debounced NVS persistence so adjusting volume ([ / ]) or cycling themes never freezes SPI Flash.
bool volumeSavePending=false,stationSavePending=false,themeSavePending=false;
uint32_t volumeChangedAt=0,stationChangedAt=0,themeChangedAt=0;

// Transient right-panel status toast.
char hudNotice[24]="";
uint32_t hudNoticeUntil=0;
void setNotice(const char* text,uint32_t durationMs=2200) {
    ui::copyTrunc(hudNotice,sizeof(hudNotice),text,20);
    hudNoticeUntil=millis()+durationMs;
    dirty=true;
}

// Active UI screen + decoupled Now-Playing metadata.
ui::View currentView=ui::View::Globe;
enum class CatalogView : uint8_t {Bank,Directory,Favorites,Search};
CatalogView catalogView=CatalogView::Bank;
char nowPlayingId[37]="";
char nowPlayingName[32]="";
char nowPlayingCountry[16]="",nowPlayingUrl[384]="";
unsigned nowPlayingBitrate=128;
char trackTitle[96]="",polledTitle[96]="",titleAtTune[96]="";
uint32_t titleStartedAt=0,lastTuneAt=0;
bool waitingForRelayTitle=false;
bool sleepScreenOff=false;
sleep_timer::SleepTimer sleepTimer;
preset_slots::Table presets;
using roamer_audio::EqPreset;

// Live globe exploration state: async background viewport scan so slow/offline
// relays NEVER block keyboard input (volume, stop, navigation) or interrupt playback!
ui::GlobeFrameState globeState;
bool explorePending=false;
uint32_t lastCameraMoveAt=0;
float lastExploredLon=999.f,lastExploredLat=999.f;
int lastExploredZoom=-1;
bool initialGlobePopulated=false;
uint32_t activeExploreGen=0,activeSearchGen=0,activeRandomGen=0;
bool pendingPublicExplore=false;
float pendingExploreLon=0,pendingExploreLat=0;
int pendingExploreZoom=1;
catalog::DirectoryPage pendingExplorePage=catalog::DirectoryPage::First;
bool pendingExploreToast=false;
uint32_t relayExploreBackoffUntil=0;

// Browser state: 9 built-in banks + FAVS + ONLINE/SEARCH
unsigned browserTab=0,browserCursor=0;
radio::SdTrack sdTracks[radio::sdTrackLimit];
unsigned sdTrackCount=0;
bool sdScanning=false;
// Search state
char searchQuery[40]="";
bool searchEditing=true,searchExecuted=false;
unsigned searchTotal=0,searchOffset=0,searchCursor=0;
bool searchPrevChars[128]={};
bool searchPrevEnter=false,searchPrevDel=false,searchPrevTab=false;

// Cached Favorites snapshot (loaded from NVS without touching active catalog).
favorites::Record favCache[favorites::capacity];
unsigned favCacheCount=0;

struct FavoritesNvs {
    Preferences& prefs;
    unsigned count() const{return prefs.getUChar("n",0);}
    bool setCount(unsigned n){return prefs.putUChar("n",n)==1;}
    static void slotKey(unsigned slot,char (&key)[4]){
        key[0]='f';
        if(slot<10){key[1]='0'+slot;key[2]=0;}
        else{key[1]='1';key[2]='0'+(slot-10);key[3]=0;}
    }
    bool read(unsigned slot,favorites::Record& record) const{
        char key[4];slotKey(slot,key);
        return prefs.getBytes(key,&record,sizeof(record))==sizeof(record);
    }
    bool write(unsigned slot,const favorites::Record& record){
        char key[4];slotKey(slot,key);
        return prefs.putBytes(key,&record,sizeof(record));
    }
    void erase(unsigned slot){
        char key[4];slotKey(slot,key);prefs.remove(key);
    }
};
using FavoriteBank=favorites::Store<FavoritesNvs>;

void refreshFavCache() {
    favCacheCount=0;
    Preferences storage;
    if(!storage.begin("roamerfav",false))return;
    FavoritesNvs adapter{storage};
    FavoriteBank bank(adapter);
    favorites::Record rec;
    for(unsigned i=0,n=bank.slots();i<n&&favCacheCount<favorites::capacity;++i){
        if(bank.read(i,rec))favCache[favCacheCount++]=rec;
    }
}
bool isFavId(const char* id) {
    if(!id||!*id)return false;
    for(unsigned i=0;i<favCacheCount;i++)
        if(favorites::sameId(favCache[i].id,id))return true;
    return false;
}
void syncGlobeFavBadges() {
    if(manualMode){
        roamer_set_favorites(prefs.getBool("manualFavorite",false));
        return;
    }
    uint32_t mask=0;
    for(unsigned i=0;i<catalog::count()&&i<32;++i)
        if(isFavId(catalog::get(i).id))mask|=1u<<i;
    roamer_set_favorites(mask);
}
void installCatalogToGlobe(const char* preferred,int fallback=0) {
    roamer_catalog_begin(catalog::count());
    int sel=fallback;
    if(sel<0||sel>=int(catalog::count()))sel=0;
    for(unsigned i=0;i<catalog::count();++i){
        const auto& s=catalog::get(i);
        roamer_station_set(i,s.displayName,s.country,s.genre,s.lon,s.lat,s.hasGeo);
        if(preferred&&*preferred&&favorites::sameId(s.id,preferred))sel=int(i);
    }
    roamer_select(sel);
    syncGlobeFavBadges();
    roamer_invalidate_scene();
    globeNeedsPush=true;
}
// Update globe pins in-place while preserving exact camera (lon, lat, zoom) so
// live viewport exploration never yanks the Earth out from under the crosshair!
void installCatalogKeepCamera() {
    roamer_catalog_begin(catalog::count());
    for(unsigned i=0;i<catalog::count();++i){
        const auto& s=catalog::get(i);
        roamer_station_set(i,s.displayName,s.country,s.genre,s.lon,s.lat,s.hasGeo);
    }
    syncGlobeFavBadges();
    roamer_invalidate_scene();
    globeNeedsPush=true;
    dirty=true;
}
bool loadFavoriteView() {
    refreshFavCache();
    if(!favCacheCount)return false;
    catalog::useSeeds();
    for(unsigned i=0;i<favCacheCount;++i)catalog::addFavorite(favCache[i]);
    catalogView=CatalogView::Favorites;
    return true;
}
void migrateFavoriteBadges() {
    if(prefs.getBool("favoritesV1",false))return;
    const String saved=prefs.getString("savedIds","");
    if(saved.indexOf("|manual|")>=0)prefs.putBool("manualFavorite",true);
    if(!saved.length()){prefs.putBool("favoritesV1",true);return;}
    Preferences storage;
    if(!storage.begin("roamerfav",false))return;
    FavoritesNvs adapter{storage};
    FavoriteBank bank(adapter);
    for(unsigned i=0;i<catalog::COUNT;++i){
        const auto& station=catalog::STATIONS[i];
        char key[40];snprintf(key,sizeof(key),"|%s|",station.id);
        if(saved.indexOf(key)>=0&&bank.find(station.id)<0){
            if(bank.toggle(station)==favorites::Result::WriteFailed)return;
        }
    }
    prefs.putBool("favoritesV1",true);
}

const char* selectedId(){return manualMode?"manual":catalog::get(roamer_selected()).id;}
void scheduleStationSave(){stationSavePending=true;stationChangedAt=millis();}

void setNowPlaying(const char* id,const char* name,const char* country,const char* url,unsigned bitrate) {
    strlcpy(nowPlayingId,id,sizeof(nowPlayingId));
    ui::copyTrunc(nowPlayingName,sizeof(nowPlayingName),name,30);
    strlcpy(nowPlayingCountry,country,sizeof(nowPlayingCountry));
    strlcpy(nowPlayingUrl,url,sizeof(nowPlayingUrl));
    nowPlayingBitrate=bitrate;
    strlcpy(titleAtTune,polledTitle,sizeof(titleAtTune));
    waitingForRelayTitle=titleAtTune[0]!=0;
    lastTuneAt=millis();
    trackTitle[0]=0;
    globeNeedsPush=true;dirty=true;
}

bool playSelectedFromCatalog(unsigned idx) {
    if(manualMode){
        if(!radio::play(ROAMER_STREAM_URL,ROAMER_BITRATE_HINT))return false;
        setNowPlaying("manual","TEST STREAM","LOCAL",ROAMER_STREAM_URL,ROAMER_BITRATE_HINT);
        return true;
    }
    if(idx>=catalog::count()||!radio::playStation(idx))return false;
    const auto& s=catalog::get(idx);
    setNowPlaying(s.id,s.displayName,s.country,s.urls[0],s.bitrate);
    scheduleStationSave();
    return true;
}
bool startSelected(){return playSelectedFromCatalog(roamer_selected());}

void stopPlayback() {
    radio::stop();audioRequested=false;trackTitle[0]=0;globeNeedsPush=true;dirty=true;
}

void setEq(EqPreset preset) {
    radio::setEq(preset);
    prefs.putUChar("eq",static_cast<uint8_t>(preset));
    char msg[24];snprintf(msg,sizeof(msg),"EQ: %s",roamer_audio::eqPresetName(preset));
    setNotice(msg);
}

void sleepNotice(unsigned minutes) {
    char msg[24]="SLEEP: OFF";
    if(minutes)snprintf(msg,sizeof(msg),"SLEEP: %u MIN",minutes);
    setNotice(msg);
}

bool recOpening=false;
void toggleRecording(int value=-1) {
    const bool active=radio::recordingPending();
    if(value==0||(value<0&&active)){
        radio::stopRecording();
        if(!radio::recording())setNotice("REC CANCELED");
    } else if(!active){
        recOpening=radio::startRecording();
        setNotice(recOpening?"REC STARTING":"REC UNAVAILABLE");
    }
}

bool persistPreset(unsigned index,const preset_slots::Slot& old) {
    const size_t size=presets.serialize(nullptr,0)+1;
    std::unique_ptr<char[]> data(new(std::nothrow) char[size]);
    if(data&&(size==1||presets.serialize(data.get(),size))){
        if(size==1)data[0]=0;
        if(prefs.putBytes("slots",data.get(),size)==size)return true;
    }
    if(old.occupied)presets.set(index,old.id,old.name,old.country,old.url,old.bitrate);
    else presets.clear(index);
    return false;
}

void usePreset(unsigned index,bool save) {
    const auto* slot=presets.get(index);
    char msg[48];
    if(save){
        const int idx=globeState.aimIdx>=0&&currentView==ui::View::Globe&&roamer_mode()==0?
            globeState.aimIdx:roamer_selected();
        const auto& station=catalog::get(idx);
        const bool playing=audioRequested&&nowPlayingUrl[0]&&radio::validStreamUrl(nowPlayingUrl);
        const auto old=*slot;
        char name[sizeof(slot->name)];
        ui::copyTrunc(name,sizeof(name),playing?nowPlayingName:station.displayName,sizeof(name)-1);
        if(!presets.set(index,playing?nowPlayingId:station.id,name,
                        playing?nowPlayingCountry:station.country,playing?nowPlayingUrl:station.urls[0],
                        playing?nowPlayingBitrate:station.bitrate)){
            setNotice("MEM SAVE FAILED");return;
        }
        if(!persistPreset(index,old)){setNotice("MEM SAVE FAILED");return;}
        snprintf(msg,sizeof(msg),"SAVED MEM %u",index+1);
    } else if(!slot->occupied){
        snprintf(msg,sizeof(msg),"MEM %u EMPTY",index+1);
    } else if(radio::play(slot->url,slot->bitrate)){
        setNowPlaying(slot->id,slot->name,slot->country,slot->url,slot->bitrate);
        audioRequested=true;
        snprintf(msg,sizeof(msg),"MEM %u: %s",index+1,slot->name);
    } else {
        snprintf(msg,sizeof(msg),"MEM %u FAILED",index+1);
    }
    setNotice(msg);
}

favorites::Result toggleFavStation(const catalog::Station& st) {
    favorites::Result result=favorites::Result::WriteFailed;
    {
        Preferences storage;
        if(storage.begin("roamerfav",false)){
            FavoritesNvs adapter{storage};
            FavoriteBank bank(adapter);
            result=bank.toggle(st);
        }
    }
    refreshFavCache();
    return result;
}
void toggleFavoriteIdx(int idx) {
    if(manualMode){
        roamer_input(FAVORITE);
        prefs.putBool("manualFavorite",(roamer_favorites()&1)!=0);
        return;
    }
    if(idx<0||idx>=int(catalog::count()))idx=roamer_selected();
    char prevId[37];strcpy(prevId,catalog::get(unsigned(idx)).id);
    auto res=toggleFavStation(catalog::get(unsigned(idx)));
    if(res==favorites::Result::Full){setNotice("FAV BANK FULL");return;}
    if(res!=favorites::Result::Added&&res!=favorites::Result::Removed){setNotice("SAVE FAILED");return;}
    setNotice(res==favorites::Result::Added?"ADDED TO FAVS":"REMOVED FAV");
    if(catalogView==CatalogView::Favorites&&res==favorites::Result::Removed){
        if(!loadFavoriteView()){catalog::useBank(0);catalogView=CatalogView::Bank;}
        int fb=idx<int(catalog::count())?idx:int(catalog::count())-1;
        installCatalogToGlobe(prevId,fb);
    } else {
        syncGlobeFavBadges();
        globeNeedsPush=true;
    }
}

const char* currentBankLabel() {
    if(manualMode)return "TEST";
    if(catalogView==CatalogView::Favorites)return "FAVS";
    if(catalogView==CatalogView::Directory)return "EXPLORE";
    if(catalogView==CatalogView::Search)return "SEARCH";
    return catalog::bankName(catalog::currentBank());
}

// Browser tab layout: [0..bankCount-1] built-in banks, [bankCount] FAVS, [bankCount+1] ONLINE
unsigned sdBrowserTab(){return catalog::bankCount()+2;}
unsigned totalBrowserTabs(){return sdBrowserTab()+1;}
void refreshSdTracks(){radio::scanSdTracks();sdScanning=audioReady;dirty=true;}
unsigned browserItemCount(unsigned tab) {
    if(tab==sdBrowserTab())return sdTrackCount;
    if(tab<catalog::bankCount())return catalog::bankSize(tab);
    if(tab==catalog::bankCount())return favCacheCount;
    return (catalogView==CatalogView::Directory||catalogView==CatalogView::Search)?catalog::count():0;
}

void buildBrowserItems(unsigned tab,ui::BrowserItem* items,unsigned& countOut) {
    countOut=0;
    if(tab==sdBrowserTab()){
        for(unsigned i=0;i<sdTrackCount;++i){
            const char* path=sdTracks[i].path;
            items[i]={strrchr(path,'/')+1,"SD",0,false,audioRequested&&!strcmp(nowPlayingUrl,path)};
        }
        countOut=sdTrackCount;
    } else if(tab<catalog::bankCount()){
        unsigned n=catalog::bankSize(tab);
        if(n>favorites::capacity)n=favorites::capacity;
        for(unsigned i=0;i<n;++i){
            const auto& s=catalog::bankStation(tab,i);
            items[i]={s.displayName,s.country,s.bitrate,isFavId(s.id),
                      audioRequested&&favorites::sameId(s.id,nowPlayingId)};
        }
        countOut=n;
    } else if(tab==catalog::bankCount()){
        for(unsigned i=0;i<favCacheCount&&i<favorites::capacity;++i){
            const auto& r=favCache[i];
            items[i]={r.displayName,r.country,r.bitrate,true,
                      audioRequested&&favorites::sameId(r.id,nowPlayingId)};
        }
        countOut=favCacheCount;
    } else if(catalogView==CatalogView::Directory||catalogView==CatalogView::Search){
        unsigned n=catalog::count();
        if(n>favorites::capacity)n=favorites::capacity;
        for(unsigned i=0;i<n;++i){
            const auto& s=catalog::get(i);
            items[i]={s.displayName,s.country,s.bitrate,isFavId(s.id),
                      audioRequested&&favorites::sameId(s.id,nowPlayingId)};
        }
        countOut=n;
    }
}

void openBrowser() {
    refreshFavCache();
    if(manualMode){
        browserTab=sdBrowserTab();browserCursor=0;refreshSdTracks();
    } else if(catalogView==CatalogView::Bank){
        browserTab=catalog::currentBank();
        browserCursor=roamer_selected();
    } else if(catalogView==CatalogView::Favorites){
        browserTab=catalog::bankCount();
        browserCursor=roamer_selected();
    } else {
        browserTab=catalog::bankCount()+1;
        browserCursor=(globeState.aimIdx>=0)?unsigned(globeState.aimIdx):unsigned(roamer_selected());
    }
    unsigned n=browserItemCount(browserTab);
    if(n&&browserCursor>=n)browserCursor=n-1;
    else if(!n)browserCursor=0;
    currentView=ui::View::Browser;
    dirty=true;
}

void tuneFromBrowser() {
    unsigned n=browserItemCount(browserTab);
    if(!n||browserCursor>=n)return;
    if(browserTab==sdBrowserTab()){
        const char* path=sdTracks[browserCursor].path;
        if(radio::playFile(path)){
            setNowPlaying("sd",strrchr(path,'/')+1,"SD",path,0);
            audioRequested=true;
        } else setNotice("SD PLAY FAILED");
        return;
    }
    if(manualMode)return;
    if(network::status()!=network::Connected){
        currentView=ui::View::Globe;
        network::open();network::render();
        return;
    }
    globeState.exploreMode=false;
    explorePending=false;
    catalog::cancelExploreRelayAsync();
    activeExploreGen=0;globeState.scanning=false;
    if(browserTab<catalog::bankCount()){
        catalog::useBank(browserTab);
        catalogView=CatalogView::Bank;
        installCatalogToGlobe("",int(browserCursor));
    } else if(browserTab==catalog::bankCount()){
        if(!loadFavoriteView())return;
        installCatalogToGlobe("",int(browserCursor));
    } else {
        roamer_select(int(browserCursor));
    }
    if(audioReady)audioRequested=startSelected();
    dirty=true;
}

void finishSearch(bool online,unsigned total=0) {
    searchExecuted=true;
    if(!online)total=catalog::searchLocal(searchQuery,12);
    searchTotal=total;
    if(total){
        catalogView=CatalogView::Search;
        installCatalogToGlobe("",0);
        searchEditing=false;
    } else searchEditing=true;
    dirty=true;
}

void runSearch(unsigned offset) {
    searchOffset=offset;searchExecuted=false;searchCursor=0;searchTotal=0;
    globeState.exploreMode=false;explorePending=false;
    catalog::cancelExploreRelayAsync();
    activeExploreGen=0;activeRandomGen=0;globeState.scanning=false;
    const bool useRelay=radio::relayConfigured()&&network::status()==network::Connected;
    activeSearchGen=useRelay?catalog::startSearchRelayAsync(radio::relayUrl(),searchQuery,offset):0;
    if(activeSearchGen)searchEditing=false;
    else finishSearch(false);
}

static void present();

// Populate the globe viewport with up to 24 spatially spread stations around
// the crosshair (lon, lat, zoom) asynchronously without blocking input or audio.
bool scanCurrentViewport(catalog::DirectoryPage page,bool forceToast=false,bool publicDirectory=false) {
    if(manualMode)return false;
    const float lon=roamer_longitude(),lat=roamer_latitude();
    const int zoom=roamer_zoom_level();
    const uint32_t now=millis();
    const bool lanOk=radio::relayConfigured()&&network::status()==network::Connected;
    const bool inBackoff=!forceToast&&relayExploreBackoffUntil&&int32_t(relayExploreBackoffUntil-now)>0;
    if((lanOk&&!inBackoff)||publicDirectory){
        uint32_t gen=publicDirectory?catalog::startExploreAsync(lon,lat,page):
            catalog::startExploreRelayAsync(radio::relayUrl(),lon,lat,zoom,page);
        if(gen){
            activeExploreGen=gen;pendingPublicExplore=publicDirectory;
            pendingExploreLon=lon;pendingExploreLat=lat;pendingExploreZoom=zoom;
            pendingExplorePage=page;pendingExploreToast=forceToast;
            globeState.scanning=true;
            globeNeedsPush=true;dirty=true;
            return true;
        }
    }
    // Offline, Direct mode, or relay temporarily backed off: instantly load 24 nearby built-in presets.
    if(page==catalog::DirectoryPage::First&&catalog::loadNearbyLocal(lon,lat,24)){
        catalogView=CatalogView::Directory;
        globeState.exploreMode=true;
        lastExploredLon=lon;lastExploredLat=lat;lastExploredZoom=zoom;
        installCatalogKeepCamera();
        if(forceToast)setNotice("24 NEARBY PRESETS",1500);
        return true;
    }
    return false;
}

// One-key Random Global Teleport (X): fly camera to a random world station,
// tune it immediately, and populate the surrounding regional beacons!
void finishRandom(bool online) {
    unsigned idx=0;
    if(!online){
        unsigned bank=esp_random()%catalog::bankCount();
        idx=esp_random()%catalog::bankSize(bank);
        catalog::useBank(bank);
        catalogView=CatalogView::Bank;
    } else catalogView=CatalogView::Directory;
    const auto& station=catalog::get(idx);
    const float targetLon=station.lon,targetLat=station.lat;
    char country[16];strlcpy(country,station.country,sizeof(country));
    installCatalogToGlobe("",int(idx));
    if(audioReady)audioRequested=playSelectedFromCatalog(idx);
    if(roamer_mode()!=0)roamer_input(TOGGLE_SCENE);
    roamer_zoom(3-roamer_zoom_level());
    float dlon=targetLon-roamer_longitude();
    if(dlon>180.f)dlon-=360.f;
    if(dlon<-180.f)dlon+=360.f;
    roamer_orbit(dlon,targetLat-roamer_latitude());
    if(radio::relayConfigured())scanCurrentViewport(catalog::DirectoryPage::First);
    char msg[24];snprintf(msg,sizeof(msg),"FLY -> %.10s",ui::countryName(country));
    setNotice(msg,2400);
    globeNeedsPush=true;dirty=true;
}

void randomTeleport() {
    if(manualMode)return;
    if(network::status()!=network::Connected){
        network::open();network::render();return;
    }
    explorePending=false;
    catalog::cancelExploreRelayAsync();
    activeExploreGen=activeSearchGen=activeRandomGen=0;
    if(radio::relayConfigured()){
        activeRandomGen=catalog::startRandomRelayAsync(radio::relayUrl());
    }
    globeState.scanning=activeRandomGen!=0;
    if(activeRandomGen){setNotice("FINDING STATION");globeNeedsPush=true;}
    else finishRandom(false);
}

void setTheme(uint8_t theme,uint32_t now) {
    currentTheme=theme%ui::THEME_COUNT;
    if(canvasReady)ui::applyTheme(screenBuf,currentTheme);
    themeSavePending=true;themeChangedAt=now;
    char msg[24];snprintf(msg,sizeof(msg),"THEME: %s",ui::themeName(currentTheme));
    setNotice(msg,1800);
    globeNeedsPush=true;dirty=true;
}

void serviceRemote(uint32_t now) {
    const bool enabled=radio::relayConfigured()&&radio::relayEnabled()&&network::status()==network::Connected;
    catalog::configureRemote(radio::relayUrl(),enabled);
    static bool posted=false;
    static uint32_t lastMetricsAt=0;
    static catalog::RemoteState last{};
    if(!enabled){posted=false;polledTitle[0]=0;return;}
    const auto cmd=catalog::takeRemoteCommand(polledTitle,sizeof(polledTitle));
    using Action=catalog::RemoteAction;
    switch(cmd.action){
        case Action::Tune: {
            const unsigned hint=std::clamp(cmd.value,32,320);
            if(radio::play(cmd.url,hint)){
                setNowPlaying("remote",cmd.name[0]?cmd.name:"RADIO",cmd.country,cmd.url,hint);
                audioRequested=true;
                char msg[40];snprintf(msg,sizeof(msg),"RMT: %.30s",nowPlayingName);setNotice(msg);
            }
            break;
        }
        case Action::Stop: stopPlayback();break;
        case Action::Volume: {
            // The phone sends +/-1 for the buttons. Absolute values use the published 0–100 scale.
            const int step=cmd.value==-1||cmd.value==1?radio::volume()+cmd.value:(std::clamp(cmd.value,0,100)+5)/10;
            radio::setVolume(std::clamp(step,0,int(roamer_audio::maxVolume)));
            volumeSavePending=true;volumeChangedAt=now;dirty=true;
            break;
        }
        case Action::Mute: radio::setMuted(cmd.value<0?!radio::muted():cmd.value!=0);dirty=true;break;
        case Action::Eq: setEq(static_cast<EqPreset>(cmd.value));break;
        case Action::Sleep: {
            const unsigned minutes=std::clamp(cmd.value,0,60);
            sleepTimer.setMinutes(minutes,now);sleepNotice(minutes);
            break;
        }
        case Action::Record: toggleRecording(cmd.value);break;
        case Action::Random: randomTeleport();break;
        case Action::PresetSave: usePreset(cmd.value,true);break;
        case Action::PresetRecall: usePreset(cmd.value,false);break;
        case Action::PresetClear: {
            const auto old=*presets.get(cmd.value);
            presets.clear(cmd.value);
            setNotice(persistPreset(cmd.value,old)?"MEM CLEARED":"MEM SAVE FAILED");
            break;
        }
        case Action::Theme: setTheme(cmd.value,now);break;
        case Action::None: break;
    }
    if(cmd.action!=Action::None)roamer_volume(radio::volume()*10,radio::muted());
    catalog::RemoteState snapshot{};
    snapshot.playing=audioRequested;
    if(audioRequested){
        strlcpy(snapshot.station,nowPlayingName,sizeof(snapshot.station));
        if(radio::validStreamUrl(nowPlayingUrl))strlcpy(snapshot.url,nowPlayingUrl,sizeof(snapshot.url));
    }
    snapshot.vol=radio::volume()*10;snapshot.muted=radio::muted();
    snapshot.eq=static_cast<unsigned>(radio::eq());snapshot.sleepMin=sleepTimer.remainingMinCeil(now);
    snapshot.rec=radio::recording();snapshot.theme=currentTheme;
    for(unsigned i=0;i<preset_slots::Table::capacity;++i){
        const auto* slot=presets.get(i);
        if(!slot->occupied)continue;
        unsigned j=0;
        for(;slot->name[j]&&j+1<sizeof(snapshot.presets[i]);++j){
            const unsigned char c=slot->name[j];
            snapshot.presets[i][j]=c>=32&&c<=126?c:'?';
        }
        if(!j)strlcpy(snapshot.presets[i],"RADIO",sizeof(snapshot.presets[i]));
    }
    const auto stats=radio::stats();
    snapshot.buffered=stats.buffered;snapshot.capacity=stats.bufferCapacity;
    snapshot.underruns=stats.underruns;snapshot.reconnects=stats.reconnects;
    const bool refreshMetrics=audioRequested&&now-lastMetricsAt>=2000;
    if(!posted||refreshMetrics||memcmp(snapshot.presets,last.presets,sizeof(snapshot.presets))||
       strcmp(snapshot.station,last.station)||strcmp(snapshot.url,last.url)||
       snapshot.playing!=last.playing||snapshot.vol!=last.vol||snapshot.muted!=last.muted||
       snapshot.eq!=last.eq||snapshot.sleepMin!=last.sleepMin||snapshot.rec!=last.rec||snapshot.theme!=last.theme){
        if(catalog::publishRemoteState(snapshot)){posted=true;last=snapshot;lastMetricsAt=now;}
    }
}

void updatePlaybackUi(uint32_t now) {
    static bool wasRecording=false;
    const bool recording=radio::recording();
    if(recording!=wasRecording){
        if(recording){
            char msg[32];snprintf(msg,sizeof(msg),"REC %s",radio::recordingFile()+3);
            setNotice(msg);
        } else {
            if(browserTab==sdBrowserTab())refreshSdTracks();
            setNotice(radio::recordingFailed()?"REC SD ERROR":"REC SAVED");
        }
        wasRecording=recording;
        recOpening=false;
    } else if(recOpening&&!radio::recordingPending()){
        setNotice(radio::recordingFailed()?"REC SD ERROR":"REC CANCELED");recOpening=false;
    }
    if(radio::pollSdTracks(sdTracks,sdTrackCount)){sdScanning=false;dirty=true;}

    char latest[96]={};
    if(audioRequested){
        radio::streamTitle(latest,sizeof(latest));
        if(waitingForRelayTitle&&(strcmp(polledTitle,titleAtTune)||now-lastTuneAt>=8000))waitingForRelayTitle=false;
        if(!latest[0]&&!waitingForRelayTitle&&radio::stats().relayActive)
            strlcpy(latest,polledTitle,sizeof(latest));
    }
    if(strcmp(trackTitle,latest)){
        strlcpy(trackTitle,latest,sizeof(trackTitle));
        titleStartedAt=now;dirty=true;
    }
}

static void present() {
    auto audio=radio::stats();
    auto& d=M5Cardputer.Display;
    if(!canvasReady)return;

    const uint32_t now=millis();
    const char* activeNotice=(hudNotice[0]&&int32_t(hudNoticeUntil-now)>0)?hudNotice:"";
    const float curLon=roamer_longitude(),curLat=roamer_latitude();
    const char* regionCC=directoryCountry(curLon,curLat);

    // Recompute live projected beacons & crosshair aim lock whenever on Globe view
    if(currentView==ui::View::Globe){
        ui::computeGlobeBeacons(globeState,catalog::count(),manualMode,nowPlayingId,audioRequested,isFavId);
        globeState.inViewTotal=catalog::regionInView();
    }

    // Determine which station (if any) the right panel previews:
    // - If crosshair is locked onto a beacon, ALWAYS preview that beacon live!
    // - If user is actively exploring open Earth/Ocean with no lock, show open-earth telemetry!
    // - Otherwise (Sky mode / manual / bank focused), show roamer_selected().
    const bool skyMode=roamer_mode()!=0;
    const bool hasLock=!manualMode&&!skyMode&&globeState.aimIdx>=0&&globeState.aimIdx<int(catalog::count());
    const bool openExplore=!manualMode&&!skyMode&&globeState.exploreMode&&!hasLock;
    const unsigned displayIdx=hasLock?unsigned(globeState.aimIdx):unsigned(roamer_selected());
    const auto& cur=catalog::get(displayIdx);
    const bool isTargetPlaying=audioRequested&&nowPlayingId[0]&&(manualMode?!strcmp(nowPlayingId,"manual"):favorites::sameId(cur.id,nowPlayingId));
    const bool playingDiff=audioRequested&&nowPlayingId[0]&&!isTargetPlaying;

    const int64_t utcEpoch=time(nullptr);
    ui::HudModel hud={
        currentBankLabel(),
        displayIdx,
        catalog::count(),
        manualMode?"TEST STREAM":cur.displayName,
        manualMode?"LOCAL":cur.country,
        manualMode?"MP3":cur.genre,
        manualMode?ROAMER_BITRATE_HINT:cur.bitrate,
        manualMode?1u:catalog::stationCluster(displayIdx),
        manualMode?(roamer_favorites()&1)!=0:isFavId(cur.id),
        hasLock,
        isTargetPlaying,
        openExplore,
        regionCC,
        curLon,
        curLat,
        globeState.inViewTotal,
        globeState.scanning,
        economyMode,
        radio::relayConfigured(),
        manualMode,
        network::status(),
        nowPlayingName,
        playingDiff,
        activeNotice,
        receiveKbps,
        pcmPerSecond,
        eqPhase,
        audio,
        utcEpoch,
        utcEpoch>=1700000000&&currentView==ui::View::Globe?solar::subsolarPoint(utcEpoch):solar::SunPos{},
        !manualMode&&cur.hasGeo?cur.lon:NAN,
        !manualMode&&cur.hasGeo?cur.lat:NAN,
        trackTitle,now-titleStartedAt,now,
        sleepTimer.remainingMinCeil(now),radio::recording()
    };

    if(currentView==ui::View::Clock){
        ui::composeClockScreen(screenBuf,hud);
        screenBuf.pushSprite(&d,0,0);
        return;
    }
    if(currentView==ui::View::Diagnostics){
        ui::composeDiagnosticsScreen(screenBuf,hud);
        screenBuf.pushSprite(&d,0,0);
        return;
    }
    if(currentView==ui::View::Help){
        ui::composeHelpScreen(screenBuf);
        screenBuf.pushSprite(&d,0,0);
        return;
    }
    if(currentView==ui::View::Browser){
        const char* tabNames[16]={};
        unsigned tc=totalBrowserTabs();
        for(unsigned i=0;i<catalog::bankCount();++i)tabNames[i]=catalog::bankName(i);
        tabNames[catalog::bankCount()]="FAVS";
        tabNames[catalog::bankCount()+1]=(catalogView==CatalogView::Search)?"SEARCH":"AREA";
        tabNames[sdBrowserTab()]="SD";
        ui::BrowserItem items[radio::sdTrackLimit];
        unsigned ic=0;
        buildBrowserItems(browserTab,items,ic);
        if(ic&&browserCursor>=ic)browserCursor=ic-1;
        ui::composeBrowserScreen(screenBuf,tabNames,tc,browserTab,items,ic,browserCursor,nowPlayingName,audio,browserTab==sdBrowserTab(),sdScanning,activeNotice);
        screenBuf.pushSprite(&d,0,0);
        return;
    }
    if(currentView==ui::View::Search){
        ui::BrowserItem items[favorites::capacity];
        unsigned ic=0;
        if(searchExecuted&&catalogView==CatalogView::Search){
            unsigned n=catalog::count();
            if(n>favorites::capacity)n=favorites::capacity;
            for(unsigned i=0;i<n;++i){
                const auto& s=catalog::get(i);
                items[i]={s.displayName,s.country,s.bitrate,isFavId(s.id),
                          audioRequested&&favorites::sameId(s.id,nowPlayingId)};
            }
            ic=n;
        }
        if(ic&&searchCursor>=ic)searchCursor=ic-1;
        const bool onlineScope=radio::relayConfigured()&&network::status()==network::Connected;
        ui::composeSearchScreen(screenBuf,searchQuery,searchEditing,onlineScope,searchTotal,searchOffset,
                                searchExecuted,items,ic,searchCursor,nowPlayingName,audio,activeSearchGen!=0);
        screenBuf.pushSprite(&d,0,0);
        return;
    }

    // View::Globe — 100% off-screen composed into 4-bit M5Canvas, then atomically blitted!
    roamer_render();
    // Pulse broadcast ring gently on the playing beacon when on-screen
    bool playingBeaconVisible=false;
    for(unsigned i=0;i<globeState.count;++i)
        if(globeState.beacons[i].visible&&globeState.beacons[i].isPlaying){playingBeaconVisible=true;break;}
    static int64_t lastSolarMinute=-1;
    const int64_t solarMinute=hud.utcEpoch>=1700000000?hud.utcEpoch/60:-1;
    const bool redrawGlobe=globeNeedsPush||roamer_dirty_x()==0||playingBeaconVisible||solarMinute!=lastSolarMinute;
    lastSolarMinute=solarMinute;
    if(redrawGlobe){
        ui::composeGlobe(screenBuf,globeState,hud,currentTheme);
        globeNeedsPush=false;
    }
    ui::composeRightPanel(screenBuf,hud);

    if(redrawGlobe){
        screenBuf.pushSprite(&d,0,0);
    } else {
        // Atomic partial blit of ONLY the right 105x135 HUD panel — ZERO flicker!
        d.setClipRect(135,0,ROAMER_WIDTH-135,ROAMER_HEIGHT);
        screenBuf.pushSprite(&d,0,0);
        d.clearClipRect();
    }
}

void setup() {
    setCpuFrequencyMhz(240);
    auto cfg=M5.config();
    cfg.internal_mic=false;
    cfg.internal_imu=false;
    cfg.internal_rtc=false;
    cfg.internal_spk=true;
    M5Cardputer.begin(cfg,true);
    M5Cardputer.Speaker.end();
    M5Cardputer.Display.setRotation(1);
    M5Cardputer.Display.setBrightness(power::ACTIVE_BRIGHTNESS);
    prefs.begin("pixelroamer",false);
    currentTheme=prefs.getUChar("theme",ui::THEME_CLASSIC)%ui::THEME_COUNT;
    canvasReady=ui::initCanvas(screenBuf,currentTheme);
    lastInteraction=millis();
    roamer_init();
    manualMode=strlen(ROAMER_STREAM_URL)>0;
    if(manualMode){roamer_catalog_begin(1);roamer_station_set(0,"TEST STREAM","LOCAL TEST","MP3",0,0,0);}
    economyMode=prefs.getBool("economy",true);radio::setEconomy(economyMode);
    radio::setVolume(prefs.getUChar("volume",roamer_audio::defaultVolume));
    radio::setEq(static_cast<EqPreset>(prefs.getUChar("eq",0)));
    if(prefs.getType("slots")==PT_BLOB){
        const size_t size=prefs.getBytesLength("slots");
        if(size&&size<=14000){
            std::unique_ptr<char[]> data(new(std::nothrow) char[size]);
            if(data&&prefs.getBytes("slots",data.get(),size)==size&&data[size-1]==0)presets.deserialize(data.get());
        }
    } else if(prefs.getType("slots")==PT_STR){
        presets.deserialize(prefs.getString("slots","").c_str());
    }
    roamer_volume(radio::volume()*10,radio::muted());
    migrateFavoriteBadges();
    refreshFavCache();
    const String last=prefs.getString("stationId","");
    if(!manualMode&&last.length()){
        unsigned b=0,idx=0;
        if(catalog::findPreset(last.c_str(),b,idx)){
            catalog::useBank(b);
            catalogView=CatalogView::Bank;
            installCatalogToGlobe("",int(idx));
        } else if(isFavId(last.c_str())&&loadFavoriteView()){
            installCatalogToGlobe(last.c_str());
        } else {
            catalog::loadNearbyLocal(roamer_longitude(),roamer_latitude(),24);
            catalogView=CatalogView::Directory;
            installCatalogKeepCamera();
        }
    } else if(!manualMode){
        catalog::loadNearbyLocal(roamer_longitude(),roamer_latitude(),24);
        catalogView=CatalogView::Directory;
        installCatalogKeepCamera();
    } else {
        syncGlobeFavBadges();
    }
    Serial.begin(115200);
    audioReady=radio::begin();
    relayPreferred=prefs.getBool("relay",strlen(ROAMER_RELAY_URL)>0||radio::relayConfigured());
    radio::setRelay(ROAMER_RELAY_URL,relayPreferred);
    network::begin(ROAMER_WIFI_SSID,ROAMER_WIFI_PASSWORD);
    audioConfigured=network::configured();
    roamer_network_status(network::status());
    if(!audioReady)roamer_audio_status(7,0,0);
    Serial.printf("Pixel Roamer 0.25\n");
}

void loop() {
    M5Cardputer.update();
    auto& kb=M5Cardputer.Keyboard;
    const uint32_t now=millis();
    static bool releaseSettingsKeys=false;
    serviceRemote(now);
    radio::setVolumeScale(sleepTimer.volumeScale(now));
    if(sleepTimer.pollExpired(now)){
        stopPlayback();radio::setVolumeScale(1.0f);
        sleepScreenOff=true;screenOff=true;currentBrightness=0;
        M5Cardputer.Display.setBrightness(0);
    }
    updatePlaybackUi(now);
    if(sleepScreenOff&&network::active()&&!kb.isPressed()){delay(50);return;}
    if(sleepScreenOff&&network::active()&&kb.isPressed())sleepScreenOff=false;
    if(network::update()){
        releaseSettingsKeys=true;
        lastInteraction=now;screenOff=false;dirty=true;globeNeedsPush=true;previousKeys=0;
        roamer_invalidate_scene();
        currentBrightness=power::ACTIVE_BRIGHTNESS;
        M5Cardputer.Display.setBrightness(currentBrightness);
        audioConfigured=network::configured();
        roamer_network_status(network::status());
        network::render();delay(5);return;
    }
    if(releaseSettingsKeys){
        if(!kb.isPressed())releaseSettingsKeys=false;
        previousKeys=0;delay(5);return;
    }

    auto& kstate=kb.keysState();
    const bool anyPressed=kb.isPressed();

    // Wake screen on keypress; allow blind [ / ] volume & M mute to act IMMEDIATELY!
    if(anyPressed&&screenOff){
        sleepScreenOff=false;
        lastInteraction=now;screenOff=false;dirty=true;globeNeedsPush=true;
        currentBrightness=power::ACTIVE_BRIGHTNESS;
        M5Cardputer.Display.setBrightness(currentBrightness);
        if(wifiDozing){WiFi.setSleep(false);wifiDozing=false;}
        bool blindAct=false;
        if(kb.isKeyPressed('[')||kb.isKeyPressed(']')){
            const int step=radio::volume()+int(kb.isKeyPressed(']'))-int(kb.isKeyPressed('['));
            if(step>=0&&step<=roamer_audio::maxVolume&&step!=radio::volume()){
                radio::setVolume(step);
                volumeSavePending=true;volumeChangedAt=now;
                roamer_volume(radio::volume()*10,radio::muted());
            }
            blindAct=true;
        }
        for(char c:kstate.word){
            if(controls::lowerLetter(c)=='m'){
                radio::setMuted(!radio::muted());
                roamer_volume(radio::volume()*10,radio::muted());
                blindAct=true;break;
            }
        }
        lastRepeat=now;
        previousKeys=blindAct?((1ull<<21)|(1ull<<22)|(1ull<<23)):~0ull;
        delay(5);return;
    }
    if(anyPressed){
        lastInteraction=now;
        if(wifiDozing){WiFi.setSleep(false);wifiDozing=false;}
    }

    // Once Wi-Fi comes online with LAN relay, enrich the initial globe view with 24 live beacons!
    if(!initialGlobePopulated&&!manualMode&&currentView==ui::View::Globe&&
       radio::relayConfigured()&&network::status()==network::Connected&&!anyPressed){
        initialGlobePopulated=true;
        if(catalogView==CatalogView::Directory){
            scanCurrentViewport(catalog::DirectoryPage::First,false);
        }
    }

    // Dedicated text-input handler while typing in Search view.
    if(currentView==ui::View::Search&&searchEditing){
        bool chars[128]={};
        for(char c:kstate.word)if(static_cast<unsigned char>(c)<128)chars[static_cast<unsigned char>(c)]=true;
        if(kstate.tab&&!searchPrevTab){
            currentView=ui::View::Globe;globeNeedsPush=true;dirty=true;
            releaseSettingsKeys=true;
        } else if(kstate.enter&&!searchPrevEnter){
            runSearch(0);dirty=true;
        } else if(kstate.del&&!searchPrevDel){
            size_t len=strlen(searchQuery);
            if(len){searchQuery[len-1]=0;dirty=true;}
        } else if(kstate.space&&!searchPrevChars[' ']){
            size_t len=strlen(searchQuery);
            if(len>0&&len+1<sizeof(searchQuery)&&searchQuery[len-1]!=' '){
                searchQuery[len]=' ';searchQuery[len+1]=0;dirty=true;
            }
            chars[' ']=true;
        } else {
            for(char c:kstate.word){
                unsigned char ch=static_cast<unsigned char>(c);
                if(ch>=32&&ch<127&&!searchPrevChars[ch]){
                    size_t len=strlen(searchQuery);
                    if(len+1<sizeof(searchQuery)){searchQuery[len]=c;searchQuery[len+1]=0;dirty=true;}
                }
            }
        }
        memcpy(searchPrevChars,chars,sizeof(chars));
        searchPrevEnter=kstate.enter;searchPrevDel=kstate.del;searchPrevTab=kstate.tab;
        previousKeys=0;
    } else {
        auto letterPressed=[&](char target){
            for(char c:kstate.word)if(controls::lowerLetter(c)==target)return true;
            return false;
        };
        uint64_t keys=0;
        if(anyPressed){
            if(kb.isKeyPressed(','))keys|=1ull<<LEFT;
            if(kb.isKeyPressed('/'))keys|=1ull<<RIGHT;
            if(kb.isKeyPressed(';'))keys|=1ull<<UP;
            if(kb.isKeyPressed('.'))keys|=1ull<<DOWN;
            if(letterPressed('n'))keys|=1ull<<NEXT;
            if(letterPressed('p'))keys|=1ull<<PREVIOUS;
            if(letterPressed('g'))keys|=1ull<<TOGGLE_SCENE;
            if(letterPressed('f'))keys|=1ull<<FAVORITE;
            if(kstate.enter)keys|=1ull<<FOCUS;
            if(kstate.space)keys|=1ull<<AUDIO_NOTICE;
            if(kb.isKeyPressed('=')||kb.isKeyPressed('+'))keys|=1ull<<ZOOM_IN;
            if(kb.isKeyPressed('-'))keys|=1ull<<ZOOM_OUT;
            if(letterPressed('b'))keys|=1ull<<13;
            if(letterPressed('v'))keys|=1ull<<(kstate.shift?25:14);
            if(letterPressed('h'))keys|=1ull<<15;
            if(letterPressed('w'))keys|=1ull<<16;
            if(letterPressed('d'))keys|=1ull<<17;
            if(letterPressed('t'))keys|=1ull<<18;
            if(letterPressed('l'))keys|=1ull<<19;
            if(letterPressed('q'))keys|=1ull<<20;
            if(kb.isKeyPressed('['))keys|=1ull<<21;
            if(kb.isKeyPressed(']'))keys|=1ull<<22;
            if(letterPressed('m'))keys|=1ull<<23;
            if(letterPressed('k'))keys|=1ull<<24;
            if(letterPressed('r'))keys|=1ull<<26;
            if(letterPressed('c'))keys|=1ull<<27;
            if(letterPressed('s'))keys|=1ull<<28;
            if(kstate.tab)keys|=1ull<<29;
            if(kstate.del)keys|=1ull<<30;
            if(letterPressed('x'))keys|=1ull<<31;
            if(letterPressed('z'))keys|=1ull<<32;
            if(letterPressed('o'))keys|=1ull<<33;
            if(letterPressed('u'))keys|=1ull<<34;
            if(letterPressed('e'))keys|=1ull<<35;
            if(letterPressed('j'))keys|=1ull<<36;
            constexpr char symbols[]="!@#$%^&*(";
            for(char key:kstate.word){
                if(key>='1'&&key<='9')keys|=1ull<<(37+key-'1');
                else if(const char* symbol=key?strchr(symbols,key):nullptr)
                    keys|=1ull<<(46+unsigned(symbol-symbols));
            }
        }
        const uint64_t newlyPressed=keys&~previousKeys;
        const bool repeat=now-lastRepeat>=80;

        // Global volume & mute keys (work in EVERY view, with NVS write debounce!)
        const uint64_t volumeKeys=(newlyPressed|(repeat?keys:0))&((1ull<<21)|(1ull<<22));
        if(volumeKeys){
            const int step=radio::volume()+bool(volumeKeys&(1ull<<22))-bool(volumeKeys&(1ull<<21));
            if(step>=0&&step<=roamer_audio::maxVolume&&step!=radio::volume()){
                radio::setVolume(step);
                volumeSavePending=true;volumeChangedAt=now;
                dirty=true;
            }
        }
        if(newlyPressed&(1ull<<23)){radio::setMuted(!radio::muted());dirty=true;}
        if(newlyPressed&(1ull<<32))setTheme((currentTheme+1)%ui::THEME_COUNT,now);
        roamer_volume(radio::volume()*10,radio::muted());

        if(newlyPressed&(1ull<<33))sleepNotice(sleepTimer.cycle(now));
        if(newlyPressed&(1ull<<35))setEq(static_cast<EqPreset>((unsigned(radio::eq())+1)%unsigned(EqPreset::Count)));
        if(newlyPressed&(1ull<<36))toggleRecording();
        for(unsigned i=0;i<preset_slots::Table::capacity;++i){
            if(newlyPressed&(1ull<<(46+i)))usePreset(i,true);
            else if(newlyPressed&(1ull<<(37+i)))usePreset(i,kstate.shift);
        }

        // Global view / utility keys
        if(newlyPressed&(1u<<16)){
            stopPlayback();
            currentView=ui::View::Globe;
            network::open();network::render();previousKeys=keys;dirty=true;return;
        }
        if(newlyPressed&(1ull<<34)){
            currentView=currentView==ui::View::Clock?ui::View::Globe:ui::View::Clock;
            globeNeedsPush=true;dirty=true;
        } else if(newlyPressed&(1u<<17)){
            currentView=(currentView==ui::View::Diagnostics)?ui::View::Globe:ui::View::Diagnostics;
            globeNeedsPush=true;dirty=true;
        } else if(newlyPressed&(1u<<15)){
            currentView=(currentView==ui::View::Help)?ui::View::Globe:ui::View::Help;
            globeNeedsPush=true;dirty=true;
        } else if(newlyPressed&(1u<<27)){
            if(currentView==ui::View::Browser){currentView=ui::View::Globe;globeNeedsPush=true;dirty=true;}
            else openBrowser();
        } else if((newlyPressed&(1u<<28))&&!manualMode){
            currentView=ui::View::Search;
            searchEditing=true;
            memset(searchPrevChars,0,sizeof(searchPrevChars));
            searchPrevChars['s']=true;searchPrevChars['S']=true;
            searchPrevEnter=kstate.enter;searchPrevDel=kstate.del;searchPrevTab=kstate.tab;
            dirty=true;
        } else if((newlyPressed&(1u<<29))&&currentView!=ui::View::Globe){
            currentView=ui::View::Globe;globeNeedsPush=true;dirty=true;
        } else if(newlyPressed&(1u<<20)){
            economyMode=!economyMode;radio::setEconomy(economyMode);
            prefs.putBool("economy",economyMode);
            setNotice(economyMode?"ECO AAC MODE":"STD STREAM");
            if(audioRequested&&!radio::stats().localFile)audioRequested=startSelected();
        } else if(newlyPressed&(1u<<26)){
            if(radio::relayConfigured()||strlen(ROAMER_RELAY_URL)>0){
                relayPreferred=!relayPreferred;
                radio::setRelay(ROAMER_RELAY_URL,relayPreferred);
                prefs.putBool("relay",relayPreferred);
                setNotice(relayPreferred?"RELAY MODE":"DIRECT MODE");
                if(audioRequested&&!radio::stats().localFile)audioRequested=startSelected();
            } else {
                setNotice("NO /RELAY.TXT");
            }
        } else if(newlyPressed&(1u<<19)){
            audioRequested=radio::testStream(ROAMER_LAB_STREAM_URL);
            currentView=ui::View::Diagnostics;dirty=true;
        } else if(newlyPressed&(1u<<18)){
            audioRequested=radio::testTone();
            currentView=ui::View::Diagnostics;dirty=true;
        } else if(currentView==ui::View::Browser){
            const unsigned tc=totalBrowserTabs(),oldTab=browserTab;
            if(newlyPressed&(1u<<LEFT)){browserTab=(browserTab+tc-1)%tc;browserCursor=0;dirty=true;}
            if(newlyPressed&(1u<<RIGHT)){browserTab=(browserTab+1)%tc;browserCursor=0;dirty=true;}
            if(browserTab==sdBrowserTab()&&browserTab!=oldTab)refreshSdTracks();
            const unsigned n=browserItemCount(browserTab);
            if(n&&((newlyPressed&(1u<<UP))||(repeat&&(keys&(1u<<UP))))){browserCursor=(browserCursor+n-1)%n;dirty=true;}
            if(n&&((newlyPressed&(1u<<DOWN))||(repeat&&(keys&(1u<<DOWN))))){browserCursor=(browserCursor+1)%n;dirty=true;}
            if(newlyPressed&(1u<<FOCUS)){tuneFromBrowser();}
            if(newlyPressed&(1u<<AUDIO_NOTICE)){
                if(audioRequested&&radio::stats().state!=radio::State::Error){stopPlayback();dirty=true;}
                else tuneFromBrowser();
            }
            if((newlyPressed&(1u<<FAVORITE))&&n&&browserTab!=sdBrowserTab()){
                if(browserTab<catalog::bankCount()){
                    toggleFavStation(catalog::bankStation(browserTab,browserCursor));
                } else if(browserTab==catalog::bankCount()&&browserCursor<favCacheCount){
                    catalog::Station tmp={favCache[browserCursor].id,favCache[browserCursor].displayName,
                        favCache[browserCursor].displayName,favCache[browserCursor].country,
                        favCache[browserCursor].genre,favCache[browserCursor].lon,favCache[browserCursor].lat,
                        favCache[browserCursor].hasGeo!=0,favCache[browserCursor].bitrate,favCache[browserCursor].routeCount,
                        {favCache[browserCursor].urls[0],favCache[browserCursor].urls[1],""}};
                    toggleFavStation(tmp);
                } else if(catalogView==CatalogView::Directory||catalogView==CatalogView::Search){
                    toggleFavStation(catalog::get(browserCursor));
                }
                syncGlobeFavBadges();dirty=true;
            }
        } else if(currentView==ui::View::Search){
            const unsigned n=(searchExecuted&&catalogView==CatalogView::Search)?catalog::count():0;
            if(newlyPressed&(1u<<30)){
                if(activeSearchGen){catalog::cancelExploreRelayAsync();activeSearchGen=0;}
                searchEditing=true;dirty=true;
            }
            if(n&&((newlyPressed&(1u<<UP))||(repeat&&(keys&(1u<<UP))))){searchCursor=(searchCursor+n-1)%n;dirty=true;}
            if(n&&((newlyPressed&(1u<<DOWN))||(repeat&&(keys&(1u<<DOWN))))){searchCursor=(searchCursor+1)%n;dirty=true;}
            if((newlyPressed&(1u<<LEFT))&&searchOffset>=12){runSearch(searchOffset-12);dirty=true;}
            if((newlyPressed&(1u<<RIGHT))&&searchOffset+12<searchTotal){runSearch(searchOffset+12);dirty=true;}
            if((newlyPressed&(1u<<FOCUS))&&n){
                roamer_select(int(searchCursor));
                if(network::status()!=network::Connected){network::open();network::render();}
                else if(audioReady)audioRequested=startSelected();
                dirty=true;
            }
            if((newlyPressed&(1u<<FAVORITE))&&n){
                toggleFavStation(catalog::get(searchCursor));
                syncGlobeFavBadges();dirty=true;
            }
            if(newlyPressed&(1u<<AUDIO_NOTICE)){
                if(audioRequested&&radio::stats().state!=radio::State::Error){stopPlayback();dirty=true;}
                else if(n){roamer_select(int(searchCursor));if(audioReady)audioRequested=startSelected();dirty=true;}
            }
        } else if(currentView==ui::View::Clock){
            if(newlyPressed&(1ull<<AUDIO_NOTICE)){
                if(audioRequested)stopPlayback();
                else if(nowPlayingUrl[0]){
                    audioRequested=radio::validStreamUrl(nowPlayingUrl)?radio::play(nowPlayingUrl,nowPlayingBitrate):
                        radio::playFile(nowPlayingUrl);
                } else if(audioReady)audioRequested=startSelected();
                dirty=true;
            }
        } else if(currentView==ui::View::Globe){
            if((newlyPressed&(1u<<31))&&!manualMode){
                randomTeleport();
            }
            // Manual region refresh / pagination (B = scan now, V / Shift+V = next/prev 24)
            if((newlyPressed&((1u<<13)|(1u<<14)|(1u<<25)))&&!manualMode){
                auto s=radio::stats();
                const auto page=newlyPressed&(1u<<25)?catalog::DirectoryPage::Previous:
                    newlyPressed&(1u<<14)?catalog::DirectoryPage::Next:catalog::DirectoryPage::First;
                const bool lanOk=radio::relayConfigured()&&network::status()==network::Connected;
                if(lanOk){
                    explorePending=false;
                    scanCurrentViewport(page,true);
                } else if(s.idle&&(!audioRequested||s.state==radio::State::Error)&&network::status()==network::Connected){
                    audioRequested=false;
                    if(!scanCurrentViewport(page,true,true))setNotice("DIR UNAVAILABLE");
                } else {
                    scanCurrentViewport(catalog::DirectoryPage::First,true);
                }
            }
            if((newlyPressed&(1ull<<24))&&!manualMode){
                explorePending=false;globeState.exploreMode=false;
                catalog::cancelExploreRelayAsync();activeExploreGen=0;globeState.scanning=false;
                if(catalogView==CatalogView::Favorites){
                    catalog::useBank(0);catalogView=CatalogView::Bank;
                    installCatalogToGlobe("");setNotice("FEATURED BANK");
                } else if(loadFavoriteView()){
                    installCatalogToGlobe("");setNotice("FAVORITES BANK");
                } else setNotice("NO FAVORITES");
            }
            for(int action=LEFT;action<=ZOOM_OUT;action++){
                if((newlyPressed&(1ull<<action))||(action<=DOWN&&repeat&&(keys&(1ull<<action)))){
                    if(action==AUDIO_NOTICE){
                        // SPACE: stop if playing, or play locked/selected station!
                        if(audioRequested&&radio::stats().state!=radio::State::Error){
                            stopPlayback();
                        } else if(network::status()!=network::Connected){
                            network::open();network::render();
                        } else if(audioReady){
                            int idx=(globeState.aimIdx>=0&&roamer_mode()==0)?globeState.aimIdx:roamer_selected();
                            audioRequested=playSelectedFromCatalog(unsigned(idx));
                        }
                        dirty=true;continue;
                    }
                    if(action==FAVORITE){
                        int idx=(globeState.aimIdx>=0&&roamer_mode()==0)?globeState.aimIdx:roamer_selected();
                        toggleFavoriteIdx(idx);dirty=true;continue;
                    }
                    if(action==FOCUS){
                        // ENTER: Confirm & tune locked beacon (or N/P previewed station)!
                        // Over open earth -> snap to nearest visible beacon (or scan area).
                        if(roamer_mode()==0&&!manualMode){
                            if(globeState.aimIdx>=0&&globeState.aimIdx<int(catalog::count())){
                                int target=globeState.aimIdx;
                                roamer_select(target);
                                if(network::status()!=network::Connected){network::open();network::render();}
                                else if(audioReady)audioRequested=playSelectedFromCatalog(unsigned(target));
                                globeNeedsPush=true;dirty=true;continue;
                            }
                            if(!globeState.exploreMode){
                                if(network::status()!=network::Connected){network::open();network::render();}
                                else if(audioReady)audioRequested=startSelected();
                                globeNeedsPush=true;dirty=true;continue;
                            }
                            if(globeState.nearestVisIdx>=0){
                                roamer_select(globeState.nearestVisIdx);
                                globeNeedsPush=true;dirty=true;continue;
                            }
                            scanCurrentViewport(catalog::DirectoryPage::First,true);
                            continue;
                        }
                        roamer_input(FOCUS);
                        if(audioReady&&network::status()==network::Connected)audioRequested=startSelected();
                        globeNeedsPush=true;dirty=true;continue;
                    }
                    if(action==ZOOM_IN&&roamer_mode()==0&&!manualMode){
                        if(globeState.aimIdx>=0&&globeState.aimIdx<int(catalog::count())){
                            const auto& ts=catalog::get(unsigned(globeState.aimIdx));
                            if(ts.hasGeo){
                                float dlon=ts.lon-roamer_longitude();
                                if(dlon>180.f)dlon-=360.f;
                                if(dlon<-180.f)dlon+=360.f;
                                float dlat=ts.lat-roamer_latitude();
                                roamer_orbit(dlon*0.75f,dlat*0.75f);
                            }
                        }
                        roamer_input(ZOOM_IN);
                        globeState.exploreMode=true;
                        explorePending=true;lastCameraMoveAt=now;
                        catalog::cancelExploreRelayAsync();activeExploreGen=0;globeState.scanning=false;
                        globeNeedsPush=true;dirty=true;continue;
                    }
                    if(action==ZOOM_OUT&&roamer_mode()==0&&!manualMode){
                        roamer_input(ZOOM_OUT);
                        globeState.exploreMode=true;
                        explorePending=true;lastCameraMoveAt=now;
                        catalog::cancelExploreRelayAsync();activeExploreGen=0;globeState.scanning=false;
                        globeNeedsPush=true;dirty=true;continue;
                    }
                    if(action>=LEFT&&action<=DOWN&&roamer_mode()==0&&!manualMode){
                        roamer_input(action);
                        globeState.exploreMode=true;
                        explorePending=true;lastCameraMoveAt=now;
                        catalog::cancelExploreRelayAsync();activeExploreGen=0;globeState.scanning=false;
                        globeNeedsPush=true;dirty=true;continue;
                    }
                    // NEXT / PREVIOUS / TOGGLE_SCENE:
                    // N/P strictly previews the next/previous station on the globe & HUD
                    // WITHOUT interrupting playback — press Enter to confirm & tune!
                    roamer_input(action);
                    if(action==NEXT||action==PREVIOUS){
                        explorePending=false;
                        globeState.exploreMode=false;
                        catalog::cancelExploreRelayAsync();activeExploreGen=0;globeState.scanning=false;
                    }
                    globeNeedsPush=true;dirty=true;
                }
            }
        }
        if(repeat||newlyPressed)lastRepeat=now;
        previousKeys=keys;
    }

    if(activeSearchGen){
        if(currentView!=ui::View::Search){
            catalog::cancelExploreRelayAsync();activeSearchGen=0;
        } else {
            unsigned total=0;
            const auto result=catalog::pollExploreRelayAsync(activeSearchGen,&total);
            if(result!=catalog::AsyncExploreStatus::Pending){
                activeSearchGen=0;
                finishSearch(result==catalog::AsyncExploreStatus::Applied,total);
            }
        }
    }
    if(activeRandomGen){
        const auto result=catalog::pollExploreRelayAsync(activeRandomGen);
        if(result!=catalog::AsyncExploreStatus::Pending){
            activeRandomGen=0;globeState.scanning=false;
            if(result!=catalog::AsyncExploreStatus::Idle)finishRandom(result==catalog::AsyncExploreStatus::Applied);
        }
    }

    // Poll background non-blocking viewport scan (stale responses are discarded automatically).
    if(activeExploreGen){
        auto st=catalog::pollExploreRelayAsync(activeExploreGen);
        if(st==catalog::AsyncExploreStatus::Applied){
            activeExploreGen=0;
            globeState.scanning=false;
            relayExploreBackoffUntil=0;
            catalogView=CatalogView::Directory;
            globeState.exploreMode=true;
            lastExploredLon=pendingExploreLon;
            lastExploredLat=pendingExploreLat;
            lastExploredZoom=pendingExploreZoom;
            installCatalogKeepCamera();
            if(pendingExploreToast)setNotice("AREA UPDATED",1400);
        } else if(st==catalog::AsyncExploreStatus::Idle){
            activeExploreGen=0;globeState.scanning=activeRandomGen!=0;dirty=true;
        } else if(st==catalog::AsyncExploreStatus::Failed){
            activeExploreGen=0;
            globeState.scanning=false;
            if(!pendingPublicExplore)relayExploreBackoffUntil=now+15000u;
            // Automatic fallback to local 108-station nearby presets so globe stays populated!
            if(pendingExplorePage==catalog::DirectoryPage::First&&
               catalog::loadNearbyLocal(roamer_longitude(),roamer_latitude(),24)){
                catalogView=CatalogView::Directory;
                globeState.exploreMode=true;
                lastExploredLon=roamer_longitude();
                lastExploredLat=roamer_latitude();
                lastExploredZoom=roamer_zoom_level();
                installCatalogKeepCamera();
                if(pendingExploreToast)setNotice("LOCAL 24 FALLBACK",1800);
            } else {
                globeNeedsPush=true;dirty=true;
                if(pendingExploreToast)setNotice(pendingPublicExplore?"DIR UNAVAILABLE":"NO MORE PAGES");
            }
        }
    }

    // Snappy auto-explore: 200 ms over fast LAN relay (350 ms offline) after pan/zoom settles!
    const uint32_t settleMs=(radio::relayConfigured()&&network::status()==network::Connected)?200u:350u;
    if(explorePending&&!activeRandomGen&&!manualMode&&currentView==ui::View::Globe&&roamer_mode()==0&&
       !anyPressed&&now-lastCameraMoveAt>=settleMs){
        explorePending=false;
        const float lon=roamer_longitude(),lat=roamer_latitude();
        const int zoom=roamer_zoom_level();
        float dlon=fabsf(lon-lastExploredLon);
        if(dlon>180.f)dlon=360.f-dlon;
        const float dlat=fabsf(lat-lastExploredLat);
        const float minMove=28.f/float(1<<(zoom<6?zoom:6));
        if(zoom!=lastExploredZoom||dlon>=minMove||dlat>=minMove*0.75f){
            scanCurrentViewport(catalog::DirectoryPage::First,false);
        }
    }

    // Debounced NVS commits (never write Flash during rapid keypresses!)
    if(volumeSavePending&&now-volumeChangedAt>=2500){
        prefs.putUChar("volume",radio::volume());
        volumeSavePending=false;
    }
    if(stationSavePending&&now-stationChangedAt>=1800){
        prefs.putString("stationId",selectedId());
        stationSavePending=false;
    }
    if(themeSavePending&&now-themeChangedAt>=1800){
        prefs.putUChar("theme",currentTheme);
        themeSavePending=false;
    }

    // Smooth 4 Hz live EQ + broadcast ripple animation (ZERO flicker via off-screen M5Canvas!)
    static uint32_t lastEq=0;
    if((currentView==ui::View::Globe||currentView==ui::View::Clock)&&!screenOff&&audioRequested&&now-lastEq>=250){
        if(radio::stats().state==radio::State::Playing&&!radio::muted()){
            eqPhase++;dirty=true;
        }
        lastEq=now;
    }
    if(!screenOff&&(currentView==ui::View::Clock||currentView==ui::View::Globe)&&trackTitle[0]&&now-lastFrame>=75)dirty=true;
    if(hudNoticeUntil&&int32_t(now-hudNoticeUntil)>=0){hudNoticeUntil=0;dirty=true;}
    if(now-lastStats>=1000){
        audioConfigured=network::configured();
        static int previousNetwork=-2;
        const int currentNetwork=network::status();
        roamer_network_status(currentNetwork);
        if(previousNetwork!=currentNetwork){dirty=true;previousNetwork=currentNetwork;}
        auto s=radio::stats();
        if(s.idle&&(s.state==radio::State::Stopped||s.state==radio::State::Error))audioRequested=false;
        static uint32_t previousReceived=0,previousFrames=0;
        const uint32_t elapsed=now-lastStats;
        receiveKbps=s.received>=previousReceived?(uint64_t)(s.received-previousReceived)*8/elapsed:0;
        pcmPerSecond=s.pcmFrames>=previousFrames?(uint64_t)(s.pcmFrames-previousFrames)*1000/elapsed:0;
        previousReceived=s.received;previousFrames=s.pcmFrames;
        const uint32_t barScale=s.sdActive?160u*1024u:(s.bufferCapacity?s.bufferCapacity:1u);
        const int barPct=static_cast<int>(s.buffered>=barScale?100u:(uint64_t(s.buffered)*100u/barScale));
        roamer_audio_status((int)s.state,barPct,s.underruns);
        if(audioRequested&&Serial&&!screenOff)Serial.printf("audio=%s mode=%s/%s buffer=%u/%u sd=%u refill=%u reconnects=%u pcm=%u spd=%u heap=%u largest=%u error=%d route=%u/%u\n",
            radio::stateName(s.state),s.relayActive?"relay":"direct",s.sdActive?"sd":"ram",s.buffered,s.bufferCapacity,s.sdBuffered,
            s.underruns,s.reconnects,s.pcmBlocks,s.playoutPermille,ESP.getFreeHeap(),
            heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),s.error,s.route,s.routeCount);
        if(!screenOff&&(currentView==ui::View::Clock||currentView==ui::View::Globe||audioRequested||lastReportedRadioState!=(int)s.state))dirty=true;
        lastReportedRadioState=(int)s.state;
        lastStats=now;
    }
    const bool streamBusy=!radio::stats().idle;
    auto powerState=power::decide(now-lastInteraction,streamBusy||network::status()==network::Connecting);
    if(sleepScreenOff){powerState.screenOff=true;powerState.brightness=0;}
    else if(currentView==ui::View::Clock){
        powerState.screenOff=false;powerState.brightness=power::DIM_BRIGHTNESS;
    }
    if(currentBrightness!=powerState.brightness){
        currentBrightness=powerState.brightness;
        M5Cardputer.Display.setBrightness(currentBrightness);
    }
    screenOff=powerState.screenOff;
    if(audioConfigured&&wifiDozing!=powerState.wifiDoze){
        WiFi.setSleep(powerState.wifiDoze);
        wifiDozing=powerState.wifiDoze;
    }
    if(dirty&&!screenOff&&!network::active()&&now-lastFrame>=55&&(currentView!=ui::View::Globe||!audioConfigured||radio::allowFrame())){
        present();
        dirty=false;lastFrame=now;
    }
    delay(screenOff?50:currentBrightness==power::DIM_BRIGHTNESS?20:5);
}
