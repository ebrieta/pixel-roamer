#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "source_routes.h"

namespace roamer_audio {
struct ParsedUrl {
    bool https=false;
    char host[128]={};
    uint16_t port=80;
    char path[384]={};
};

inline bool parseStreamUrl(const char* url,ParsedUrl& out,size_t maxLen=511) {
    out=ParsedUrl{};
    if(!url)return false;
    const size_t len=strlen(url);
    if(!len||len>maxLen)return false;
    for(size_t i=0;i<len;i++)if((unsigned char)url[i]<32||url[i]==' ')return false;
    size_t pos=0;
    if(!strncmp(url,"http://",7)){out.https=false;out.port=80;pos=7;}
    else if(!strncmp(url,"https://",8)){out.https=true;out.port=443;pos=8;}
    else return false;
    const char* p=url+pos;
    if(!*p||*p=='/'||*p=='?'||*p=='#')return false;
    const char* authEnd=p;
    while(*authEnd&&*authEnd!='/'&&*authEnd!='?'&&*authEnd!='#'){
        if(*authEnd=='@')return false;
        authEnd++;
    }
    const char* hostStart=p;
    const char* hostEnd=authEnd;
    if(*p=='['){
        const char* close=static_cast<const char*>(memchr(p,']',size_t(authEnd-p)));
        if(!close||close==p+1)return false;
        hostStart=p+1;hostEnd=close;
        if(close+1<authEnd){
            if(close[1]!=':')return false;
            const char* portStr=close+2;
            if(portStr>=authEnd)return false;
            unsigned portVal=0;
            for(const char* q=portStr;q<authEnd;q++){
                if(*q<'0'||*q>'9')return false;
                portVal=portVal*10u+unsigned(*q-'0');
                if(portVal>65535u)return false;
            }
            if(!portVal)return false;
            out.port=static_cast<uint16_t>(portVal);
        }
    } else {
        const char* colon=static_cast<const char*>(memchr(p,':',size_t(authEnd-p)));
        if(colon){
            hostEnd=colon;
            const char* portStr=colon+1;
            if(portStr>=authEnd)return false;
            unsigned portVal=0;
            for(const char* q=portStr;q<authEnd;q++){
                if(*q<'0'||*q>'9')return false;
                portVal=portVal*10u+unsigned(*q-'0');
                if(portVal>65535u)return false;
            }
            if(!portVal)return false;
            out.port=static_cast<uint16_t>(portVal);
        }
    }
    const size_t hostLen=size_t(hostEnd-hostStart);
    if(!hostLen||hostLen>=sizeof(out.host))return false;
    memcpy(out.host,hostStart,hostLen);out.host[hostLen]=0;

    const char* frag=strchr(authEnd,'#');
    const size_t pathLen=frag?size_t(frag-authEnd):strlen(authEnd);
    if(!pathLen){
        out.path[0]='/';out.path[1]=0;
    } else if(authEnd[0]=='?'){
        if(pathLen+1>=sizeof(out.path))return false;
        out.path[0]='/';memcpy(out.path+1,authEnd,pathLen);out.path[pathLen+1]=0;
    } else {
        if(pathLen>=sizeof(out.path))return false;
        memcpy(out.path,authEnd,pathLen);out.path[pathLen]=0;
    }
    return true;
}

inline bool resolveRedirectUrl(const ParsedUrl& base,const char* location,char* out,size_t outSize) {
    if(!location||!*location||!out||outSize<16)return false;
    for(const char* p=location;*p;p++)if((unsigned char)*p<=32)return false;
    if(!strncmp(location,"http://",7)||!strncmp(location,"https://",8)){
        const size_t n=strlen(location);
        if(n>=outSize)return false;
        memcpy(out,location,n+1);return true;
    }
    if(location[0]=='/'&&location[1]=='/'){
        const int n=snprintf(out,outSize,"%s:%s",base.https?"https":"http",location);
        return n>0&&static_cast<size_t>(n)<outSize;
    }
    const bool ipv6=strchr(base.host,':')!=nullptr;
    const uint16_t defaultPort=base.https?443:80;
    char origin[160];
    int on=0;
    if(base.port==defaultPort){
        on=snprintf(origin,sizeof(origin),"%s://%s%s%s",base.https?"https":"http",ipv6?"[":"",base.host,ipv6?"]":"");
    } else {
        on=snprintf(origin,sizeof(origin),"%s://%s%s%s:%u",base.https?"https":"http",ipv6?"[":"",base.host,ipv6?"]":"",unsigned(base.port));
    }
    if(on<=0||static_cast<size_t>(on)>=sizeof(origin))return false;
    if(location[0]=='/'){
        const int n=snprintf(out,outSize,"%s%s",origin,location);
        return n>0&&static_cast<size_t>(n)<outSize;
    }
    // Relative path against base directory.
    const char* query=strchr(base.path,'?');
    size_t baseLen=query?size_t(query-base.path):strlen(base.path);
    while(baseLen>0&&base.path[baseLen-1]!='/')baseLen--;
    const int n=snprintf(out,outSize,"%s%.*s%s",origin,int(baseLen),base.path,location);
    return n>0&&static_cast<size_t>(n)<outSize;
}

inline bool buildRelayUrl(const char* relayBase,const char* targetUrl,char* out,size_t outSize) {
    if(!relayBase||!*relayBase||!targetUrl||!*targetUrl||!out||outSize<32)return false;
    ParsedUrl parsedBase;
    if(!parseStreamUrl(relayBase,parsedBase,192))return false;
    if(strchr(relayBase,'?')||strchr(relayBase,'#'))return false;
    size_t baseLen=strlen(relayBase);
    while(baseLen>0&&relayBase[baseLen-1]=='/')baseLen--;
    static const char suffix[]="/relay?url=";
    constexpr size_t suffixLen=sizeof(suffix)-1;
    if(baseLen+suffixLen>=outSize)return false;
    memcpy(out,relayBase,baseLen);
    memcpy(out+baseLen,suffix,suffixLen);
    size_t pos=baseLen+suffixLen;
    static const char hex[]="0123456789ABCDEF";
    for(const unsigned char* p=reinterpret_cast<const unsigned char*>(targetUrl);*p;p++){
        const unsigned char c=*p;
        const bool safe=(c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~';
        if(safe){
            if(pos+1>=outSize)return false;
            out[pos++]=static_cast<char>(c);
        } else {
            if(pos+3>=outSize)return false;
            out[pos++]='%';out[pos++]=hex[c>>4];out[pos++]=hex[c&15];
        }
    }
    out[pos]=0;
    return true;
}

inline bool asciiStartsWithIgnoreCase(const char* text,const char* prefix) {
    for(;*prefix;text++,prefix++){
        char a=*text,b=*prefix;
        if(a>='A'&&a<='Z')a=char(a+32);
        if(b>='A'&&b<='Z')b=char(b+32);
        if(a!=b)return false;
    }
    return true;
}

inline bool asciiEqualsIgnoreCase(const char* a,const char* b) {
    for(;*a&&*b;a++,b++){
        char ca=*a,cb=*b;
        if(ca>='A'&&ca<='Z')ca=char(ca+32);
        if(cb>='A'&&cb<='Z')cb=char(cb+32);
        if(ca!=cb)return false;
    }
    return *a==*b;
}

inline bool asciiContainsIgnoreCase(const char* haystack,const char* needle) {
    if(!*needle)return true;
    for(const char* p=haystack;*p;p++)
        if(asciiStartsWithIgnoreCase(p,needle))return true;
    return false;
}

// Incremental parser for HTTP/1.x and Shoutcast "ICY 200 OK" response headers.
class StreamHeaderParser {
public:
    static constexpr size_t maxHeaderBytes=4096;
    static constexpr size_t maxLineBytes=512;
    int statusCode=0;
    uint32_t metaint=0;
    unsigned bitrate=0;
    bool chunked=false;
    bool invalidType=false;
    bool hasLocation=false;
    bool locationTooLong=false;
    char location[384]={};

    void reset() {
        statusCode=0;metaint=0;bitrate=0;chunked=false;invalidType=false;
        hasLocation=false;locationTooLong=false;location[0]=0;
        total_=0;lineLen_=0;gotStatus_=false;done_=false;failed_=false;
    }

    // Returns 1 when headers complete (consumed = bytes belonging to header),
    // 0 when more bytes are needed, -1 on malformed/oversized headers.
    int feed(const uint8_t* data,size_t len,size_t& consumed) {
        consumed=0;
        if(done_)return 1;
        if(failed_)return -1;
        for(size_t i=0;i<len;i++){
            consumed=i+1;
            if(++total_>maxHeaderBytes){failed_=true;return -1;}
            const char c=static_cast<char>(data[i]);
            if(c=='\r')continue;
            if(c=='\n'){
                line_[lineLen_]=0;
                if(!gotStatus_){
                    if(!parseStatusLine(line_)){failed_=true;return -1;}
                    gotStatus_=true;
                } else if(lineLen_==0){
                    done_=true;return 1;
                } else {
                    parseHeaderLine(line_);
                }
                lineLen_=0;
            } else if(lineLen_+1<sizeof(line_)){
                line_[lineLen_++]=c;
            } else {
                // Keep reading to EOL; track if Location line overflowed.
                if(gotStatus_&&asciiStartsWithIgnoreCase(line_,"location:"))locationTooLong=true;
            }
        }
        return 0;
    }
private:
    char line_[maxLineBytes]={};
    size_t total_=0,lineLen_=0;
    bool gotStatus_=false,done_=false,failed_=false;

    bool parseStatusLine(const char* line) {
        const char* sp=nullptr;
        if(asciiStartsWithIgnoreCase(line,"HTTP/1."))sp=strchr(line,' ');
        else if(asciiStartsWithIgnoreCase(line,"ICY "))sp=line+3;
        else return false;
        if(!sp)return false;
        while(*sp==' ')sp++;
        if(sp[0]<'1'||sp[0]>'5'||sp[1]<'0'||sp[1]>'9'||sp[2]<'0'||sp[2]>'9')return false;
        statusCode=(sp[0]-'0')*100+(sp[1]-'0')*10+(sp[2]-'0');
        return true;
    }

    void parseHeaderLine(char* line) {
        char* colon=strchr(line,':');
        if(!colon)return;
        *colon=0;
        char* val=colon+1;
        while(*val==' '||*val=='\t')val++;
        size_t vlen=strlen(val);
        while(vlen>0&&(val[vlen-1]==' '||val[vlen-1]=='\t'))val[--vlen]=0;

        if(asciiEqualsIgnoreCase(line,"icy-metaint")){
            char* end=nullptr;
            long v=strtol(val,&end,10);
            if(end==val||v<0||v>1024*1024)invalidType=true;
            else metaint=static_cast<uint32_t>(v);
        } else if(asciiEqualsIgnoreCase(line,"icy-br")){
            unsigned long v=strtoul(val,nullptr,10);
            if(v>=32&&v<=320)bitrate=static_cast<unsigned>(v);
        } else if(asciiEqualsIgnoreCase(line,"transfer-encoding")){
            if(asciiContainsIgnoreCase(val,"chunked"))chunked=true;
        } else if(asciiEqualsIgnoreCase(line,"content-type")){
            const bool ok=asciiStartsWithIgnoreCase(val,"audio/mpeg")
                ||asciiStartsWithIgnoreCase(val,"audio/mp3")
                ||asciiStartsWithIgnoreCase(val,"audio/aac")
                ||asciiStartsWithIgnoreCase(val,"application/octet-stream");
            if(!ok)invalidType=true;
        } else if(asciiEqualsIgnoreCase(line,"location")){
            if(vlen>0&&vlen<sizeof(location)){
                memcpy(location,val,vlen+1);hasLocation=true;
            } else {
                locationTooLong=true;hasLocation=false;
            }
        }
    }
};

// In-place HTTP/1.1 Transfer-Encoding: chunked decoder.
class ChunkedDecoder {
    enum State : uint8_t {SizeHex,SizeExt,SizeLf,Data,DataCr,DataLf,Done,Err};
    State state_=SizeHex;
    uint32_t remaining_=0;
    bool sawDigit_=false;
public:
    void reset(){state_=SizeHex;remaining_=0;sawDigit_=false;}
    bool eof()const{return state_==Done;}
    bool error()const{return state_==Err;}

    // Decodes data[0..len) in-place; returns decoded payload length (<= len).
    size_t decode(uint8_t* data,size_t len) {
        size_t out=0;
        for(size_t i=0;i<len;i++){
            const uint8_t b=data[i];
            switch(state_){
                case SizeHex: {
                    int digit=-1;
                    if(b>='0'&&b<='9')digit=b-'0';
                    else if(b>='a'&&b<='f')digit=10+(b-'a');
                    else if(b>='A'&&b<='F')digit=10+(b-'A');
                    if(digit>=0){
                        if(remaining_>0x0FFFFFFFu){state_=Err;return out;}
                        remaining_=(remaining_<<4)|static_cast<uint32_t>(digit);
                        sawDigit_=true;
                    } else if(b==';'&&sawDigit_){
                        state_=SizeExt;
                    } else if((b==' '||b=='\t')&&sawDigit_){
                        state_=SizeExt;
                    } else if(b=='\r'&&sawDigit_){
                        state_=SizeLf;
                    } else if(b=='\n'&&sawDigit_){
                        state_=remaining_?Data:Done;
                        sawDigit_=false;
                    } else {
                        state_=Err;return out;
                    }
                    break;
                }
                case SizeExt:
                    if(b=='\r')state_=SizeLf;
                    else if(b=='\n'){state_=remaining_?Data:Done;sawDigit_=false;}
                    break;
                case SizeLf:
                    if(b=='\n'){state_=remaining_?Data:Done;sawDigit_=false;}
                    else {state_=Err;return out;}
                    break;
                case Data: {
                    const size_t avail=len-i;
                    const size_t take=avail<remaining_?avail:size_t(remaining_);
                    if(out!=i)memmove(data+out,data+i,take);
                    out+=take;
                    i+=take-1;
                    remaining_-=static_cast<uint32_t>(take);
                    if(!remaining_)state_=DataCr;
                    break;
                }
                case DataCr:
                    if(b=='\r')state_=DataLf;
                    else if(b=='\n'){state_=SizeHex;remaining_=0;sawDigit_=false;}
                    else {state_=Err;return out;}
                    break;
                case DataLf:
                    if(b=='\n'){state_=SizeHex;remaining_=0;sawDigit_=false;}
                    else {state_=Err;return out;}
                    break;
                case Done:
                case Err:
                    return out;
            }
        }
        return out;
    }
};
}
