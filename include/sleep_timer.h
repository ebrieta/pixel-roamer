#pragma once

#include <stdint.h>

namespace sleep_timer {

class SleepTimer {
    static constexpr uint8_t presets_[] = {0, 15, 30, 45, 60};
    static constexpr uint32_t msPerMinute_ = 60000;
    static constexpr uint32_t fadeMs_ = 30000;

    uint32_t startMs_ = 0;
    uint8_t minutes_ = 0;

    uint32_t remainingMs(uint32_t nowMs) const {
        const uint32_t elapsed = nowMs - startMs_;
        const uint32_t duration = minutes_ * msPerMinute_;
        return elapsed < duration ? duration - elapsed : 0;
    }

public:
    uint8_t cycle(uint32_t nowMs) {
        for (uint8_t preset : presets_) {
            if (preset > minutes_) {
                setMinutes(preset, nowMs);
                return minutes_;
            }
        }
        cancel();
        return 0;
    }

    void setMinutes(uint8_t minutes, uint32_t nowMs) {
        minutes_ = minutes > 180 ? 180 : minutes;
        startMs_ = nowMs;
    }

    void cancel() { minutes_ = 0; }
    bool active() const { return minutes_ != 0; }

    uint32_t remainingSec(uint32_t nowMs) const {
        return (remainingMs(nowMs) + 999) / 1000;
    }

    uint8_t remainingMinCeil(uint32_t nowMs) const {
        return static_cast<uint8_t>((remainingMs(nowMs) + msPerMinute_ - 1) / msPerMinute_);
    }

    float volumeScale(uint32_t nowMs) const {
        if (!active()) return 1.0f;
        const uint32_t remaining = remainingMs(nowMs);
        return remaining >= fadeMs_ ? 1.0f : static_cast<float>(remaining) / fadeMs_;
    }

    bool pollExpired(uint32_t nowMs) {
        if (!active() || remainingMs(nowMs) != 0) return false;
        cancel();
        return true;
    }
};

}
