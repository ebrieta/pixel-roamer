#pragma once
#include <AudioGeneratorAAC.h>
#include "adts_header.h"
#ifdef AAC_ENABLE_SBR
#error "AAC SBR exceeds the Cardputer memory budget; apply the checked build patch"
#endif
namespace radio {
// Reuses Helix's preallocated decoder. Read complete ADTS frames, retaining
// bytes on short network reads instead of attempting to decode partial frames.
class FramedAAC final:public AudioGeneratorAAC {
    unsigned errors_=0;
    bool exact(uint8_t* dest,unsigned size){
        while(size){auto n=file->read(dest,size);if(!n)return false;dest+=n;size-=n;}
        return true;
    }
public:
    FramedAAC(void* arena,int bytes):AudioGeneratorAAC(arena,bytes){}
    bool begin(AudioFileSource* source,AudioOutput* sink)override{
        file=source;output=sink;running=false;
        if(!hAACDecoder||!file||!output||!file->isOpen())return false;
        validSamples=curSample=0;lastRate=0;lastChannels=0;errors_=0;
        output->SetBitsPerSample(16);
        running=output->begin();return running;
    }
    bool loop()override{
        if(!running)return false;
        while(validSamples){
            int16_t sample[2];
            sample[0]=outSample[curSample*lastChannels];
            sample[1]=lastChannels==1?sample[0]:outSample[curSample*2+1];
            if(!output->ConsumeSample(sample))return true;
            curSample++;validSamples--;
        }
        AdtsHeader header;
        if(!readAdtsHeader(buff,header,[this](uint8_t* dest,unsigned size){return exact(dest,size);})
           ||!exact(buff+7,header.length-7)){
            running=false;return false;
        }
        unsigned char* input=buff;int left=header.length;
        int result=AACDecode(hAACDecoder,&input,&left,outSample);
        if(result){if(++errors_>=3){running=false;return false;}return true;}
        errors_=0;AACFrameInfo info;AACGetLastFrameInfo(hAACDecoder,&info);
        if(info.nChans<1||info.nChans>2||info.outputSamps<1||info.outputSamps>2048){running=false;return false;}
        if(info.sampRateOut!=(int)lastRate&&!output->SetRate(info.sampRateOut)){running=false;return false;}
        if(info.nChans!=lastChannels&&!output->SetChannels(info.nChans)){running=false;return false;}
        lastRate=info.sampRateOut;lastChannels=info.nChans;
        validSamples=info.outputSamps/info.nChans;curSample=0;return true;
    }
};
}
