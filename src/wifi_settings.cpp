#include "wifi_settings.h"
#include "network_clock.h"
#include <time.h>
#include <atomic>
#include "wifi_validation.h"
#include <M5Cardputer.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>

namespace network {
namespace {
Preferences settings;
String ssid,password,inputSsid,inputPassword;
bool known=false,editing=false,redraw=true;
bool previousChars[128]={},previousEnter=false,previousDelete=false,previousTab=false;
unsigned field=0;
std::atomic<bool> clockSyncStarted{false};
uint32_t connectingSince=0;
const char* error="";

void connect() {
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.begin(ssid.c_str(),password.c_str());
    known=true;connectingSince=millis();
}
}

void begin(const char* defaultSsid,const char* defaultPassword) {
    settings.begin("roamerwifi",false);
    ssid=settings.getString("ssid",defaultSsid);
    password=settings.getString("password",defaultPassword);
    WiFi.mode(WIFI_STA);
    if(ssid.length()){connect();return;}
    // Reuse the ESP Wi-Fi driver's saved network when Launcher persisted one.
    // Launcher can also keep a separate network list; W always permits explicit setup.
    wifi_config_t config={};
    if(esp_wifi_get_config(WIFI_IF_STA,&config)==ESP_OK&&config.sta.ssid[0]) {
        ssid=String(reinterpret_cast<const char*>(config.sta.ssid),
                    strnlen(reinterpret_cast<const char*>(config.sta.ssid),32));
        known=true;WiFi.setSleep(false);WiFi.setAutoReconnect(true);
        WiFi.begin();connectingSince=millis();
    }
}
static void startClockSync(){
    if(WiFi.status()==WL_CONNECTED&&!clockSyncStarted.exchange(true))
        configTime(0,0,"pool.ntp.org","time.cloudflare.com");
}
bool ensureClockSynced(uint32_t timeoutMs,CancelCheck cancelled){
    if(cancelled&&cancelled())return false;
    startClockSync();
    const uint32_t started=millis();
    while(!(cancelled&&cancelled())){
        if(time(nullptr)>=1700000000)return true;
        if(WiFi.status()!=WL_CONNECTED||millis()-started>=timeoutMs)return false;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return false;
}
bool configured(){return known;}
Status status(){
    if(WiFi.status()==WL_CONNECTED){startClockSync();return Connected;}
    if(!known)return NeedsSetup;
    if(WiFi.status()==WL_CONNECT_FAILED||WiFi.status()==WL_NO_SSID_AVAIL||
       millis()-connectingSince>=25000)return Failed;
    return Connecting;
}
bool active(){return editing;}
void open(){
    editing=true;field=0;inputSsid=ssid;
    // Always type the password explicitly; never display a saved password.
    inputPassword="";error="";redraw=true;
}
bool update(){
    auto& k=M5Cardputer.Keyboard.keysState();
    const bool consumed=editing;
    bool chars[128]={};
    for(char c:k.word)if(static_cast<unsigned char>(c)<128)chars[static_cast<unsigned char>(c)]=true;
    if(editing){
        String& value=field==0?inputSsid:inputPassword;
        if(k.tab&&!previousTab){editing=false;inputPassword="";redraw=true;}
        else if(k.enter&&!previousEnter){
            if(field==0){
                if(validSsid(inputSsid.c_str())){field=1;error="";}
                else error="SSID: 1-32 bytes";
            }else if(!validPassword(inputPassword.c_str()))error="Password: 8-63 chars, or empty";
            else {
                ssid=inputSsid;password=inputPassword;
                settings.putString("ssid",ssid);settings.putString("password",password);
                inputPassword="";connect();editing=false;
            }
            redraw=true;
        }else if(k.del&&!previousDelete){
            if(value.length())value.remove(value.length()-1);
            error="";redraw=true;
        }else for(char c:k.word){
            const unsigned char ch=c;
            if(ch>=32&&ch<127&&!previousChars[ch]&&value.length()<(field==0?32u:64u)){
                value+=c;error="";redraw=true;
            }
        }
    }
    memcpy(previousChars,chars,sizeof(chars));
    previousEnter=k.enter;previousDelete=k.del;previousTab=k.tab;
    return consumed;
}
void render(){
    if(!editing||!redraw)return;
    redraw=false;
    auto& d=M5Cardputer.Display;
    d.fillScreen(0x080f1bu);d.setTextSize(1);d.setTextWrap(false);
    d.setTextColor(0xffb454u,0x080f1bu);d.setCursor(8,8);d.print("WI-FI SETUP  /  2.4 GHz");
    d.setTextColor(0x8cd6aau,0x080f1bu);d.setCursor(8,31);
    d.print(field==0?"Network name (SSID)":"Password (hidden)");
    d.setTextColor(0xe7eddau,0x080f1bu);d.setCursor(8,48);
    if(field==0)d.print(inputSsid.substring(inputSsid.length()>34?inputSsid.length()-34:0));
    else {for(unsigned i=0;i<inputPassword.length()&&i<32;i++)d.print('*');}
    d.print('_');
    d.setCursor(8,72);d.setTextColor(0xffb454u,0x080f1bu);d.print(error);
    d.setTextColor(0x667e89u,0x080f1bu);d.setCursor(8,95);d.print("ENTER: next / save   DEL: erase");
    d.setCursor(8,109);d.print("TAB: cancel   SHIFT: capitals");
    d.setCursor(8,123);d.print("Open network: empty password");
}
}
