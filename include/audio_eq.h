#pragma once

#include <algorithm>
#include <cmath>
#include <stddef.h>
#include <stdint.h>

namespace roamer_audio {

enum class EqPreset : uint8_t { Flat = 0, Voice = 1, Warm = 2, Count = 3 };

inline const char* eqPresetName(EqPreset preset) {
    switch (preset) {
        case EqPreset::Voice: return "VOICE";
        case EqPreset::Warm: return "WARM";
        default: return "FLAT";
    }
}

class StereoBiquadEq {
    struct Coefficients {
        float b0, b1, b2, a1, a2;
    };
    struct State {
        float z1, z2;

        static float flushTiny(float value) {
            return std::fabs(value) < 1e-20f ? 0.0f : value;
        }

        float process(float input, const Coefficients& c) {
            const float output = c.b0 * input + z1;
            z1 = flushTiny(c.b1 * input - c.a1 * output + z2);
            z2 = flushTiny(c.b2 * input - c.a2 * output);
            return output;
        }
    };

    Coefficients sections_[2]{};
    State state_[2][2]{};
    bool bypass_ = true;

    static float angularFrequency(float frequency, float sampleRate) {
        // Keep the shelf away from Nyquist at the lowest supported rates.
        return 6.283185307179586f * std::min(frequency, 0.45f * sampleRate) / sampleRate;
    }

    static Coefficients normalize(float b0, float b1, float b2, float a0, float a1, float a2) {
        const float scale = 1.0f / a0;
        return {b0 * scale, b1 * scale, b2 * scale, a1 * scale, a2 * scale};
    }

    // Audio EQ Cookbook coefficients, with shelf slope S = 1.
    static Coefficients shelf(float frequency, float gainDb, float sampleRate, bool high) {
        const float omega = angularFrequency(frequency, sampleRate);
        const float a = std::pow(10.0f, gainDb / 40.0f);
        const float plus = a + 1.0f;
        const float minus = a - 1.0f;
        const float c = std::cos(omega);
        const float beta = std::sqrt(2.0f * a) * std::sin(omega);
        if (high) {
            return normalize(a * (plus + minus * c + beta), -2.0f * a * (minus + plus * c),
                             a * (plus + minus * c - beta), plus - minus * c + beta,
                             2.0f * (minus - plus * c), plus - minus * c - beta);
        }
        return normalize(a * (plus - minus * c + beta), 2.0f * a * (minus - plus * c),
                         a * (plus - minus * c - beta), plus + minus * c + beta,
                         -2.0f * (minus + plus * c), plus + minus * c - beta);
    }

    static Coefficients peak(float frequency, float gainDb, float q, float sampleRate) {
        const float omega = angularFrequency(frequency, sampleRate);
        const float a = std::pow(10.0f, gainDb / 40.0f);
        const float alpha = std::sin(omega) / (2.0f * q);
        const float middle = -2.0f * std::cos(omega);
        return normalize(1.0f + alpha * a, middle, 1.0f - alpha * a,
                         1.0f + alpha / a, middle, 1.0f - alpha / a);
    }

    static int16_t roundAndClip(float output) {
        if (output >= 32767.0f) return 32767;
        if (output <= -32768.0f) return -32768;
        return static_cast<int16_t>(output + (output < 0.0f ? -0.5f : 0.5f));
    }

    int16_t processChannel(int16_t input, State (&state)[2]) const {
        const float first = state[0].process(static_cast<float>(input), sections_[0]);
        const float output = state[1].process(first, sections_[1]);
        if (!std::isfinite(output)) {
            state[0] = state[1] = {};
            return 0;
        }
        return roundAndClip(output);
    }

public:
    void reset() {
        for (auto& channel : state_) {
            for (auto& section : channel) section = {};
        }
    }

    void configure(EqPreset preset, uint32_t sampleRate) {
        reset();
        const float rate = static_cast<float>(std::clamp(sampleRate, uint32_t{8000}, uint32_t{48000}));
        bypass_ = false;
        switch (preset) {
            case EqPreset::Voice:
                sections_[0] = shelf(220.0f, -4.0f, rate, false);
                sections_[1] = peak(2600.0f, 3.5f, 1.0f, rate);
                break;
            case EqPreset::Warm:
                sections_[0] = shelf(180.0f, 3.0f, rate, false);
                sections_[1] = shelf(4500.0f, -4.5f, rate, true);
                break;
            default:
                bypass_ = true;
                break;
        }
    }

    void process(int16_t* interleavedStereo, size_t frameCount) {
        if (bypass_) return;
        for (size_t frame = 0; frame < frameCount; ++frame, interleavedStereo += 2) {
            interleavedStereo[0] = processChannel(interleavedStereo[0], state_[0]);
            interleavedStereo[1] = processChannel(interleavedStereo[1], state_[1]);
        }
    }

    void processSample(int16_t& left, int16_t& right) {
        if (bypass_) return;
        left = processChannel(left, state_[0]);
        right = processChannel(right, state_[1]);
    }

    int16_t processMono(int16_t sample) {
        if (bypass_) return sample;
        auto& state = state_[0];
        const float first = state[0].process(static_cast<float>(sample), sections_[0]);
        const float output = state[1].process(first, sections_[1]);
        if (!(output >= -1e6f && output <= 1e6f)) {
            state[0] = state[1] = {};
            return 0;
        }
        return roundAndClip(output);
    }
};

static_assert(sizeof(StereoBiquadEq) < 160, "Stereo EQ must fit the firmware memory budget");

}
