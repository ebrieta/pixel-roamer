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
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif
#ifndef ROAMER_RELAY_URL
#define ROAMER_RELAY_URL ""
#endif

Preferences prefs;
// Use one RGB565 scanline alongside the packed framebuffer.
// An explicit pixel type makes M5GFX convert native RGB565 to LCD wire order.
// uint16_t* defaults to already-swapped pixels and corrupts every palette color.
display::Pixel scanline[ROAMER_WIDTH],palette565[16];
bool dirty=true;
uint32_t lastRepeat=0;
uint32_t previousKeys=0;
uint32_t lastFrame=0,lastStats=0;
uint32_t lastInteraction=0;
uint8_t currentBrightness=power::ACTIVE_BRIGHTNESS;
bool wifiDozing=false,screenOff=false;
bool audioConfigured=false,audioRequested=false;
bool audioReady=false;
bool diagnosticsOpen=false;
unsigned receiveKbps=0,pcmPerSecond=0;
bool manualMode=false,economyMode=true,relayPreferred=false;
enum class CatalogView : uint8_t {Seed,Directory,Favorites};
CatalogView catalogView=CatalogView::Seed;
int lastReportedRadioState=-1;
const char* selectedId(){return manualMode?"manual":catalog::get(roamer_selected()).id;}
bool startSelected(){
    return manualMode?radio::play(ROAMER_STREAM_URL,ROAMER_BITRATE_HINT):radio::playStation(roamer_selected());
}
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

void loadFavoriteBadges(FavoriteBank& bank){
    if(manualMode){
        roamer_set_favorites(prefs.getBool("manualFavorite",false));
        return;
    }
    uint32_t mask=0;
    favorites::Record record;
    for(unsigned slot=0,n=bank.slots();slot<n;++slot){
        if(!bank.read(slot,record))continue;
        for(unsigned i=0;i<catalog::count();++i)
            if(favorites::sameId(record.id,catalog::get(i).id))mask|=1u<<i;
    }
    roamer_set_favorites(mask);
}
void loadFavoriteBadges(){
    Preferences storage;
    if(!storage.begin("roamerfav",false))return;
    FavoritesNvs adapter{storage};
    FavoriteBank bank(adapter);
    loadFavoriteBadges(bank);
}
void installCatalog(const char* preferred,int fallback=0){
    roamer_catalog_begin(catalog::count());
    int selected=fallback;
    for(unsigned i=0;i<catalog::count();++i){
        const auto& s=catalog::get(i);
        roamer_station_set(i,s.displayName,s.country,s.genre,s.lon,s.lat,s.hasGeo);
        if(*preferred&&favorites::sameId(s.id,preferred))selected=i;
    }
    roamer_select(selected);
    loadFavoriteBadges();
}
bool loadFavoriteView(){
    Preferences storage;
    if(!storage.begin("roamerfav",false))return false;
    FavoritesNvs adapter{storage};
    FavoriteBank bank(adapter);
    favorites::Record record;
    bool loaded=false;
    for(unsigned i=0,n=bank.slots();i<n;++i){
        if(!bank.read(i,record))continue;
        if(!loaded){catalog::useSeeds();loaded=true;}
        catalog::addFavorite(record);
    }
    if(loaded)catalogView=CatalogView::Favorites;
    return loaded;
}
void migrateFavoriteBadges(){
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
            const auto result=bank.toggle(station);
            if(result==favorites::Result::WriteFailed)return;
        }
    }
    prefs.putBool("favoritesV1",true);
}
void toggleFavorite(){
    if(manualMode){
        roamer_input(FAVORITE);
        prefs.putBool("manualFavorite",(roamer_favorites()&1)!=0);
        return;
    }
    char previous[37];strcpy(previous,selectedId());
    const int previousIndex=roamer_selected();
    favorites::Result result=favorites::Result::WriteFailed;
    {
        Preferences storage;
        if(storage.begin("roamerfav",false)){
            FavoritesNvs adapter{storage};
            FavoriteBank bank(adapter);
            result=bank.toggle(catalog::get(previousIndex));
        }
    }
    if(result==favorites::Result::Full){roamer_directory_notice(6);return;}
    if(result!=favorites::Result::Added&&result!=favorites::Result::Removed){roamer_directory_notice(7);return;}
    if(catalogView==CatalogView::Favorites&&result==favorites::Result::Removed){
        if(!loadFavoriteView()){catalog::useSeeds();catalogView=CatalogView::Seed;roamer_directory_notice(5);}
        const int fallback=previousIndex<int(catalog::count())?previousIndex:catalog::count()-1;
        installCatalog(previous,fallback);
        prefs.putString("stationId",selectedId());
        if(audioRequested)audioRequested=startSelected();
    }else{
        roamer_input(FAVORITE);
        loadFavoriteBadges();
    }
}
void toggleFavoriteView(){
    char previous[37];strcpy(previous,selectedId());
    if(catalogView!=CatalogView::Seed){
        catalog::useSeeds();catalogView=CatalogView::Seed;roamer_directory_notice(9);
    }else{
        if(!loadFavoriteView()){roamer_directory_notice(5);return;}
        roamer_directory_notice(8);
    }
    installCatalog(previous);
    if(!favorites::sameId(previous,selectedId())){
        prefs.putString("stationId",selectedId());
        if(audioRequested)audioRequested=startSelected();
    }
}

