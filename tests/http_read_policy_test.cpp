#include "http_read_policy.h"
#include "source_routes.h"
#include <cassert>
#include <cstdio>

int main() {
    using namespace roamer_audio;
    constexpr int idfTimeout=-0x7007;
    auto check=[&](int n,int e,bool complete,HttpRead kind,int error=0){
        auto result=classifyHttpRead(n,e,complete,idfTimeout);
        assert(result.kind==kind&&result.error==error);
    };
    check(1,EIO,false,HttpRead::Data);
    check(0,0,true,HttpRead::End);
    check(0,EAGAIN,false,HttpRead::End,-5);
    check(idfTimeout,0,false,HttpRead::Timeout);
    check(-1,EAGAIN,false,HttpRead::Timeout);
    check(-1,EWOULDBLOCK,false,HttpRead::Timeout);
    check(-1,ETIMEDOUT,false,HttpRead::Timeout);
    check(-1,ECONNRESET,false,HttpRead::Failed,ECONNRESET);
    check(-1,0,false,HttpRead::Failed,-5);

    bool usedHttps=false;
    assert(radio::checkStreamRedirect("http://one/live",usedHttps)==0&&!usedHttps);
    assert(radio::checkStreamRedirect("https://two/live",usedHttps)==0&&usedHttps);
    assert(radio::checkStreamRedirect("https://three/live",usedHttps)==0&&usedHttps);
    assert(radio::checkStreamRedirect("http://four/live",usedHttps)==-8);
    assert(radio::checkStreamRedirect("https://four/list.m3u8?x=1",usedHttps)==-7);
    assert(radio::checkStreamRedirect("ftp://four/live",usedHttps)==-7);
    assert(radio::checkStreamRedirect("",usedHttps)==-7);
    puts("PASS HTTP: data, EOF, retryable reads, fatal reads and multi-hop redirect policy");
}
