#include "roamer.h"
#include <assert.h>
#include <stdio.h>
#include <array>

// Run once in each framebuffer build and compare the output files. The trace
// includes zooms, clipped geometry, sky, selected markers, help and network UI.
int main(int argc,char** argv){
    assert(argc==2);FILE* trace=fopen(argv[1],"wb");assert(trace);
    roamer_init();
    assert(roamer_pixel_at(-1)==0&&roamer_pixel_at(240*135)==0);
    std::array<uint8_t,ROAMER_WIDTH*ROAMER_HEIGHT> pixels;
    unsigned frames=0;
    for(int scene=0;scene<2;scene++){
        if(scene)roamer_input(TOGGLE_SCENE);
        for(int zoom=0;zoom<8;zoom++){
            roamer_zoom(-20);roamer_zoom(zoom);
            for(int angle=0;angle<20;angle++){
                roamer_orbit(19,7);roamer_select(angle%roamer_count());
                roamer_network_status(angle%5-1);
                if(angle%5==0)roamer_input(15);
                roamer_render();assert(roamer_dirty_x()==0);
                bool help=((angle/5)%2)==0;
                for(int tick=0;tick<3;++tick){
                    roamer_audio_status(tick+3,angle*5,tick);
                    roamer_network_status((angle+tick)%5-1);
                    roamer_volume(angle*5,tick==1);
                    roamer_station_info((angle*71+tick)%1440,96+tick*16);
                    roamer_audio_codec(tick==1);
                    roamer_directory_notice(tick==2?4:0);
                    roamer_render();
                    assert(roamer_dirty_x()==(help?0:135));
                    for(unsigned i=0;i<pixels.size();++i)pixels[i]=roamer_pixel_at(i);
                    roamer_invalidate_scene();roamer_render();
                    assert(roamer_dirty_x()==0);
                    for(unsigned i=0;i<pixels.size();++i)
                        assert(pixels[i]<16&&pixels[i]==roamer_pixel_at(i));
                    assert(fwrite(pixels.data(),1,pixels.size(),trace)==pixels.size());
                    ++frames;
                }
            }
        }
    }
    fclose(trace);printf("PASS: %u full/partial frame pairs; storage %u bytes\n",frames,roamer_framebuffer_bytes());
}
