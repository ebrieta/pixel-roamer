#pragma once
#include <stdint.h>
namespace radio {
enum class State:int {Demo=0,Connecting,Prebuffer,Playing,Rebuffer,Retry,Stopped,Error};
struct Stats {
    State state;
    uint32_t buffered,underruns,reconnects,received,pcmBlocks;
    uint32_t minimumBuffered,networkGapsMs;
    unsigned bitrate;
    int error;
    unsigned route,routeCount;
    uint32_t pcmFrames,pcmMaxGapMs,pcmQueueDry;
    unsigned pcmRate;
    bool testing;
    unsigned toneStage; // 0=none, 1=queued, 2=running, 3=finished, 4=failed
    bool labStream;
    bool aac;
    bool idle;
    bool relayActive;
    unsigned playoutPermille;
    uint32_t bufferCapacity;
    uint32_t sdBuffered;
    bool sdActive;
};
bool begin();
bool play(const char* url,unsigned bitrateHint=128);
bool playStation(unsigned index);
void stop();
void setVolume(uint8_t step);
void setMuted(bool muted);
uint8_t volume();
bool muted();
void setEconomy(bool enabled);
void setRelay(const char* baseUrl,bool enabled);
bool relayConfigured();
bool relayEnabled();
const char* relayUrl();
bool testTone();
bool testStream(const char* url);
Stats stats();
bool allowFrame();
const char* stateName(State);
}
