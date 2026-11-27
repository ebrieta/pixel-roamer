#include "http_stream_parser.h"
#include <algorithm>
#include <assert.h>
#include <cstdio>
#include <string>
#include <vector>

using namespace roamer_audio;

static void testUrlAndRedirect() {
    ParsedUrl u;
    assert(parseStreamUrl("https://st01.sslstream.dlf.de/dlf/01/low/aac/stream.aac?aggregator=web",u));
    assert(u.https&&u.port==443&&std::string(u.host)=="st01.sslstream.dlf.de"&&
           std::string(u.path)=="/dlf/01/low/aac/stream.aac?aggregator=web");

    assert(parseStreamUrl("http://192.168.10.102:8767/relay?url=abc#frag",u));
    assert(!u.https&&u.port==8767&&std::string(u.host)=="192.168.10.102"&&
           std::string(u.path)=="/relay?url=abc");

    assert(parseStreamUrl("http://[::1]:8080/live",u));
    assert(!u.https&&u.port==8080&&std::string(u.host)=="::1"&&std::string(u.path)=="/live");

    assert(parseStreamUrl("http://example.com",u)&&std::string(u.path)=="/"&&u.port==80);
    assert(!parseStreamUrl("http://user:pass@example.com/a",u));
    assert(!parseStreamUrl("http://example.com:99999/a",u));
    assert(!parseStreamUrl("ftp://example.com/a",u));

    char resolved[512];
    assert(parseStreamUrl("https://radio.example:8443/dir/live.mp3",u));
    assert(resolveRedirectUrl(u,"/alt/stream.aac?x=1",resolved,sizeof(resolved)));
    assert(std::string(resolved)=="https://radio.example:8443/alt/stream.aac?x=1");
    assert(resolveRedirectUrl(u,"//cdn.example/s.mp3",resolved,sizeof(resolved)));
    assert(std::string(resolved)=="https://cdn.example/s.mp3");
    assert(resolveRedirectUrl(u,"backup.aac",resolved,sizeof(resolved)));
    assert(std::string(resolved)=="https://radio.example:8443/dir/backup.aac");

    bool usedHttps=true;
    assert(radio::checkStreamRedirect("http://cdn.example/s.mp3",usedHttps)==-8);
    assert(radio::checkStreamRedirect("https://cdn.example/s.mp3",usedHttps)==0);

    char relay[512];
    assert(buildRelayUrl("http://192.168.1.5:8767/","https://ice6.somafm.com/groovesalad-64-aac?a=1&b=2",relay,sizeof(relay)));
    assert(std::string(relay)=="http://192.168.1.5:8767/relay?url=https%3A%2F%2Fice6.somafm.com%2Fgroovesalad-64-aac%3Fa%3D1%26b%3D2");
    assert(!buildRelayUrl("http://192.168.1.5:8767/?bad=1","https://a.example/x",relay,sizeof(relay)));
    puts("PASS URL parsing, redirect resolution, HTTPS downgrade block, relay URL builder");
}

static void testHeaderParser() {
    const std::string httpResp=
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: audio/aacp; charset=utf-8\r\n"
        "icy-br: 64\r\n"
        "icy-metaint: 8192\r\n"
        "Transfer-Encoding: Chunked\r\n"
        "\r\n"
        "AUDIO_BODY_TAIL";
    for(size_t step:{size_t(1),size_t(3),size_t(7),size_t(64),httpResp.size()}){
        StreamHeaderParser p;p.reset();
        size_t pos=0;int status=0;std::string tail;
        while(pos<httpResp.size()&&status==0){
            size_t take=std::min(step,httpResp.size()-pos);
            size_t consumed=0;
            status=p.feed(reinterpret_cast<const uint8_t*>(httpResp.data()+pos),take,consumed);
            assert(status>=0);
            if(status==1)tail.assign(httpResp.data()+pos+consumed,take-consumed);
            pos+=take;
        }
        tail.append(httpResp.data()+pos,httpResp.size()-pos);
        assert(status==1&&p.statusCode==200&&!p.invalidType&&p.bitrate==64&&p.metaint==8192&&p.chunked);
        assert(tail=="AUDIO_BODY_TAIL");
    }

    // Legacy Shoutcast ICY 200 OK status line
    const std::string icyResp=
        "ICY 200 OK\r\n"
        "icy-br:128\r\n"
        "content-type: audio/mpeg\r\n"
        "\r\n"
        "XYZ";
    StreamHeaderParser p;p.reset();
    size_t consumed=0;
    assert(p.feed(reinterpret_cast<const uint8_t*>(icyResp.data()),icyResp.size(),consumed)==1);
    assert(p.statusCode==200&&p.bitrate==128&&!p.invalidType&&!p.chunked);
    assert(std::string(icyResp.data()+consumed)=="XYZ");

    // Redirect + invalid content-type + oversized headers
    const std::string redir="HTTP/1.1 302 Found\r\nLocation: /next/stream.mp3\r\n\r\n";
    p.reset();
    assert(p.feed(reinterpret_cast<const uint8_t*>(redir.data()),redir.size(),consumed)==1);
    assert(p.statusCode==302&&p.hasLocation&&std::string(p.location)=="/next/stream.mp3");

    const std::string html="HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n";
    p.reset();
    assert(p.feed(reinterpret_cast<const uint8_t*>(html.data()),html.size(),consumed)==1);
    assert(p.invalidType);

    std::string huge="HTTP/1.1 200 OK\r\n";
    huge.append(StreamHeaderParser::maxHeaderBytes+10,'x');
    p.reset();
    assert(p.feed(reinterpret_cast<const uint8_t*>(huge.data()),huge.size(),consumed)==-1);
    puts("PASS HTTP/ICY header parser: split reads, ICY 200 OK, chunked, redirects, bounds");
}

static void testChunkedDecoder() {
    std::string wire;
    std::string expected;
    const char* chunks[]={"Hello, ","Pixel Roamer!","0123456789abcdef",""};
    for(const char* c:chunks){
        size_t n=strlen(c);
        char hdr[32];
        if(n)snprintf(hdr,sizeof(hdr),"%zX;ext=1\r\n",n);
        else snprintf(hdr,sizeof(hdr),"0\r\n\r\n");
        wire+=hdr;
        if(n){wire.append(c,n);wire+="\r\n";expected.append(c,n);}
    }
    for(size_t step=1;step<=64;step++){
        ChunkedDecoder dec;dec.reset();
        std::string actual;
        for(size_t pos=0;pos<wire.size();pos+=step){
            size_t take=std::min(step,wire.size()-pos);
            std::vector<uint8_t> buf(wire.begin()+pos,wire.begin()+pos+take);
            size_t n=dec.decode(buf.data(),buf.size());
            assert(!dec.error());
            actual.append(reinterpret_cast<const char*>(buf.data()),n);
        }
        assert(dec.eof()&&!dec.error()&&actual==expected);
    }
    ChunkedDecoder bad;bad.reset();
    uint8_t junk[]={'Z','Z','\r','\n'};
    bad.decode(junk,sizeof(junk));
    assert(bad.error());
    puts("PASS in-place ChunkedDecoder: 64 split chunk sizes, extensions, EOF, error handling");
}

int main() {
    testUrlAndRedirect();
    testHeaderParser();
    testChunkedDecoder();
    return 0;
}
