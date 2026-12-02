#include "audio_eq.h"
#include <assert.h>
#include <cstdio>

using roamer_audio::EqPreset;
using roamer_audio::StereoBiquadEq;

int main() {
    for (const auto preset : {EqPreset::Flat, EqPreset::Voice, EqPreset::Warm}) {
        for (const uint32_t rate : {8000u, 22050u, 44100u, 48000u}) {
            StereoBiquadEq mono, stereo;
            mono.configure(preset, rate);
            stereo.configure(preset, rate);
            for (int i = -32768; i <= 32767; ++i) {
                const auto input = static_cast<int16_t>(i);
                int16_t left = input, right = input;
                stereo.processSample(left, right);
                assert(mono.processMono(input) == left && left == right);
                if (preset == EqPreset::Flat) assert(left == input);
            }

            // Full-scale steps exercise both clipping limits and their filter history.
            bool clippedLow = false, clippedHigh = false;
            for (int i = 0; i < 4096; ++i) {
                const int16_t input = i < 2048 ? -32768 : 32767;
                int16_t left = input, right = input;
                stereo.processSample(left, right);
                const int16_t output = mono.processMono(input);
                assert(output == left && left == right);
                clippedLow |= output == -32768;
                clippedHigh |= output == 32767;
            }
            if (preset == EqPreset::Warm) assert(clippedLow && clippedHigh);
        }
    }
    puts("PASS mono EQ matches stereo EQ on identical input and clips full-scale steps");
}
