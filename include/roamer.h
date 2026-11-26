#pragma once
#include <stdint.h>

// Identical core is compiled for ESP32, native tests and WebAssembly.
// No allocation, networking, platform clock, or hardware API in this layer.
extern "C" {
void roamer_init();
// Local wall-clock minute from a resolved timezone, -1 when unavailable.
void roamer_station_info(int minute,int bitrate);
void roamer_audio_codec(int aac);
void roamer_directory_notice(int state);
void roamer_density_set(int cell,int count);
void roamer_render();
void roamer_invalidate_scene();
int roamer_dirty_x(); // Left edge of the region updated by the last render.
void roamer_volume(int percent,int muted);
void roamer_catalog_begin(int count);
void roamer_station_set(int index,const char* name,const char* country,const char* genre,float longitude,float latitude,int hasGeo);
char* roamer_scratch();
int roamer_has_geo(int index);
void roamer_input(int action);
void roamer_orbit(float longitude_delta, float latitude_delta);
void roamer_zoom(int delta);
int roamer_zoom_level();
int roamer_target();
int roamer_pick_target();
void roamer_select(int index);
void roamer_set_favorites(uint32_t mask);
void roamer_audio_status(int state,int bufferedPercent,int underruns);
// -1: browser-owned; 0: setup needed; 1: joining; 2: online; 3: failed.
void roamer_network_status(int state);
uint32_t roamer_favorites();
int roamer_selected();
int roamer_mode();
int roamer_count();
float roamer_longitude();
float roamer_latitude();
const uint8_t* roamer_pixels();
// The device stores two 4-bit palette indices per byte; this accessor also
// works with the browser's 8-bit framebuffer. Out-of-range reads return black.
uint8_t roamer_pixel_at(int offset);
unsigned roamer_framebuffer_bytes();
const uint32_t* roamer_palette();
const char* roamer_name(int index);
const char* roamer_city(int index);
// Diagnostic projection: returns 1 if a surface point faces the camera.
int roamer_project(float longitude, float latitude, float* x, float* y);
}
enum RoamerAction {
    LEFT=1, RIGHT, UP, DOWN, NEXT, PREVIOUS, TOGGLE_SCENE,
    FAVORITE, FOCUS, AUDIO_NOTICE, ZOOM_IN, ZOOM_OUT
};
constexpr int ROAMER_WIDTH=240, ROAMER_HEIGHT=135;
