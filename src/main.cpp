#include <M5Cardputer.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include "roamer.h"
#include "audio_service.h"
#include "station_catalog.h"
#include "power_policy.h"
#include "wifi_settings.h"
#include "display_color.h"
#include "network_tuning.h"
#include "control_key.h"
#include "lab_stream.h"
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

Preferences prefs;
// Convert one RGB565 scanline at a time alongside the packed framebuffer.
// An explicit pixel type makes M5GFX convert native RGB565 to LCD wire order.
// uint16_t* defaults to already-swapped pixels and corrupts every palette color.
display::Pixel scanline[ROAMER_WIDTH];
bool dirty=true,statusDirty=false,listOpen=false;
display::Pixel lcdPalette[16];
char tunedId[37]={},tunedName[32]={};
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
bool manualMode=false,economyMode=true;
int lastReportedRadioState=-1;
const char* selectedId(){return manualMode?"manual":catalog::get(roamer_selected()).id;}
bool startSelected(){
    bool accepted=manualMode?radio::play(ROAMER_STREAM_URL,ROAMER_BITRATE_HINT):radio::playStation(roamer_selected());
    if(accepted){
        strlcpy(tunedId,selectedId(),sizeof(tunedId));
        strlcpy(tunedName,roamer_name(roamer_selected()),sizeof(tunedName));
        if(!manualMode)prefs.putString("stationId",tunedId);
    }
    return accepted;
}
void saveFavorites(){
    String saved=prefs.getString("savedIds","|");
    for(int i=0;i<roamer_count();i++){
        String key="|";key+=manualMode?"manual":catalog::get(i).id;key+='|';
        saved.replace(key,"|");
        if(roamer_favorites()&(1u<<i)){saved+=manualMode?"manual":catalog::get(i).id;saved+='|';}
    }
    prefs.putString("savedIds",saved);
}
void loadFavorites(){
    String saved=prefs.getString("savedIds","");uint32_t mask=0;
    for(int i=0;i<roamer_count();i++){
        String key="|";key+=manualMode?"manual":catalog::get(i).id;key+='|';
        if(saved.indexOf(key)>=0)mask|=1u<<i;
    }
    roamer_set_favorites(mask);
}

void installPage(){
    roamer_catalog_begin(catalog::count());
    for(unsigned i=0;i<catalog::count();i++){
        const auto& s=catalog::get(i);
        roamer_station_set(i,catalog::label(s),s.country,s.genre,s.lon,s.lat,s.hasGeo);
    }
    loadFavorites();
}

void tuneSelected(bool toggle){
    const bool same=audioRequested&&!strcmp(tunedId,selectedId());
    const bool test=audioRequested&&!tunedId[0];
    const bool failed=radio::stats().state==radio::State::Error;
    if((same||test)&&toggle&&!failed){
        radio::stop();audioRequested=false;
    }else if(!same||failed){
        if(network::status()!=network::Connected){network::open();network::render();}
        else if(audioReady)audioRequested=startSelected();
        else roamer_audio_status(7,0,0);
    }
}

void presentList(){
    auto& d=M5Cardputer.Display;
    int row=roamer_selected(),count=roamer_count();
    int first=row<3?0:row-2;
    if(first+5>count)first=count>5?count-5:0;
    d.startWrite();d.fillScreen(0x080f1bu);d.setTextSize(1);d.setTextWrap(false);
    d.setTextColor(0xffb454u);d.setCursor(4,3);
    d.printf("%s   %d/%d",catalog::isDirectory()?"Regional":catalog::bankName(catalog::bankIndex()),row+1,count);
    for(int i=first;i<count&&i<first+5;i++){
        int y=20+(i-first)*15;
        if(i==row)d.fillRect(0,y-2,240,14,0x253746u);
        d.setCursor(4,y);d.setTextColor(i==row?0xffb454u:0xe7eddau);
        const auto& s=catalog::get(i);
        d.printf("%c %-21.21s %c",i==row?'>':' ',catalog::label(s),(roamer_favorites()&(1u<<i))?'*':' ');
    }
    d.setCursor(4,99);d.setTextColor(0x9ccabau);
    auto state=radio::stats().state;
    if(audioRequested||state==radio::State::Error)d.printf("%s %.20s",radio::stateName(state),tunedName);
    else d.print("Select a station");
    d.setCursor(4,112);d.print("Left/Right genre   Up/Down station");
    d.setCursor(4,124);d.print("Enter tune  S stop  F save  C map");
    d.endWrite();
}

