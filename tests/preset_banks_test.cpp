#include "station_catalog.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <set>
#include <string>

int main() {
    assert(catalog::bankCount()==9);
    assert(catalog::totalBuiltIn()==108);

    std::set<std::string> seenIds;
    for(unsigned b=0;b<catalog::bankCount();b++) {
        assert(catalog::bankName(b)&&catalog::bankName(b)[0]);
        assert(catalog::bankSize(b)==12);
        catalog::useBank(b);
        assert(catalog::currentBank()==b);
        assert(catalog::count()==12);
        for(unsigned i=0;i<catalog::bankSize(b);i++) {
            const auto& s=catalog::bankStation(b,i);
            const auto& g=catalog::get(i);
            assert(strcmp(s.id,g.id)==0);
            assert(s.id&&s.id[0]);
            assert(s.name&&s.name[0]);
            assert(s.displayName&&s.displayName[0]);
            assert(s.country&&s.country[0]);
            assert(s.genre&&s.genre[0]);
            assert(s.routeCount>=1&&s.routeCount<=3);
            assert(s.urls[0]&&strncmp(s.urls[0],"http",4)==0);
            assert(seenIds.insert(s.id).second);
        }
    }
    assert(seenIds.size()==108);

    // Lookup across banks (case-insensitive)
    unsigned foundBank=99,foundIndex=99;
    const auto& first=catalog::bankStation(0,0);
    assert(catalog::findPreset(first.id,foundBank,foundIndex));
    assert(foundBank==0&&foundIndex==0);

    const auto& last=catalog::bankStation(8,11);
    std::string upperId(last.id);
    for(char& ch:upperId) if(ch>='a'&&ch<='z') ch=char(ch-32);
    assert(catalog::findPreset(upperId.c_str(),foundBank,foundIndex));
    assert(foundBank==8&&foundIndex==11);
    assert(!catalog::findPreset("non-existent-station-id",foundBank,foundIndex));
    assert(!catalog::findPreset("",foundBank,foundIndex));
    assert(!catalog::findPreset(nullptr,foundBank,foundIndex));

    // Local search across all 108 stations
    unsigned nJazz=catalog::searchLocal("jazz");
    assert(nJazz>=6&&nJazz<=12);
    assert(catalog::count()==nJazz);
    assert(catalog::get(0).id&&catalog::get(0).id[0]);

    unsigned nClassical=catalog::searchLocal("classical");
    assert(nClassical>=6&&nClassical<=12);

    unsigned nChinese=catalog::searchLocal("chinese");
    assert(nChinese>=6&&nChinese<=12);

    unsigned nNone=catalog::searchLocal("zzqxx_no_match_999");
    assert(nNone==0);

    // Offline spatial nearby loader across all 108 presets
    unsigned nearBj=catalog::loadNearbyLocal(116.4f,39.9f,24);
    assert(nearBj==24&&catalog::count()==24);
    assert(strcmp(catalog::get(0).country,"CN")==0||strcmp(catalog::get(0).country,"TW")==0||strcmp(catalog::get(0).country,"HK")==0);

    unsigned nearLon=catalog::loadNearbyLocal(-0.13f,51.51f,24);
    assert(nearLon==24&&catalog::count()==24);
    assert(strcmp(catalog::get(0).country,"GB")==0||strcmp(catalog::get(0).country,"FR")==0||strcmp(catalog::get(0).country,"NL")==0);

    // Restoring a bank clears local search override
    catalog::useBank(0);
    assert(catalog::currentBank()==0);
    assert(catalog::count()==12);
    assert(strcmp(catalog::get(0).id,first.id)==0);

    printf("PASS preset banks: %u banks, %u unique stations, lookup and local search\n",
           catalog::bankCount(),catalog::totalBuiltIn());
    return 0;
}
