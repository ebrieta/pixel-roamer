#include <M5Cardputer.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include "roamer.h"
#include "audio_service.h"
#include "audio_buffer.h"
#include "station_catalog.h"
#include "power_policy.h"
#include "wifi_settings.h"
#include "display_color.h"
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
display::Pixel scanline[ROAMER_WIDTH],palette565[16];
bool dirty=true,globeNeedsPush=true;
uint32_t lastRepeat=0;
uint32_t previousKeys=0;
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

// Debounced NVS persistence so adjusting volume ([ / ]) never freezes SPI Flash.
bool volumeSavePending=false,stationSavePending=false;
uint32_t volumeChangedAt=0,stationChangedAt=0;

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

// Browser state: 9 built-in banks + FAVS + ONLINE/SEARCH
unsigned browserTab=0,browserCursor=0;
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
        return prefs.putBytes(key,&record,sizeof(record))==sizeof(record);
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

bool playSelectedFromCatalog(unsigned idx) {
    if(manualMode){
        strcpy(nowPlayingId,"manual");
        ui::copyTrunc(nowPlayingName,sizeof(nowPlayingName),"TEST STREAM",28);
        return radio::play(ROAMER_STREAM_URL,ROAMER_BITRATE_HINT);
    }
    if(idx>=catalog::count())return false;
    const auto& s=catalog::get(idx);
    strcpy(nowPlayingId,s.id);
    ui::copyTrunc(nowPlayingName,sizeof(nowPlayingName),s.displayName,28);
    scheduleStationSave();
    return radio::playStation(idx);
}
bool startSelected(){return playSelectedFromCatalog(roamer_selected());}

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
void toggleFavoriteCurrent() {
    if(manualMode){
        roamer_input(FAVORITE);
        prefs.putBool("manualFavorite",(roamer_favorites()&1)!=0);
        return;
    }
    const int idx=roamer_selected();
    char prevId[37];strcpy(prevId,selectedId());
    auto res=toggleFavStation(catalog::get(idx));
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
    if(catalogView==CatalogView::Directory)return "REGION";
    if(catalogView==CatalogView::Search)return "SEARCH";
    return catalog::bankName(catalog::currentBank());
}

// Browser tab layout: [0..bankCount-1] built-in banks, [bankCount] FAVS, [bankCount+1] ONLINE
unsigned totalBrowserTabs(){return catalog::bankCount()+2;}
unsigned browserItemCount(unsigned tab) {
    if(tab<catalog::bankCount())return catalog::bankSize(tab);
    if(tab==catalog::bankCount())return favCacheCount;
    return (catalogView==CatalogView::Directory||catalogView==CatalogView::Search)?catalog::count():0;
}

