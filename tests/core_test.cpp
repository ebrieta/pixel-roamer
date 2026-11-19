#include "roamer.h"
#include "station_catalog.h"
#include "source_routes.h"
#include <set>
#include <string>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>

uint32_t hash() {
    uint32_t h=2166136261u;
    for(int i=0;i<240*135;i++){h^=roamer_pixel_at(i);h*=16777619;}
    return h;
}
int main(int argc,char** argv) {
    roamer_init();
    float x,y;
    assert(roamer_project(40,22,&x,&y));
    assert(fabs(x-67)<.01&&fabs(y-67)<.01);
    assert(!roamer_project(-140,-22,&x,&y)); // antipode is hidden
    roamer_render();uint32_t start=hash();
    roamer_orbit(360,0);roamer_render();assert(start==hash());
    roamer_input(RIGHT);roamer_render();assert(start!=hash());
    roamer_orbit(-10000,0);assert(roamer_longitude()>=-180&&roamer_longitude()<180);
    roamer_orbit(0,1000);assert(roamer_latitude()==80);
    roamer_orbit(0,-2000);assert(roamer_latitude()==-80);
    roamer_select(-1);assert(roamer_selected()==11);
    roamer_input(NEXT);assert(roamer_selected()==0);
    roamer_input(FAVORITE);assert(roamer_favorites()==1);
    roamer_input(FAVORITE);assert(roamer_favorites()==0);
    roamer_set_favorites(0xffffffff);assert(roamer_favorites()==4095);
    roamer_set_favorites(0);
    // Full camera sweep: clipping/palette integrity and input-state safety.
    for(int scene=0;scene<2;scene++){
        if(scene)roamer_input(TOGGLE_SCENE);
        for(int a=0;a<360;a+=13){
            roamer_orbit(13,7);
            roamer_render();
            for(int i=0;i<240*135;i++)assert(roamer_pixel_at(i)<16);
            roamer_input(FOCUS);
            assert(roamer_selected()>=0&&roamer_selected()<roamer_count());
        }
    }
    roamer_catalog_begin(1);
    roamer_station_set(0,"NO GEO","UNKNOWN","RADIO",0,0,0);
    assert(!roamer_has_geo(0));roamer_select(100);assert(roamer_selected()==0);
    roamer_input(TOGGLE_SCENE);roamer_render();
    roamer_station_set(0,"ZERO GEO","TEST","MP3",0,0,1);assert(roamer_has_geo(0));
    roamer_station_set(0,"BAD GEO","TEST","MP3",181,91,1);assert(!roamer_has_geo(0));
    roamer_catalog_begin(1000);assert(roamer_count()==24);
    roamer_set_favorites(0xffffffffu);assert(roamer_favorites()==0xffffffu);
    roamer_init();roamer_catalog_begin(3);
    roamer_station_set(0,"A","TEST","MP3",40,22,1);
    roamer_station_set(1,"B","TEST","MP3",46,22,1);
    roamer_station_set(2,"UNKNOWN","TEST","MP3",45,22,0);
    roamer_select(0);roamer_orbit(5,0);
    assert(roamer_target()==1);float beforeLon=roamer_longitude();
    assert(roamer_pick_target()==1&&roamer_selected()==1);
    assert(roamer_longitude()==beforeLon); // Highlight never moves the camera.
    roamer_orbit(180,0);assert(roamer_target()==-1);
    roamer_init();roamer_catalog_begin(3);roamer_zoom(3);
    roamer_station_set(0,"A","TEST","MP3",40,22,1);
    roamer_station_set(1,"B","TEST","MP3",40,22,1);
    roamer_station_set(2,"C","TEST","MP3",40,22,1);
    for(int i=0;i<3;i++){roamer_select(i);assert(roamer_target()==i);roamer_render();}
    roamer_init();roamer_render();
    const auto idleHash=hash();
    roamer_network_status(0);roamer_render();assert(hash()!=idleHash);
    const auto setupHash=hash();
    roamer_network_status(1);roamer_render();assert(hash()!=setupHash);
    const auto joiningHash=hash();
    roamer_network_status(3);roamer_render();assert(hash()!=joiningHash);
    const auto offlineHash=hash();
    roamer_network_status(2);roamer_render();assert(hash()!=offlineHash&&hash()!=joiningHash);
    roamer_network_status(-1);roamer_render();assert(hash()==idleHash);
    roamer_network_status(2);roamer_render();
    roamer_other_station("GROOVE SALAD");
    roamer_audio_status(4,21,1);roamer_render_panel();
    auto partial=hash();roamer_render();assert(hash()==partial);
    std::set<std::string> ids;
    for(unsigned bank=0;bank<catalog::bankCount();bank++){
        catalog::selectBank(bank);
        assert(catalog::count()>0&&catalog::count()<=24);
        for(unsigned i=0;i<catalog::count();i++){
            const auto& station=catalog::get(i);
            assert(ids.insert(station.id).second);
            assert(station.routeCount>0&&station.routeCount<=3);
            for(unsigned route=0;route<station.routeCount;route++)
                assert(radio::validStreamUrl(station.urls[route]));
        }
    }
    printf("PASS: %zu unique presets in %u banks; panel and full frame match\n",ids.size(),catalog::bankCount());
    roamer_init();roamer_render();
    printf("PASS: projection, culling, rotation, wrapping, favorites, modes, palette\n");
    printf("framebuffer=%u bytes; initial_hash=%08x\n",roamer_framebuffer_bytes(),hash());
    if(argc>1) {
        FILE* f=fopen(argv[1],"wb");assert(f);
        fprintf(f,"P6\n240 135\n255\n");
        for(int i=0;i<240*135;i++){
            uint32_t c=roamer_palette()[roamer_pixel_at(i)];
            unsigned char rgb[]={(unsigned char)(c>>16),(unsigned char)(c>>8),(unsigned char)c};
            fwrite(rgb,1,3,f);
        }
        fclose(f);
    }
}
