#include "roamer.h"
#include "world_data.h"
#include "station_catalog.h"
#include "directory_density.h"
#ifdef __wasm__
extern "C" float sinf(float), cosf(float), sqrtf(float), fmodf(float,float), atan2f(float,float);
#define isfinite __builtin_isfinite
#else
#include <math.h>
#endif

namespace {
bool stationAac=false;
constexpr float PI=3.14159265358979323846f, RAD=PI/180;
constexpr int W=ROAMER_WIDTH,H=ROAMER_HEIGHT,CX=67,CY=67,PANEL_X=135;
bool sceneDirty=true;
uint8_t dirtyX=0,volumePercent=50;
bool volumeMuted=false;
#ifdef ROAMER_PACKED_FRAMEBUFFER
uint8_t frame[(W*H+1)/2];
#else
uint8_t frame[W*H];
#endif
// Packed RRGGBB. RGB565 conversion is only performed at the hardware boundary.
const uint32_t colors[]={
    0x080f1b,0x101e2b,0x18313c,0x294651,
    0x2c635e,0x49947a,0x8cd6aa,0xe7edda,
    0xffb454,0xa47247,0x667e89,0x345564,
    0x17232f,0x0e1926,0xbee6d2,0xeca56c
};
constexpr int MAX_STATIONS=24;
uint16_t density[648]={};
int directoryNotice=0;
struct Station {
    char name[64],city[16],country[16],genre[16];
    float lon,lat;bool hasGeo;
};
Station stations[MAX_STATIONS];
int COUNT=1;
char scratch[512];
void copyText(char* dest,const char* src,int size) {
    int i=0;for(;src&&src[i]&&i<size-1;i++)dest[i]=src[i];dest[i]=0;
}
void setStation(int i,const char* name,const char* country,const char* genre,float lo,float la,int hasGeo) {
    if(i<0||i>=COUNT)return;
    auto& station=stations[i];
    copyText(station.name,name,64);copyText(station.city,name,15);
    copyText(station.country,country,15);copyText(station.genre,genre,15);
    station.hasGeo=hasGeo&&isfinite(lo)&&isfinite(la)&&lo>=-180&&lo<=180&&la>=-90&&la<=90;
    station.lon=station.hasGeo?lo:0;station.lat=station.hasGeo?la:0;
}
float lon=40,lat=22;
int selected=0,scene=0,zoom=0;
bool audioNotice=false,helpOpen=false;
int audioState=0,audioPercent=0,audioUnderruns=0;
int networkState=-1;
int localMinute=-1,stationBitrate=0;
uint32_t savedMask=0;
float sl,cl,sp,cp;

// Compact original 5x7 bitmap alphabet; row bits, top to bottom.
const char glyphChars[]="ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-+./:<>? []";
const uint8_t glyphs[][7]={
{14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},
{30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
{14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{31,4,4,4,4,4,31},
{7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
{17,27,21,21,17,17,17},{17,25,25,21,19,19,17},{14,17,17,17,17,17,14},
{30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
{17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
{14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
{30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
{14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
{14,17,17,15,1,1,14},
{0,0,0,31,0,0,0},{0,4,4,31,4,4,0},{0,0,0,0,0,6,6},
{1,2,2,4,8,8,16},{0,6,6,0,6,6,0},{2,4,8,16,8,4,2},
{8,4,2,1,2,4,8},{14,17,1,2,4,0,4},{0,0,0,0,0,0,0},
{14,8,8,8,8,8,14},{14,2,2,2,2,2,14}
};
bool globeClip=false;
void pixel(int x,int y,int c) {
    if(globeClip&&(x<0||x>134||y<0||y>134))return;
    if(x>=0&&x<W&&y>=0&&y<H){
        const unsigned n=y*W+x;
#ifdef ROAMER_PACKED_FRAMEBUFFER
        const unsigned shift=(n&1)*4;
        frame[n/2]=(frame[n/2]&~(15u<<shift))|((c&15u)<<shift);
#else
        frame[n]=(uint8_t)c;
#endif
    }
}
void rect(int x,int y,int w,int h,int c) {
    for(int j=0;j<h;j++)for(int i=0;i<w;i++)pixel(x+i,y+j,c);
}
void text(int x,int y,const char* s,int c) {
    for(;*s;s++,x+=6) {
        int k=0;
        while(glyphChars[k]&&glyphChars[k]!=*s)++k;
        if(!glyphChars[k])k=43;
        for(int j=0;j<7;j++)for(int i=0;i<5;i++)
            if(glyphs[k][j]&(1<<(4-i)))pixel(x+i,y+j,c);
    }
}
void line(int x0,int y0,int x1,int y1,int c) {
    int dx=x1-x0,dy=y1-y0;
    int sx=dx<0?-1:1,sy=dy<0?-1:1;
    dx=dx<0?-dx:dx; dy=dy<0?-dy:dy;
    int err=dx-dy;
    while(true) {
        pixel(x0,y0,c);if(x0==x1&&y0==y1)break;
        int e=2*err;
        if(e>-dy){err-=dy;x0+=sx;}
        if(e<dx){err+=dx;y0+=sy;}
    }
}
struct V {float x,y,z;};
V sphere(float lo,float la) {
    float c=cosf(la*RAD);
    return {c*sinf(lo*RAD),sinf(la*RAD),c*cosf(lo*RAD)};
}
void camera() {sl=sinf(lon*RAD);cl=cosf(lon*RAD);sp=sinf(lat*RAD);cp=cosf(lat*RAD);}
V rotate(V p) {
    float x=p.x*cl-p.z*sl;
    float z=p.x*sl+p.z*cl;
    return {x,p.y*cp-z*sp,p.y*sp+z*cp};
}
V world(WorldPoint p) {return {p.x/32767.f,p.y/32767.f,p.z/32767.f};}
int radius() {const int sizes[]={39,60,100,160,256,410,656,1050};return sizes[zoom];}
int px(float a) {return (int)(a+0.5f);}
void cross(int x,int y,int c,int r) {
    line(x-r-2,y,x-r,y,c);line(x+r,y,x+r+2,y,c);
    line(x,y-r-2,x,y-r,c);line(x,y+r,x,y+r+2,c);
}
void globePoint(V p,int color,int size=1) {
    p=rotate(p);
    if(p.z<=0)return;
    int x=px(CX+p.x*radius()),y=px(CY-p.y*radius());
    rect(x,y,size,size,color);
}
float absValue(float v){return v<0?-v:v;}
int nameOrder(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return (unsigned char)*a-(unsigned char)*b;}
V stationPoint(int i) {
    V p=rotate(sphere(stations[i].lon,stations[i].lat));
    if(zoom<3||!stations[i].hasGeo)return p;
    int count=0,rank=0;
    for(int j=0;j<COUNT;j++)if(stations[j].hasGeo&&absValue(stations[j].lon-stations[i].lon)<.05f&&absValue(stations[j].lat-stations[i].lat)<.05f){
        count++;int cmp=nameOrder(stations[j].name,stations[i].name);
        if(cmp<0||(cmp==0&&j<i))rank++;
    }
    if(count>1&&rank>0){
        float a=rank*2.399963f,spread=(3.f+(zoom-3)*.8f)*sqrtf((float)rank);
        p.x+=cosf(a)*spread/radius();p.y+=sinf(a)*spread/radius();
    }
    return p;
}
int aimTarget() {
    if(scene)return -1;
    int nearest=-1;float best=18.f*18.f;
    for(int i=0;i<COUNT;i++){
        if(!stations[i].hasGeo)continue;
        V p=stationPoint(i);if(p.z<=0)continue;
        float d=(p.x*p.x+p.y*p.y)*radius()*radius();
        if(d<best){best=d;nearest=i;}
    }
    return nearest;
}
void stars() {
    for(int i=0;i<53;i++) {
        int x=(i*71+19)%135,y=(i*37+9)%135;
        if((x-CX)*(x-CX)+(y-CY)*(y-CY)>(radius()+4)*(radius()+4))
            pixel(x,y,i%9==0?10:3);
    }
}
void globe() {
    globeClip=true;
    stars();
    int r=radius();
    for(int y=-67;y<=67;y++)for(int x=-67;x<=67;x++) {
        int d=x*x+y*y;
        if(d>r*r)continue;
        int c=d>(r-1)*(r-1)?3:1;
        if(c==1&&x-y<r/2&&(x+y)%3==0)c=2;
        pixel(CX+x,CY+y,c);
    }
    // Dotted graticules, sampled in geographic coordinates, back-face culled.
    for(const auto& point:GRID)globePoint(world(point),3);
    for(const auto& point:LAND) {
        V p=rotate(world(point)); if(p.z<=0)continue;
        int c=(p.z>0.5f&&p.x-p.y<0.25f)?5:4;
        pixel(px(CX+p.x*r),px(CY-p.y*r),c);
    }
    for(const auto& point:COAST) {
        V p=rotate(world(point)); if(p.z<=0)continue;
        pixel(px(CX+p.x*r),px(CY-p.y*r),p.z>.35f?6:5);
    }
    // Fixed 1.3 KiB geographic density layer: directory size never affects frame cost.
    if(zoom<2){
        struct Trig {float s,c;};
        Trig longitude[36],latitude[18];
        for(int i=0;i<36;i++){float a=(i*10.f-175.f)*RAD;longitude[i]={sinf(a),cosf(a)};}
        for(int i=0;i<18;i++){float a=(i*10.f-85.f)*RAD;latitude[i]={sinf(a),cosf(a)};}
        for(int i=0;i<648;i++)if(density[i]){
            const auto lo=longitude[i%36],la=latitude[i/36];
            V p=rotate({la.c*lo.s,la.s,la.c*lo.c});
            if(p.z>.05f){
                int x=px(CX+p.x*r),y=px(CY-p.y*r);
                // Muted hollow density marks are regions, never selectable stations.
                pixel(x,y,11);
                if(density[i]>10){pixel(x,y,0);pixel(x-1,y,11);pixel(x+1,y,11);pixel(x,y-1,11);pixel(x,y+1,11);}
            }
        }
    }
    // Suppress overlapping unselected markers in 7px screen cells.
    bool occupied[20*20]={};
    for(int order=0;order<COUNT;order++) {
        int i=order==COUNT-1?selected:order>=selected?order+1:order;
        if(!stations[i].hasGeo)continue;
        V p=stationPoint(i); if(p.z<=0)continue;
        int x=px(CX+p.x*r),y=px(CY-p.y*r);
        if(x<0||x>134||y<0||y>134)continue;
        int cell=(y/7)*20+x/7;
        if(zoom<3&&i!=selected&&cell>=0&&cell<400&&occupied[cell])continue;
        if(cell>=0&&cell<400)occupied[cell]=true;
        rect(x-1,y-1,3,3,0);
        pixel(x,y,i==selected?8:7);
        if(i==selected){pixel(x-2,y,8);pixel(x+2,y,8);}
        else if(savedMask&(1u<<i))pixel(x+1,y,8);
    }
    // Reticle is fixed to the geographic camera center, never to a station marker.
    int target=aimTarget();
    if(target>=0){V p=stationPoint(target);
        int x=px(CX+p.x*r),y=px(CY-p.y*r);rect(x-1,y-1,3,3,8);
    }
    rect(CX-7,CY-1,5,3,0);rect(CX+3,CY-1,5,3,0);
    rect(CX-1,CY-7,3,5,0);rect(CX-1,CY+3,3,5,0);
    rect(CX-1,CY-1,3,3,0);cross(CX,CY,target>=0?8:7,4);pixel(CX,CY,target>=0?8:7);
    globeClip=false;
    

}
V skyNode(int i) {
    // Deliberate star-space layout, not geographic positions or real stars.
    float angle=i*2.399963f;
    float height=-.8f+1.6f*i/(COUNT>1?COUNT-1:1);
    float r=sqrtf(1-height*height);
    return {r*sinf(angle)*1.25f,height,r*cosf(angle)*1.25f};
}
void sky() {
    globeClip=true;
    // Sparse 3D star volume. Camera movement produces depth-dependent parallax.
    for(int i=0;i<100;i++) {
        V p={((i*67)%101-50)/25.f,((i*37)%97-48)/27.f,((i*43)%89-44)/27.f};
        p=rotate(p);float scale=(38+zoom*5)/(3.4f-p.z);
        int x=px(CX+p.x*scale),y=px(CY-p.y*scale);
        if(x>=0&&x<135&&y>=0&&y<135)pixel(x,y,p.z>0?10:3);
    }
    // Back to front painter order for real station nodes in the star layout.
    int order[MAX_STATIONS];V positions[MAX_STATIONS];
    for(int i=0;i<COUNT;i++){order[i]=i;positions[i]=rotate(skyNode(i));}
    for(int i=0;i<COUNT;i++)for(int j=i+1;j<COUNT;j++)
        if(positions[order[i]].z>positions[order[j]].z){int t=order[i];order[i]=order[j];order[j]=t;}
    for(int k=0;k<COUNT;k++) {
        int i=order[k];V p=positions[i];
        float scale=(65+zoom*7)/(2.9f-p.z);
        int x=px(CX+p.x*scale),y=px(CY-p.y*scale);
        int size=p.z>.4f?3:2;
        rect(x,y,size,size,i==selected?8:p.z>0?6:5);
        if(i==selected)cross(x+1,y+1,8,5);
    }
    globeClip=false;
}
void panel() {
    rect(PANEL_X,0,1,H,3);
    const Station& s=stations[selected];
    char title[16];copyText(title,s.name,16);
    text(143,10,title,8);
    int length=0;while(s.name[length])length++;
    if(length>15){copyText(title,s.name+15,16);text(143,21,title,8);}
    text(143,37,s.country,6);
    char clock[]="LOCAL --:--";
    if(localMinute>=0){int hour=localMinute/60,minute=localMinute%60;
        clock[6]='0'+hour/10;clock[7]='0'+hour%10;clock[9]='0'+minute/10;clock[10]='0'+minute%10;}
    text(143,51,clock,localMinute>=0?14:10);
    text(143,69,s.genre,10);
    char volume[]="VOL 000";
    int digit=4;
    if(volumePercent==100)volume[digit++]='1';
    if(volumePercent>=10)volume[digit++]='0'+volumePercent/10%10;
    volume[digit++]='0'+volumePercent%10;
    volume[digit]=0;
    text(143,59,volumeMuted?"MUTE":volume,volumeMuted?8:10);
    char quality[]="MP3 --- KBPS";
    if(stationAac){quality[0]='A';quality[1]='A';quality[2]='C';}
    if(stationBitrate>0){quality[4]='0'+stationBitrate/100;quality[5]='0'+stationBitrate/10%10;quality[6]='0'+stationBitrate%10;if(quality[4]=='0')quality[4]=' ';}
    text(143,82,quality,10);
    rect(143,96,89,1,3);
    static const char* states[]={"READY","CONNECTING","PREBUFFER","PLAYING","REBUFFER","RETRY","STOPPED","ERROR"};
    const char* status=states[audioState];
    if(networkState==0)status="W: WIFI SETUP";
    if(networkState==1)status="WIFI JOINING";
    if(networkState==3)status="WIFI OFFLINE";
    const bool online=networkState<0||networkState==2;
    pixel(144,107,online&&audioState==3?6:!online||audioState==7?8:10);
    text(151,104,status,online&&audioState==3?6:!online||audioState==7?8:10);
    if(online&&audioState&&audioPercent>=0){rect(143,115,89,2,2);rect(143,115,89*audioPercent/100,2,6);}
    const char* scales[]={"1.0X","1.5X","2.6X","4.1X","6.6X","10X","17X","27X"};
    text(143,124,scene?"SKY":scales[zoom],10);
    if(savedMask&(1u<<selected))text(197,124,"SAVED",8);
}
void focus() {
    if(scene==0){if(stations[selected].hasGeo){lon=stations[selected].lon;lat=stations[selected].lat;
        camera();V marker=stationPoint(selected);
        float cosLat=cosf(lat*RAD);if(cosLat<.2f)cosLat=.2f;
        lon+=marker.x/RAD/cosLat;lat+=marker.y/RAD;
        if(lon>180)lon-=360;
        if(lon< -180)lon+=360;
        if(lat>80)lat=80;
        if(lat< -80)lat=-80;}}
    else {
        V p=skyNode(selected);
        lon=atan2f(p.x,p.z)/RAD;
        lat=atan2f(p.y,sqrtf(p.x*p.x+p.z*p.z))/RAD;
    }
}
} // namespace

extern "C" {
void roamer_network_status(int state){networkState=state>=0&&state<=3?state:-1;}
void roamer_audio_codec(int aac){stationAac=aac!=0;}
void roamer_station_info(int minute,int bitrate){localMinute=minute>=0&&minute<1440?minute:-1;stationBitrate=bitrate>0&&bitrate<1000?bitrate:0;}
void roamer_directory_notice(int state){directoryNotice=state;}
void roamer_volume(int percent,int muted){
    volumePercent=percent<0?0:percent>100?100:percent;volumeMuted=muted!=0;
}
void roamer_density_set(int cell,int count){
    if(cell>=0&&cell<648){density[cell]=count<0?0:count>65535?65535:count;sceneDirty=true;}
}
void roamer_init(){
    sceneDirty=true;stationAac=false;roamer_volume(50,0);
    directoryNotice=0;helpOpen=false;localMinute=-1;stationBitrate=0;networkState=-1;
    for(int i=0;i<648;i++)density[i]=DIRECTORY_DENSITY[i];
    lon=40;lat=22;zoom=1;selected=0;scene=0;savedMask=0;audioNotice=false;audioState=0;audioPercent=-1;audioUnderruns=0;
    COUNT=catalog::COUNT>MAX_STATIONS?MAX_STATIONS:catalog::COUNT;
    for(int i=0;i<COUNT;i++){
        const auto& s=catalog::get(i);setStation(i,s.displayName,s.country,s.genre,s.lon,s.lat,s.hasGeo);
    }
}
void roamer_catalog_begin(int n){sceneDirty=true;COUNT=n<1?1:n>MAX_STATIONS?MAX_STATIONS:n;selected=0;savedMask=0;localMinute=-1;stationBitrate=0;}
void roamer_station_set(int i,const char* name,const char* country,const char* genre,float lo,float la,int geo){sceneDirty=true;setStation(i,name,country,genre,lo,la,geo);}
char* roamer_scratch(){return scratch;}
int roamer_has_geo(int i){return stations[((i%COUNT)+COUNT)%COUNT].hasGeo;}

void roamer_invalidate_scene(){sceneDirty=true;}
int roamer_dirty_x(){return dirtyX;}
void roamer_render(){
    dirtyX=sceneDirty||helpOpen?0:PANEL_X;
    if(dirtyX==0){
        for(unsigned i=0;i<sizeof(frame);i++)frame[i]=0;
        camera();
        if(scene==0)globe();else sky();
        sceneDirty=false;
    }else rect(PANEL_X,0,W-PANEL_X,H,0);
    panel();
    static const char* notices[]={"","LOADING...","STOP AUDIO","CACHE KEPT","PAGE READY",
                                  "NO FAVORITES","BANK FULL","SAVE FAILED","FAVORITES","SEED STATIONS"};
    if(directoryNotice>0&&directoryNotice<int(sizeof(notices)/sizeof(*notices))){
        rect(140,92,100,29,0);text(143,96,notices[directoryNotice],10);
        if(directoryNotice==2)text(143,106,"THEN B / V",10);
    }
    if(helpOpen){
        rect(10,7,220,108,0);rect(10,7,220,1,3);
        text(18,14,"HELP                     H CLOSE",7);
        text(18,29,"ARROWS MOVE    +/- ZOOM",6);
        text(18,40,"SPACE PLAY     ENTER FOCUS",6);
        text(18,51,"N/P STATION    G EARTH/SKY",6);
        text(18,62,"F SAVE        B/V DIRECTORY",6);
        text(18,73,"[ ] VOLUME    M MUTE",6);
        text(18,84,networkState>=0?"W WIFI SETUP   D AUDIO DIAG":"WHITE DOT - STATION",7);
        text(18,95,networkState>=0?"K SEED/SAVED  Q ECONOMY":"DIM RING - AREA DENSITY",10);
        if(networkState>=0)text(18,106,"SHIFT+V PREV PAGE",10);
    }
}
void roamer_orbit(float dx,float dy){
    if(!isfinite(dx)||!isfinite(dy))return;
    sceneDirty=true;
    lon=fmodf(lon+dx,360.f);
    if(lon>=180)lon-=360;
    if(lon< -180)lon+=360;
    lat+=dy;if(lat>80)lat=80;if(lat<-80)lat=-80;
}
int roamer_target(){camera();return aimTarget();}
int roamer_pick_target(){camera();int target=aimTarget();if(target>=0&&target!=selected){selected=target;sceneDirty=true;}return target;}
int roamer_zoom_level(){return zoom;}
void roamer_zoom(int delta){
    const int next=delta< -zoom?0:delta>7-zoom?7:zoom+delta;
    if(next!=zoom){zoom=next;sceneDirty=true;}
}
void roamer_select(int i){sceneDirty=true;selected=((i%COUNT)+COUNT)%COUNT;localMinute=-1;stationBitrate=0;audioNotice=false;focus();}
void roamer_input(int action) {
    if(action==15){helpOpen=!helpOpen;sceneDirty=true;return;}
    if(helpOpen){helpOpen=false;sceneDirty=true;}
    const float step=39.f/radius();
    switch(action) {
        case LEFT:roamer_orbit(-8*step,0);break;case RIGHT:roamer_orbit(8*step,0);break;
        case UP:roamer_orbit(0,6*step);break;case DOWN:roamer_orbit(0,-6*step);break;
        case NEXT:roamer_select(selected+1);break;case PREVIOUS:roamer_select(selected-1);break;
        case TOGGLE_SCENE:sceneDirty=true;scene=1-scene;focus();break;
        case FAVORITE:sceneDirty=true;savedMask^=1u<<selected;break;
        case FOCUS:{
            if(scene==0){camera();int target=aimTarget();if(target>=0)roamer_select(target);break;}
            camera();float score=-100;int best=selected;
            for(int i=0;i<COUNT;i++) {
                if(scene==0&&!stations[i].hasGeo)continue;
                V p=rotate(scene?skyNode(i):sphere(stations[i].lon,stations[i].lat));
                float value=scene?p.z/sqrtf(p.x*p.x+p.y*p.y+p.z*p.z):p.z;
                if(value>score){score=value;best=i;}
            }
            roamer_select(best);break;
        }
        case AUDIO_NOTICE:audioNotice=!audioNotice;break;
        case ZOOM_IN:roamer_zoom(1);break;case ZOOM_OUT:roamer_zoom(-1);break;
    }
}
void roamer_set_favorites(uint32_t m){
    m&=(1u<<COUNT)-1;
    if(m!=savedMask){savedMask=m;sceneDirty=true;}
}
void roamer_audio_status(int s,int p,int u){
    audioState=s<0?0:s>7?7:s;
    audioPercent=p<0?-1:p>100?100:p;
    audioUnderruns=u<0?0:u;
}
uint32_t roamer_favorites(){return savedMask;}
int roamer_selected(){return selected;}
int roamer_mode(){return scene;}
int roamer_count(){return COUNT;}
float roamer_longitude(){return lon;}
float roamer_latitude(){return lat;}
const uint8_t* roamer_pixels(){return frame;}
unsigned roamer_framebuffer_bytes(){return sizeof(frame);}
uint8_t roamer_pixel_at(int offset){
    if(offset<0||offset>=W*H)return 0;
#ifdef ROAMER_PACKED_FRAMEBUFFER
    return (frame[offset/2]>>((offset&1)*4))&15;
#else
    return frame[offset];
#endif
}
const uint32_t* roamer_palette(){return colors;}
const char* roamer_name(int i){return stations[((i%COUNT)+COUNT)%COUNT].name;}
const char* roamer_city(int i){return stations[((i%COUNT)+COUNT)%COUNT].city;}
int roamer_project(float longitude,float latitude,float* x,float* y){
    camera();V p=rotate(sphere(longitude,latitude));
    *x=CX+p.x*radius();*y=CY-p.y*radius();return p.z>0;
}
}
