#pragma once
#include <stdint.h>

// A pure policy so timing and playback safety can be checked without hardware.
namespace power {
constexpr uint32_t DIM_AFTER_MS=60'000;
constexpr uint32_t SCREEN_OFF_AFTER_MS=180'000;
constexpr uint32_t WIFI_DOZE_AFTER_MS=30'000;
constexpr uint8_t ACTIVE_BRIGHTNESS=110;
constexpr uint8_t DIM_BRIGHTNESS=24;

struct Decision {
    uint8_t brightness;
    bool wifiDoze;
    bool screenOff;
};

inline Decision decide(uint32_t idleMs,bool streamBusy) {
    // Never enable modem sleep while a source can be connecting or decoding.
    return {
        static_cast<uint8_t>(idleMs>=SCREEN_OFF_AFTER_MS?0:idleMs>=DIM_AFTER_MS?DIM_BRIGHTNESS:ACTIVE_BRIGHTNESS),
        !streamBusy&&idleMs>=WIFI_DOZE_AFTER_MS,
        idleMs>=SCREEN_OFF_AFTER_MS
    };
}
}
