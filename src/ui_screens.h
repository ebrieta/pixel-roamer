#pragma once
#include <M5Cardputer.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <string.h>
#include "audio_service.h"
#include "station_catalog.h"
#include "roamer.h"
#include "wifi_settings.h"
#include "lab_stream.h"

namespace ui {
// Cohesive Deep Ocean + Amber + Mint retro-instrument palette (24-bit RGB for M5GFX).
constexpr uint32_t BG_DEEP = 0x080F1Bu;
constexpr uint32_t BG_CARD = 0x101E2Bu;
constexpr uint32_t BG_SEL  = 0x1B394Au;
constexpr uint32_t BORDER  = 0x294651u;
constexpr uint32_t AMBER   = 0xFFB454u;
constexpr uint32_t MINT    = 0x8CD6AAu;
constexpr uint32_t ICE     = 0xE7EDDAu;
constexpr uint32_t MUTED   = 0x667E89u;
constexpr uint32_t CORAL   = 0xF27059u;

enum class View : uint8_t {Globe, Browser, Search, Diagnostics, Help};

struct HudModel {
    const char* bankLabel;
    unsigned indexInBank;
    unsigned bankCount;
    const char* stationName;
    const char* stationCountry;
    const char* stationGenre;
    unsigned stationBitrate;
    bool isFavorite;
    bool economyMode;
    bool relayConfigured;
    bool isManual;
    int networkState; // 0=setup,1=joining,2=online,3=failed
    const char* nowPlayingName;
    bool playingDifferent;
    const char* notice;
    unsigned receiveKbps;
    unsigned pcmPerSecond;
    uint8_t eqPhase;
    radio::Stats audio;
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

inline void drawPill(lgfx::LovyanGFX& d,int x,int y,int w,int h,uint32_t bg,uint32_t fg,const char* label) {
    d.fillRoundRect(x,y,w,h,2,bg);
    d.setTextColor(fg,bg);
    int tw=int(strlen(label))*6;
    int tx=x+(w-tw)/2;
    if(tx<x+2)tx=x+2;
    d.setCursor(tx,y+(h-7)/2);
    d.print(label);
}

inline void drawGauge(lgfx::LovyanGFX& d,int x,int y,int w,int h,unsigned pct,uint32_t fillCol,uint32_t trackCol=BG_CARD) {
    if(pct>100)pct=100;
    d.fillRoundRect(x,y,w,h,2,trackCol);
    d.drawRoundRect(x,y,w,h,2,BORDER);
    int inner=w-2;
    int fill=(inner*int(pct)+50)/100;
    if(fill>0)d.fillRect(x+1,y+1,fill,h-2,fillCol);
}

inline void drawGlobeCornerOverlay(lgfx::LovyanGFX& d,const HudModel& m) {
    d.setTextSize(1);d.setTextWrap(false);
    // Top-left bank + index pill
    char tag[36];
    snprintf(tag,sizeof(tag),"%.10s %u/%u",m.bankLabel,m.indexInBank+1,m.bankCount?m.bankCount:1u);
    int w=int(strlen(tag))*6+6;
    if(w>130)w=130;
    d.fillRoundRect(2,2,w,11,2,BG_DEEP);
    d.drawRoundRect(2,2,w,11,2,BORDER);
    d.setTextColor(MINT,BG_DEEP);
    d.setCursor(5,4);d.print(tag);

    // Bottom-left zoom / sky badge
    static const char* scales[]={"1.0X","1.5X","2.6X","4.1X","6.6X","10X","17X","27X"};
    const char* sc=roamer_mode()?"SKY":scales[roamer_zoom_level()&7];
    int sw=int(strlen(sc))*6+6;
    d.fillRoundRect(2,122,sw,11,2,BG_DEEP);
    d.drawRoundRect(2,122,sw,11,2,BORDER);
    d.setTextColor(MUTED,BG_DEEP);
    d.setCursor(5,124);d.print(sc);
}

inline void drawRightPanel(lgfx::LovyanGFX& d,const HudModel& m) {
    constexpr int PX=135,PW=ROAMER_WIDTH-PX; // x=135..239, width=105
    d.fillRect(PX,0,PW,ROAMER_HEIGHT,BG_DEEP);
    d.drawFastVLine(PX,0,ROAMER_HEIGHT,BORDER);
    d.setTextSize(1);d.setTextWrap(false);

    // Row 1: Mode pills (RLY/DIR + SD/RAM) + Favorite star
    const bool rly=m.audio.relayActive||radio::relayEnabled();
    drawPill(d,139,3,24,11,rly?MINT:BG_CARD,rly?BG_DEEP:MUTED,rly?"RLY":"DIR");
    if(m.audio.sdActive)drawPill(d,166,3,22,11,BG_CARD,MINT,"SD");
    else drawPill(d,166,3,24,11,BG_CARD,MUTED,"RAM");
    if(m.economyMode)drawPill(d,191,3,24,11,BG_CARD,MUTED,"ECO");
    d.setTextColor(m.isFavorite?AMBER:BORDER,BG_DEEP);
    d.setCursor(228,5);d.print(m.isFavorite?"*":".");

    // Row 2: Station Name (2 crisp lines, 16 chars per line)
    char line1[17]={},line2[17]={};
    const char* name=m.stationName?m.stationName:"RADIO";
    size_t nlen=strlen(name);
    copyTrunc(line1,sizeof(line1),name,16);
    if(nlen>16){
        const char* p=name+16;
        while(*p==' ')++p;
        copyTrunc(line2,sizeof(line2),p,16);
    }
    d.setTextColor(AMBER,BG_DEEP);
    d.setCursor(139,18);d.print(line1);
    if(line2[0]){d.setCursor(139,28);d.print(line2);}

    // Row 3: Country · Genre
    d.setTextColor(MINT,BG_DEEP);
    d.setCursor(139,39);
    char cc[8];copyTrunc(cc,sizeof(cc),m.stationCountry?m.stationCountry:"??",6);
    d.print(cc);
    d.setTextColor(MUTED,BG_DEEP);
    int gx=139+int(strlen(cc))*6+4;
    if(gx<228){
        char gn[14];copyTrunc(gn,sizeof(gn),m.stationGenre?m.stationGenre:"RADIO",(237-gx)/6);
        d.setCursor(gx,39);d.print(gn);
    }

    // Row 4: Codec/Bitrate pill + animated 4-bar live audio EQ
    const bool active=m.audio.state==radio::State::Playing||m.audio.state==radio::State::Rebuffer;
    const unsigned br=active&&m.audio.bitrate?m.audio.bitrate:m.stationBitrate;
    char codec[20];
    if(br)snprintf(codec,sizeof(codec),"%s %uK",(active&&m.audio.aac)?"AAC":"MP3",br);
    else snprintf(codec,sizeof(codec),"%s ---",(active&&m.audio.aac)?"AAC":"MP3");
    drawPill(d,139,51,58,11,BG_CARD,ICE,codec);

    // 4-bar micro EQ (x=204..234, y=51..61)
    const bool playingLive=m.audio.state==radio::State::Playing&&!radio::muted();
    static const uint8_t eqTable[8][4]={
        {3,7,5,9},{6,4,9,5},{9,6,4,7},{5,9,7,3},
        {4,8,6,8},{8,5,8,4},{6,9,5,6},{7,3,9,6}
    };
    for(int b=0;b<4;b++){
        int h=playingLive?eqTable[m.eqPhase&7][b]:2;
        int bx=206+b*7;
        d.fillRect(bx,52,4,10,BG_CARD);
        d.fillRect(bx,62-h,4,h,playingLive?(b%2?MINT:AMBER):BORDER);
    }

    d.drawFastHLine(139,66,97,BORDER);

    // Row 5: Status LED + state label
    const bool online=m.networkState<0||m.networkState==2;
    const char* st=radio::stateName(m.audio.state);
    uint32_t stCol=MUTED;
    if(m.networkState==0){st="W:WIFI SETUP";stCol=AMBER;}
    else if(m.networkState==1){st="WIFI JOINING";stCol=AMBER;}
    else if(m.networkState==3){st="WIFI OFFLINE";stCol=CORAL;}
    else if(m.audio.state==radio::State::Playing){stCol=MINT;}
    else if(m.audio.state==radio::State::Error){stCol=CORAL;}
    else if(m.audio.state==radio::State::Connecting||m.audio.state==radio::State::Prebuffer||
            m.audio.state==radio::State::Rebuffer||m.audio.state==radio::State::Retry){stCol=AMBER;}
    else if(m.audio.state==radio::State::Demo){st="READY";stCol=ICE;}
    d.fillCircle(142,74,2,stCol);
    d.setTextColor(stCol,BG_DEEP);
    d.setCursor(148,71);
    char stShort[16];copyTrunc(stShort,sizeof(stShort),st,14);
    d.print(stShort);

    // Row 6: Visual Buffer Gauge
    const uint32_t scale=m.audio.sdActive?160u*1024u:(m.audio.bufferCapacity?m.audio.bufferCapacity:1u);
    const unsigned bufPct=online&&m.audio.state!=radio::State::Demo&&m.audio.state!=radio::State::Stopped
        ?static_cast<unsigned>(m.audio.buffered>=scale?100u:(uint64_t(m.audio.buffered)*100u/scale)):0u;
    d.setTextColor(MUTED,BG_DEEP);d.setCursor(139,83);d.print("BUF");
    drawGauge(d,159,83,50,7,bufPct,bufPct<25?AMBER:MINT);
    char bufTxt[16];
    const unsigned bufK=unsigned(m.audio.buffered/1024u);
    if(bufK>=1000u)snprintf(bufTxt,sizeof(bufTxt),"%u.%uM",bufK/1024u,(bufK%1024u)*10u/1024u);
    else if(bufK>=1u)snprintf(bufTxt,sizeof(bufTxt),"%uK",bufK);
    else snprintf(bufTxt,sizeof(bufTxt),"%u%%",bufPct);
    d.setTextColor(ICE,BG_DEEP);d.setCursor(212,83);d.print(bufTxt);

    // Row 7: Visual Volume Gauge
    const unsigned volPct=unsigned(radio::volume())*10u;
    const bool muted=radio::muted();
    d.setTextColor(MUTED,BG_DEEP);d.setCursor(139,95);d.print("VOL");
    drawGauge(d,159,95,50,7,muted?0u:volPct,muted?CORAL:AMBER);
    d.setTextColor(muted?CORAL:ICE,BG_DEEP);d.setCursor(212,95);
    if(muted)d.print("MUTE");
    else d.printf("%u%%",volPct);

    // Row 8: Notice OR Currently-Playing station if browsing another
    if(m.notice&&m.notice[0]){
        d.setTextColor(AMBER,BG_DEEP);d.setCursor(139,108);
        char nt[17];copyTrunc(nt,sizeof(nt),m.notice,16);
        d.print(nt);
    } else if(m.playingDifferent&&m.nowPlayingName&&m.nowPlayingName[0]){
        d.setTextColor(MINT,BG_DEEP);d.setCursor(139,108);
        char np[15];copyTrunc(np,sizeof(np),m.nowPlayingName,14);
        d.printf(">%s",np);
    } else {
        d.setTextColor(MUTED,BG_DEEP);d.setCursor(139,108);
        d.print("SPC:PLAY [ ]:VOL");
    }

    // Footer bar: clean discoverable action shortcuts
    d.fillRect(PX+1,121,PW-1,14,BG_CARD);
    d.drawFastHLine(PX+1,120,PW-1,BORDER);
    d.setCursor(139,124);
    d.setTextColor(AMBER,BG_CARD);d.print("C");
    d.setTextColor(MUTED,BG_CARD);d.print(":CH  ");
    d.setTextColor(AMBER,BG_CARD);d.print("S");
    d.setTextColor(MUTED,BG_CARD);d.print(":FIND ");
    d.setTextColor(AMBER,BG_CARD);d.print("H");
    d.setTextColor(MUTED,BG_CARD);d.print(":?");
}

inline void drawNowPlayingFooter(lgfx::LovyanGFX& d,const char* nowName,const radio::Stats& audio,const char* rightHint) {
    d.fillRect(0,117,ROAMER_WIDTH,18,BG_CARD);
    d.drawFastHLine(0,116,ROAMER_WIDTH,BORDER);
    d.setTextSize(1);d.setTextWrap(false);
    const bool playing=audio.state==radio::State::Playing;
    const bool busy=audio.state==radio::State::Connecting||audio.state==radio::State::Prebuffer||
                    audio.state==radio::State::Rebuffer||audio.state==radio::State::Retry;
    uint32_t dotCol=playing?MINT:busy?AMBER:audio.state==radio::State::Error?CORAL:MUTED;
    d.fillCircle(6,126,2,dotCol);
    d.setTextColor(playing?MINT:ICE,BG_CARD);
    d.setCursor(12,122);
    char np[18];
    if(nowName&&nowName[0]&&(playing||busy))copyTrunc(np,sizeof(np),nowName,15);
    else copyTrunc(np,sizeof(np),radio::stateName(audio.state),15);
    d.print(np);

    int rw=int(strlen(rightHint))*6;
    d.setTextColor(MUTED,BG_CARD);
    d.setCursor(ROAMER_WIDTH-rw-4,122);
    d.print(rightHint);
}

inline void drawBrowserScreen(lgfx::LovyanGFX& d,
                              const char* const* tabNames,unsigned tabCount,unsigned activeTab,
                              const BrowserItem* items,unsigned itemCount,unsigned cursor,
                              const char* nowName,const radio::Stats& audio) {
    d.startWrite();
    d.fillScreen(BG_DEEP);
    d.setTextSize(1);d.setTextWrap(false);

    // Top scrollable category tabs bar (y=0..18)
    d.fillRect(0,0,ROAMER_WIDTH,19,BG_CARD);
    d.drawFastHLine(0,19,ROAMER_WIDTH,BORDER);
    char idxTxt[16];snprintf(idxTxt,sizeof(idxTxt),"%u/%u",activeTab+1,tabCount);
    int idxW=int(strlen(idxTxt))*6+6;
    d.setTextColor(MUTED,BG_CARD);d.setCursor(ROAMER_WIDTH-idxW+2,6);d.print(idxTxt);

    // Render prev / active / next tabs cleanly within x=2..(ROAMER_WIDTH-idxW-2)
    int maxX=ROAMER_WIDTH-idxW-4;
    unsigned prevTab=(activeTab+tabCount-1)%tabCount;
    unsigned nextTab=(activeTab+1)%tabCount;
    int x=4;
    if(tabCount>1){
        char pBuf[10];copyTrunc(pBuf,sizeof(pBuf),tabNames[prevTab],7);
        d.setTextColor(MUTED,BG_CARD);d.setCursor(x,6);d.print("<");
        x+=7;d.setCursor(x,6);d.print(pBuf);
        x+=int(strlen(pBuf))*6+6;
    }
    char aBuf[12];copyTrunc(aBuf,sizeof(aBuf),tabNames[activeTab],10);
    int aw=int(strlen(aBuf))*6+10;
    if(x+aw>maxX)aw=maxX-x;
    drawPill(d,x,3,aw,13,AMBER,BG_DEEP,aBuf);
    x+=aw+6;
    if(tabCount>2&&x+18<maxX){
        char nBuf[10];copyTrunc(nBuf,sizeof(nBuf),tabNames[nextTab],(maxX-x-8)/6);
        d.setTextColor(MUTED,BG_CARD);d.setCursor(x,6);d.print(nBuf);
        int rx=x+int(strlen(nBuf))*6+2;
        if(rx+6<=maxX){d.setCursor(rx,6);d.print(">");}
    }

    // Station list (6 visible rows, y=22..112)
    constexpr unsigned VISIBLE=6;
    if(!itemCount){
        d.setTextColor(MUTED,BG_DEEP);
        d.setCursor(24,58);d.print("NO STATIONS IN THIS BANK");
        d.setCursor(24,72);d.print("PRESS , / FOR OTHER TABS");
    } else {
        unsigned top=cursor>=VISIBLE?cursor-VISIBLE+1:0;
        for(unsigned row=0;row<VISIBLE&&top+row<itemCount;row++){
            unsigned idx=top+row;
            const auto& it=items[idx];
            const bool sel=(idx==cursor);
            const int y=22+int(row)*15;
            if(sel){
                d.fillRoundRect(3,y,ROAMER_WIDTH-9,14,2,BG_SEL);
                d.fillRect(3,y+1,2,12,AMBER);
            }
            const uint32_t bg=sel?BG_SEL:BG_DEEP;
            d.setTextColor(sel?AMBER:MUTED,bg);
            d.setCursor(7,y+3);
            if(it.isPlaying){d.setTextColor(MINT,bg);d.print(">");}
            else d.printf("%02u",idx+1);

            char nm[23];copyTrunc(nm,sizeof(nm),it.name,21);
            d.setTextColor(it.isPlaying?MINT:(sel?AMBER:ICE),bg);
            d.setCursor(23,y+3);d.print(nm);

            d.setTextColor(MINT,bg);
            d.setCursor(156,y+3);
            char cc[4];copyTrunc(cc,sizeof(cc),it.country?it.country:"??",2);
            d.print(cc);

            d.setTextColor(MUTED,bg);
            d.setCursor(174,y+3);
            d.printf("%3uK",it.bitrate);

            if(it.isFavorite){
                d.setTextColor(AMBER,bg);
                d.setCursor(218,y+3);d.print("*");
            }
        }
        // Subtle right-edge scrollbar
        if(itemCount>VISIBLE){
            int trackH=88;
            int thumbH=trackH*int(VISIBLE)/int(itemCount);
            if(thumbH<10)thumbH=10;
            int thumbY=22+(trackH-thumbH)*int(top)/int(itemCount-VISIBLE);
            d.drawFastVLine(237,22,trackH,BG_CARD);
            d.fillRect(236,thumbY,3,thumbH,BORDER);
        }
    }

    drawNowPlayingFooter(d,nowName,audio,"ENT:PLAY F:FAV C:MAP");
    d.endWrite();
}

inline void drawSearchScreen(lgfx::LovyanGFX& d,
                             const char* query,bool editing,bool onlineScope,
                             unsigned totalMatches,unsigned pageOffset,bool searched,
                             const BrowserItem* items,unsigned itemCount,unsigned cursor,
                             const char* nowName,const radio::Stats& audio) {
    d.startWrite();
    d.fillScreen(BG_DEEP);
    d.setTextSize(1);d.setTextWrap(false);

    // Search bar (y=0..21)
    d.fillRect(0,0,ROAMER_WIDTH,22,BG_CARD);
    d.drawFastHLine(0,22,ROAMER_WIDTH,editing?AMBER:BORDER);
    d.setTextColor(AMBER,BG_CARD);d.setCursor(4,7);d.print("FIND:");
    char qShow[22];
    size_t qlen=strlen(query);
    const char* qStart=qlen>19?query+(qlen-19):query;
    copyTrunc(qShow,sizeof(qShow),qStart,19);
    d.setTextColor(ICE,BG_CARD);d.setCursor(36,7);d.print(qShow);
    if(editing){d.setTextColor(AMBER,BG_CARD);d.print("_");}
    drawPill(d,190,4,46,13,onlineScope?MINT:BG_DEEP,onlineScope?BG_DEEP:MUTED,onlineScope?"28K":"108");

    if(!searched){
        d.setTextColor(ICE,BG_DEEP);d.setCursor(10,36);
        d.print(onlineScope?"SEARCH ALL 28,495 STATIONS":"SEARCH 108 BUILT-IN PRESETS");
        d.setTextColor(MUTED,BG_DEEP);
        d.setCursor(10,52);d.print("TRY: JAZZ, TOKYO, BBC, LOFI");
        d.setCursor(10,64);d.print("     CHINA, PIANO, ROCK, NEWS");
        d.setCursor(10,82);d.print("ENTER: SEARCH   TAB: BACK");
    } else if(!itemCount){
        d.setTextColor(CORAL,BG_DEEP);d.setCursor(16,52);d.print("NO MATCHING STATIONS");
        d.setTextColor(MUTED,BG_DEEP);d.setCursor(16,68);d.print("PRESS S OR DEL TO EDIT QUERY");
    } else {
        // Compact match count sub-header (y=24..33)
        d.setTextColor(MUTED,BG_DEEP);d.setCursor(5,24);
        d.printf("%u MATCHES  PAGE %u",totalMatches,pageOffset/12+1);
        d.setCursor(148,24);d.print(editing?"ENT:GO":",/:PG S:EDIT");

        constexpr unsigned VISIBLE=5;
        unsigned top=cursor>=VISIBLE?cursor-VISIBLE+1:0;
        for(unsigned row=0;row<VISIBLE&&top+row<itemCount;row++){
            unsigned idx=top+row;
            const auto& it=items[idx];
            const bool sel=(!editing&&idx==cursor);
            const int y=36+int(row)*16;
            if(sel){
                d.fillRoundRect(3,y,ROAMER_WIDTH-9,14,2,BG_SEL);
                d.fillRect(3,y+1,2,12,AMBER);
            }
            const uint32_t bg=sel?BG_SEL:BG_DEEP;
            d.setTextColor(it.isPlaying?MINT:(sel?AMBER:MUTED),bg);
            d.setCursor(7,y+3);d.printf("%02u",idx+1);
            char nm[23];copyTrunc(nm,sizeof(nm),it.name,21);
            d.setTextColor(it.isPlaying?MINT:(sel?AMBER:ICE),bg);
            d.setCursor(23,y+3);d.print(nm);
            d.setTextColor(MINT,bg);d.setCursor(156,y+3);
            char cc[4];copyTrunc(cc,sizeof(cc),it.country?it.country:"??",2);d.print(cc);
            d.setTextColor(MUTED,bg);d.setCursor(174,y+3);d.printf("%3uK",it.bitrate);
            if(it.isFavorite){d.setTextColor(AMBER,bg);d.setCursor(218,y+3);d.print("*");}
        }
    }

    drawNowPlayingFooter(d,nowName,audio,editing?"ENT:SEARCH TAB:BACK":"ENT:PLAY S:EDIT TAB:MAP");
    d.endWrite();
}

inline void drawDiagnosticsScreen(lgfx::LovyanGFX& d,const HudModel& m) {
    const auto& s=m.audio;
    d.startWrite();d.fillScreen(BG_DEEP);d.setTextSize(1);d.setTextWrap(false);
    d.setTextColor(AMBER,BG_DEEP);d.setCursor(5,5);
    d.printf("v0.20 %s %s %s %s",m.economyMode?"ECO":"STD",s.aac?"AAC":"MP3",s.relayActive?"RLY":"DIR",s.sdActive?"SD1M":"RAM");
    d.setTextColor(ICE,BG_DEEP);d.setCursor(5,20);
    d.printf("%s WIFI %d",s.toneStage==1?"TEST WAIT":s.testing?"TEST TONE":radio::stateName(s.state),WiFi.RSSI());
    d.setCursor(174,20);
    if(radio::muted())d.print("MUTE");
    else d.printf("VOL %u",unsigned(radio::volume())*10);
    d.setCursor(5,33);
    if(s.sdActive)d.printf("BUF %u/%uK SD %uK MIN %u",s.buffered/1024,s.bufferCapacity/1024,s.sdBuffered/1024,s.minimumBuffered/1024);
    else d.printf("BUFFER %u/%u KB  MIN %u",s.buffered/1024,s.bufferCapacity/1024,s.minimumBuffered/1024);
    d.setCursor(5,46);d.printf("RX %u Kbps  NEED ~%u",m.receiveKbps,s.bitrate);
    d.setCursor(5,59);d.printf("NET REBUF %u  MAX GAP %u ms",s.underruns,s.networkGapsMs);
    d.setCursor(5,72);d.printf("PCM %u/%u  SPD %u.%03ux",m.pcmPerSecond,s.pcmRate,s.playoutPermille/1000,s.playoutPermille%1000);
    d.setCursor(5,85);d.printf("PCM GAP %u ms  LATE %u",s.pcmMaxGapMs,s.pcmQueueDry);
    d.setCursor(5,98);d.printf("HEAP %u  MAX %u",ESP.getFreeHeap(),heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    d.setCursor(5,111);d.printf("ERROR %d  ROUTE %u/%u",s.error,s.route,s.routeCount);
    d.setTextColor(MUTED,BG_DEEP);d.setCursor(5,124);
    static const char* toneLabels[]={"","T: STOPPING RADIO...","T: 440Hz TEST RUNNING","T: FINISHED / L: LAN MP3","T: FAILED - SEE ERROR","T: CANCELED"};
    d.print(s.toneStage?toneLabels[s.toneStage]:s.labStream?ROAMER_LAB_STREAM_URL:(m.nowPlayingName&&m.nowPlayingName[0]?m.nowPlayingName:m.stationName));
    d.endWrite();
}

inline void drawHelpScreen(lgfx::LovyanGFX& d) {
    d.startWrite();d.fillScreen(BG_DEEP);d.setTextSize(1);d.setTextWrap(false);
    d.fillRect(0,0,ROAMER_WIDTH,18,BG_CARD);
    d.drawFastHLine(0,18,ROAMER_WIDTH,BORDER);
    d.setTextColor(AMBER,BG_CARD);d.setCursor(6,5);d.print("PIXEL ROAMER v0.20 CONTROLS");
    d.setTextColor(MUTED,BG_CARD);d.setCursor(192,5);d.print("H:CLOSE");

    struct Row {const char* k1,*d1,*k2,*d2;};
    static const Row rows[]={
        {"C","Channel List",  "S","Search 28K"},
        {"SPACE","Play/Stop", "ENTER","Tune/Lock"},
        {"[ ]","Volume",      "M","Mute"},
        {",./;","Orbit/Nav",  "+/-","Zoom"},
        {"N / P","Next/Prev", "F","Favorite"},
        {"G","Globe/Sky",     "K","Favs/Bank"},
        {"B / V","Region Pg", "R","Relay/Dir"},
        {"Q","Eco/Std",       "D / W","Diag/WiFi"},
    };
    for(unsigned i=0;i<sizeof(rows)/sizeof(*rows);i++){
        int y=24+int(i)*13;
        d.setTextColor(AMBER,BG_DEEP);d.setCursor(6,y);d.print(rows[i].k1);
        d.setTextColor(ICE,BG_DEEP);d.setCursor(42,y);d.print(rows[i].d1);
        d.setTextColor(AMBER,BG_DEEP);d.setCursor(126,y);d.print(rows[i].k2);
        d.setTextColor(ICE,BG_DEEP);d.setCursor(164,y);d.print(rows[i].d2);
    }
    d.endWrite();
}
}