static void present(bool panelOnly=false) {
    if(diagnosticsOpen){
        auto s=radio::stats();auto& d=M5Cardputer.Display;
        d.startWrite();d.fillScreen(0x080f1bu);d.setTextSize(1);d.setTextWrap(false);
        d.setTextColor(0xffb454u,0x080f1bu);d.setCursor(5,5);
        d.printf("v0.17 %s %s CPU%u",economyMode?"ECO":"STD",s.aac?"AAC":"MP3",ESP.getCpuFreqMHz());
        d.setTextColor(0xe7eddau,0x080f1bu);d.setCursor(5,20);
        d.printf("%s   WIFI %d dBm",s.toneStage==1?"TEST WAIT":s.testing?"TEST TONE":radio::stateName(s.state),WiFi.RSSI());
        d.setCursor(5,33);d.printf("BUFFER %u/%u KB  MIN %u",s.buffered/1024,64,s.minimumBuffered/1024);
        d.setCursor(5,46);d.printf("RX %u Kbps  NEED ~%u",receiveKbps,s.bitrate);
        d.setCursor(5,59);d.printf("NET REBUF %u  MAX GAP %u ms",s.underruns,s.networkGapsMs);
        d.setCursor(5,72);d.printf("PCM %u/%u frames/s",pcmPerSecond,s.pcmRate);
        d.setCursor(5,85);d.printf("PCM GAP %u ms  LATE %u",s.pcmMaxGapMs,s.pcmQueueDry);
        d.setCursor(5,98);d.printf("HEAP %u  MAX %u",ESP.getFreeHeap(),heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        d.setCursor(5,111);d.printf("ERROR %d  ROUTE %u/%u",s.error,s.route,s.routeCount);
        d.setTextColor(0x667e89u,0x080f1bu);d.setCursor(5,124);static const char* toneLabels[]={"", "T: STOPPING RADIO...", "T: 440Hz TEST RUNNING", "T: FINISHED / L: LAN MP3", "T: FAILED - SEE ERROR", "T: CANCELED"};
        d.print(s.toneStage?toneLabels[s.toneStage]:s.labStream?"LAN MP3":tunedName);
        d.endWrite();return;
    }
    if(listOpen){presentList();return;}
    // Runtime directory has no timezone rules yet; never invent a local time.
    auto audio=radio::stats();
    bool other=(audioRequested||audio.state==radio::State::Error)&&tunedName[0]&&strcmp(tunedId,selectedId())!=0;
    roamer_other_station(other?tunedName:"");
    roamer_audio_status(other?0:audioReady?(int)audio.state:7,other?-1:audio.buffered*100/(64*1024),audio.underruns);
    bool active=audio.state==radio::State::Playing||audio.state==radio::State::Rebuffer;
    roamer_station_info(-1,active&&!other?audio.bitrate:manualMode?ROAMER_BITRATE_HINT:catalog::get(roamer_selected()).bitrate);
    roamer_audio_codec(active&&!other&&audio.aac);
    int left=panelOnly?135:0;
    if(panelOnly)roamer_render_panel();else roamer_render();
    M5Cardputer.Display.startWrite();
    for(int y=0;y<ROAMER_HEIGHT;y++) {
        for(int x=left;x<ROAMER_WIDTH;x++) {
            scanline[x-left]=lcdPalette[roamer_pixel_at(y*ROAMER_WIDTH+x)];
        }
        M5Cardputer.Display.pushImage(left,y,ROAMER_WIDTH-left,1,scanline);
    }
    M5Cardputer.Display.endWrite();
}
void setup() {
    setCpuFrequencyMhz(240);
    auto cfg=M5.config();
    cfg.internal_mic=false;
    cfg.internal_spk=true;
    M5Cardputer.begin(cfg,true);
    M5Cardputer.Speaker.end();
    M5Cardputer.Display.setRotation(1);
    M5Cardputer.Display.setBrightness(power::ACTIVE_BRIGHTNESS);
    lastInteraction=millis();
    roamer_init();
    for(unsigned i=0;i<16;i++)lcdPalette[i]=display::fromRgb(roamer_palette()[i]);
    manualMode=strlen(ROAMER_STREAM_URL)>0;
    if(manualMode){roamer_catalog_begin(1);roamer_station_set(0,"TEST STREAM","LOCAL TEST","MP3",0,0,0);}
    prefs.begin("pixelroamer",false);
    economyMode=prefs.getBool("economy",true);radio::setEconomy(economyMode);
    loadFavorites();
    String last=prefs.getString("stationId","");
    if(!manualMode&&last.length()){
        bool found=false;
        for(unsigned bank=0;bank<catalog::bankCount()&&!found;bank++){
            catalog::selectBank(bank);
            for(unsigned i=0;i<catalog::count();i++)if(last==catalog::get(i).id){
                installPage();roamer_select(i);found=true;break;
            }
        }
        if(!found)catalog::selectBank(0);
    }
    Serial.begin(115200);
    audioReady=radio::begin();
    network::begin(ROAMER_WIFI_SSID,ROAMER_WIFI_PASSWORD);
    configTime(0,0,"pool.ntp.org","time.cloudflare.com");
    audioConfigured=network::configured();
    roamer_network_status(network::status());
    if(!audioReady)roamer_audio_status(7,0,0);
    Serial.println("Pixel Roamer 0.17: C station list; T local tone; L LAN MP3; W Wi-Fi; D audio diagnostics; Space play/stop; H help. No credentials are logged.");
}
void loop() {
    M5Cardputer.update();
    auto& kb=M5Cardputer.Keyboard;
    const uint32_t now=millis();
    static bool releaseSettingsKeys=false;
    if(network::update()){
        releaseSettingsKeys=true;
        lastInteraction=now;screenOff=false;dirty=true;previousKeys=0;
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
        if(letterPressed('v'))keys|=1u<<14;
        if(letterPressed('h'))keys|=1u<<15;
        if(letterPressed('w'))keys|=1u<<16;
        if(letterPressed('d'))keys|=1u<<17;
        if(letterPressed('t'))keys|=1u<<18;
        if(letterPressed('l'))keys|=1u<<19;
        if(letterPressed('q'))keys|=1u<<20;
        if(letterPressed('c'))keys|=1u<<21;
        if(letterPressed('s'))keys|=1u<<22;
    }
    const uint32_t newlyPressed=keys&~previousKeys;
    // A key wakes the display first; it cannot also change station or start audio.
    if(keys&&screenOff){
        lastInteraction=now;
        screenOff=false;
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
    if(newlyPressed&(1u<<22)){
        radio::stop();audioRequested=false;dirty=true;
    }
    if(newlyPressed&(1u<<20)){
        economyMode=!economyMode;radio::setEconomy(economyMode);
        prefs.putBool("economy",economyMode);
        if(audioRequested&&!strcmp(tunedId,selectedId()))audioRequested=startSelected();
        dirty=true;
    }
    if((newlyPressed&(1u<<21))&&!manualMode){
        listOpen=!listOpen;diagnosticsOpen=false;dirty=true;
    }
    if(newlyPressed&(1u<<19)){
        listOpen=false;tunedId[0]=0;strlcpy(tunedName,"LAN MP3",sizeof(tunedName));
        audioRequested=radio::testStream(ROAMER_LAB_STREAM_URL);diagnosticsOpen=true;dirty=true;
    }
    if(newlyPressed&(1u<<18)){listOpen=false;tunedId[0]=0;strlcpy(tunedName,"TEST TONE",sizeof(tunedName));audioRequested=radio::testTone();diagnosticsOpen=true;dirty=true;}
    if(newlyPressed&(1u<<17)){listOpen=false;diagnosticsOpen=!diagnosticsOpen;dirty=true;}
    if(newlyPressed&(1u<<15)){listOpen=false;diagnosticsOpen=false;roamer_input(15);dirty=true;}
    if((newlyPressed&((1u<<13)|(1u<<14)))&&!manualMode){
        auto state=radio::stats().state;
        // No directory TLS while the audio pipeline is playing or still shutting down.
        if(!audioRequested&&WiFi.status()==WL_CONNECTED&&(state==radio::State::Stopped||state==radio::State::Demo||state==radio::State::Error)){
            float lon=roamer_longitude(),lat=roamer_latitude();
            roamer_directory_notice(1);present();
            Serial.println("Loading directory page...");
            if(catalog::explore(lon,lat,(newlyPressed&(1u<<14))!=0)){
                installPage();listOpen=true;roamer_directory_notice(4);Serial.printf("Directory page: %u stations. N/P choose, Space play.\n",catalog::count());
            }else {roamer_directory_notice(3);Serial.println("Directory unavailable or end of pages; previous page retained.");}
            dirty=true;
        }else {roamer_directory_notice(2);dirty=true;Serial.println("Stop audio and wait for Wi-Fi before B/V directory browsing.");}
    }
    const bool repeat=now-lastRepeat>=90;
    for(int action=LEFT;action<=ZOOM_OUT;action++) {
        if((newlyPressed&(1u<<action))||
           (action<=DOWN&&repeat&&(keys&(1u<<action)))) {
            roamer_directory_notice(0);
            if(listOpen&&(action==LEFT||action==RIGHT)){
                const unsigned n=catalog::bankCount();
                unsigned bank=catalog::isDirectory()?(action==RIGHT?0:n-1):
                    (catalog::bankIndex()+(action==RIGHT?1:n-1))%n;
                catalog::selectBank(bank);installPage();
            }else if(listOpen&&(action==UP||action==DOWN)){
                roamer_input(action==UP?PREVIOUS:NEXT);
            }else if(listOpen&&action==FOCUS){
                tuneSelected(false);listOpen=false;
            }else if(action==AUDIO_NOTICE){
                tuneSelected(true);
            }else roamer_input(action);
            if(action==FAVORITE)saveFavorites();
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
        if(s.state==radio::State::Stopped&&!tunedId[0]&&s.toneStage==3)audioRequested=false;
        if(s.state==radio::State::Error)audioRequested=false;
        static uint32_t previousReceived=0,previousFrames=0;
        const uint32_t elapsed=now-lastStats;
        receiveKbps=s.received>=previousReceived?(uint64_t)(s.received-previousReceived)*8/elapsed:0;
        pcmPerSecond=s.pcmFrames>=previousFrames?(uint64_t)(s.pcmFrames-previousFrames)*1000/elapsed:0;
        previousReceived=s.received;previousFrames=s.pcmFrames;
        // Keep serial diagnostics off during idle and screen-off periods.
        if(audioRequested&&Serial&&!screenOff)Serial.printf("audio=%s buffer=%u refill=%u reconnects=%u pcm=%u heap=%u largest=%u error=%d route=%u/%u\n",
            radio::stateName(s.state),s.buffered,s.underruns,s.reconnects,s.pcmBlocks,ESP.getFreeHeap(),
            heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),s.error,s.route,s.routeCount);
        if(!screenOff&&(audioRequested||lastReportedRadioState!=(int)s.state))statusDirty=true;
        lastReportedRadioState=(int)s.state;
        lastStats=now;
    }
    const auto radioState=audioConfigured?radio::stats().state:radio::State::Demo;
    const bool streamBusy=(audioRequested&&radioState!=radio::State::Error)
        ||(radioState!=radio::State::Demo&&radioState!=radio::State::Stopped&&radioState!=radio::State::Error);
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
    // Keep the lighter list/panel responsive even on a low input queue.
    // Rate-limit globe redraws during a dip instead of hiding input indefinitely.
    const bool heavy=dirty&&!listOpen&&!diagnosticsOpen;
    const unsigned frameInterval=heavy&&audioConfigured&&!radio::allowFrame()?250:66;
    if((dirty||statusDirty)&&!screenOff&&!network::active()&&now-lastFrame>=frameInterval) {
        present(!dirty);
        statusDirty=dirty=false;lastFrame=now;
    }
    delay(screenOff?50:currentBrightness==power::DIM_BRIGHTNESS?20:5);
}
