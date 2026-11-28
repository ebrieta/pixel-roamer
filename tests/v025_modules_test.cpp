#include "audio_buffer.h"
#include "audio_eq.h"
#include "preset_slots.h"
#include "sleep_timer.h"
#include "solar_time.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

namespace {

void solarTest() {
    using namespace solar;

    constexpr int64_t juneNoon = 1718971200;      // 2024-06-21 12:00 UTC
    constexpr int64_t decemberNoon = 1734782400;  // 2024-12-21 12:00 UTC
    constexpr int64_t marchNoon = 1710936000;     // 2024-03-20 12:00 UTC
    constexpr int64_t septemberNoon = 1727006400; // 2024-09-22 12:00 UTC
    const auto summer = subsolarPoint(juneNoon);
    assert(summer.latDeg > 23.35f && summer.latDeg <= 23.44f);
    const auto winter = subsolarPoint(decemberNoon);
    assert(winter.latDeg < -23.35f && winter.latDeg >= -23.44f);
    assert(std::fabs(subsolarPoint(marchNoon).latDeg) < 0.25f);
    assert(std::fabs(subsolarPoint(septemberNoon).latDeg) < 0.25f);
    assert(std::fabs(summer.lonDeg) < 1.0f);
    // At the March equinox the equation of time shifts the Sun east of Greenwich.
    assert(subsolarPoint(marchNoon).lonDeg > 1.5f && subsolarPoint(marchNoon).lonDeg < 2.1f);
    assert(std::fabs(subsolarPoint(juneNoon + 3600).lonDeg - summer.lonDeg + 15.0f) < 0.01f);
    assert(std::fabs(subsolarPoint(-1).lonDeg - subsolarPoint(0).lonDeg) < 0.005f);
    assert(std::fabs(subsolarPoint(juneNoon - 43200).lonDeg) > 179.0f);

    assert(std::fabs(sunDot(summer.lonDeg, summer.latDeg, summer) - 1.0f) < 1e-6f);
    assert(std::fabs(sunDot(summer.lonDeg - 180.0f, -summer.latDeg, summer) + 1.0f) < 1e-6f);
    constexpr float radians = 0.017453292519943295f;
    const float sunLat = summer.latDeg * radians;
    assert(std::fabs(sunDot(100.0f, 42.0f, summer)
                     - sunDot(100.0f, 42.0f, std::sin(sunLat), std::cos(sunLat),
                              summer.lonDeg * radians)) < 1e-6f);

    assert(phaseFromDot(0.081f) == DayPhase::Day);
    assert(phaseFromDot(0.08f) == DayPhase::Twilight);
    assert(phaseFromDot(-0.10f) == DayPhase::Twilight);
    assert(phaseFromDot(-0.101f) == DayPhase::Night);
    assert(std::strcmp(phaseTag(DayPhase::Day), "DAY") == 0);
    assert(std::strcmp(phaseTag(DayPhase::Twilight), "DUSK") == 0);
    assert(std::strcmp(phaseTag(DayPhase::Night), "NIGHT") == 0);

    const auto east = localClockAt(juneNoon + 11 * 3600 + 15 * 60, 22.5f, 0.0f);
    assert(east.valid && east.hour == 1 && east.minute == 15 && east.phase == DayPhase::Night);
    const auto west = localClockAt(juneNoon - 11 * 3600 - 30 * 60, -7.5f, 0.0f);
    assert(west.valid && west.hour == 23 && west.minute == 30);
    const auto noon = localClockAt(juneNoon, 0.0f, 0.0f);
    assert(noon.valid && noon.hour == 12 && noon.minute == 0 && noon.phase == DayPhase::Day);
    assert(!localClockAt(1699999999, 0.0f, 0.0f).valid);
    assert(localClockAt(1700000000, 0.0f, 0.0f).valid);
    assert(!localClockAt(juneNoon, std::numeric_limits<float>::infinity(), 0.0f).valid);
}

double toneGain(roamer_audio::EqPreset preset, int frequency) {
    roamer_audio::StereoBiquadEq eq;
    eq.configure(preset, 48000);
    double inputPower = 0;
    double outputPower = 0;
    constexpr double tau = 6.283185307179586;
    for (int frame = 0; frame < 48000; ++frame) {
        const auto input = static_cast<int16_t>(8000.0 * std::sin(tau * frequency * frame / 48000));
        int16_t left = input, right = 0;
        eq.processSample(left, right);
        assert(right == 0);
        assert(std::abs(static_cast<int>(left)) < 16000);
        if (frame >= 4800) {
            inputPower += static_cast<double>(input) * input;
            outputPower += static_cast<double>(left) * left;
        }
    }
    return std::sqrt(outputPower / inputPower);
}

void eqTest() {
    using namespace roamer_audio;

    assert(std::strcmp(eqPresetName(EqPreset::Flat), "FLAT") == 0);
    assert(std::strcmp(eqPresetName(EqPreset::Voice), "VOICE") == 0);
    assert(std::strcmp(eqPresetName(EqPreset::Warm), "WARM") == 0);
    StereoBiquadEq eq;
    const std::array<int16_t, 8> original{INT16_MIN, INT16_MAX, 0, 1, -1, -123, 456, -789};
    auto pcm = original;
    eq.process(pcm.data(), pcm.size() / 2);
    assert(pcm == original);
    eq.configure(EqPreset::Voice, 44100);
    eq.process(pcm.data(), pcm.size() / 2);
    assert(pcm != original);
    eq.configure(EqPreset::Flat, 44100);
    pcm = original;
    eq.process(pcm.data(), pcm.size() / 2);
    eq.processSample(pcm[0], pcm[1]);
    assert(pcm == original);

    const double voiceBass = toneGain(EqPreset::Voice, 100);
    const double voicePresence = toneGain(EqPreset::Voice, 2500);
    assert(voiceBass > 0.60 && voiceBass < 0.75);
    assert(voicePresence > 1.40 && voicePresence < 1.55);
    const double warmBass = toneGain(EqPreset::Warm, 200);
    const double warmTreble = toneGain(EqPreset::Warm, 8000);
    assert(warmBass > 1.10 && warmBass < 1.25);
    assert(warmTreble > 0.58 && warmTreble < 0.68);

    constexpr uint32_t rates[] = {0, 8000, 11025, 44100, 48000, UINT32_MAX};
    for (const auto preset : {EqPreset::Voice, EqPreset::Warm}) {
        for (uint32_t rate : rates) {
            StereoBiquadEq reference;
            reference.configure(preset, std::clamp<uint32_t>(rate, 8000, 48000));
            eq.configure(preset, rate);
            for (int step = 0; step < 2000; ++step) {
                const int16_t sample = step < 1000 ? INT16_MAX : INT16_MIN;
                int16_t block[] = {sample, static_cast<int16_t>(-1 - sample)};
                int16_t left = block[0], right = block[1];
                reference.processSample(left, right);
                eq.process(block, 1);
                assert(block[0] == left && block[1] == right);
            }
            // A filter driven to either rail must settle to silence.
            int16_t left = 0, right = 0;
            for (int step = 0; step < 2000; ++step) {
                left = right = 0;
                eq.processSample(left, right);
            }
            assert(left == 0 && right == 0);
        }
    }
    eq.configure(EqPreset::Warm, 48000);
    int16_t left = INT16_MAX, right = INT16_MIN;
    for (int step = 0; step < 2000; ++step) {
        left = INT16_MAX;
        right = INT16_MIN;
        eq.processSample(left, right);
    }
    assert(left == INT16_MAX && right == INT16_MIN);
    eq.reset();
    left = right = 0;
    eq.processSample(left, right);
    assert(left == 0 && right == 0);
}

void sleepTest() {
    sleep_timer::SleepTimer timer;
    assert(!timer.active() && timer.volumeScale(0) == 1.0f);
    const uint8_t presets[] = {15, 30, 45, 60, 0};
    for (uint8_t minutes : presets) {
        assert(timer.cycle(123) == minutes);
        assert(timer.remainingMinCeil(123) == minutes);
        assert(timer.active() == (minutes != 0));
    }
    timer.setMinutes(255, 0);
    assert(timer.remainingMinCeil(0) == 180);
    assert(timer.remainingSec(0) == 10800);
    assert(timer.cycle(1) == 0);
    timer.setMinutes(20, 0);
    assert(timer.cycle(1) == 30);
    timer.setMinutes(0, 2);
    assert(!timer.active() && !timer.pollExpired(30000));

    constexpr uint32_t start = UINT32_MAX - 10000;
    timer.setMinutes(1, start);
    assert(timer.remainingSec(start) == 60);
    assert(timer.volumeScale(start + 30000) == 1.0f);
    assert(timer.volumeScale(start + 45000) == 0.5f);
    assert(timer.remainingSec(start + 45000) == 15);
    assert(timer.remainingMinCeil(start + 59999) == 1);
    assert(timer.remainingSec(start + 59999) == 1);
    assert(timer.volumeScale(start + 59999) > 0.0f);
    assert(!timer.pollExpired(start + 59999));
    assert(timer.volumeScale(start + 60000) == 0.0f);
    assert(timer.remainingSec(start + 60000) == 0);
    assert(timer.remainingMinCeil(start + 60000) == 0);
    assert(timer.pollExpired(start + 60000));
    assert(!timer.active() && !timer.pollExpired(start + 60001));
    timer.setMinutes(15, 12345);
    timer.cancel();
    assert(!timer.active() && timer.volumeScale(12345) == 1.0f);
}

void slotsTest() {
    static_assert(std::is_trivial_v<preset_slots::Slot> && std::is_standard_layout_v<preset_slots::Slot>);
    preset_slots::Table table;
    assert(table.get(0) && !table.get(0)->occupied && !table.get(8)->occupied);
    assert(!table.get(9) && !table.get(255) && !table.clear(9));
    assert(!table.set(9, "1", "Test", "GB", "http://example.test", 128));
    assert(table.set(0, "1", "First", "GB", "http://example.test/1", 128));
    assert(table.get(0)->occupied && std::strcmp(table.get(0)->name, "First") == 0);
    assert(table.set(0, table.get(0)->id, "Second", "US", "https://example.test/2", 192));
    assert(std::strcmp(table.get(0)->name, "Second") == 0 && table.get(0)->bitrate == 192);
    assert(table.set(3, "3", "Removed", "US", "https://example.test/3", 160));
    assert(table.clear(3) && !table.get(3)->occupied && !table.get(3)->id[0]);
    const char escapedName[] = "Jazz\t\n C\xC3\xA9";
    assert(table.set(8, "eighth", escapedName, "FR", "https://example.test/a%20b", UINT16_MAX));
    const std::string maximumUrl(sizeof(preset_slots::Slot::url) - 1, 'u');
    assert(table.set(7, "", "", "", maximumUrl.c_str(), 0));
    assert(!table.set(7, "", "", "", (maximumUrl + "u").c_str(), 123));
    assert(!table.set(7, "", "", "", nullptr, 123));
    assert(table.get(7)->url == maximumUrl && table.get(7)->bitrate == 0);

    const size_t size = table.serialize(nullptr, 0);
    std::vector<char> serialized(size + 1);
    assert(table.serialize(serialized.data(), size) == 0 && serialized[0] == '\0');
    assert(table.serialize(serialized.data(), serialized.size()) == size);
    assert(std::strstr(serialized.data(), "0\t1\tSecond\tUS\thttps://example.test/2\t192\n"));
    assert(std::strstr(serialized.data(), "8\teighth\tJazz%09%0A C%C3%A9\tFR\thttps://example.test/a%2520b\t65535\n"));
    preset_slots::Table restored;
    assert(restored.deserialize(serialized.data()));
    assert(restored.get(7)->url == maximumUrl && restored.get(7)->bitrate == 0);
    assert(std::strcmp(restored.get(8)->name, escapedName) == 0);
    assert(restored.get(8)->bitrate == UINT16_MAX);
    assert(!restored.get(3)->occupied);
    std::vector<char> roundtrip(size + 1);
    assert(restored.serialize(roundtrip.data(), roundtrip.size()) == size && roundtrip == serialized);
    const char* malformed[] = {nullptr, "9\tx\tx\tx\tx\t1", "0\tx\tx\tx\tx\t65536",
                               "0\tx\tx\tx\tx\t123garbage", "0\tx\tx\tx",
                               "0\tx\tx\tx\t%0", "0\tx\tx\tx\t%00\t123",
                               "0\tx\tx\tx\tx\t1\n0\tx\tx\tx\tx\t2"};
    for (const char* bad : malformed) {
        assert(!restored.deserialize(bad));
        assert(restored.serialize(roundtrip.data(), roundtrip.size()) == size && roundtrip == serialized);
    }
    assert(restored.deserialize("") && !restored.get(8)->occupied);
    assert(restored.serialize(roundtrip.data(), roundtrip.size()) == 0 && roundtrip[0] == 0);
}

void appendIcyBlock(std::vector<uint8_t>& stream, std::vector<uint8_t>& audio,
                    const std::string& metadata) {
    constexpr uint8_t bytes[] = {0, 255, 0x61, 0x27, 0x3b};
    stream.insert(stream.end(), std::begin(bytes), std::end(bytes));
    audio.insert(audio.end(), std::begin(bytes), std::end(bytes));
    const size_t units = (metadata.size() + 15) / 16;
    assert(units <= 255);
    stream.push_back(static_cast<uint8_t>(units));
    stream.insert(stream.end(), metadata.begin(), metadata.end());
    stream.insert(stream.end(), units * 16 - metadata.size(), 0);
}

void icyTest() {
    using roamer_audio::IcyStripper;
    std::vector<uint8_t> stream, expected;
    appendIcyBlock(stream, expected, "StreamTitle='Miles Davis - So What';StreamUrl='';");
    const size_t firstEnd = stream.size();
    appendIcyBlock(stream, expected, "");
    appendIcyBlock(stream, expected, "StreamTitle=' \t\x01 ';");
    appendIcyBlock(stream, expected, "StreamTitle='unterminated");
    const size_t emptyEnd = stream.size();
    appendIcyBlock(stream, expected, "StreamUrl='" + std::string(500, 'x')
                   + "';StreamTitle='  Don't\x01 Stop  ';");
    const size_t quoteEnd = stream.size();
    appendIcyBlock(stream, expected, "StreamTitle='" + std::string(4000, 'A') + "';");
    const std::string longExpected(95, 'A');

    for (size_t chunk = 1; chunk <= 73; ++chunk) {
        IcyStripper parser, inPlace;
        parser.reset(5);
        inPlace.reset(5);
        std::vector<uint8_t> actual;
        uint8_t output[73], overlapping[73];
        for (size_t pos = 0; pos < stream.size();) {
            const size_t length = std::min(chunk, stream.size() - pos);
            std::memcpy(overlapping, stream.data() + pos, length);
            const size_t used = parser.process(stream.data() + pos, length, output);
            assert(inPlace.process(overlapping, length, overlapping) == used);
            assert(std::memcmp(output, overlapping, used) == 0);
            assert(std::strcmp(parser.streamTitle(), inPlace.streamTitle()) == 0);
            assert(parser.titleRevision() == inPlace.titleRevision());
            actual.insert(actual.end(), output, output + used);
            pos += length;
            if (pos < firstEnd) {
                assert(parser.titleRevision() == 0 && !parser.streamTitle()[0]);
            } else if (pos <= emptyEnd || pos < quoteEnd) {
                assert(parser.titleRevision() == 1);
                assert(std::strcmp(parser.streamTitle(), "Miles Davis - So What") == 0);
            } else if (pos < stream.size()) {
                assert(parser.titleRevision() == 2);
                assert(std::strcmp(parser.streamTitle(), "Don't  Stop") == 0);
            }
        }
        assert(actual == expected);
        assert(parser.titleRevision() == 3 && parser.streamTitle() == longExpected);
        parser.clearTitle();
        assert(parser.titleRevision() == 4 && !parser.streamTitle()[0]);
        parser.clearTitle();
        assert(parser.titleRevision() == 4);
        parser.reset(5);
        parser.process(stream.data(), firstEnd - 1, output);
        assert(!parser.streamTitle()[0]);
        parser.reset(5);
        assert(parser.process(stream.data(), firstEnd, output) == 5);
        assert(parser.titleRevision() == 5);
        parser.reset(0);
        assert(parser.titleRevision() == 6 && !parser.streamTitle()[0]);
        assert(parser.process(stream.data(), 7, output) == 7);
        assert(std::memcmp(stream.data(), output, 7) == 0);
    }
}

}

int main() {
    solarTest();
    eqTest();
    sleepTest();
    slotsTest();
    icyTest();
    std::puts("PASS v0.25 solar time, stereo EQ, sleep timer, preset slots and ICY titles");
}
