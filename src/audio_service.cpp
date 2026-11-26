#include "audio_service.h"
#include "audio_buffer.h"
#include "volume_control.h"
#include "station_catalog.h"
#include "directory_resolver.h"
#include "mp3_probe.h"
#include "pcm_pending.h"
#include "recovery_deadline.h"
#include "route_health.h"
#include "economy_routes.h"
#include "framed_aac.h"
#include "http_client_read.h"
#include "network_clock.h"
#include <new>
#include <type_traits>
#include <driver/i2s.h>
#include <math.h>
#include <Arduino.h>
#include <WiFi.h>
#include <M5Cardputer.h>
#include <AudioFileSource.h>
#include <AudioOutput.h>
#include <AudioGeneratorMP3.h>
#include <esp_http_client.h>
#include <strings.h>
// Arduino 2.x ships a different esp_crt_bundle.h that shadows the IDF header.
// Use the documented IDF API and its embedded default CA bundle.
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);

namespace radio {
namespace {
using namespace roamer_audio;
SpscBuffer<BUFFER_CAPACITY> ring;
std::atomic<State> state{State::Demo};
std::atomic<bool> cancel{true},netIdle{true},netDone{true},headersReady{false},decoderBusy{false};
std::atomic<uint32_t> underruns{0},reconnects{0},received{0},blocks{0};
std::atomic<uint32_t> minimum{BUFFER_CAPACITY},maxGap{0};
std::atomic<uint32_t> pcmFrames{0},pcmMaxGap{0},pcmQueueDry{0};
std::atomic<unsigned> pcmRate{0};
std::atomic<bool> testing{false},labStream{false};
std::atomic<unsigned> toneStage{0};
std::atomic<unsigned> bitrate{128};
std::atomic<bool> aacFormat{false},economyMode{true};
std::atomic<int> errorCode{0};
std::atomic<bool> fadeIn{true};
std::atomic<unsigned> volumeStep{defaultVolume};
std::atomic<bool> mutedOutput{false};
static_assert(decltype(volumeStep)::is_always_lock_free&&decltype(mutedOutput)::is_always_lock_free,"PCM controls must be lock-free");
std::atomic<unsigned> routeIndex{0},routeCount{0};
struct Command {SourceRoutes routes;char uuid[37]={};unsigned bitrateHint=128,attempt=0;bool stop=false,test=false,lab=false,economy=false;};
Mp3Probe streamProbe(true);
QueueHandle_t commands=nullptr,jobs=nullptr;
TaskHandle_t networkHandle=nullptr,decoderHandle=nullptr;
bool initialized=false;

bool interrupted(){return cancel.load()||(commands&&uxQueueMessagesWaiting(commands));}
void updateMinimum(uint32_t n) {
    uint32_t old=minimum.load();
    while(n<old&&!minimum.compare_exchange_weak(old,n)){}
}
struct Headers {uint32_t metaint=0;bool invalidType=false,validLocation=false;};
esp_err_t onHttp(esp_http_client_event_t* event) {
    if(event->event_id!=HTTP_EVENT_ON_HEADER)return ESP_OK;
    auto& h=*static_cast<Headers*>(event->user_data);
    if(!strcasecmp(event->header_key,"icy-metaint")) {
        long value=strtol(event->header_value,nullptr,10);
        if(value<0||value>1024*1024)h.invalidType=true;
        else h.metaint=(uint32_t)value;
    }
    if(!strcasecmp(event->header_key,"icy-br")){
        unsigned value=strtoul(event->header_value,nullptr,10);
        if(value>=32&&value<=320)bitrate=value;
    }
    if(!strcasecmp(event->header_key,"Content-Type")) {
        const char* type=event->header_value;
        h.invalidType=h.invalidType||(strncasecmp(type,"audio/mpeg",10)&&strncasecmp(type,"audio/mp3",9)
            &&strncasecmp(type,"audio/aac",9)&&strncasecmp(type,"application/octet-stream",24));
    }
    if(!strcasecmp(event->header_key,"Location")){
        const char* url=event->header_value;
        // IDF's reconstructed URL omits user info and the query.
        if(url[0]=='/'&&url[1]!='/'){
            h.validLocation=strlen(url)<=383;
            for(const char* p=url;*p&&h.validLocation;p++)if((unsigned char)*p<=32)h.validLocation=false;
        } else h.validLocation=validStreamUrl(url);
    }
    return ESP_OK;
}
void networkTask(void*) {
    static Command job;
    static SourceRoutes routes;
    static uint8_t input[1024];
    bool alreadyResolved=false;
    unsigned routeBase=0,resolvedBitrate=0;
    for(;;) {
        if(xQueueReceive(jobs,&job,portMAX_DELAY)!=pdTRUE)continue;
        if(!job.attempt){routes=job.routes;alreadyResolved=false;routeBase=0;resolvedBitrate=0;}
        const auto eco=job.economy?economyRoutes(job.uuid):EconomyRoutes{};
        const unsigned initialCount=job.routes.count+eco.count;
        if(job.uuid[0]&&shouldResolveStation(job.attempt,initialCount,alreadyResolved)){
            alreadyResolved=true;
            unsigned hint=job.bitrateHint;
            if(resolveStation(job.uuid,routes,hint,interrupted)){
                routeBase=job.attempt;resolvedBitrate=hint;
            }
        }
        if(interrupted()){netDone=true;netIdle=true;continue;}
        const unsigned ecoCount=resolvedBitrate?0:eco.count;
        const unsigned count=routes.count+ecoCount;
        const unsigned route=(job.attempt-routeBase)%count;
        const char* sourceUrl=route<ecoCount?eco.entries[route].url:routes.urls[route-ecoCount];
        const unsigned routeHint=route<ecoCount?eco.entries[route].bitrate:routes.hints[route-ecoCount];
        if(routeHint||resolvedBitrate)bitrate=routeHint?routeHint:resolvedBitrate;
        bool usedHttps=isHttps(sourceUrl);
        routeIndex=route+1;routeCount=count;
        Headers headers;streamProbe.reset();bool verified=false;
        esp_http_client_config_t cfg={};
        cfg.url=sourceUrl;cfg.timeout_ms=10000;cfg.disable_auto_redirect=true;cfg.buffer_size=2048;cfg.buffer_size_tx=512;
        cfg.event_handler=onHttp;cfg.user_data=&headers;
        cfg.crt_bundle_attach=esp_crt_bundle_attach;
        cfg.keep_alive_enable=true;
        auto client=esp_http_client_init(&cfg);
        bool opened=false;
        if(client) {
            esp_http_client_set_header(client,"Icy-MetaData","0");
            esp_http_client_set_header(client,"Accept","audio/mpeg, audio/aac, audio/aacp, application/octet-stream");
            esp_http_client_set_header(client,"User-Agent","PixelRoamer/0.3");
            for(int redirect=0;redirect<4&&!interrupted();redirect++) {
                if(usedHttps&&!network::ensureClockSynced(10000,interrupted)){
                    if(!interrupted())errorCode=-11;
                    break;
                }
                headers=Headers{};
                int result=esp_http_client_open(client,0);
                if(result!=ESP_OK){errorCode=result;break;}
                opened=true;
                if(interrupted())break;
                if(esp_http_client_fetch_headers(client)<0){errorCode=-2;break;}
                if(interrupted())break;
                int code=esp_http_client_get_status_code(client);
                if(code==200) {
                    if(headers.invalidType){errorCode=-3;break;}
                    esp_http_client_set_timeout_ms(client,450);
                    headersReady=true;
                    IcyStripper stripper;stripper.reset(headers.metaint);
                    uint32_t lastByte=millis();
                    while(!interrupted()) {
                        size_t free=ring.free();
                        if(!free||(free<256&&ring.size()>8192)){
                            vTaskDelay(pdMS_TO_TICKS(5));lastByte=millis();continue;
                        }
                        int want=(int)(free>sizeof(input)?sizeof(input):free);
                        int n=esp_http_client_read(client,(char*)input,want);
                        if(interrupted())break;
                        if(n<=0){
                            auto result=httpClientReadResult(client,n);
                            if(result.kind!=HttpRead::Timeout){
                                if(result.error)errorCode=result.error;
                                break;
                            }
                            if(millis()-lastByte>12000){errorCode=-6;break;}
                            vTaskDelay(pdMS_TO_TICKS(5));continue;
                        }
                        uint32_t now=millis(),gap=now-lastByte;lastByte=now;
                        if(gap>maxGap.load())maxGap=gap;
                        size_t clean=stripper.process(input,(size_t)n,input),consumed=0;
                        if(!verified){
                            int verdict=streamProbe.feed(input,clean,consumed);
                            if(verdict<0){errorCode=-16;break;}
                            if(!verdict)continue;
                            verified=true;bitrate=streamProbe.bitrate();aacFormat=streamProbe.aac();
                            if(aacFormat.load()&&(routeHint||resolvedBitrate))bitrate=routeHint?routeHint:resolvedBitrate;
                            size_t buffered=streamProbe.size();
                            if(ring.write(streamProbe.data(),buffered)!=buffered){errorCode=-4;break;}
                            received.fetch_add((uint32_t)buffered);
                        }
                        // Once verified, the consumer can only increase free space.
                        size_t tail=clean-consumed;
                        if(tail&&ring.write(input+consumed,tail)!=tail){errorCode=-4;break;}
                        received.fetch_add((uint32_t)tail);
                    }
                    break;
                }
                if(code<300||code>399){errorCode=code;break;}
                if(redirect==3||!headers.validLocation||esp_http_client_set_redirection(client)!=ESP_OK){errorCode=-7;break;}
                char next[385]={}; // Detect truncation past the 383-byte route limit.
                if(esp_http_client_get_url(client,next,sizeof(next))!=ESP_OK){errorCode=-7;break;}
                int redirectError=checkStreamRedirect(next,usedHttps);
                if(redirectError){errorCode=redirectError;break;}
                esp_http_client_close(client);opened=false;
            }
            if(opened)esp_http_client_close(client);
            esp_http_client_cleanup(client);
        } else errorCode=-9;
        netDone=true;
        netIdle=true; // Published only after the last possible producer write.
    }
}
class BufferedSource:public AudioFileSource {
    uint32_t position_=0;
    bool open_=true;
    StarvationGate gate_{0};
    RecoveryDeadline recovery_;
    RouteHealth health_;
public:
    void reset(){position_=0;open_=true;gate_.reset(millis());recovery_.reset();health_.reset(millis());}
    bool isOpen() override{return open_&&!interrupted();}
    bool close() override{open_=false;return true;}
    uint32_t getPos() override{return position_;}
    uint32_t read(void* destination,uint32_t length) override {
        if(!length||!isOpen())return 0;
        for(;;) {
            if(!isOpen())return 0;
            const size_t available=ring.size();
            updateMinimum((uint32_t)available);
            auto decision=gate_.poll(available,netDone.load(),bitrate.load(),millis());
            if(decision==StarvationGate::Ready||decision==StarvationGate::Resumed) {
                if(decision==StarvationGate::Resumed&&available){recovery_.reset();state=State::Playing;fadeIn=true;}
                uint32_t count=(uint32_t)ring.read((uint8_t*)destination,length);
                position_+=count;return count;
            }
            if(decision==StarvationGate::EnterRecovery) {
                underruns.fetch_add(1);state=State::Rebuffer;recovery_.start(millis());
                if(health_.unstable(millis())&&routeCount.load()>1){
                    errorCode=-20;open_=false;return 0;
                }
            }
            if(recovery_.expired(millis())){errorCode=-18;open_=false;return 0;}
            // A missing packet is not EOF: don't tear down the decoder just
            // because the network producer is briefly behind.
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
};
class PcmOutput:public AudioOutput {
    static constexpr i2s_port_t PORT=I2S_NUM_1;
    PcmPending pending_;
    bool active_=false,failed_=false,sent_=false;
    VolumeSlew volumeSlew_;
    uint32_t lastQueued_=0;
    bool queueBlock() {
        if(pending_.empty())return true;
        size_t written=0;
        // Bounded backpressure. No sample is dropped on timeout/short write.
        esp_err_t err=i2s_write(PORT,pending_.data(),pending_.remaining(),&written,pdMS_TO_TICKS(20));
        if(!pending_.advance(written)||(err!=ESP_OK&&err!=ESP_ERR_TIMEOUT)){
            errorCode=-17;failed_=true;return false;
        }
        if(pending_.remaining())return false;
        uint32_t now=millis();
        if(sent_){
            uint32_t gap=now-lastQueued_;
            if(gap>pcmMaxGap.load())pcmMaxGap=gap;
            // Conservative scheduling-gap indicator, not a hardware underrun count.
            if(gap>100)pcmQueueDry.fetch_add(1);
        }
        lastQueued_=now;sent_=true;
        pcmFrames.fetch_add(pending_.frames());pcmRate=hertz;blocks.fetch_add(1);
        pending_.reset();return true;
    }
public:
    PcmOutput(){hertz=44100;channels=2;SetGain(1);}
    bool begin() override {
        stop();pending_.reset();failed_=sent_=false;volumeSlew_.reset();fadeIn=true;
        // ES8311 setup from M5Unified's Cardputer ADV enable callback (MIT).
        static const uint8_t regs[][2]={{0x00,0x80},{0x01,0xB5},{0x02,0x18},{0x0D,0x01},
            {0x12,0x00},{0x13,0x10},{0x32,0xBF},{0x37,0x08}};
        for(const auto& reg:regs){
            if(!M5.In_I2C.writeRegister8(0x18,reg[0],reg[1],400000)){errorCode=-19;return false;}
        }
        i2s_config_t cfg={};
        cfg.mode=(i2s_mode_t)(I2S_MODE_MASTER|I2S_MODE_TX);
        cfg.sample_rate=hertz;cfg.bits_per_sample=I2S_BITS_PER_SAMPLE_16BIT;
        cfg.channel_format=I2S_CHANNEL_FMT_RIGHT_LEFT;
        cfg.communication_format=I2S_COMM_FORMAT_STAND_I2S;
        cfg.intr_alloc_flags=ESP_INTR_FLAG_LEVEL1;
        cfg.dma_buf_count=12;cfg.dma_buf_len=256;
        cfg.tx_desc_auto_clear=true;
        if(i2s_driver_install(PORT,&cfg,0,nullptr)!=ESP_OK){errorCode=-17;return false;}
        active_=true;
        i2s_pin_config_t pins={};
        pins.mck_io_num=I2S_PIN_NO_CHANGE;pins.bck_io_num=41;pins.ws_io_num=43;
        pins.data_out_num=42;pins.data_in_num=I2S_PIN_NO_CHANGE;
        if(i2s_set_pin(PORT,&pins)!=ESP_OK){stop();errorCode=-17;return false;}
        i2s_zero_dma_buffer(PORT);return true;
    }
    bool failed()const{return failed_;}
    bool SetRate(int hz) override {
        if(hz<8000||hz>48000)return false;
        if(hz==hertz)return true;
        flush();
        if(active_&&i2s_set_sample_rates(PORT,hz)!=ESP_OK){failed_=true;errorCode=-17;return false;}
        hertz=hz;return true;
    }
    bool SetChannels(int ch) override {if(ch!=1&&ch!=2)return false;channels=ch;return true;}
    bool ConsumeSample(int16_t sample[2]) override {
        if(!active_||failed_||interrupted())return false;
        if(pending_.full()&&!queueBlock())return false;
        MakeSampleStereo16(sample);
        if(fadeIn.load(std::memory_order_relaxed)){fadeIn=false;volumeSlew_.reset();}
        // Duplicate mono into the two I2S slots at the decoder's native rate.
        const int16_t mono=(int32_t(sample[0])+sample[1])/2;
        pending_.push(volumeSlew_.apply(mono,{volume(),muted()}));
        return true;
    }
    void flush() override {
        while(active_&&!failed_&&!pending_.empty()&&!interrupted()&&!queueBlock()){}
    }
    bool stop() override {
        if(active_){i2s_zero_dma_buffer(PORT);i2s_driver_uninstall(PORT);}
        active_=false;pending_.reset();return true;
    }
};
// MP3 and AAC are mutually exclusive and share one bounded arena. Recreate
// each decoder before reuse: AAC initializes state inside the arena in its ctor.
alignas(8) uint8_t decoderMemory[32768];
static_assert(AudioGeneratorMP3::preAllocSize()<=sizeof(decoderMemory),"MP3 arena too small");
BufferedSource source;
PcmOutput output;
std::aligned_union<0,AudioGeneratorMP3,FramedAAC>::type decoderStorage;
AudioGenerator* decoder=nullptr;
bool decoderIsAac=false;
void destroyDecoder(){
    if(!decoder)return;
    if(decoderIsAac)static_cast<FramedAAC*>(decoder)->~FramedAAC();
    else static_cast<AudioGeneratorMP3*>(decoder)->~AudioGeneratorMP3();
    decoder=nullptr;
}
void createDecoder(bool aac){
    destroyDecoder();decoderIsAac=aac;
    if(aac)decoder=new(&decoderStorage)FramedAAC(decoderMemory,sizeof(decoderMemory));
    else decoder=new(&decoderStorage)AudioGeneratorMP3(decoderMemory,sizeof(decoderMemory));
}

bool waitInterruptible(uint32_t duration) {
    uint32_t start=millis();
    while(millis()-start<duration){
        if(uxQueueMessagesWaiting(commands))return false;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return true;
}
void decoderTask(void*) {
    Command job;
    for(;;) {
        decoderBusy=false;
        // Publish activity before removing the pending command from the queue.
        if(xQueuePeek(commands,&job,portMAX_DELAY)!=pdTRUE)continue;
        decoderBusy=true;
        if(xQueueReceive(commands,&job,0)!=pdTRUE)continue;
        testing=false;labStream=job.lab;
        if(job.stop){
            if(!uxQueueMessagesWaiting(commands))state=State::Stopped;
            continue;
        }
        routeIndex=0;routeCount=0;
        if(!job.test)toneStage=0;
        underruns=0;reconnects=0;received=0;blocks=0;minimum=BUFFER_CAPACITY;maxGap=0;
        pcmFrames=0;pcmMaxGap=0;pcmQueueDry=0;pcmRate=0;
        if(job.test){
            errorCode=0;aacFormat=false;cancel=false;testing=true;toneStage=2;state=State::Playing;
            output.SetRate(48000);
            if(output.begin()){
                // Five seconds at a low level. This exercises the identical DMA
                // output path without Wi-Fi, stream source, or MP3 decoding.
                for(unsigned frame=0;frame<240000&&!interrupted()&&!output.failed();){
                    int16_t value=(int16_t)(4000*sin(2*3.141592653589793*440*frame/48000));
                    int16_t sample[2]={value,value};
                    if(output.ConsumeSample(sample))frame++;
                }
                output.flush();
                if(!interrupted())vTaskDelay(pdMS_TO_TICKS(80));
            }
            bool failed=output.failed()||errorCode.load()!=0;
            bool aborted=interrupted();
            output.stop();cancel=true;testing=false;toneStage=failed?4:aborted?5:3;
            if(!uxQueueMessagesWaiting(commands))state=failed?State::Error:State::Stopped;
            continue;
        }
        job.economy=economyMode.load();
        const unsigned initialRouteCount=job.routes.count+(job.economy?economyRoutes(job.uuid).count:0);
        unsigned attempt=0,consecutiveFailures=0;
        uint32_t acquisitionStarted=millis();
        bool fatal=false;
        while(!uxQueueMessagesWaiting(commands)) {
            state=State::Connecting;
            uint32_t started=millis();
            while(WiFi.status()!=WL_CONNECTED&&!uxQueueMessagesWaiting(commands)&&millis()-started<15000)
                vTaskDelay(pdMS_TO_TICKS(50));
            if(uxQueueMessagesWaiting(commands))break;
            if(WiFi.status()!=WL_CONNECTED){errorCode=-10;state=State::Retry;}
            else {
                ring.reset();source.reset();job.attempt=attempt;
                bitrate=job.bitrateHint;aacFormat=false;errorCode=0;headersReady=false;
                netDone=false;netIdle=false;cancel=false;
                if(xQueueSend(jobs,&job,0)!=pdTRUE){netDone=true;netIdle=true;errorCode=-12;}
                else ++attempt;
                uint32_t phaseStarted=millis();
                while(!uxQueueMessagesWaiting(commands)&&!netDone.load()&&!headersReady.load()&&
                      millis()-phaseStarted<45000)
                    vTaskDelay(pdMS_TO_TICKS(10));
                if(headersReady.load()&&!uxQueueMessagesWaiting(commands)){
                    state=State::Prebuffer;phaseStarted=millis();
                    while(!uxQueueMessagesWaiting(commands)&&!netDone.load()&&
                          ring.size()<BufferPolicy::target(bitrate.load(),false)&&millis()-phaseStarted<30000)
                        vTaskDelay(pdMS_TO_TICKS(10));
                }
                bool ready=!uxQueueMessagesWaiting(commands)&&ring.size()>=BufferPolicy::target(bitrate.load(),false);
                if(!ready&&!netDone.load()&&!uxQueueMessagesWaiting(commands))
                    errorCode=headersReady.load()?-13:-2;
                uint32_t before=pcmFrames.load();
                bool decoderAttempted=false,played=false;
                uint32_t playingSince=0,playingMs=0;
                if(ready) {
                    decoderAttempted=true;
                    createDecoder(aacFormat.load());
                    if(decoder->begin(&source,&output)) {
                        played=true;playingSince=millis();state=State::Playing;
                        while(decoder->isRunning()&&!output.failed()&&!uxQueueMessagesWaiting(commands)) {
                            if(!decoder->loop())break;
                            // i2s_write supplies hardware-clocked backpressure.
                            taskYIELD();
                        }
                        playingMs=millis()-playingSince;
                    } else {if(!errorCode.load())errorCode=-14;fatal=true;}
                }
                // Stop producer, join it, then and only then reset the SPSC buffer.
                cancel=true;
                if(decoderAttempted)decoder->stop();
                destroyDecoder();
                output.stop();
                while(!netIdle.load())vTaskDelay(pdMS_TO_TICKS(5));
                ring.reset();
                unsigned rate=pcmRate.load();
                if(played&&rate&&pcmFrames.load()-before>=rate*10u){
                    consecutiveFailures=0;acquisitionStarted=millis();
                } else {
                    acquisitionStarted+=playingMs;consecutiveFailures++;
                }
                unsigned routesAvailable=routeCount.load();if(!routesAvailable)routesAvailable=job.routes.count;
                const unsigned retryLimit=routesAvailable*2;
                if(consecutiveFailures>=retryLimit&&attempt>initialRouteCount)fatal=true;
            }
            if(uxQueueMessagesWaiting(commands))break;
            if(fatal||millis()-acquisitionStarted>60000){state=State::Error;break;}
            state=State::Retry;reconnects.fetch_add(1);
            unsigned shift=consecutiveFailures?consecutiveFailures-1:0;if(shift>3)shift=3;
            if(!waitInterruptible(1000u<<shift))break;
        }
    }
}
}

bool begin() {
    if(initialized)return true;
    commands=xQueueCreate(1,sizeof(Command));jobs=xQueueCreate(1,sizeof(Command));
    if(!commands||!jobs){
        if(commands)vQueueDelete(commands);
        if(jobs)vQueueDelete(jobs);
        commands=jobs=nullptr;state=State::Error;errorCode=-15;return false;
    }
    if(xTaskCreatePinnedToCore(networkTask,"radio-net",12288,nullptr,2,&networkHandle,0)!=pdPASS||
       xTaskCreatePinnedToCore(decoderTask,"radio-mp3",8192,nullptr,3,&decoderHandle,1)!=pdPASS) {
        if(networkHandle)vTaskDelete(networkHandle);
        vQueueDelete(commands);vQueueDelete(jobs);
        commands=jobs=nullptr;networkHandle=nullptr;state=State::Error;errorCode=-15;return false;
    }
    initialized=true;return true;
}
bool play(const char* url,unsigned hint) {
    if(!initialized||!validStreamUrl(url))return false;
    Command job={};job.routes.add(url);job.bitrateHint=hint<32?32:hint>320?320:hint;
    return xQueueOverwrite(commands,&job)==pdTRUE;
}
bool playStation(unsigned index) {
    if(!initialized||index>=catalog::count())return false;
    const auto& station=catalog::get(index);
    Command job={};strcpy(job.uuid,station.id);job.bitrateHint=station.bitrate;
    for(unsigned i=0;i<station.routeCount;i++)job.routes.add(station.urls[i]);
    if(!job.routes.count)return false;
    return xQueueOverwrite(commands,&job)==pdTRUE;
}
void setVolume(uint8_t step){volumeStep.store(VolumeSetting::clampStep(step),std::memory_order_relaxed);}
void setMuted(bool value){mutedOutput.store(value,std::memory_order_relaxed);}
uint8_t volume(){return volumeStep.load(std::memory_order_relaxed);}
bool muted(){return mutedOutput.load(std::memory_order_relaxed);}
void setEconomy(bool enabled){economyMode=enabled;}
bool testTone(){
    if(!initialized)return false;
    Command cmd={};cmd.test=true;
    toneStage=1;
    if(xQueueOverwrite(commands,&cmd)!=pdTRUE){toneStage=4;return false;}
    return true;
}
bool testStream(const char* url){
    if(!initialized||!validStreamUrl(url))return false;
    Command cmd={};cmd.routes.add(url);cmd.bitrateHint=128;cmd.lab=true;
    return xQueueOverwrite(commands,&cmd)==pdTRUE;
}
void stop(){if(commands){Command cmd={};cmd.stop=true;xQueueOverwrite(commands,&cmd);}}
Stats stats() {
    const bool pendingCommand=commands&&uxQueueMessagesWaiting(commands);
    const bool idleTasks=!pendingCommand&&!decoderBusy.load()&&netIdle.load();
    const State current=state.load();
    const bool idle=idleTasks&&(current==State::Demo||current==State::Stopped||current==State::Error);
    return {current,(uint32_t)ring.size(),underruns.load(),reconnects.load(),
            received.load(),blocks.load(),minimum.load(),maxGap.load(),bitrate.load(),errorCode.load(),routeIndex.load(),routeCount.load(),
            pcmFrames.load(),pcmMaxGap.load(),pcmQueueDry.load(),pcmRate.load(),testing.load(),toneStage.load(),labStream.load(),aacFormat.load(),idle};
}
bool allowFrame() {
    return toneStage.load()==1||testing.load()||state.load()!=State::Playing||ring.size()>BufferPolicy::renderGuard(bitrate.load());
}
const char* stateName(State s) {
    static const char* names[]={"DEMO","CONNECTING","PREBUFFER","PLAYING","REBUFFER","RETRY","STOPPED","ERROR"};
    return names[(int)s];
}
}