static void present() {
    if(diagnosticsOpen){
        auto s=radio::stats();auto& d=M5Cardputer.Display;
        d.startWrite();d.fillScreen(0x080f1bu);d.setTextSize(1);d.setTextWrap(false);
        d.setTextColor(0xffb454u,0x080f1bu);d.setCursor(5,5);
        d.printf("v0.19 %s %s %s %s",economyMode?"ECO":"STD",s.aac?"AAC":"MP3",s.relayActive?"RLY":"DIR",s.sdActive?"SD1M":"RAM");
        d.setTextColor(0xe7eddau,0x080f1bu);d.setCursor(5,20);
        d.printf("%s WIFI %d",s.toneStage==1?"TEST WAIT":s.testing?"TEST TONE":radio::stateName(s.state),WiFi.RSSI());
        d.setCursor(174,20);
        if(radio::muted())d.print("MUTE");
        else d.printf("VOL %u",unsigned(radio::volume())*10);
        d.setCursor(5,33);
        if(s.sdActive)d.printf("BUF %u/%uK SD %uK MIN %u",s.buffered/1024,s.bufferCapacity/1024,s.sdBuffered/1024,s.minimumBuffered/1024);
        else d.printf("BUFFER %u/%u KB  MIN %u",s.buffered/1024,s.bufferCapacity/1024,s.minimumBuffered/1024);
        d.setCursor(5,46);d.printf("RX %u Kbps  NEED ~%u",receiveKbps,s.bitrate);
        d.setCursor(5,59);d.printf("NET REBUF %u  MAX GAP %u ms",s.underruns,s.networkGapsMs);
        d.setCursor(5,72);d.printf("PCM %u/%u  SPD %u.%03ux",pcmPerSecond,s.pcmRate,s.playoutPermille/1000,s.playoutPermille%1000);
        d.setCursor(5,85);d.printf("PCM GAP %u ms  LATE %u",s.pcmMaxGapMs,s.pcmQueueDry);
        d.setCursor(5,98);d.printf("HEAP %u  MAX %u",ESP.getFreeHeap(),heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        d.setCursor(5,111);d.printf("ERROR %d  ROUTE %u/%u",s.error,s.route,s.routeCount);
        d.setTextColor(0x667e89u,0x080f1bu);d.setCursor(5,124);static const char* toneLabels[]={"", "T: STOPPING RADIO...", "T: 440Hz TEST RUNNING", "T: FINISHED / L: LAN MP3", "T: FAILED - SEE ERROR", "T: CANCELED"};
        d.print(s.toneStage?toneLabels[s.toneStage]:s.labStream?ROAMER_LAB_STREAM_URL:roamer_name(roamer_selected()));
        d.endWrite();return;
    }
    // Runtime directory has no timezone rules yet; never invent a local time.
    auto audio=radio::stats();
    bool active=audio.state==radio::State::Playing||audio.state==radio::State::Rebuffer;
    roamer_station_info(-1,active?audio.bitrate:manualMode?ROAMER_BITRATE_HINT:catalog::get(roamer_selected()).bitrate);
    roamer_audio_codec(active&&audio.aac);
    roamer_render();
    const int dirtyX=roamer_dirty_x(),width=ROAMER_WIDTH-dirtyX;
    auto& display=M5Cardputer.Display;
    display.startWrite();
    display.setAddrWindow(dirtyX,0,width,ROAMER_HEIGHT);
    for(int y=0;y<ROAMER_HEIGHT;y++) {
        for(int x=0;x<width;x++)
            scanline[x]=palette565[roamer_pixel_at(y*ROAMER_WIDTH+dirtyX+x)];
        display.writePixels(scanline,width);
    }
    display.endWrite();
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
    loadFavoriteBadges();
    const String last=prefs.getString("stationId","");
    if(!manualMode&&last.length()){
        bool seedFound=false;
        for(unsigned i=0;i<catalog::count();i++){
            if(!favorites::sameId(last.c_str(),catalog::get(i).id))continue;
            roamer_select(i);seedFound=true;break;
        }
        if(!seedFound){
            bool saved=false;
            {
                Preferences storage;
                if(storage.begin("roamerfav",false)){
                    FavoritesNvs adapter{storage};
                    FavoriteBank bank(adapter);
                    saved=bank.find(last.c_str())>=0;
                }
            }
            if(saved&&loadFavoriteView())installCatalog(last.c_str());
        }
    }
    Serial.begin(115200);
    audioReady=radio::begin();
    // Apply compile-time or SD (/roamer-relay.txt) relay configuration after radio::begin() mounts SD.
    relayPreferred=prefs.getBool("relay",strlen(ROAMER_RELAY_URL)>0||radio::relayConfigured());
    radio::setRelay(ROAMER_RELAY_URL,relayPreferred);
    network::begin(ROAMER_WIFI_SSID,ROAMER_WIFI_PASSWORD);
    audioConfigured=network::configured();
    roamer_network_status(network::status());
    if(!audioReady)roamer_audio_status(7,0,0);
    Serial.println("Pixel Roamer 0.19: SD 1MiB ring + optional LAN relay (R); T tone; L LAN MP3; W Wi-Fi; D diag; K favorites; Space play/stop.");
}
void loop() {
    M5Cardputer.update();
    auto& kb=M5Cardputer.Keyboard;
    const uint32_t now=millis();
    static bool releaseSettingsKeys=false;
    if(network::update()){
        releaseSettingsKeys=true;
        lastInteraction=now;screenOff=false;dirty=true;previousKeys=0;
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
    // Track each logical key independently: the library's isChange() only
    // compares key counts and misses swapping keys while one remains held.
    uint32_t keys=0;
    auto& state=kb.keysState();
    auto letterPressed=[&](char target){
        for(char c:state.word)if(controls::lowerLetter(c)==target)return true;
        return false;
    };
    if(kb.isPressed()) {
        if(kb.isKeyPressed(','))keys|=1u<<LEFT;
        if(kb.isKeyPressed('/'))keys|=1u<<RIGHT;
        if(kb.isKeyPressed(';'))keys|=1u<<UP;
        if(kb.isKeyPressed('.'))keys|=1u<<DOWN;
        if(letterPressed('n'))keys|=1u<<NEXT;
        if(letterPressed('p'))keys|=1u<<PREVIOUS;
        if(letterPressed('g'))keys|=1u<<TOGGLE_SCENE;
        if(letterPressed('f'))keys|=1u<<FAVORITE;
        if(state.enter)keys|=1u<<FOCUS;
        if(state.space)keys|=1u<<AUDIO_NOTICE;
        if(kb.isKeyPressed('=')||kb.isKeyPressed('+'))keys|=1u<<ZOOM_IN;
        if(kb.isKeyPressed('-'))keys|=1u<<ZOOM_OUT;
        if(letterPressed('b'))keys|=1u<<13;
        if(letterPressed('v'))keys|=1u<<(state.shift?25:14);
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
    }
    const uint32_t newlyPressed=keys&~previousKeys;
    // A key wakes the display first; it cannot also change station or start audio.
    if(keys&&screenOff){
        lastInteraction=now;
        screenOff=false;dirty=true;
        currentBrightness=power::ACTIVE_BRIGHTNESS;
        M5Cardputer.Display.setBrightness(currentBrightness);
        if(wifiDozing){WiFi.setSleep(false);wifiDozing=false;}
        previousKeys=keys;
        delay(5);
        return;
    }
    if(keys){
        lastInteraction=now;
        if(wifiDozing){WiFi.setSleep(false);wifiDozing=false;}
    }
    if(newlyPressed&(1u<<16)){
        radio::stop();audioRequested=false;
        network::open();network::render();previousKeys=keys;dirty=true;return;
    }
    if(newlyPressed&(1u<<20)){
        economyMode=!economyMode;radio::setEconomy(economyMode);
        prefs.putBool("economy",economyMode);
        if(audioRequested)audioRequested=startSelected();
        dirty=true;
    }
    if(newlyPressed&(1u<<26)){
        if(radio::relayConfigured()||strlen(ROAMER_RELAY_URL)>0){
            relayPreferred=!relayPreferred;
            radio::setRelay(ROAMER_RELAY_URL,relayPreferred);
            prefs.putBool("relay",relayPreferred);
            if(audioRequested)audioRequested=startSelected();
        } else if(Serial){
            Serial.println("Relay not configured: put URL in /roamer-relay.txt on SD or ROAMER_RELAY_URL.");
        }
        dirty=true;
    }
    if(newlyPressed&(1u<<19)){
        audioRequested=radio::testStream(ROAMER_LAB_STREAM_URL);diagnosticsOpen=true;dirty=true;
    }
    if(newlyPressed&(1u<<18)){audioRequested=radio::testTone();diagnosticsOpen=true;dirty=true;}
    if(newlyPressed&(1u<<17)){diagnosticsOpen=!diagnosticsOpen;roamer_invalidate_scene();dirty=true;}
    if(newlyPressed&(1u<<15)){roamer_input(15);dirty=true;}
    if((newlyPressed&((1u<<13)|(1u<<14)|(1u<<25)))&&!manualMode){
        auto s=radio::stats();
        if(s.idle&&(!audioRequested||s.state==radio::State::Error)&&network::status()==network::Connected){
            audioRequested=false;
            float lon=roamer_longitude(),lat=roamer_latitude();
            roamer_directory_notice(1);present();
            Serial.println("Loading directory page...");
            const auto page=newlyPressed&(1u<<25)?catalog::DirectoryPage::Previous:
                newlyPressed&(1u<<14)?catalog::DirectoryPage::Next:catalog::DirectoryPage::First;
            if(catalog::explore(lon,lat,page)){
                catalogView=CatalogView::Directory;
                installCatalog("");roamer_directory_notice(4);Serial.printf("Directory page: %u stations. N/P choose, Space play.\n",catalog::count());
            }else {roamer_directory_notice(3);Serial.println("Directory unavailable or end of pages; previous page retained.");}
            dirty=true;
        }else {roamer_directory_notice(2);dirty=true;Serial.println("Stop audio and wait for Wi-Fi before B/V directory browsing.");}
    }
    if((newlyPressed&(1u<<24))&&!manualMode){toggleFavoriteView();dirty=true;}
    const bool repeat=now-lastRepeat>=90;
    const uint32_t volumeKeys=(newlyPressed|(repeat?keys:0))&((1u<<21)|(1u<<22));
    if(volumeKeys){
        const int step=radio::volume()+bool(volumeKeys&(1u<<22))-bool(volumeKeys&(1u<<21));
        if(step>=0&&step<=roamer_audio::maxVolume&&step!=radio::volume()){
            radio::setVolume(step);
            prefs.putUChar("volume",radio::volume());
            dirty=true;
        }
    }
    if(newlyPressed&(1u<<23)){radio::setMuted(!radio::muted());dirty=true;}
    roamer_volume(radio::volume()*10,radio::muted());
    for(int action=LEFT;action<=ZOOM_OUT;action++) {
        if((newlyPressed&(1u<<action))||
           (action<=DOWN&&repeat&&(keys&(1u<<action)))) {
            roamer_directory_notice(0);
            int before=roamer_selected();
            if(action==AUDIO_NOTICE) {
                if(audioRequested&&radio::stats().state!=radio::State::Error){radio::stop();audioRequested=false;}
                else if(network::status()!=network::Connected){network::open();network::render();}
                else if(audioReady){
                    audioRequested=startSelected();
                    if(audioRequested)prefs.putString("stationId",selectedId());
                }
                else roamer_audio_status(7,0,0);
            } else if(action==FAVORITE){toggleFavorite();dirty=true;continue;}
            else roamer_input(action);
            if(roamer_selected()!=before){
                prefs.putString("stationId",selectedId());
                if(audioRequested)audioRequested=startSelected();
            }
            dirty=true;
        }
    }
    if(repeat||newlyPressed)lastRepeat=now;
    previousKeys=keys;
    if(now-lastStats>=1000) {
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
        // Keep serial diagnostics off during idle and screen-off periods.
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
    if(dirty&&!screenOff&&!network::active()&&now-lastFrame>=66&&(diagnosticsOpen||!audioConfigured||radio::allowFrame())) {
        present();
        dirty=false;lastFrame=now;
    }
    delay(screenOff?50:currentBrightness==power::DIM_BRIGHTNESS?20:5);
}