void buildBrowserItems(unsigned tab,ui::BrowserItem (&items)[favorites::capacity],unsigned& countOut) {
    countOut=0;
    if(tab<catalog::bankCount()){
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
    if(catalogView==CatalogView::Bank){
        browserTab=catalog::currentBank();
        browserCursor=roamer_selected();
    } else if(catalogView==CatalogView::Favorites){
        browserTab=catalog::bankCount();
        browserCursor=roamer_selected();
    } else {
        browserTab=catalog::bankCount()+1;
        browserCursor=roamer_selected();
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
    if(network::status()!=network::Connected){
        currentView=ui::View::Globe;
        network::open();network::render();
        return;
    }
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

void runSearch(unsigned offset) {
    const bool useRelay=radio::relayConfigured()&&network::status()==network::Connected;
    searchOffset=offset;
    searchExecuted=true;
    searchCursor=0;
    if(useRelay){
        unsigned total=0;
        if(catalog::searchRelay(radio::relayUrl(),searchQuery,offset,total)){
            searchTotal=total;
            catalogView=CatalogView::Search;
            installCatalogToGlobe("",0);
            searchEditing=false;
            return;
        }
    }
    // Fallback to instant offline search across all 108 built-in presets.
    unsigned found=catalog::searchLocal(searchQuery,12);
    searchTotal=found;
    if(found){
        catalogView=CatalogView::Search;
        installCatalogToGlobe("",0);
        searchEditing=false;
    } else {
        searchEditing=true;
    }
}

static void present() {
    auto audio=radio::stats();
    auto& d=M5Cardputer.Display;
    const uint32_t now=millis();
    const char* activeNotice=(hudNotice[0]&&int32_t(hudNoticeUntil-now)>0)?hudNotice:"";
    const auto& cur=catalog::get(roamer_selected());
    const bool playingDiff=audioRequested&&nowPlayingId[0]&&!favorites::sameId(cur.id,nowPlayingId);

    ui::HudModel hud={
        currentBankLabel(),
        static_cast<unsigned>(roamer_selected()),
        catalog::count(),
        manualMode?"TEST STREAM":cur.displayName,
        manualMode?"LOCAL":cur.country,
        manualMode?"MP3":cur.genre,
        manualMode?ROAMER_BITRATE_HINT:cur.bitrate,
        manualMode?(roamer_favorites()&1)!=0:isFavId(cur.id),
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
        audio
    };

    if(currentView==ui::View::Diagnostics){ui::drawDiagnosticsScreen(d,hud);return;}
    if(currentView==ui::View::Help){ui::drawHelpScreen(d);return;}
    if(currentView==ui::View::Browser){
        const char* tabNames[16]={};
        unsigned tc=totalBrowserTabs();
        for(unsigned i=0;i<catalog::bankCount();++i)tabNames[i]=catalog::bankName(i);
        tabNames[catalog::bankCount()]="FAVS";
        tabNames[catalog::bankCount()+1]=(catalogView==CatalogView::Search)?"SEARCH":"REGION";
        ui::BrowserItem items[favorites::capacity];
        unsigned ic=0;
        buildBrowserItems(browserTab,items,ic);
        if(ic&&browserCursor>=ic)browserCursor=ic-1;
        ui::drawBrowserScreen(d,tabNames,tc,browserTab,items,ic,browserCursor,nowPlayingName,audio);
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
        ui::drawSearchScreen(d,searchQuery,searchEditing,onlineScope,searchTotal,searchOffset,
                             searchExecuted,items,ic,searchCursor,nowPlayingName,audio);
        return;
    }

    // View::Globe — left 135x135 3D pixel globe + right 105x135 redesigned M5GFX HUD
    roamer_render();
    const bool redrawGlobe=globeNeedsPush||roamer_dirty_x()==0;
    d.startWrite();
    if(redrawGlobe){
        d.setAddrWindow(0,0,135,ROAMER_HEIGHT);
        for(int y=0;y<ROAMER_HEIGHT;y++){
            for(int x=0;x<135;x++)scanline[x]=palette565[roamer_pixel_at(y*ROAMER_WIDTH+x)];
            d.writePixels(scanline,135);
        }
        ui::drawGlobeCornerOverlay(d,hud);
        globeNeedsPush=false;
    }
    ui::drawRightPanel(d,hud);
    d.endWrite();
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
    lastInteraction=millis();
    roamer_init();
    for(unsigned i=0;i<16;++i)palette565[i]=display::fromRgb(roamer_palette()[i]);
    manualMode=strlen(ROAMER_STREAM_URL)>0;
    if(manualMode){roamer_catalog_begin(1);roamer_station_set(0,"TEST STREAM","LOCAL TEST","MP3",0,0,0);}
    prefs.begin("pixelroamer",false);
    economyMode=prefs.getBool("economy",true);radio::setEconomy(economyMode);
    radio::setVolume(prefs.getUChar("volume",roamer_audio::defaultVolume));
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
            syncGlobeFavBadges();
        }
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
    Serial.printf("Pixel Roamer 0.20: %u built-in presets + 28K relay search; C browser; S search; [ ] vol; R relay; D diag.\n",catalog::totalBuiltIn());
}

void loop() {
    M5Cardputer.update();
    auto& kb=M5Cardputer.Keyboard;
    const uint32_t now=millis();
    static bool releaseSettingsKeys=false;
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

    // Wake screen first without triggering any action.
    if(anyPressed&&screenOff){
        lastInteraction=now;screenOff=false;dirty=true;globeNeedsPush=true;
        currentBrightness=power::ACTIVE_BRIGHTNESS;
        M5Cardputer.Display.setBrightness(currentBrightness);
        if(wifiDozing){WiFi.setSleep(false);wifiDozing=false;}
        previousKeys=~0u;delay(5);return;
    }
    if(anyPressed){
        lastInteraction=now;
        if(wifiDozing){WiFi.setSleep(false);wifiDozing=false;}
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
        uint32_t keys=0;
        if(anyPressed){
            if(kb.isKeyPressed(','))keys|=1u<<LEFT;
            if(kb.isKeyPressed('/'))keys|=1u<<RIGHT;
            if(kb.isKeyPressed(';'))keys|=1u<<UP;
            if(kb.isKeyPressed('.'))keys|=1u<<DOWN;
            if(letterPressed('n'))keys|=1u<<NEXT;
            if(letterPressed('p'))keys|=1u<<PREVIOUS;
            if(letterPressed('g'))keys|=1u<<TOGGLE_SCENE;
            if(letterPressed('f'))keys|=1u<<FAVORITE;
            if(kstate.enter)keys|=1u<<FOCUS;
            if(kstate.space)keys|=1u<<AUDIO_NOTICE;
            if(kb.isKeyPressed('=')||kb.isKeyPressed('+'))keys|=1u<<ZOOM_IN;
            if(kb.isKeyPressed('-'))keys|=1u<<ZOOM_OUT;
            if(letterPressed('b'))keys|=1u<<13;
            if(letterPressed('v'))keys|=1u<<(kstate.shift?25:14);
            if(letterPressed('h'))keys|=1u<<15;
            if(letterPressed('w'))keys|=1u<<16;
            if(letterPressed('d'))keys|=1u<<17;
            if(letterPressed('t'))keys|=1u<<18;
            if(letterPressed('l'))keys|=1u<<19;
            if(letterPressed('q'))keys|=1u<<20;
            if(kb.isKeyPressed('['))keys|=1u<<21;
            if(kb.isKeyPressed(']'))keys|=1u<<22;
            if(letterPressed('m'))keys|=1u<<23;
            if(letterPressed('k'))keys|=1u<<24;
            if(letterPressed('r'))keys|=1u<<26;
            if(letterPressed('c'))keys|=1u<<27;
            if(letterPressed('s'))keys|=1u<<28;
            if(kstate.tab)keys|=1u<<29;
            if(kstate.del)keys|=1u<<30;
        }
        const uint32_t newlyPressed=keys&~previousKeys;
        const bool repeat=now-lastRepeat>=90;

        // Global volume & mute keys (work in EVERY view, with NVS write debounce!)
        const uint32_t volumeKeys=(newlyPressed|(repeat?keys:0))&((1u<<21)|(1u<<22));
        if(volumeKeys){
            const int step=radio::volume()+bool(volumeKeys&(1u<<22))-bool(volumeKeys&(1u<<21));
            if(step>=0&&step<=roamer_audio::maxVolume&&step!=radio::volume()){
                radio::setVolume(step);
                volumeSavePending=true;volumeChangedAt=now;
                dirty=true;
            }
        }
        if(newlyPressed&(1u<<23)){radio::setMuted(!radio::muted());dirty=true;}
        roamer_volume(radio::volume()*10,radio::muted());

        // Global view / utility keys
        if(newlyPressed&(1u<<16)){
            radio::stop();audioRequested=false;
            currentView=ui::View::Globe;
            network::open();network::render();previousKeys=keys;dirty=true;return;
        }
        if(newlyPressed&(1u<<17)){
            currentView=(currentView==ui::View::Diagnostics)?ui::View::Globe:ui::View::Diagnostics;
            globeNeedsPush=true;dirty=true;
        } else if(newlyPressed&(1u<<15)){
            currentView=(currentView==ui::View::Help)?ui::View::Globe:ui::View::Help;
            globeNeedsPush=true;dirty=true;
        } else if((newlyPressed&(1u<<27))&&!manualMode){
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
            if(audioRequested)audioRequested=startSelected();
        } else if(newlyPressed&(1u<<26)){
            if(radio::relayConfigured()||strlen(ROAMER_RELAY_URL)>0){
                relayPreferred=!relayPreferred;
                radio::setRelay(ROAMER_RELAY_URL,relayPreferred);
                prefs.putBool("relay",relayPreferred);
                setNotice(relayPreferred?"RELAY MODE":"DIRECT MODE");
                if(audioRequested)audioRequested=startSelected();
            } else {
                setNotice("NO /relay.txt");
            }
        } else if(newlyPressed&(1u<<19)){
            audioRequested=radio::testStream(ROAMER_LAB_STREAM_URL);
            currentView=ui::View::Diagnostics;dirty=true;
        } else if(newlyPressed&(1u<<18)){
            audioRequested=radio::testTone();
            currentView=ui::View::Diagnostics;dirty=true;
        } else if(currentView==ui::View::Browser){
            const unsigned tc=totalBrowserTabs();
            if(newlyPressed&(1u<<LEFT)){browserTab=(browserTab+tc-1)%tc;browserCursor=0;dirty=true;}
            if(newlyPressed&(1u<<RIGHT)){browserTab=(browserTab+1)%tc;browserCursor=0;dirty=true;}
            const unsigned n=browserItemCount(browserTab);
            if(n&&((newlyPressed&(1u<<UP))||(repeat&&(keys&(1u<<UP))))){browserCursor=(browserCursor+n-1)%n;dirty=true;}
            if(n&&((newlyPressed&(1u<<DOWN))||(repeat&&(keys&(1u<<DOWN))))){browserCursor=(browserCursor+1)%n;dirty=true;}
            if(newlyPressed&(1u<<FOCUS)){tuneFromBrowser();}
            if(newlyPressed&(1u<<AUDIO_NOTICE)){
                if(audioRequested&&radio::stats().state!=radio::State::Error){radio::stop();audioRequested=false;dirty=true;}
                else tuneFromBrowser();
            }
            if((newlyPressed&(1u<<FAVORITE))&&n){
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
            if(newlyPressed&(1u<<30)){searchEditing=true;dirty=true;}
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
                if(audioRequested&&radio::stats().state!=radio::State::Error){radio::stop();audioRequested=false;dirty=true;}
                else if(n){roamer_select(int(searchCursor));if(audioReady)audioRequested=startSelected();dirty=true;}
            }
        } else if(currentView==ui::View::Globe){
            // Region explore: fast LAN relay works even while playing; direct HTTPS requires idle audio.
            if((newlyPressed&((1u<<13)|(1u<<14)|(1u<<25)))&&!manualMode){
                auto s=radio::stats();
                const auto page=newlyPressed&(1u<<25)?catalog::DirectoryPage::Previous:
                    newlyPressed&(1u<<14)?catalog::DirectoryPage::Next:catalog::DirectoryPage::First;
                const bool lanOk=radio::relayConfigured()&&network::status()==network::Connected;
                if(lanOk){
                    setNotice("LOADING REGION...",4000);present();
                    if(catalog::exploreRelay(radio::relayUrl(),roamer_longitude(),roamer_latitude(),page)){
                        catalogView=CatalogView::Directory;
                        installCatalogToGlobe("");setNotice("REGION READY");
                    } else setNotice("NO MORE PAGES");
                } else if(s.idle&&(!audioRequested||s.state==radio::State::Error)&&network::status()==network::Connected){
                    audioRequested=false;
                    setNotice("LOADING REGION...",6000);present();
                    if(catalog::explore(roamer_longitude(),roamer_latitude(),page)){
                        catalogView=CatalogView::Directory;
                        installCatalogToGlobe("");setNotice("REGION READY");
                    } else setNotice("DIR UNAVAILABLE");
                } else {
                    setNotice("STOP AUDIO FIRST");
                }
            }
            if((newlyPressed&(1u<<24))&&!manualMode){
                if(catalogView==CatalogView::Favorites){
                    catalog::useBank(0);catalogView=CatalogView::Bank;
                    installCatalogToGlobe("");setNotice("FEATURED BANK");
                } else if(loadFavoriteView()){
                    installCatalogToGlobe("");setNotice("FAVORITES BANK");
                } else setNotice("NO FAVORITES");
            }
            for(int action=LEFT;action<=ZOOM_OUT;action++){
                if((newlyPressed&(1u<<action))||(action<=DOWN&&repeat&&(keys&(1u<<action)))){
                    int before=roamer_selected();
                    if(action==AUDIO_NOTICE){
                        if(audioRequested&&radio::stats().state!=radio::State::Error){radio::stop();audioRequested=false;}
                        else if(network::status()!=network::Connected){network::open();network::render();}
                        else if(audioReady)audioRequested=startSelected();
                    } else if(action==FAVORITE){toggleFavoriteCurrent();dirty=true;continue;}
                    else roamer_input(action);
                    if(roamer_selected()!=before){
                        scheduleStationSave();
                        if(audioRequested&&action!=LEFT&&action!=RIGHT&&action!=UP&&action!=DOWN)
                            audioRequested=startSelected();
                    }
                    dirty=true;
                }
            }
        }
        if(repeat||newlyPressed)lastRepeat=now;
        previousKeys=keys;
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

    // Periodic 1 Hz telemetry + subtle 4 Hz live EQ animation while playing on Globe view.
    static uint32_t lastEq=0;
    if(currentView==ui::View::Globe&&!screenOff&&audioRequested&&now-lastEq>=250){
        if(radio::stats().state==radio::State::Playing&&!radio::muted()){
            eqPhase++;dirty=true;
        }
        lastEq=now;
    }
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
        if(!screenOff&&(audioRequested||lastReportedRadioState!=(int)s.state))dirty=true;
        lastReportedRadioState=(int)s.state;
        lastStats=now;
    }
    const bool streamBusy=!radio::stats().idle;
    const auto powerState=power::decide(now-lastInteraction,streamBusy||network::status()==network::Connecting);
    if(currentBrightness!=powerState.brightness){
        currentBrightness=powerState.brightness;
        M5Cardputer.Display.setBrightness(currentBrightness);
    }
    screenOff=powerState.screenOff;
    if(audioConfigured&&wifiDozing!=powerState.wifiDoze){
        WiFi.setSleep(powerState.wifiDoze);
        wifiDozing=powerState.wifiDoze;
    }
    if(dirty&&!screenOff&&!network::active()&&now-lastFrame>=66&&(currentView!=ui::View::Globe||!audioConfigured||radio::allowFrame())){
        present();
        dirty=false;lastFrame=now;
    }
    delay(screenOff?50:currentBrightness==power::DIM_BRIGHTNESS?20:5);
}
