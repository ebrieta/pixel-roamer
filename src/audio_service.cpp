#include "audio_service.h"
#include "audio_buffer.h"
#include "tiered_buffer.h"
#include "adaptive_playout.h"
#include "http_stream_parser.h"
#include "volume_control.h"
#include "station_catalog.h"
#include "directory_resolver.h"
#include "mp3_probe.h"
#include "pcm_pending.h"
#include "recovery_deadline.h"
#include "route_health.h"
#include "economy_routes.h"
#include "framed_aac.h"
#include "network_clock.h"
#include <new>
#include <type_traits>
#include <driver/i2s.h>
#include <math.h>
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <SPI.h>
#include <SD.h>
#include <M5Cardputer.h>
#include <AudioFileSource.h>
#include <AudioOutput.h>
#include <AudioGeneratorMP3.h>
#include <esp_transport.h>
#include <esp_transport_tcp.h>
#include <esp_transport_ssl.h>
#include <esp_tls.h>
#include <errno.h>
#include <fcntl.h>
#include <strings.h>
#include <unistd.h>
// Arduino 2.x ships a different esp_crt_bundle.h that shadows the IDF header.
// Use the documented IDF API and its embedded default CA bundle.
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);

namespace radio {
namespace {
using namespace roamer_audio;

constexpr size_t INGRESS_RAM_BYTES=16*1024;
constexpr size_t EGRESS_RAM_BYTES=32*1024;
constexpr size_t SD_RING_BYTES=1024*1024; // 1 MiB sequential ring file on MicroSD
constexpr size_t SD_ADAPTIVE_CUSHION=160*1024; // Gently build ~88 KiB cushion on SD
constexpr size_t RAM_ADAPTIVE_CUSHION=INGRESS_RAM_BYTES+EGRESS_RAM_BYTES;

// Cardputer ADV onboard MicroSD uses dedicated SPI3 (HSPI), completely separate
// from the ST7789 LCD on SPI2 (FSPI), I2S1 (41-43), and I2C (8-9).
constexpr int SD_SCK_PIN=40,SD_MISO_PIN=39,SD_MOSI_PIN=14,SD_CS_PIN=12;
SPIClass sdSpi(HSPI);

class PosixSdBacking final : public RingBackingStore {
    int fd_=-1;
public:
    bool openFile(const char* path) {
        closeFile();
        fd_=::open(path,O_RDWR|O_CREAT|O_TRUNC,0666);
        return fd_>=0;
    }
    void closeFile() {
        if(fd_>=0){::close(fd_);fd_=-1;}
    }
    bool writeAt(uint32_t offset,const uint8_t* data,size_t length) override {
        if(fd_<0)return false;
        if(::lseek(fd_,static_cast<off_t>(offset),SEEK_SET)<0)return false;
        size_t done=0;
        while(done<length){
            ssize_t w=::write(fd_,data+done,length-done);
            if(w<=0)return false;
            done+=static_cast<size_t>(w);
        }
        return true;
    }
    bool readAt(uint32_t offset,uint8_t* data,size_t length) override {
        if(fd_<0)return false;
        if(::lseek(fd_,static_cast<off_t>(offset),SEEK_SET)<0)return false;
        size_t done=0;
        while(done<length){
            ssize_t r=::read(fd_,data+done,length-done);
            if(r<=0)return false;
            done+=static_cast<size_t>(r);
        }
        return true;
    }
    void reset() override {
        if(fd_>=0)::lseek(fd_,0,SEEK_SET);
    }
};

PosixSdBacking sdBacking;
TieredAudioBuffer<INGRESS_RAM_BYTES,EGRESS_RAM_BYTES,SD_RING_BYTES> ring;
std::atomic<State> state{State::Demo};
std::atomic<bool> cancel{true},netIdle{true},netDone{true},headersReady{false},decoderBusy{false};
std::atomic<bool> storagePause{false},storagePaused{false};
std::atomic<uint32_t> underruns{0},reconnects{0},received{0},blocks{0};
std::atomic<uint32_t> minimum{INGRESS_RAM_BYTES+EGRESS_RAM_BYTES},maxGap{0};
std::atomic<uint32_t> pcmFrames{0},pcmMaxGap{0},pcmQueueDry{0};
std::atomic<unsigned> pcmRate{0};
std::atomic<bool> testing{false},labStream{false};
std::atomic<unsigned> toneStage{0};
std::atomic<unsigned> bitrate{128};
std::atomic<bool> aacFormat{false},economyMode{true};
std::atomic<bool> relayMode{false},relayActive{false};
std::atomic<unsigned> playoutPermille{1000};
std::atomic<int> errorCode{0};
bool fadeIn=true; // Only decoderTask reads and writes this flag.
std::atomic<unsigned> volumeStep{defaultVolume};
std::atomic<bool> mutedOutput{false};
static_assert(decltype(volumeStep)::is_always_lock_free&&decltype(mutedOutput)::is_always_lock_free,"PCM controls must be lock-free");
std::atomic<unsigned> routeIndex{0},routeCount{0};
char relayBaseUrl[192]={};
struct Command {SourceRoutes routes;char uuid[37]={};unsigned bitrateHint=128,attempt=0;bool stop=false,test=false,lab=false,economy=false,useRelay=false;};
Mp3Probe streamProbe(true);
QueueHandle_t commands=nullptr,jobs=nullptr;
TaskHandle_t networkHandle=nullptr,storageHandle=nullptr,decoderHandle=nullptr;
bool initialized=false;

bool interrupted(){return cancel.load(std::memory_order_relaxed)||(commands&&uxQueueMessagesWaiting(commands));}
void updateMinimum(uint32_t n) {
    uint32_t old=minimum.load(std::memory_order_relaxed);
    while(n<old&&!minimum.compare_exchange_weak(old,n,std::memory_order_relaxed)){}
}

// Quiesce storageTask before resetting all three tiers so SD/RAM indices never race.
void resetTieredBuffer() {
    storagePause.store(true,std::memory_order_release);
    while(storageHandle&&!storagePaused.load(std::memory_order_acquire))vTaskDelay(pdMS_TO_TICKS(2));
    ring.reset();
    storagePause.store(false,std::memory_order_release);
}

void initSdAndOptionalRelayConfig() {
    sdSpi.begin(SD_SCK_PIN,SD_MISO_PIN,SD_MOSI_PIN,SD_CS_PIN);
    if(!SD.begin(SD_CS_PIN,sdSpi,20000000,"/sd",3)){
        return;
    }
    // Optional zero-recompile companion relay config: /relay.txt (strict 8.3 for FATFS_LFN_NONE).
    if(!relayBaseUrl[0]){
        int rfd=::open("/sd/relay.txt",O_RDONLY);
        if(rfd>=0){
            char line[192]={};
            ssize_t n=::read(rfd,line,sizeof(line)-1);
            ::close(rfd);
            if(n>0){
                line[n]=0;
                char* nl=strpbrk(line,"\r\n");
                if(nl)*nl=0;
                char* start=line;
                while(*start==' '||*start=='\t')start++;
                size_t len=strlen(start);
                while(len>0&&(start[len-1]==' '||start[len-1]=='\t'))start[--len]=0;
                ParsedUrl parsed;
                if(len&&parseStreamUrl(start,parsed,sizeof(relayBaseUrl)-1)&&!strchr(start,'?')&&!strchr(start,'#')){
                    strncpy(relayBaseUrl,start,sizeof(relayBaseUrl)-1);
                    relayBaseUrl[sizeof(relayBaseUrl)-1]=0;
                }
            }
        }
    }
    const uint64_t total=SD.totalBytes(),used=SD.usedBytes();
    if(total>used&&(total-used)>=SD_RING_BYTES+512*1024ull){
        if(sdBacking.openFile("/sd/roamer.buf")){
            ring.attachBacking(&sdBacking);
        }
    }
}

void storageTask(void*) {
    for(;;) {
        if(storagePause.load(std::memory_order_acquire)){
            storagePaused.store(true,std::memory_order_release);
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        storagePaused.store(false,std::memory_order_relaxed);
        const bool done=netDone.load(std::memory_order_acquire);
        if(!ring.pump(done)){
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
}

int formatGetRequest(const ParsedUrl& url,char* out,size_t outSize) {
    const bool ipv6=strchr(url.host,':')!=nullptr;
    const uint16_t defaultPort=url.https?443:80;
    if(url.port==defaultPort){
        return snprintf(out,outSize,
            "GET %s HTTP/1.1\r\n"
            "Host: %s%s%s\r\n"
            "User-Agent: PixelRoamer/0.19\r\n"
            "Accept: audio/mpeg, audio/aac, audio/aacp, application/octet-stream\r\n"
            "Icy-MetaData: 0\r\n"
            "Connection: close\r\n\r\n",
            url.path,ipv6?"[":"",url.host,ipv6?"]":"");
    }
    return snprintf(out,outSize,
        "GET %s HTTP/1.1\r\n"
        "Host: %s%s%s:%u\r\n"
        "User-Agent: PixelRoamer/0.19\r\n"
        "Accept: audio/mpeg, audio/aac, audio/aacp, application/octet-stream\r\n"
        "Icy-MetaData: 0\r\n"
        "Connection: close\r\n\r\n",
        url.path,ipv6?"[":"",url.host,ipv6?"]":"",unsigned(url.port));
}

bool writeAll(esp_transport_handle_t transport,const char* data,int len) {
    int sent=0;
    while(sent<len&&!interrupted()){
        int w=esp_transport_write(transport,data+sent,len-sent,4000);
        if(w<=0)return false;
        sent+=w;
    }
    return sent==len;
}

bool writeIngressAll(const uint8_t* data,size_t len) {
    size_t pos=0;
    while(pos<len&&!interrupted()){
        size_t w=ring.writeIngress(data+pos,len-pos);
        if(w)pos+=w;
        else vTaskDelay(pdMS_TO_TICKS(3));
    }
    return pos==len;
}

void networkTask(void*) {
    static Command job;
    static SourceRoutes routes;
    static char activeUrl[512],nextUrl[512],requestBuf[768];
    static uint8_t probeBuf[512];
    static StreamHeaderParser headerParser;
    bool alreadyResolved=false;
    unsigned routeBase=0,resolvedBitrate=0;
    esp_transport_keep_alive_t keepAlive={true,30,5,3};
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
        if(!count){errorCode=-7;netDone=true;netIdle=true;continue;}
        const unsigned route=(job.attempt-routeBase)%count;
        const char* sourceUrl=route<ecoCount?eco.entries[route].url:routes.urls[route-ecoCount];
        const unsigned routeHint=route<ecoCount?eco.entries[route].bitrate:routes.hints[route-ecoCount];
        if(routeHint||resolvedBitrate)bitrate=routeHint?routeHint:resolvedBitrate;
        routeIndex=route+1;routeCount=count;

        // Optional companion relay on first pass; if relay is unreachable, fall
        // back to direct routes automatically on later attempts.
        bool usingRelay=false;
        if(job.useRelay&&!job.lab&&relayBaseUrl[0]&&job.attempt<count){
            if(buildRelayUrl(relayBaseUrl,sourceUrl,activeUrl,sizeof(activeUrl)))usingRelay=true;
        }
        if(!usingRelay){
            strncpy(activeUrl,sourceUrl,sizeof(activeUrl)-1);
            activeUrl[sizeof(activeUrl)-1]=0;
        }
        relayActive=usingRelay;
        bool usedHttps=isHttps(activeUrl);
        streamProbe.reset();bool verified=false;

        for(int redirect=0;redirect<4&&!interrupted();redirect++) {
            ParsedUrl parsed;
            if(!parseStreamUrl(activeUrl,parsed,sizeof(activeUrl)-1)){errorCode=-7;break;}
            usedHttps|=parsed.https;
            if(parsed.https&&!network::ensureClockSynced(10000,interrupted)){
                if(!interrupted())errorCode=-11;
                break;
            }
            esp_transport_handle_t transport=parsed.https?esp_transport_ssl_init():esp_transport_tcp_init();
            if(!transport){errorCode=-9;break;}
            if(parsed.https){
                esp_transport_ssl_crt_bundle_attach(transport,esp_crt_bundle_attach);
                esp_transport_ssl_set_keep_alive(transport,&keepAlive);
            } else {
                esp_transport_tcp_set_keep_alive(transport,&keepAlive);
            }
            bool doRedirect=false;
            if(esp_transport_connect(transport,parsed.host,parsed.port,8000)<0){
                int e=esp_transport_get_errno(transport);
                errorCode=e?e:-5;
            } else if(!interrupted()){
                const int reqLen=formatGetRequest(parsed,requestBuf,sizeof(requestBuf));
                if(reqLen<=0||static_cast<size_t>(reqLen)>=sizeof(requestBuf)||!writeAll(transport,requestBuf,reqLen)){
                    errorCode=-2;
                } else {
                    headerParser.reset();
                    uint32_t hdrStart=millis();
                    int hdrStatus=0;
                    size_t bodyStart=0,bodyLen=0;
                    while(!interrupted()&&hdrStatus==0){
                        if(millis()-hdrStart>10000){errorCode=-2;break;}
                        int n=esp_transport_read(transport,reinterpret_cast<char*>(probeBuf),sizeof(probeBuf),400);
                        if(n>0){
                            size_t consumed=0;
                            hdrStatus=headerParser.feed(probeBuf,static_cast<size_t>(n),consumed);
                            if(hdrStatus<0){errorCode=-2;break;}
                            if(hdrStatus==1){bodyStart=consumed;bodyLen=static_cast<size_t>(n)-consumed;}
                        } else if(n==0||n==ESP_TLS_ERR_SSL_WANT_READ){
                            if(n==ESP_TLS_ERR_SSL_WANT_READ)vTaskDelay(pdMS_TO_TICKS(2));
                        } else {
                            int e=esp_transport_get_errno(transport);
                            if(e==EAGAIN||e==EWOULDBLOCK||e==ETIMEDOUT){vTaskDelay(pdMS_TO_TICKS(5));continue;}
                            errorCode=-2;break;
                        }
                    }
                    if(hdrStatus==1&&!interrupted()){
                        const int code=headerParser.statusCode;
                        if(code==200){
                            if(headerParser.invalidType){errorCode=-3;}
                            else {
                                if(headerParser.bitrate)bitrate=headerParser.bitrate;
                                headersReady=true;
                                ChunkedDecoder chunked;chunked.reset();
                                IcyStripper stripper;stripper.reset(headerParser.metaint);
                                uint32_t lastByte=millis();

                                auto ingest=[&](uint8_t* buf,size_t len,bool inRing)->bool {
                                    if(headerParser.chunked){
                                        len=chunked.decode(buf,len);
                                        if(chunked.error()){errorCode=-5;return false;}
                                    }
                                    len=stripper.process(buf,len,buf);
                                    if(!len)return true;
                                    if(!verified){
                                        size_t consumed=0;
                                        int verdict=streamProbe.feed(buf,len,consumed);
                                        if(verdict<0){errorCode=-16;return false;}
                                        if(!verdict)return true;
                                        verified=true;bitrate=streamProbe.bitrate();aacFormat=streamProbe.aac();
                                        if(aacFormat.load()&&(routeHint||resolvedBitrate))bitrate=routeHint?routeHint:resolvedBitrate;
                                        size_t buffered=streamProbe.size();
                                        if(!writeIngressAll(streamProbe.data(),buffered)){
                                            if(!interrupted())errorCode=-4;
                                            return false;
                                        }
                                        received.fetch_add(static_cast<uint32_t>(buffered),std::memory_order_relaxed);
                                        size_t tail=len-consumed;
                                        if(tail){
                                            if(!writeIngressAll(buf+consumed,tail)){
                                                if(!interrupted())errorCode=-4;
                                                return false;
                                            }
                                            received.fetch_add(static_cast<uint32_t>(tail),std::memory_order_relaxed);
                                        }
                                        return true;
                                    }
                                    if(inRing){
                                        ring.commitIngress(len);
                                    } else if(!writeIngressAll(buf,len)){
                                        if(!interrupted())errorCode=-4;
                                        return false;
                                    }
                                    received.fetch_add(static_cast<uint32_t>(len),std::memory_order_relaxed);
                                    return true;
                                };

                                bool streamOk=true;
                                if(bodyLen){
                                    streamOk=ingest(probeBuf+bodyStart,bodyLen,false);
                                }
                                while(streamOk&&!interrupted()&&(!headerParser.chunked||!chunked.eof())){
                                    uint8_t* dst=probeBuf;
                                    size_t want=sizeof(probeBuf);
                                    bool directToRing=false;
                                    if(verified){
                                        const size_t freeTotal=ring.ingressFree();
                                        if(!freeTotal||(freeTotal<512&&ring.ingressSize()>4096)){
                                            vTaskDelay(pdMS_TO_TICKS(5));lastByte=millis();continue;
                                        }
                                        size_t span=ring.writeIngressSpan(dst);
                                        if(!span){vTaskDelay(pdMS_TO_TICKS(3));lastByte=millis();continue;}
                                        want=span>2048?2048:span;
                                        directToRing=true;
                                    }
                                    int n=esp_transport_read(transport,reinterpret_cast<char*>(dst),static_cast<int>(want),400);
                                    if(interrupted())break;
                                    if(n>0){
                                        uint32_t now=millis(),gap=now-lastByte;lastByte=now;
                                        if(gap>maxGap.load(std::memory_order_relaxed))maxGap.store(gap,std::memory_order_relaxed);
                                        streamOk=ingest(dst,static_cast<size_t>(n),directToRing);
                                    } else if(n==0||n==ESP_TLS_ERR_SSL_WANT_READ){
                                        if(millis()-lastByte>12000){errorCode=-6;break;}
                                        if(n==ESP_TLS_ERR_SSL_WANT_READ)vTaskDelay(pdMS_TO_TICKS(2));
                                    } else {
                                        int e=esp_transport_get_errno(transport);
                                        if(e==EAGAIN||e==EWOULDBLOCK||e==ETIMEDOUT){
                                            if(millis()-lastByte>12000){errorCode=-6;break;}
                                            vTaskDelay(pdMS_TO_TICKS(5));continue;
                                        }
                                        errorCode=e?e:-5;break;
                                    }
                                }
                            }
                        } else if(code>=300&&code<=399){
                            if(redirect==3||!headerParser.hasLocation||headerParser.locationTooLong
                               ||!resolveRedirectUrl(parsed,headerParser.location,nextUrl,sizeof(nextUrl))){
                                errorCode=-7;
                            } else {
                                int redirectError=checkStreamRedirect(nextUrl,usedHttps);
                                if(redirectError){errorCode=redirectError;}
                                else {strcpy(activeUrl,nextUrl);doRedirect=true;}
                            }
                        } else {
                            errorCode=code?code:-2;
                        }
                    }
                }
            }
            esp_transport_close(transport);
            esp_transport_destroy(transport);
            if(!doRedirect)break;
        }
        netDone=true;
        netIdle=true; // Published only after the last possible producer write.
    }
}

class BufferedSource:public AudioFileSource {
    uint32_t position_=0;
    bool open_=true;
    StarvationGate gate_{0,INGRESS_RAM_BYTES+EGRESS_RAM_BYTES};
    RecoveryDeadline recovery_;
    RouteHealth health_;
    size_t policyCapacity()const {
        return ring.backingEnabled()?BUFFER_CAPACITY:(INGRESS_RAM_BYTES+EGRESS_RAM_BYTES);
    }
public:
    void reset(){
        position_=0;open_=true;
        gate_=StarvationGate(millis(),policyCapacity());
        recovery_.reset();health_.reset(millis());
    }
    bool isOpen() override{return open_&&!interrupted();}
    bool close() override{open_=false;return true;}
    uint32_t getPos() override{return position_;}
    uint32_t read(void* destination,uint32_t length) override {
        if(!length||!isOpen())return 0;
        for(;;) {
            if(!isOpen())return 0;
            if(ring.backingReadFailed()){errorCode=-21;open_=false;return 0;}
            const size_t egressAvail=ring.egressSize();
            const size_t totalAvail=ring.totalBuffered();
            updateMinimum(static_cast<uint32_t>(totalAvail));
            const bool drained=ring.storageDrained();
            // When recovering, measure totalBuffered (RAM + SD); while playing, check
            // egressAvail so we only block when egress is actually empty.
            const size_t pollBytes=gate_.recovering()?totalAvail:egressAvail;
            auto decision=gate_.poll(pollBytes,drained,bitrate.load(std::memory_order_relaxed),millis(),
                                     pcmFrames.load(std::memory_order_relaxed),
                                     pcmRate.load(std::memory_order_relaxed));
            if(decision==StarvationGate::Ready||decision==StarvationGate::Resumed) {
                if(decision==StarvationGate::Resumed&&totalAvail){
                    if(!egressAvail&&!drained){vTaskDelay(pdMS_TO_TICKS(2));continue;}
                    recovery_.reset();state=State::Playing;fadeIn=true;
                }
                uint32_t count=static_cast<uint32_t>(ring.readEgress(static_cast<uint8_t*>(destination),length));
                if(count||drained){position_+=count;return count;}
                vTaskDelay(pdMS_TO_TICKS(2));continue;
            }
            if(decision==StarvationGate::EnterRecovery) {
                underruns.fetch_add(1);state=State::Rebuffer;recovery_.start(millis());
                if(health_.unstable(millis())&&routeCount.load()>1){
                    errorCode=-20;open_=false;return 0;
                }
            }
            if(recovery_.expired(millis())){errorCode=-18;open_=false;return 0;}
            vTaskDelay(pdMS_TO_TICKS(gate_.recovering()?10:2));
        }
    }
};

class PcmOutput:public AudioOutput {
    static constexpr i2s_port_t PORT=I2S_NUM_1;
    PcmPending pending_;
    VolumeSlew volumeSlew_;
    AdaptivePlayout playout_;
    int16_t carrySample_=0;
    bool hasCarry_=false;
    bool active_=false,failed_=false,sent_=false;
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
            if(gap>pcmMaxGap.load(std::memory_order_relaxed))pcmMaxGap.store(gap,std::memory_order_relaxed);
            if(gap>100)pcmQueueDry.fetch_add(1,std::memory_order_relaxed);
        }
        lastQueued_=now;sent_=true;
        pcmFrames.fetch_add(pending_.frames(),std::memory_order_relaxed);
        pcmRate.store(hertz,std::memory_order_relaxed);
        blocks.fetch_add(1,std::memory_order_relaxed);
        pending_.reset();
        const bool adaptiveOn=!testing.load(std::memory_order_relaxed)&&!netDone.load(std::memory_order_relaxed);
        const size_t cushionCap=ring.backingEnabled()?SD_ADAPTIVE_CUSHION:RAM_ADAPTIVE_CUSHION;
        playout_.updateFill(ring.totalBuffered(),cushionCap,adaptiveOn);
        playoutPermille.store(playout_.permille(),std::memory_order_relaxed);
        return true;
    }
public:
    PcmOutput(){hertz=44100;channels=2;SetGain(1);}
    bool begin() override {
        stop();pending_.reset();failed_=sent_=false;hasCarry_=false;
        volumeSlew_.reset();playout_.reset();playoutPermille.store(1000,std::memory_order_relaxed);
        fadeIn=true;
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
        // 16 x 256 frames (~85 ms @ 48 kHz, ~93 ms @ 44.1 kHz, ~171 ms @ 24 kHz).
        cfg.dma_buf_count=16;cfg.dma_buf_len=256;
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
        if(!active_||failed_)return false;
        if(hasCarry_){
            if(pending_.full()&&(interrupted()||!queueBlock()))return false;
            pending_.push(carrySample_);
            hasCarry_=false;
        }
        if(pending_.full()&&(interrupted()||!queueBlock()))return false;
        MakeSampleStereo16(sample);
        if(fadeIn){fadeIn=false;volumeSlew_.reset();}
        const int16_t mono=static_cast<int16_t>((int32_t(sample[0])+sample[1])/2);
        const VolumeSetting vol{volume(),muted()};
        int16_t emitted[2];
        const unsigned count=playout_.process(mono,emitted);
        pending_.push(volumeSlew_.apply(emitted[0],vol));
        if(count==2){
            const int16_t second=volumeSlew_.apply(emitted[1],vol);
            if(!pending_.full())pending_.push(second);
            else {carrySample_=second;hasCarry_=true;}
        }
        return true;
    }
    void flush() override {
        if(hasCarry_){
            while(active_&&!failed_&&pending_.full()&&!interrupted()&&!queueBlock()){}
            if(active_&&!failed_&&!pending_.full()){pending_.push(carrySample_);hasCarry_=false;}
        }
        while(active_&&!failed_&&!pending_.empty()&&!interrupted()&&!queueBlock()){}
    }
    bool stop() override {
        if(active_){i2s_zero_dma_buffer(PORT);i2s_driver_uninstall(PORT);}
        active_=false;hasCarry_=false;pending_.reset();return true;
    }
};

// MP3 and AAC are mutually exclusive and share one bounded arena.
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
    static Command job;
    for(;;) {
        decoderBusy=false;
        if(xQueuePeek(commands,&job,portMAX_DELAY)!=pdTRUE)continue;
        decoderBusy=true;
        if(xQueueReceive(commands,&job,0)!=pdTRUE)continue;
        testing=false;labStream=job.lab;
        if(job.stop){
            if(!uxQueueMessagesWaiting(commands))state=State::Stopped;
            continue;
        }
        routeIndex=0;routeCount=0;relayActive=false;playoutPermille=1000;
        if(!job.test)toneStage=0;
        underruns=0;reconnects=0;received=0;blocks=0;minimum=static_cast<uint32_t>(ring.totalCapacity());maxGap=0;
        pcmFrames=0;pcmMaxGap=0;pcmQueueDry=0;pcmRate=0;
        if(job.test){
            errorCode=0;aacFormat=false;cancel=false;testing=true;toneStage=2;state=State::Playing;
            output.SetRate(48000);
            if(output.begin()){
                for(unsigned frame=0;frame<240000&&!interrupted()&&!output.failed();){
                    int16_t value=static_cast<int16_t>(4000*sin(2*3.141592653589793*440*frame/48000));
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
        job.useRelay=relayMode.load()&&!job.lab&&relayBaseUrl[0]!=0;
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
                esp_wifi_set_ps(WIFI_PS_NONE);
                resetTieredBuffer();source.reset();job.attempt=attempt++;
                bitrate=job.bitrateHint;aacFormat=false;errorCode=0;headersReady=false;
                netDone=false;netIdle=false;cancel=false;
                if(xQueueSend(jobs,&job,0)!=pdTRUE){netDone=true;netIdle=true;errorCode=-12;}
                uint32_t phaseStarted=millis();
                while(!uxQueueMessagesWaiting(commands)&&!netDone.load()&&!headersReady.load()&&
                      millis()-phaseStarted<45000)
                    vTaskDelay(pdMS_TO_TICKS(10));
                const size_t startupCap=ring.backingEnabled()?BUFFER_CAPACITY:(INGRESS_RAM_BYTES+EGRESS_RAM_BYTES);
                if(headersReady.load()&&!uxQueueMessagesWaiting(commands)){
                    state=State::Prebuffer;phaseStarted=millis();
                    while(!uxQueueMessagesWaiting(commands)&&!netDone.load()&&
                          (ring.totalBuffered()<BufferPolicy::target(bitrate.load(),false,startupCap)||ring.egressSize()<4096)&&
                          millis()-phaseStarted<30000)
                        vTaskDelay(pdMS_TO_TICKS(10));
                }
                bool ready=!uxQueueMessagesWaiting(commands)&&
                           ring.totalBuffered()>=BufferPolicy::target(bitrate.load(),false,startupCap)&&
                           ring.egressSize()>0;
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
                            taskYIELD();
                        }
                        playingMs=millis()-playingSince;
                    } else {if(!errorCode.load())errorCode=-14;fatal=true;}
                }
                cancel=true;
                if(decoderAttempted)decoder->stop();
                destroyDecoder();
                output.stop();
                while(!netIdle.load())vTaskDelay(pdMS_TO_TICKS(5));
                resetTieredBuffer();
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
    initSdAndOptionalRelayConfig();
    commands=xQueueCreate(1,sizeof(Command));jobs=xQueueCreate(1,sizeof(Command));
    if(!commands||!jobs){
        if(commands)vQueueDelete(commands);
        if(jobs)vQueueDelete(jobs);
        commands=jobs=nullptr;state=State::Error;errorCode=-15;return false;
    }
    if(xTaskCreatePinnedToCore(networkTask,"radio-net",10240,nullptr,2,&networkHandle,0)!=pdPASS||
       xTaskCreatePinnedToCore(storageTask,"radio-sd",4096,nullptr,2,&storageHandle,0)!=pdPASS||
       xTaskCreatePinnedToCore(decoderTask,"radio-mp3",8192,nullptr,3,&decoderHandle,1)!=pdPASS) {
        if(networkHandle)vTaskDelete(networkHandle);
        if(storageHandle)vTaskDelete(storageHandle);
        vQueueDelete(commands);vQueueDelete(jobs);
        commands=jobs=nullptr;networkHandle=nullptr;storageHandle=nullptr;state=State::Error;errorCode=-15;return false;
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
void setRelay(const char* baseUrl,bool enabled) {
    if(baseUrl&&baseUrl[0]){
        ParsedUrl parsed;
        if(parseStreamUrl(baseUrl,parsed,sizeof(relayBaseUrl)-1)&&!strchr(baseUrl,'?')&&!strchr(baseUrl,'#')){
            strncpy(relayBaseUrl,baseUrl,sizeof(relayBaseUrl)-1);
            relayBaseUrl[sizeof(relayBaseUrl)-1]=0;
        }
    }
    relayMode=enabled&&relayBaseUrl[0]!=0;
}
bool relayConfigured(){return relayBaseUrl[0]!=0;}
bool relayEnabled(){return relayMode.load()&&relayBaseUrl[0]!=0;}
const char* relayUrl(){return relayBaseUrl;}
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
    return {current,static_cast<uint32_t>(ring.totalBuffered()),underruns.load(),reconnects.load(),
            received.load(),blocks.load(),minimum.load(),maxGap.load(),bitrate.load(),errorCode.load(),routeIndex.load(),routeCount.load(),
            pcmFrames.load(),pcmMaxGap.load(),pcmQueueDry.load(),pcmRate.load(),testing.load(),toneStage.load(),labStream.load(),aacFormat.load(),idle,
            relayActive.load(),playoutPermille.load(std::memory_order_relaxed),
            static_cast<uint32_t>(ring.totalCapacity()),ring.backingBuffered(),ring.backingEnabled()};
}
bool allowFrame() {
    return toneStage.load()==1||testing.load()||state.load()!=State::Playing||ring.egressSize()>BufferPolicy::renderGuard(bitrate.load());
}
const char* stateName(State s) {
    static const char* names[]={"DEMO","CONNECTING","PREBUFFER","PLAYING","REBUFFER","RETRY","STOPPED","ERROR"};
    return names[(int)s];
}
}
