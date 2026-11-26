#include "favorites_store.h"
#include <assert.h>
#include <stdio.h>

struct MemoryNvs {
    favorites::Record records[favorites::capacity]={};
    unsigned n=0;
    bool writable=true;
    unsigned count()const{return n;}
    bool setCount(unsigned count){if(!writable)return false;n=count;return true;}
    bool read(unsigned slot,favorites::Record& out)const{out=records[slot];return true;}
    void erase(unsigned slot){records[slot]={};}
    bool write(unsigned slot,const favorites::Record& value){
        if(!writable)return false;
        records[slot]=value;return true;
    }
};

int main(){
    using favorites::Result;
    MemoryNvs nvs;
    favorites::Store<MemoryNvs> bank(nvs);
    char id[37]="a1234567-1234-1234-1234-000000000000";
    catalog::Station station={id,"test","JAZZ|LIVE\nHD","UNITED STATES","JAZZ",
                              -73.9f,41.f,true,128,3,
                              {"ftp://invalid","https://radio.example/main","http://radio.example/backup"}};
    assert(bank.slots()==0&&bank.find(id)==-1);
    for(unsigned i=0;i<12;++i){
        id[35]="0123456789ab"[i];
        assert(bank.toggle(station)==Result::Added);
    }
    id[35]='c';
    assert(bank.toggle(station)==Result::Full);
    favorites::Record read;
    assert(bank.read(0,read)&&read.hasGeo&&read.lon==station.lon&&read.lat==station.lat);
    assert(read.bitrate==128&&read.routeCount==2);
    assert(!strcmp(read.displayName,"JAZZ LIVE HD")&&!strcmp(read.country,station.country));
    assert(!strcmp(read.urls[1],station.urls[2]));
    id[0]='A';id[35]='2';
    assert(bank.find(id)==2&&bank.toggle(station)==Result::Removed);
    assert(bank.slots()==11&&bank.find(id)<0&&bank.read(2,read)&&read.id[35]=='3');
    assert(nvs.records[11].version==0);
    nvs.records[2].hasGeo=2;
    assert(!bank.read(2,read));
    id[35]='c';station.hasGeo=false;station.lon=NAN;
    assert(bank.toggle(station)==Result::Added);
    assert(bank.slots()==11&&bank.read(2,read)&&!read.hasGeo&&read.lon==0);
    memset(nvs.records[1].urls[0],'a',sizeof(read.urls[0]));
    assert(!bank.read(1,read));
    nvs.writable=false;
    id[35]='e';
    assert(bank.toggle(station)==Result::WriteFailed&&bank.find(id)<0);
    nvs.writable=true;
    id[8]='x';
    assert(bank.toggle(station)==Result::Invalid);
    nvs.n=255;
    assert(bank.slots()==0&&!bank.read(0,read));
    puts("PASS favorites capacity, metadata round-trip, case-insensitive UUIDs, compaction and recovery");
}
