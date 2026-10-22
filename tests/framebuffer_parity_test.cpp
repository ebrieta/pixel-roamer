#include "roamer.h"
#include <assert.h>
#include <stdio.h>

// Run once in each framebuffer build and compare the output files. The trace
// includes zooms, clipped geometry, sky, selected markers, help and network UI.
int main(int argc,char** argv){
    assert(argc==2);FILE* trace=fopen(argv[1],"wb");assert(trace);
    roamer_init();
    assert(roamer_pixel_at(-1)==0&&roamer_pixel_at(240*135)==0);
    for(int scene=0;scene<2;scene++){
        if(scene)roamer_input(TOGGLE_SCENE);
        for(int zoom=0;zoom<8;zoom++){
            roamer_zoom(-20);roamer_zoom(zoom);
            for(int angle=0;angle<20;angle++){
                roamer_orbit(19,7);roamer_select(angle%roamer_count());
                roamer_network_status(angle%5-1);
                if(angle%5==0)roamer_input(15);
                roamer_render();uint32_t hash=2166136261u;
                for(int i=0;i<240*135;i++){
                    const auto p=roamer_pixel_at(i);assert(p<16);
                    hash^=p;hash*=16777619u;
                }
                assert(fwrite(&hash,sizeof(hash),1,trace)==1);
            }
        }
    }
    fclose(trace);printf("PASS: 320 frames; storage %u bytes\n",roamer_framebuffer_bytes());
}
