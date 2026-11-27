#include "mp3_probe.h"
#include "source_routes.h"
#include <assert.h>
#include <stdio.h>
#include <vector>
int main(int argc,char** argv){
    for(unsigned count=0;count<=5;++count){
        for(unsigned attempt=0;attempt<8;++attempt){
            assert(radio::shouldResolveStation(attempt,count,false)==(attempt>=count));
            assert(!radio::shouldResolveStation(attempt,count,true));
        }
    }
    puts("PASS lazy directory resolution after known and ECO routes");
    assert(argc==2);
    radio::SourceRoutes r;
    assert(!r.add("file:///tmp/test"));assert(!r.add("https://host/list.m3u"));assert(!r.add("https://host/list.pls?x=1"));
    assert(!r.add("http://user:password@host/live"));assert(!r.add("https://host/live\r\nInjected: 1"));
    assert(r.add("https://host/main"));assert(r.add("https://host/main"));assert(r.count==1);
    assert(r.add("https://host/backup"));assert(r.add("http://host/third"));assert(!r.add("https://host/fourth"));
    assert(!strcmp(r.at(0),r.urls[0]));assert(!strcmp(r.at(1),r.urls[1]));assert(!strcmp(r.at(2),r.urls[2]));assert(!strcmp(r.at(3),r.urls[0]));
    FILE* f=fopen(argv[1],"rb");assert(f);std::vector<uint8_t> data(16000);size_t n=fread(data.data(),1,data.size(),f);fclose(f);assert(n>8192);
    for(unsigned chunk=1;chunk<=2048;chunk*=2){
        radio::Mp3Probe probe;int verdict=0;
        for(size_t p=0;p<n&&!verdict;p+=chunk)verdict=probe.feed(data.data()+p,chunk<n-p?chunk:n-p);
        assert(verdict==1&&probe.bitrate()==128);
    }
    radio::Mp3Probe fake;uint8_t garbage[1024]={};int verdict=0;
    for(int i=0;i<64;i++)verdict=fake.feed(garbage,sizeof(garbage));assert(verdict==-1);
    fake.reset();assert(fake.feed(data.data(),8192)==1);
    puts("PASS source routes: URL filter, dedup, bounded fallback, real MP3 frame validation, false audio rejection");
}
