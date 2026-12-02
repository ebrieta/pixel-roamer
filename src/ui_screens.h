#pragma once
#include <M5Cardputer.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <string.h>
#include "audio_service.h"
#include "station_catalog.h"
#include "favorites_store.h"
#include "directory_country.h"
#include "roamer.h"
#include "wifi_settings.h"
#include "lab_stream.h"

#include "solar_time.h"
#include <time.h>

namespace ui {
#include "night_lights.inc"

// 16-entry semantic 4-bit palette shared across all 4 switchable hardware themes
// (240x135x4bpp = 16,200 bytes -> 100% zero-flicker rendering across all views).
enum ColorIdx : uint8_t {
    C_BG_DEEP   = 0,  // space / panel background
    C_BG_CARD   = 1,  // ocean / HUD card surface
    C_OCEAN_HI  = 2,  // ocean subtle highlight
    C_BORDER    = 3,  // rim / dividers / graticule
    C_LAND_DARK = 4,  // dark landmass
    C_LAND_HI   = 5,  // mid landmass & calm coastline
    C_MINT      = 6,  // HUD secondary accent (country, BUF bar, SD pill)
    C_ICE       = 7,  // crisp white/ice (HUD values, target lock brackets)
    C_AMBER     = 8,  // HUD primary accent (title, VOL bar, RLY pill) & warm beacon
    C_BG_SEL    = 9,  // list selection highlight
    C_MUTED     = 10, // muted labels & zoom >= 3 city landmarks
    C_LIGHT_LO  = 11, // 3D night-lights dim glow
    C_LIGHT_HI  = 12, // 3D night-lights bright city corridor & star tips
    C_CYAN      = 13, // live playing station wave & >NOW PLAYING
    C_CORAL     = 14, // error / mute / favorite alert
    C_BRIGHT    = 15, // incandescent star core
};

enum ThemeId : uint8_t {
    THEME_CLASSIC     = 0, // Default: classic deep-ocean teal + warm night-lights & stars
    THEME_NIGHT_ORBIT = 1, // A: midnight slate blue + champagne gold stars
    THEME_TE_MONO     = 2, // B: matte charcoal monochrome + sole International Orange focus
    THEME_PHOSPHOR    = 3, // C: obsidian dark + luminous emerald phosphor radar
    THEME_COUNT       = 4
};

static constexpr const char* THEME_NAMES[THEME_COUNT]={
    "CLASSIC", "NIGHT ORBIT", "TE MONO", "PHOSPHOR"
};

static constexpr uint32_t THEME_PALETTES[THEME_COUNT][16]={
    // 0: CLASSIC (original deep-ocean teal + amber tone, refined with night-lights!)
    {
        0x080F1Bu, 0x101E2Bu, 0x162C38u, 0x294651u,
        0x1E4B49u, 0x327062u, 0x8CD6AAu, 0xEEF4ECu,
        0xFFB454u, 0x1B394Au, 0x667E89u, 0x784E24u,
        0xD68F3Cu, 0x52D9FFu, 0xF27059u, 0xFFF5D6u
    },
    // 1: NIGHT ORBIT (A)
    {
        0x05080Fu, 0x0A111Cu, 0x0E1826u, 0x1E2E40u,
        0x121D2Bu, 0x1B2B3Eu, 0x7BCFA6u, 0xF0F5FAu,
        0xF0C274u, 0x162638u, 0x5A6F85u, 0x593E1Eu,
        0xC79144u, 0x66D9FFu, 0xF27059u, 0xFFF6DCu
    },
    // 2: TE MONO + INTERNATIONAL ORANGE (B)
    {
        0x08090Bu, 0x101215u, 0x15181Cu, 0x2B3038u,
        0x1D2026u, 0x2A3038u, 0xCBD2DCu, 0xF3F5F8u,
        0xFF5A1Fu, 0x1E2229u, 0x646C78u, 0x3F4650u,
        0x8C95A3u, 0xFF5A1Fu, 0xFF5A1Fu, 0xFFFFFFu
    },
    // 3: DARK PHOSPHOR (C)
    {
        0x040807u, 0x07100Eu, 0x0A1613u, 0x172E28u,
        0x0E1E1Au, 0x162F28u, 0x45E898u, 0xEAFAF2u,
        0x45E898u, 0x112B23u, 0x4F7064u, 0x1A593Eu,
        0x2AB06Fu, 0x72FFB8u, 0xFF7B6Bu, 0xEEFFF6u
    }
};

inline const char* themeName(uint8_t idx) {
    return THEME_NAMES[idx%THEME_COUNT];
}

inline void applyTheme(M5Canvas& c,uint8_t themeIdx) {
    const uint32_t* pal=THEME_PALETTES[themeIdx%THEME_COUNT];
    for(size_t i=0;i<16;++i)c.setPaletteColor(i,pal[i]);
}

inline bool initCanvas(M5Canvas& c,uint8_t themeIdx=THEME_CLASSIC) {
    c.setPsram(false);
    c.setColorDepth(lgfx::palette_4bit);
    if(!c.createSprite(ROAMER_WIDTH,ROAMER_HEIGHT))return false;
    applyTheme(c,themeIdx);
    c.setTextSize(1);
    c.setTextWrap(false);
    return true;
}

enum class View : uint8_t {Globe, Browser, Search, Diagnostics, Help, Clock};

struct BeaconPos {
    int16_t x=0,y=0;
    uint16_t cluster=1;
    bool visible=false;
    bool isFav=false;
    bool isPlaying=false;
};

struct GlobeFrameState {
    BeaconPos beacons[24];
    unsigned count=0;
    int aimIdx=-1;           // Station locked under crosshair, or -1 if open earth/ocean
    int nearestVisIdx=-1;    // Nearest visible station on screen (for Enter snap)
    unsigned inViewTotal=0;  // Total stations in current viewport reported by server/catalog
    bool scanning=false;     // True while auto-explore request is in flight
    bool exploreMode=false;  // True when user has panned/zoomed into live exploration
};

struct HudModel {
    const char* bankLabel;
    unsigned indexInBank;
    unsigned bankCount;
    const char* stationName;
    const char* stationCountry;
    const char* stationGenre;
    unsigned stationBitrate;
    unsigned stationCluster;
    bool isFavorite;
    bool isTargetLocked;     // True when displaying a hovered/locked station
    bool isTargetPlaying;    // True when displayed station == currently playing
    bool openExploreCard;    // True when crosshair is over open land/ocean (no lock)
    const char* cursorRegionCode;
    float cursorLon;
    float cursorLat;
    unsigned inViewTotal;
    bool scanning;
    bool economyMode;
    bool relayConfigured;
    bool isManual;
    int networkState;        // 0=setup,1=joining,2=online,3=failed
    const char* nowPlayingName;
    bool playingDifferent;
    const char* notice;
    unsigned receiveKbps;
    unsigned pcmPerSecond;
    uint8_t eqPhase;
    radio::Stats audio;
    int64_t utcEpoch;
    solar::SunPos sun;
    float stationLon,stationLat;
    const char* trackTitle;
    uint32_t titleAgeMs,uptimeMs;
    unsigned sleepMin;
    bool recording;
};

struct BrowserItem {
    const char* name;
    const char* country;
    unsigned bitrate;
    bool isFavorite;
    bool isPlaying;
};

inline void copyTrunc(char* dst,size_t dstSize,const char* src,size_t maxChars) {
    if(!dstSize)return;
    size_t cap=dstSize-1;
    if(maxChars<cap)cap=maxChars;
    size_t i=0;
    for(;src&&src[i]&&i<cap;++i)dst[i]=src[i];
    dst[i]=0;
}

inline const char* countryName(const char* cc) {
    if(!cc||!cc[0])return "WORLD";
    struct Entry {const char* code,*name;};
    static const Entry map[]={
        {"CN","CHINA"},{"JP","JAPAN"},{"HK","HONG KONG"},{"TW","TAIWAN"},
        {"KR","S. KOREA"},{"SG","SINGAPORE"},{"MY","MALAYSIA"},{"TH","THAILAND"},
        {"VN","VIETNAM"},{"ID","INDONESIA"},{"PH","PHILIPPINES"},{"IN","INDIA"},
        {"AU","AUSTRALIA"},{"NZ","NEW ZEALAND"},{"GB","UK"},{"IE","IRELAND"},
        {"FR","FRANCE"},{"DE","GERMANY"},{"NL","NETHERLANDS"},{"BE","BELGIUM"},
        {"CH","SWITZERLAND"},{"AT","AUSTRIA"},{"IT","ITALY"},{"ES","SPAIN"},
        {"PT","PORTUGAL"},{"SE","SWEDEN"},{"NO","NORWAY"},{"DK","DENMARK"},
        {"FI","FINLAND"},{"IS","ICELAND"},{"PL","POLAND"},{"CZ","CZECHIA"},
        {"HU","HUNGARY"},{"RO","ROMANIA"},{"GR","GREECE"},{"RU","RUSSIA"},
        {"TR","TURKEY"},{"UA","UKRAINE"},{"US","USA"},{"CA","CANADA"},
        {"MX","MEXICO"},{"BR","BRAZIL"},{"AR","ARGENTINA"},{"CL","CHILE"},
        {"CO","COLOMBIA"},{"PE","PERU"},{"ZA","S. AFRICA"},{"EG","EGYPT"},
        {"AE","UAE"},{"IL","ISRAEL"},{"SA","SAUDI"},{"NG","NIGERIA"},
        {"KE","KENYA"},{"CU","CUBA"},{"JM","JAMAICA"},{"PR","PUERTO RICO"},
    };
    for(const auto& e:map){
        if(e.code[0]==cc[0]&&e.code[1]==cc[1]&&cc[2]==0)return e.name;
    }
    return cc;
}

inline void formatCoord(char* dst,size_t n,float lon,float lat) {
    char ns=lat>=0?'N':'S';
    char ew=lon>=0?'E':'W';
    int alat=int(fabsf(lat)+0.5f);
    int alon=int(fabsf(lon)+0.5f);
    snprintf(dst,n,"%d%c %d%c",alat,ns,alon,ew);
}

inline void drawPill(lgfx::LovyanGFX& d,int x,int y,int w,int h,uint8_t bg,uint8_t fg,const char* label,int border=-1) {
    d.fillRoundRect(x,y,w,h,2,bg);
    if(border>=0)d.drawRoundRect(x,y,w,h,2,uint8_t(border));
    d.setTextColor(fg,bg);
    int tw=int(strlen(label))*6;
    int tx=x+(w-tw)/2;
    if(tx<x+2)tx=x+2;
    d.setCursor(tx,y+(h-7)/2);
    d.print(label);
}

inline void drawGauge(lgfx::LovyanGFX& d,int x,int y,int w,int h,unsigned pct,uint8_t fillCol,uint8_t trackCol=C_BG_CARD) {
    if(pct>100)pct=100;
    d.fillRoundRect(x,y,w,h,2,trackCol);
    d.drawRoundRect(x,y,w,h,2,C_BORDER);
    int inner=w-2;
    int fill=(inner*int(pct)+50)/100;
    if(fill>0)d.fillRect(x+1,y+1,fill,h-2,fillCol);
}

// Compute screen-space beacon positions (with golden-angle spread for overlapping
// city stations) and lock onto the closest beacon inside the radar capture ring.
inline void computeGlobeBeacons(GlobeFrameState& gs,unsigned count,bool manualMode,
                                const char* nowPlayingId,bool audioRequested,
                                bool (*isFavFn)(const char*)) {
    gs.count=count>24?24:count;
    gs.aimIdx=-1;
    gs.nearestVisIdx=-1;
    if(manualMode||roamer_mode()!=0)return;

    const int zoom=roamer_zoom_level();
    // Capture radius tightens smoothly at city zoom so dense beacons are easy to pick.
    const int captureR=zoom>=6?13:zoom>=4?15:18;
    const int captureR2=captureR*captureR;
    int bestAimD2=captureR2+1;
    int bestAnyD2=999999;

    for(unsigned i=0;i<gs.count;++i){
        auto& b=gs.beacons[i];
        b={};
        const auto& s=catalog::get(i);
        b.cluster=static_cast<uint16_t>(catalog::stationCluster(i));
        b.isFav=isFavFn?isFavFn(s.id):false;
        b.isPlaying=audioRequested&&nowPlayingId&&nowPlayingId[0]&&favorites::sameId(s.id,nowPlayingId);
        if(!s.hasGeo)continue;
        float fx=0,fy=0;
        if(!roamer_project(s.lon,s.lat,&fx,&fy))continue;

        // Screen-space golden-angle fan-out so co-located/nearby city stations
        // cleanly separate into individual pickable beacons when zoomed in.
        if(zoom>=2){
            int rank=0;
            for(unsigned j=0;j<i;++j){
                if(!gs.beacons[j].visible)continue;
                float dx=fx-float(gs.beacons[j].x);
                float dy=fy-float(gs.beacons[j].y);
                if(dx*dx+dy*dy<20.f)rank++;
            }
            if(rank>0){
                float angle=rank*2.399963f;
                float spread=(4.2f+float(zoom-2)*0.95f)*sqrtf(float(rank));
                fx+=cosf(angle)*spread;
                fy+=sinf(angle)*spread;
            }
        }
        int ix=int(fx+0.5f),iy=int(fy+0.5f);
        if(ix<2||ix>132||iy<2||iy>132)continue;
        b.x=int16_t(ix);b.y=int16_t(iy);b.visible=true;

        int dx=ix-67,dy=iy-67;
        int d2=dx*dx+dy*dy;
        if(d2<bestAnyD2){bestAnyD2=d2;gs.nearestVisIdx=int(i);}
        if(d2<=captureR2&&d2<bestAimD2){bestAimD2=d2;gs.aimIdx=int(i);}
    }
}

// Render the left 135x135 radar globe cleanly into the off-screen 4-bit M5Canvas.
inline void composeGlobe(M5Canvas& c,const GlobeFrameState& gs,const HudModel& m,uint8_t themeIdx=THEME_CLASSIC) {
    const bool skyMode=roamer_mode()!=0;
    const bool teMono=(themeIdx%THEME_COUNT)==THEME_TE_MONO;
    const int zoom=roamer_zoom_level();
    static const int radii[]={39,60,100,160,256,410,656,1050};
    const int r=radii[zoom&7];
    const int rInner2=(r>3)?(r-2)*(r-2):0;

    constexpr float RAD=3.1415926535f/180.f;
    const bool hasSun=!skyMode&&m.utcEpoch>=1700000000;
    const float sl=sinf(m.cursorLon*RAD),cl=cosf(m.cursorLon*RAD);
    const float sp=sinf(m.cursorLat*RAD),cp=cosf(m.cursorLat*RAD);
    const float sinSunLat=sinf(m.sun.latDeg*RAD),cosSunLat=cosf(m.sun.latDeg*RAD);
    const float sunLonRad=m.sun.lonDeg*RAD;
    // Work in the same Cartesian basis as the projected globe and light cloud.
    const float sunX=cosSunLat*sinf(sunLonRad),sunY=sinSunLat,sunZ=cosSunLat*cosf(sunLonRad);
    const float sunEast=sunX*cl-sunZ*sl,sunDepth=sunX*sl+sunZ*cl;
    const float sunNorth=sunY*cp-sunDepth*sp,sunFront=sunY*sp+sunDepth*cp;
    const float inverseRadius=1.0f/r;
    auto shade=[&](int dx,int dy,uint8_t color){
        if(!hasSun||(color!=C_BG_CARD&&color!=C_OCEAN_HI&&color!=C_LAND_DARK&&color!=C_LAND_HI))return color;
        const float x=dx*inverseRadius,y=-dy*inverseRadius;
        const float z=sqrtf(fmaxf(0.0f,1.0f-x*x-y*y));
        const float dot=x*sunEast+y*sunNorth+z*sunFront;
        if(color==C_BG_CARD&&dot>=0.08f)return uint8_t(C_OCEAN_HI);
        if(color==C_OCEAN_HI&&dot< -0.10f)return uint8_t(C_BG_CARD);
        if(color==C_LAND_HI&&dot< -0.10f)return uint8_t(C_LAND_DARK);
        return color;
    };

    // 1. Copy terrain framebuffer from roamer into left 135x135 of the 4-bit canvas.
    // Calm bright coastlines (6 -> C_LAND_HI) and strip legacy markers/density (0/7/8/11)
    // inside the Earth disc so our fine 3D night-lights & airy star beacons shine cleanly!
    for(int y=0;y<ROAMER_HEIGHT;++y){
        const int dy=y-67;
        const int rowOff=y*ROAMER_WIDTH;
        for(int x=0;x<135;++x){
            uint8_t p=roamer_pixel_at(rowOff+x);
            if(!skyMode){
                int dx=x-67;
                if(dx*dx+dy*dy<rInner2){
                    if(p==0||p==7||p==8||p==11)p=C_BG_CARD;
                    else if(p==C_MINT)p=C_LAND_HI;
                    p=shade(dx,dy,p);
                }
            }
            c.drawPixel(x,y,p);
        }
    }

    if(!skyMode){
        // 2. High-zoom terrain enhancement: gently dilate sparse land/coast point clouds
        // so continents & coastlines remain readable even at 6.6X-27X city zoom.
        if(zoom>=4){
            const int tile=zoom>=6?3:2;
            for(int y=1;y<ROAMER_HEIGHT-2;++y){
                const int rowOff=y*ROAMER_WIDTH;
                for(int x=1;x<133;++x){
                    uint8_t p=roamer_pixel_at(rowOff+x);
                    if(p==C_LAND_DARK||p==C_LAND_HI){
                        c.fillRect(x,y,tile,tile,shade(x-67,y-67,p));
                    }
                }
            }
            for(int y=1;y<ROAMER_HEIGHT-2;++y){
                const int rowOff=y*ROAMER_WIDTH;
                for(int x=1;x<133;++x){
                    uint8_t p=roamer_pixel_at(rowOff+x);
                    if(p==C_MINT){
                        c.fillRect(x,y,2,2,shade(x-67,y-67,C_LAND_HI));
                    }
                }
            }
            for(int gx=22;gx<=112;gx+=22){
                for(int gy=22;gy<=112;gy+=22){
                    c.drawPixel(gx,gy,C_BORDER);
                }
            }
        }

        // 2b. 1,600-point 3D Night-Lights cloud (Flash DROM, <0.4ms) with atmospheric limb dimming!
        auto glowPix=[&](int gx,int gy,uint8_t col){
            if(gx<2||gx>132||gy<2||gy>132)return;
            uint32_t cur=c.readPixelValue(gx,gy);
            if(cur!=C_LIGHT_HI&&cur!=C_AMBER&&cur!=C_BRIGHT){
                if(cur!=C_LIGHT_LO||col==C_LIGHT_HI)c.drawPixel(gx,gy,col);
            }
        };
        for(unsigned i=0;i<sizeof(NIGHT_LIGHTS)/sizeof(*NIGHT_LIGHTS);++i){
            const auto& nl=NIGHT_LIGHTS[i];
            float vx=nl.x*(1.f/32767.f),vy=nl.y*(1.f/32767.f),vz=nl.z*(1.f/32767.f);
            const float dot=vx*sunX+vy*sunY+vz*sunZ;
            if(hasSun&&dot>=0.08f)continue;
            float rx=vx*cl-vz*sl;
            float tz=vx*sl+vz*cl;
            float ry=vy*cp-tz*sp;
            float rz=vy*sp+tz*cp;
            if(rz<=0.16f)continue;
            int sx=int(67.f+rx*float(r)+0.5f);
            int sy=int(67.f-ry*float(r)+0.5f);
            if(sx<2||sx>132||sy<2||sy>132)continue;
            int lvl=hasSun&&dot>=-0.10f?1:nl.level;
            if(rz<0.32f&&lvl>1)lvl--;
            if(lvl>=3){
                glowPix(sx-1,sy,C_LIGHT_LO);glowPix(sx+1,sy,C_LIGHT_LO);
                glowPix(sx,sy-1,C_LIGHT_LO);glowPix(sx,sy+1,C_LIGHT_LO);
                glowPix(sx,sy,C_LIGHT_HI);
            } else if(lvl==2){
                glowPix(sx,sy,C_LIGHT_HI);
            } else {
                glowPix(sx,sy,C_LIGHT_LO);
            }
        }

        // 2c. Subtle city landmarks ONLY at zoom >= 3 (4.1X+), max 2 non-overlapping labels
        // avoiding center crosshair so the globe always stays ultra-clean!
        if(zoom>=3){
            struct CityMark {const char* name;float lon,lat;};
            static const CityMark cities[]={
                {"BEIJING",116.4f,39.9f},{"SHANGHAI",121.5f,31.2f},{"GUANGZHOU",113.3f,23.1f},
                {"HK",114.2f,22.3f},{"TAIPEI",121.6f,25.0f},{"CHENGDU",104.1f,30.7f},
                {"TOKYO",139.7f,35.7f},{"OSAKA",135.5f,34.7f},{"SEOUL",127.0f,37.6f},
                {"SINGAPORE",103.8f,1.4f},{"BANGKOK",100.5f,13.8f},{"MANILA",121.0f,14.6f},
                {"SYDNEY",151.2f,-33.9f},{"MELBOURNE",145.0f,-37.8f},{"AUCKLAND",174.8f,-36.8f},
                {"DELHI",77.2f,28.6f},{"MUMBAI",72.9f,19.1f},{"DUBAI",55.3f,25.2f},
                {"CAIRO",31.2f,30.0f},{"MOSCOW",37.6f,55.8f},{"ISTANBUL",29.0f,41.0f},
                {"LONDON",-0.1f,51.5f},{"PARIS",2.4f,48.9f},{"BERLIN",13.4f,52.5f},
                {"AMSTERDAM",4.9f,52.4f},{"MADRID",-3.7f,40.4f},{"ROME",12.5f,41.9f},
                {"ZURICH",8.5f,47.4f},{"STOCKHOLM",18.1f,59.3f},{"WARSAW",21.0f,52.2f},
                {"ATHENS",23.7f,38.0f},{"NYC",-74.0f,40.7f},{"LA",-118.2f,34.1f},
                {"SF",-122.4f,37.8f},{"CHICAGO",-87.6f,41.9f},{"TORONTO",-79.4f,43.7f},
                {"MIAMI",-80.2f,25.8f},{"MEXICO",-99.1f,19.4f},{"SAO PAULO",-46.6f,-23.6f},
                {"RIO",-43.2f,-22.9f},{"B.AIRES",-58.4f,-34.6f},{"CAPE TOWN",18.4f,-33.9f},
            };
            struct Box {int x0,y0,x1,y1;};
            // Reserve center crosshair zone so city labels never tangle with locked reticle
            Box placed[3]={{50,50,84,84}};
            unsigned placedCount=1;
            c.setTextSize(1);c.setTextWrap(false);
            c.setTextColor(uint8_t(C_MUTED));
            for(unsigned i=0;i<sizeof(cities)/sizeof(*cities)&&placedCount<3;++i){
                float fx=0,fy=0;
                if(!roamer_project(cities[i].lon,cities[i].lat,&fx,&fy))continue;
                int ix=int(fx+0.5f),iy=int(fy+0.5f);
                if(ix<8||ix>122||iy<18||iy>110)continue;
                int tw=int(strlen(cities[i].name))*6;
                int tx=ix+4,ty=iy-3;
                if(tx+tw>131)tx=ix-tw-3;
                if(tx<4)tx=4;
                Box b={tx-3,ty-3,tx+tw+3,ty+10};
                bool overlap=false;
                for(unsigned j=0;j<placedCount;++j){
                    if(!(b.x1<placed[j].x0||b.x0>placed[j].x1||b.y1<placed[j].y0||b.y0>placed[j].y1)){
                        overlap=true;break;
                    }
                }
                if(overlap)continue;
                placed[placedCount++]=b;
                c.setCursor(tx,ty);
                c.print(cities[i].name);
            }
        }

        // 3. Airy, jeweler-grade micro-pixel beacons: 2x2 luminous pinpoint (single)
        //    and delicate star-sparkle ✦ (multi-station city hub) — zero chunky blobs!
        const uint8_t bMain=teMono?uint8_t(C_MINT):uint8_t(C_AMBER);
        const uint8_t bSoft=C_LIGHT_HI;
        const uint8_t lockCol=teMono?uint8_t(C_AMBER):uint8_t(C_ICE);
        const uint8_t tetherCol=teMono?uint8_t(C_AMBER):uint8_t(C_CYAN);

        auto drawOneBeacon=[&](unsigned i){
            const auto& b=gs.beacons[i];
            if(!b.visible)return;
            const int x=b.x,y=b.y;
            if(b.isPlaying){
                // Animated concentric broadcast ripple radiating from live station
                int pr=5+(m.eqPhase%3);
                c.drawCircle(x,y,pr,C_CYAN);
                if(pr>5)c.drawCircle(x,y,pr-2,teMono?C_AMBER:C_ICE);
                c.drawPixel(x,y-1,C_CYAN);c.drawPixel(x,y+1,C_CYAN);
                c.drawPixel(x-1,y,C_CYAN);c.drawPixel(x+1,y,C_CYAN);
                c.drawPixel(x,y,C_BRIGHT);
                return;
            }
            if(b.cluster>1){
                // Delicate satellite star-sparkle (✦) for city hubs
                c.drawPixel(x,y-2,bSoft);c.drawPixel(x,y+2,bSoft);
                c.drawPixel(x-2,y,bSoft);c.drawPixel(x+2,y,bSoft);
                c.drawPixel(x,y-1,bMain);c.drawPixel(x,y+1,bMain);
                c.drawPixel(x-1,y,bMain);c.drawPixel(x+1,y,bMain);
                c.drawPixel(x,y,C_BRIGHT);
            } else if(b.isFav){
                // Subtle luminous favorite star
                c.drawPixel(x,y-1,C_CORAL);c.drawPixel(x,y+1,C_CORAL);
                c.drawPixel(x-1,y,C_CORAL);c.drawPixel(x+1,y,C_CORAL);
                c.drawPixel(x,y,C_BRIGHT);
            } else {
                // Crisp, airy 2x2 luminous pinpoint (never obscures coastlines!)
                c.drawPixel(x,y,C_BRIGHT);
                c.drawPixel(x+1,y,bMain);
                c.drawPixel(x,y+1,bMain);
                c.drawPixel(x+1,y+1,bSoft);
            }
        };
        for(unsigned i=0;i<gs.count;++i)if(gs.beacons[i].cluster<=1&&!gs.beacons[i].isFav&&!gs.beacons[i].isPlaying)drawOneBeacon(i);
        for(unsigned i=0;i<gs.count;++i)if(gs.beacons[i].cluster>1&&!gs.beacons[i].isPlaying)drawOneBeacon(i);
        for(unsigned i=0;i<gs.count;++i)if(gs.beacons[i].isFav&&!gs.beacons[i].isPlaying)drawOneBeacon(i);
        for(unsigned i=0;i<gs.count;++i)if(gs.beacons[i].isPlaying)drawOneBeacon(i);

        // 4. Sleek precision radar reticle + airy 4-corner lock brackets (no map-covering pill!)
        const int capR=zoom>=6?13:zoom>=4?15:18;
        const bool locked=(gs.aimIdx>=0&&gs.aimIdx<int(gs.count)&&gs.beacons[gs.aimIdx].visible);
        if(!locked){
            static const int8_t dx12[12]={10,9,5,0,-5,-9,-10,-9,-5,0,5,9};
            static const int8_t dy12[12]={0,5,9,10,9,5,0,-5,-9,-10,-9,-5};
            for(int k=0;k<12;++k){
                int rx=67+(dx12[k]*capR)/10;
                int ry=67+(dy12[k]*capR)/10;
                c.drawPixel(rx,ry,C_BORDER);
            }
            c.drawFastHLine(61,67,4,C_ICE);c.drawFastHLine(70,67,4,C_ICE);
            c.drawFastVLine(67,61,4,C_ICE);c.drawFastVLine(67,70,4,C_ICE);
        } else {
            const auto& tb=gs.beacons[gs.aimIdx];
            const int tx=tb.x,ty=tb.y;
            int d2=(tx-67)*(tx-67)+(ty-67)*(ty-67);
            if(d2>16)c.drawLine(67,67,tx,ty,tetherCol);
            // Minimal center crosshair
            c.drawFastHLine(63,67,3,lockCol);c.drawFastHLine(69,67,3,lockCol);
            c.drawFastVLine(67,63,3,lockCol);c.drawFastVLine(67,69,3,lockCol);
            // Crisp 4-corner brackets around locked star beacon
            const int br=5;
            c.drawFastHLine(tx-br,ty-br,3,lockCol);c.drawFastVLine(tx-br,ty-br,3,lockCol);
            c.drawFastHLine(tx+br-2,ty-br,3,lockCol);c.drawFastVLine(tx+br,ty-br,3,lockCol);
            c.drawFastHLine(tx-br,ty+br,3,lockCol);c.drawFastVLine(tx-br,ty+br-2,3,lockCol);
            c.drawFastHLine(tx+br-2,ty+br,3,lockCol);c.drawFastVLine(tx+br,ty+br-2,3,lockCol);
            c.drawPixel(tx,ty,C_BRIGHT);
        }
    }

    // 5. Corner HUD pills (top-left: live geo/bank + SCAN indicator; bottom-left: zoom + station density)
    c.setTextSize(1);c.setTextWrap(false);
    char topTag[40];
    if(m.scanning){
        snprintf(topTag,sizeof(topTag),"SCANNING...");
    } else if(gs.exploreMode&&!skyMode){
        char crd[24];formatCoord(crd,sizeof(crd),m.cursorLon,m.cursorLat);
        snprintf(topTag,sizeof(topTag),"%.2s %.16s",m.cursorRegionCode?m.cursorRegionCode:"--",crd);
    } else {
        snprintf(topTag,sizeof(topTag),"%.10s %u/%u",m.bankLabel,m.indexInBank+1,m.bankCount?m.bankCount:1u);
    }
    int tw=int(strlen(topTag))*6+6;
    if(tw>130)tw=130;
    drawPill(c,2,2,tw,11,C_BG_DEEP,m.scanning?C_AMBER:C_MINT,topTag,m.scanning?C_AMBER:C_BORDER);

    static const char* scales[]={"1.0X","1.5X","2.6X","4.1X","6.6X","10X","17X","27X"};
    char botTag[32];
    if(skyMode){
        snprintf(botTag,sizeof(botTag),"SKY %u",m.bankCount);
    } else if(m.inViewTotal>999){
        snprintf(botTag,sizeof(botTag),"%s 999+",scales[zoom&7]);
    } else if(m.inViewTotal>0){
        snprintf(botTag,sizeof(botTag),"%s %uSTN",scales[zoom&7],m.inViewTotal);
    } else {
        snprintf(botTag,sizeof(botTag),"%s OCEAN",scales[zoom&7]);
    }
    int bw=int(strlen(botTag))*6+6;
    if(bw>130)bw=130;
    drawPill(c,2,122,bw,11,C_BG_DEEP,m.inViewTotal?C_ICE:C_MUTED,botTag,C_BORDER);
}

// Render the right 105x135 HUD panel into the off-screen 4-bit M5Canvas (ZERO flicker!).
inline const char* eqTag() {
    switch(radio::eq()){
        case roamer_audio::EqPreset::Voice:return "EQ:VOX";
        case roamer_audio::EqPreset::Warm:return "EQ:WRM";
        default:return "";
    }
}

inline void drawTrackTitle(M5Canvas& c,int x,int y,int width,const HudModel& m) {
    c.setTextSize(1);
    c.setTextColor(C_CYAN,C_BG_DEEP);
    const int textWidth=c.textWidth(m.trackTitle);
    int offset=0;
    if(textWidth>width){
        const unsigned cycle=unsigned(textWidth+24);
        offset=int((m.titleAgeMs>1000?(m.titleAgeMs-1000)/82:0)%cycle);
    }
    c.setClipRect(x,y,width,8);
    c.setCursor(x-offset,y);c.print(m.trackTitle);
    if(offset){c.setCursor(x-offset+textWidth+24,y);c.print(m.trackTitle);}
    c.clearClipRect();
}

inline unsigned bufferPercent(const radio::Stats& s) {
    const uint32_t capacity=s.localFile?16u*1024u:s.sdActive?160u*1024u:std::max(s.bufferCapacity,1u);
    return s.buffered>=capacity?100u:unsigned(uint64_t(s.buffered)*100u/capacity);
}

inline void drawAudioBars(M5Canvas& c,const HudModel& m,int x,int y,int height) {
    const bool playing=m.audio.state==radio::State::Playing&&!radio::muted();
    static constexpr uint8_t levels[8][4]={
        {3,7,5,9},{6,4,9,5},{9,6,4,7},{5,9,7,3},
        {4,8,6,8},{8,5,8,4},{6,9,5,6},{7,3,9,6}
    };
    for(int b=0;b<4;++b){
        const int h=playing?levels[m.eqPhase&7][b]*height/10:2;
        const int bx=x+b*7;
        c.fillRect(bx,y,4,height,C_BG_CARD);
        c.fillRect(bx,y+height-h,4,h,playing?(b%2?C_MINT:C_AMBER):C_BORDER);
    }
}

inline void composeClockScreen(M5Canvas& c,const HudModel& m) {
    c.fillScreen(C_BG_DEEP);c.setTextSize(1);c.setTextWrap(false);
    const time_t utc=static_cast<time_t>(m.utcEpoch);
    tm clock{};
    const bool hasTime=m.utcEpoch>=1700000000&&localtime_r(&utc,&clock);
    char zone[12]="UPTIME";
    uint32_t seconds=m.uptimeMs/1000;
    unsigned hour=(seconds/3600)%24,minute=(seconds/60)%60;
    seconds%=60;
    if(hasTime){
        hour=clock.tm_hour;minute=clock.tm_min;seconds=clock.tm_sec;
        if(!strftime(zone,sizeof(zone),"%Z",&clock)||!zone[0])strcpy(zone,"UTC");
    }
    c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(12,9);c.print(zone);
    c.setCursor(168,9);c.print("TAB: GLOBE");
    c.drawFastHLine(12,22,216,C_BORDER);

    c.setTextColor(C_MINT,C_BG_DEEP);c.setTextSize(5);
    c.setCursor(16,29);c.printf("%02u:%02u",hour,minute);
    c.setTextSize(2);c.setTextColor(C_MUTED,C_BG_DEEP);
    c.setCursor(178,49);c.printf(":%02u",unsigned(seconds));
    c.setTextSize(1);

    c.drawFastHLine(12,75,216,C_BORDER);
    c.setTextColor(C_ICE,C_BG_DEEP);c.setCursor(12,83);
    c.print(m.nowPlayingName[0]?m.nowPlayingName:"SPACE: PLAY");
    drawAudioBars(c,m,200,82,25);
    if(m.notice&&m.notice[0]){
        c.setTextColor(C_AMBER,C_BG_DEEP);c.setCursor(12,100);c.print(m.notice);
    } else if(m.trackTitle[0])drawTrackTitle(c,12,100,181,m);
    else {
        c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(12,100);c.print(radio::stateName(m.audio.state));
    }

    c.fillRect(0,115,ROAMER_WIDTH,20,C_BG_CARD);
    c.drawFastHLine(0,115,ROAMER_WIDTH,C_BORDER);
    c.setTextColor(radio::muted()?C_CORAL:C_AMBER,C_BG_CARD);c.setCursor(12,122);
    if(radio::muted())c.print("MUTE");
    else c.printf("VOL %u",unsigned(radio::volume())*10);
    c.setTextColor(C_MINT,C_BG_CARD);c.setCursor(64,122);c.printf("BUF %u%%",bufferPercent(m.audio));
    if(m.sleepMin){c.setTextColor(C_AMBER,C_BG_CARD);c.setCursor(125,122);c.printf("SLP %um",m.sleepMin);}
    if(m.recording)drawPill(c,200,119,28,13,C_CORAL,C_BG_DEEP,"REC");
}

inline void composeRightPanel(M5Canvas& c,const HudModel& m) {
    constexpr int PX=135,PW=ROAMER_WIDTH-PX; // x=135..239, width=105
    c.fillRect(PX,0,PW,ROAMER_HEIGHT,C_BG_DEEP);
    c.drawFastVLine(PX,0,ROAMER_HEIGHT,C_BORDER);
    c.setTextSize(1);c.setTextWrap(false);

    // Row 1: Mode pills (RLY/DIR + SD/RAM + ECO) + Favorite star
    const bool rly=!m.audio.localFile&&(m.audio.relayActive||radio::relayEnabled());
    drawPill(c,139,3,24,11,rly?C_MINT:C_BG_CARD,rly?C_BG_DEEP:C_MUTED,m.audio.localFile?"FILE":rly?"RLY":"DIR");
    if(m.audio.sdActive)drawPill(c,166,3,22,11,C_BG_CARD,C_MINT,"SD");
    else drawPill(c,166,3,24,11,C_BG_CARD,C_MUTED,"RAM");
    if(m.recording)drawPill(c,191,3,27,11,C_CORAL,C_BG_DEEP,"REC");
    else if(m.economyMode)drawPill(c,191,3,24,11,C_BG_CARD,C_MUTED,"ECO");
    if(!m.openExploreCard){
        c.setTextColor(m.isFavorite?C_AMBER:C_BORDER,C_BG_DEEP);
        c.setCursor(228,5);c.print(m.isFavorite?"*":".");
    }

    if(m.openExploreCard){
        // Open-earth / ocean exploration card: live geography + station richness!
        c.setTextColor(C_CYAN,C_BG_DEEP);
        c.setCursor(139,18);
        char rname[17];copyTrunc(rname,sizeof(rname),countryName(m.cursorRegionCode),16);
        c.print(rname);

        char crd[20];formatCoord(crd,sizeof(crd),m.cursorLon,m.cursorLat);
        c.setTextColor(C_MINT,C_BG_DEEP);
        c.setCursor(139,29);c.print(crd);

        c.setTextColor(C_MUTED,C_BG_DEEP);
        c.setCursor(139,40);
        if(m.inViewTotal>0){
            char cnt[20];snprintf(cnt,sizeof(cnt),"%u IN VIEW",m.inViewTotal);
            c.print(cnt);
        } else {
            c.print("OPEN WATER");
        }

        static const char* tierNames[]={"WORLD","HEMI","CONTINENT","COUNTRY","REGION","METRO","CITY","LOCAL"};
        drawPill(c,139,51,62,11,C_BG_CARD,C_ICE,tierNames[roamer_zoom_level()&7]);
        drawAudioBars(c,m,206,52,10);
    } else {
        // Station card (live crosshair-locked preview OR selected station!)
        char line1[17]={},line2[17]={};
        const char* name=m.stationName?m.stationName:"RADIO";
        size_t nlen=strlen(name);
        copyTrunc(line1,sizeof(line1),name,16);
        if(nlen>16){
            const char* p=name+16;
            while(*p==' ')++p;
            copyTrunc(line2,sizeof(line2),p,16);
        }
        c.setTextColor(m.isTargetPlaying?C_MINT:C_AMBER,C_BG_DEEP);
        c.setCursor(139,18);c.print(line1);
        if(line2[0]){c.setCursor(139,28);c.print(line2);}

        const auto city=solar::localClockAt(m.utcEpoch,m.stationLon,m.stationLat,m.sun);
        if(city.valid){
            c.setTextColor(C_MINT,C_BG_DEEP);c.setCursor(139,39);
            c.printf("%02d:%02d %s",city.hour,city.minute,solar::phaseTag(city.phase));
            c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(220,39);
            c.printf("%.2s",m.stationCountry?m.stationCountry:"");
        } else {
            // Row 3: Readable country name + genre
            const char* cn=countryName(m.stationCountry);
            char cshort[10];copyTrunc(cshort,sizeof(cshort),cn,8);
            c.setTextColor(C_MINT,C_BG_DEEP);
            c.setCursor(139,39);c.print(cshort);
            int gx=139+int(strlen(cshort))*6+4;
            if(gx<228){
                char gn[14];copyTrunc(gn,sizeof(gn),m.stationGenre?m.stationGenre:"RADIO",(237-gx)/6);
                c.setTextColor(C_MUTED,C_BG_DEEP);
                c.setCursor(gx,39);c.print(gn);
            }

        }

        // Row 4: Codec/Bitrate pill + animated 4-bar live audio EQ
        const bool active=m.isTargetPlaying&&(m.audio.state==radio::State::Playing||m.audio.state==radio::State::Rebuffer);
        const unsigned br=active&&m.audio.bitrate?m.audio.bitrate:m.stationBitrate;
        char codec[20];
        if(br)snprintf(codec,sizeof(codec),"%s %uK",(active&&m.audio.aac)?"AAC":"MP3",br);
        else snprintf(codec,sizeof(codec),"%s ---",(active&&m.audio.aac)?"AAC":"MP3");
        drawPill(c,139,51,58,11,C_BG_CARD,C_ICE,codec);
        drawAudioBars(c,m,206,52,10);
    }

    c.drawFastHLine(139,66,97,C_BORDER);

    // Row 5: Action prompt (when aiming a new station/cluster) OR Radio Status LED
    const bool online=m.audio.localFile||m.networkState<0||m.networkState==2;
    if(!online){
        const char* st=m.networkState==0?"W:WIFI SETUP":m.networkState==1?"WIFI JOINING":"WIFI OFFLINE";
        uint8_t col=m.networkState==3?C_CORAL:C_AMBER;
        c.fillCircle(142,74,2,col);
        c.setTextColor(col,C_BG_DEEP);
        c.setCursor(148,71);c.print(st);
    } else if(m.openExploreCard){
        c.fillCircle(142,74,2,m.scanning?C_AMBER:C_CYAN);
        c.setTextColor(m.scanning?C_AMBER:C_ICE,C_BG_DEEP);
        c.setCursor(148,71);
        c.print(m.scanning?"SCANNING...":(m.inViewTotal?"ENT:NEAREST":"+/- ZOOM OUT"));
    } else if((m.isTargetLocked||m.playingDifferent)&&!m.isTargetPlaying){
        // Clear, tangible call-to-action: hit Enter to tune! (+ cluster split hint)
        drawPill(c,139,69,56,11,C_AMBER,C_BG_DEEP,"ENT:TUNE");
        if(m.stationCluster>1){
            char cl[16];snprintf(cl,sizeof(cl),"+:%u",m.stationCluster>999u?999u:m.stationCluster);
            drawPill(c,198,69,38,11,C_BG_CARD,C_CYAN,cl);
        }
    } else {
        const char* st=radio::stateName(m.audio.state);
        uint8_t stCol=C_MUTED;
        if(m.audio.state==radio::State::Playing){stCol=C_MINT;}
        else if(m.audio.state==radio::State::Error){stCol=C_CORAL;}
        else if(m.audio.state==radio::State::Connecting||m.audio.state==radio::State::Prebuffer||
                m.audio.state==radio::State::Rebuffer||m.audio.state==radio::State::Retry){stCol=C_AMBER;}
        else if(m.audio.state==radio::State::Demo){st="ENT:PLAY";stCol=C_ICE;}
        c.fillCircle(142,74,2,stCol);
        c.setTextColor(stCol,C_BG_DEEP);
        c.setCursor(148,71);
        char stShort[16];copyTrunc(stShort,sizeof(stShort),st,14);
        c.print(stShort);
    }

    // Row 6: Visual Buffer Gauge
    const unsigned bufPct=bufferPercent(m.audio);
    c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(139,83);c.print("BUF");
    drawGauge(c,159,83,50,7,bufPct,bufPct<25?C_AMBER:C_MINT);
    char bufTxt[16];
    const unsigned bufK=unsigned(m.audio.buffered/1024u);
    if(bufK>=1000u)snprintf(bufTxt,sizeof(bufTxt),"%u.%uM",bufK/1024u,(bufK%1024u)*10u/1024u);
    else if(bufK>=1u)snprintf(bufTxt,sizeof(bufTxt),"%uK",bufK);
    else snprintf(bufTxt,sizeof(bufTxt),"%u%%",bufPct);
    c.setTextColor(C_ICE,C_BG_DEEP);c.setCursor(212,83);c.print(bufTxt);

    // Row 7: Visual Volume Gauge
    const unsigned volPct=unsigned(radio::volume())*10u;
    const bool muted=radio::muted();
    c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(139,95);c.print("VOL");
    drawGauge(c,159,95,50,7,muted?0u:volPct,muted?C_CORAL:C_AMBER);
    c.setTextColor(muted?C_CORAL:C_ICE,C_BG_DEEP);c.setCursor(212,95);
    if(muted)c.print("MUTE");
    else c.printf("%u%%",volPct);

    // Row 8: Notice OR Currently-Playing station strip OR zoom hint
    if(m.notice&&m.notice[0]){
        c.setTextColor(C_AMBER,C_BG_DEEP);c.setCursor(139,108);
        char nt[17];copyTrunc(nt,sizeof(nt),m.notice,16);
        c.print(nt);
    } else if(m.trackTitle[0]){
        drawTrackTitle(c,139,108,97,m);
    } else if((m.playingDifferent||m.openExploreCard)&&m.nowPlayingName&&m.nowPlayingName[0]&&
              (m.audio.state==radio::State::Playing||m.audio.state==radio::State::Rebuffer||
               m.audio.state==radio::State::Prebuffer||m.audio.state==radio::State::Connecting)){
        c.setTextColor(C_CYAN,C_BG_DEEP);c.setCursor(139,108);
        char np[15];copyTrunc(np,sizeof(np),m.nowPlayingName,14);
        c.printf(">%s",np);
    } else {
        c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(139,108);
        c.print("+/-:ZOOM [ ]:VOL");
    }

    c.fillRect(PX+1,121,PW-1,14,C_BG_CARD);
    c.drawFastHLine(PX+1,120,PW-1,C_BORDER);
    c.setCursor(139,124);
    const char* tag=eqTag();
    if(*tag){c.setTextColor(C_MINT,C_BG_CARD);c.print(tag);}
    if(m.sleepMin){
        c.setCursor(*tag?192:139,124);
        c.setTextColor(C_AMBER,C_BG_CARD);c.printf("SLP %um",m.sleepMin);
    }
    if(!*tag&&!m.sleepMin){
        c.setTextColor(C_MUTED,C_BG_CARD);c.print("C:CH S:FIND H:?");
    }
}

inline void drawNowPlayingFooter(M5Canvas& c,const char* nowName,const radio::Stats& audio,const char* rightHint) {
    c.fillRect(0,117,ROAMER_WIDTH,18,C_BG_CARD);
    c.drawFastHLine(0,116,ROAMER_WIDTH,C_BORDER);
    c.setTextSize(1);c.setTextWrap(false);
    const bool playing=audio.state==radio::State::Playing;
    const bool busy=audio.state==radio::State::Connecting||audio.state==radio::State::Prebuffer||
                    audio.state==radio::State::Rebuffer||audio.state==radio::State::Retry;
    uint8_t dotCol=playing?C_MINT:busy?C_AMBER:audio.state==radio::State::Error?C_CORAL:C_MUTED;
    c.fillCircle(6,126,2,dotCol);
    c.setTextColor(playing?C_MINT:C_ICE,C_BG_CARD);
    c.setCursor(12,122);
    char np[18];
    if(nowName&&nowName[0]&&(playing||busy))copyTrunc(np,sizeof(np),nowName,15);
    else copyTrunc(np,sizeof(np),radio::stateName(audio.state),15);
    c.print(np);

    int rw=int(strlen(rightHint))*6;
    c.setTextColor(C_MUTED,C_BG_CARD);
    c.setCursor(ROAMER_WIDTH-rw-4,122);
    c.print(rightHint);
}

inline void composeBrowserScreen(M5Canvas& c,
                                 const char* const* tabNames,unsigned tabCount,unsigned activeTab,
                                 const BrowserItem* items,unsigned itemCount,unsigned cursor,
                                 const char* nowName,const radio::Stats& audio,bool sdTab,bool scanning,const char* notice) {
    c.fillScreen(C_BG_DEEP);
    c.setTextSize(1);c.setTextWrap(false);

    // Top scrollable category tabs bar (y=0..18)
    c.fillRect(0,0,ROAMER_WIDTH,19,C_BG_CARD);
    c.drawFastHLine(0,19,ROAMER_WIDTH,C_BORDER);
    char idxTxt[16];snprintf(idxTxt,sizeof(idxTxt),"%u/%u",activeTab+1,tabCount);
    int idxW=int(strlen(idxTxt))*6+6;
    c.setTextColor(C_MUTED,C_BG_CARD);c.setCursor(ROAMER_WIDTH-idxW+2,6);c.print(idxTxt);

    int maxX=ROAMER_WIDTH-idxW-4;
    unsigned prevTab=(activeTab+tabCount-1)%tabCount;
    unsigned nextTab=(activeTab+1)%tabCount;
    int x=4;
    if(tabCount>1){
        char pBuf[10];copyTrunc(pBuf,sizeof(pBuf),tabNames[prevTab],7);
        c.setTextColor(C_MUTED,C_BG_CARD);c.setCursor(x,6);c.print("<");
        x+=7;c.setCursor(x,6);c.print(pBuf);
        x+=int(strlen(pBuf))*6+6;
    }
    char aBuf[12];copyTrunc(aBuf,sizeof(aBuf),tabNames[activeTab],10);
    int aw=int(strlen(aBuf))*6+10;
    if(x+aw>maxX)aw=maxX-x;
    drawPill(c,x,3,aw,13,C_AMBER,C_BG_DEEP,aBuf);
    x+=aw+6;
    if(tabCount>2&&x+18<maxX){
        char nBuf[10];copyTrunc(nBuf,sizeof(nBuf),tabNames[nextTab],(maxX-x-8)/6);
        c.setTextColor(C_MUTED,C_BG_CARD);c.setCursor(x,6);c.print(nBuf);
        int rx=x+int(strlen(nBuf))*6+2;
        if(rx+6<=maxX){c.setCursor(rx,6);c.print(">");}
    }

    constexpr unsigned VISIBLE=6;
    if(!itemCount){
        c.setTextColor(C_MUTED,C_BG_DEEP);
        c.setCursor(24,58);c.print(sdTab?(scanning?"SCANNING MICROSD":"NO MP3 OR AAC FILES"):"NO STATIONS IN THIS BANK");
        c.setCursor(24,72);c.print("PRESS , / FOR OTHER TABS");
    } else {
        unsigned top=cursor>=VISIBLE?cursor-VISIBLE+1:0;
        for(unsigned row=0;row<VISIBLE&&top+row<itemCount;row++){
            unsigned idx=top+row;
            const auto& it=items[idx];
            const bool sel=(idx==cursor);
            const int y=22+int(row)*15;
            if(sel){
                c.fillRoundRect(3,y,ROAMER_WIDTH-9,14,2,C_BG_SEL);
                c.fillRect(3,y+1,2,12,C_AMBER);
            }
            const uint8_t bg=sel?C_BG_SEL:C_BG_DEEP;
            c.setTextColor(sel?C_AMBER:C_MUTED,bg);
            c.setCursor(7,y+3);
            if(it.isPlaying){c.setTextColor(C_CYAN,bg);c.print(">");}
            else c.printf("%02u",idx+1);

            char nm[23];copyTrunc(nm,sizeof(nm),it.name,21);
            c.setTextColor(it.isPlaying?C_MINT:(sel?C_AMBER:C_ICE),bg);
            c.setCursor(23,y+3);c.print(nm);

            c.setTextColor(C_MINT,bg);
            c.setCursor(156,y+3);
            char cc[4];copyTrunc(cc,sizeof(cc),it.country?it.country:"??",2);
            c.print(cc);

            c.setTextColor(C_MUTED,bg);
            c.setCursor(174,y+3);
            if(it.bitrate)c.printf("%3uK",it.bitrate);

            if(it.isFavorite){
                c.setTextColor(C_AMBER,bg);
                c.setCursor(218,y+3);c.print("*");
            }
        }
        if(itemCount>VISIBLE){
            int trackH=88;
            int thumbH=trackH*int(VISIBLE)/int(itemCount);
            if(thumbH<10)thumbH=10;
            int thumbY=22+(trackH-thumbH)*int(top)/int(itemCount-VISIBLE);
            c.drawFastVLine(237,22,trackH,C_BG_CARD);
            c.fillRect(236,thumbY,3,thumbH,C_BORDER);
        }
    }

    drawNowPlayingFooter(c,nowName,audio,sdTab?(*notice?notice:"ENT:PLAY C:MAP"):"ENT:PLAY F:FAV C:MAP");
}

inline void composeSearchScreen(M5Canvas& c,
                                const char* query,bool editing,bool onlineScope,
                                unsigned totalMatches,unsigned page,bool searched,
                                const BrowserItem* items,unsigned itemCount,unsigned cursor,
                                const char* nowName,const radio::Stats& audio,bool loading) {
    c.fillScreen(C_BG_DEEP);
    c.setTextSize(1);c.setTextWrap(false);

    c.fillRect(0,0,ROAMER_WIDTH,22,C_BG_CARD);
    c.drawFastHLine(0,22,ROAMER_WIDTH,editing?C_AMBER:C_BORDER);
    c.setTextColor(C_AMBER,C_BG_CARD);c.setCursor(4,7);c.print("FIND:");
    char qShow[22];
    size_t qlen=strlen(query);
    const char* qStart=qlen>19?query+(qlen-19):query;
    copyTrunc(qShow,sizeof(qShow),qStart,19);
    c.setTextColor(C_ICE,C_BG_CARD);c.setCursor(36,7);c.print(qShow);
    if(editing){c.setTextColor(C_AMBER,C_BG_CARD);c.print("_");}
    drawPill(c,190,4,46,13,onlineScope?C_MINT:C_BG_DEEP,onlineScope?C_BG_DEEP:C_MUTED,onlineScope?"28K":"108");

    if(loading){
        c.setTextColor(C_MINT,C_BG_DEEP);c.setCursor(10,48);c.print("SEARCHING...");
    } else if(!searched){
        c.setTextColor(C_ICE,C_BG_DEEP);c.setCursor(10,36);
        c.print(onlineScope?"SEARCH ALL 28,495 STATIONS":"SEARCH 108 BUILT-IN PRESETS");
        c.setTextColor(C_MUTED,C_BG_DEEP);
        c.setCursor(10,52);c.print("TRY: JAZZ, TOKYO, BBC, LOFI");
        c.setCursor(10,64);c.print("     CHINA, PIANO, ROCK, NEWS");
        c.setCursor(10,82);c.print("ENTER: SEARCH   TAB: BACK");
    } else if(!itemCount){
        c.setTextColor(C_CORAL,C_BG_DEEP);c.setCursor(16,52);c.print("NO MATCHING STATIONS");
        c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(16,68);c.print("PRESS S OR DEL TO EDIT QUERY");
    } else {
        c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(5,24);
        c.printf("%u MATCHES  PAGE %u",totalMatches,page);
        c.setCursor(148,24);c.print(editing?"ENT:GO":",/:PG S:EDIT");

        constexpr unsigned VISIBLE=5;
        unsigned top=cursor>=VISIBLE?cursor-VISIBLE+1:0;
        for(unsigned row=0;row<VISIBLE&&top+row<itemCount;row++){
            unsigned idx=top+row;
            const auto& it=items[idx];
            const bool sel=(!editing&&idx==cursor);
            const int y=36+int(row)*16;
            if(sel){
                c.fillRoundRect(3,y,ROAMER_WIDTH-9,14,2,C_BG_SEL);
                c.fillRect(3,y+1,2,12,C_AMBER);
            }
            const uint8_t bg=sel?C_BG_SEL:C_BG_DEEP;
            c.setTextColor(it.isPlaying?C_CYAN:(sel?C_AMBER:C_MUTED),bg);
            c.setCursor(7,y+3);c.printf("%02u",idx+1);
            char nm[23];copyTrunc(nm,sizeof(nm),it.name,21);
            c.setTextColor(it.isPlaying?C_MINT:(sel?C_AMBER:C_ICE),bg);
            c.setCursor(23,y+3);c.print(nm);
            c.setTextColor(C_MINT,bg);c.setCursor(156,y+3);
            char cc[4];copyTrunc(cc,sizeof(cc),it.country?it.country:"??",2);c.print(cc);
            c.setTextColor(C_MUTED,bg);c.setCursor(174,y+3);c.printf("%3uK",it.bitrate);
            if(it.isFavorite){c.setTextColor(C_AMBER,bg);c.setCursor(218,y+3);c.print("*");}
        }
    }

    drawNowPlayingFooter(c,nowName,audio,editing?"ENT:SEARCH TAB:BACK":"ENT:PLAY S:EDIT TAB:MAP");
}

inline void composeDiagnosticsScreen(M5Canvas& c,const HudModel& m) {
    const auto& s=m.audio;
    c.fillScreen(C_BG_DEEP);c.setTextSize(1);c.setTextWrap(false);
    c.setTextColor(C_AMBER,C_BG_DEEP);c.setCursor(5,5);
    c.printf("v0.26 %s %s %s %s",m.economyMode?"ECO":"STD",s.aac?"AAC":"MP3",s.localFile?"FILE":s.relayActive?"RLY":"DIR",s.sdActive?"SD1M":"RAM");
    c.setTextColor(C_MINT,C_BG_DEEP);c.setCursor(168,5);c.print(eqTag());
    if(m.recording)drawPill(c,209,3,27,12,C_CORAL,C_BG_DEEP,"REC");
    c.setTextColor(C_ICE,C_BG_DEEP);c.setCursor(5,20);
    c.printf("%s WIFI %d",s.toneStage==1?"TEST WAIT":s.testing?"TEST TONE":radio::stateName(s.state),WiFi.RSSI());
    c.setCursor(174,20);
    if(radio::muted())c.print("MUTE");
    else c.printf("VOL %u",unsigned(radio::volume())*10);
    c.setCursor(5,33);
    if(s.sdActive)c.printf("BUF %u/%uK SD %uK MIN %u",s.buffered/1024,s.bufferCapacity/1024,s.sdBuffered/1024,s.minimumBuffered/1024);
    else c.printf("BUFFER %u/%u KB  MIN %u",s.buffered/1024,s.bufferCapacity/1024,s.minimumBuffered/1024);
    c.setCursor(5,46);c.printf("RX %u Kbps  NEED ~%u",m.receiveKbps,s.bitrate);
    c.setCursor(5,59);c.printf("NET REBUF %u  MAX GAP %u ms",s.underruns,s.networkGapsMs);
    c.setCursor(5,72);c.printf("PCM %u/%u  SPD %u.%03ux",m.pcmPerSecond,s.pcmRate,s.playoutPermille/1000,s.playoutPermille%1000);
    c.setCursor(5,85);c.printf("PCM GAP %u ms  LATE %u",s.pcmMaxGapMs,s.pcmQueueDry);
    c.setCursor(5,98);c.printf("HEAP %u  MAX %u",ESP.getFreeHeap(),heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    c.setCursor(5,111);c.printf("ERROR %d  ROUTE %u/%u",s.error,s.route,s.routeCount);
    c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(5,124);
    static const char* toneLabels[]={"","T: STOPPING RADIO...","T: 440Hz TEST RUNNING","T: FINISHED / L: LAN MP3","T: FAILED - SEE ERROR","T: CANCELED"};
    c.print(s.toneStage?toneLabels[s.toneStage]:s.labStream?ROAMER_LAB_STREAM_URL:(m.nowPlayingName&&m.nowPlayingName[0]?m.nowPlayingName:m.stationName));
}

inline void composeHelpScreen(M5Canvas& c) {
    c.fillScreen(C_BG_DEEP);c.setTextSize(1);c.setTextWrap(false);
    c.fillRect(0,0,ROAMER_WIDTH,18,C_BG_CARD);
    c.drawFastHLine(0,18,ROAMER_WIDTH,C_BORDER);
    c.setTextColor(C_AMBER,C_BG_CARD);c.setCursor(6,5);c.print("PIXEL ROAMER v0.26 CONTROLS");
    c.setTextColor(C_MUTED,C_BG_CARD);c.setCursor(192,5);c.print("H:CLOSE");

    struct Row {const char* k1,*d1,*k2,*d2;};
    static const Row rows[]={
        {",./;","Pan / Aim", "+/-","Zoom"},
        {"ENTER","Tune", "SPACE","Play/Stop"},
        {"C","Channels/SD", "S","Search"},
        {"[ ]","Volume", "M / F","Mute/Fav"},
        {"N / P","Next/Prev", "B / V","Scan/More"},
        {"O / U","Sleep/Clock", "E / J","EQ/Record"},
        {"1-9","Recall Mem", "SH+1-9","Save Mem"},
        {"X / Z","Fly/Theme", "D / W","Diag/WiFi"},
        {"K / G","Favs/Sky", "Q / R","Eco/Relay"},
    };
    for(unsigned i=0;i<sizeof(rows)/sizeof(*rows);i++){
        int y=24+int(i)*11;
        c.setTextColor(C_AMBER,C_BG_DEEP);c.setCursor(6,y);c.print(rows[i].k1);
        c.setTextColor(C_ICE,C_BG_DEEP);c.setCursor(42,y);c.print(rows[i].d1);
        c.setTextColor(C_AMBER,C_BG_DEEP);c.setCursor(126,y);c.print(rows[i].k2);
        c.setTextColor(C_ICE,C_BG_DEEP);c.setCursor(169,y);c.print(rows[i].d2);
    }
    c.setTextColor(C_MUTED,C_BG_DEEP);c.setCursor(6,123);c.print("FN+SHIFT+1-9: CLEAR MEM");
}
}
