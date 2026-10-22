"""Compile a small global density grid and country lookup from cached metadata."""
import json,pathlib,math
root=pathlib.Path(__file__).resolve().parents[1]
data=json.loads((root/'assets/global-catalog.json').read_text());bins=[0]*648;countries={}
for s in data['stations']:
    if not s['hasGeo']:continue
    x=min(35,int((s['longitude']+180)/10));y=min(17,int((s['latitude']+90)/10));bins[y*36+x]+=1
    cc=s['countryCode']
    if len(cc)==2 and cc.isascii() and cc.isalpha():countries.setdefault(cc,[]).append(s)
# Use an actual reported station near each country's vector average, not invented station locations.
regions=[]
for cc,stations in sorted(countries.items()):
    xyz=[(math.cos(math.radians(s['latitude']))*math.cos(math.radians(s['longitude'])),math.cos(math.radians(s['latitude']))*math.sin(math.radians(s['longitude'])),math.sin(math.radians(s['latitude']))) for s in stations]
    center=[sum(v[i] for v in xyz) for i in range(3)]
    best=max(range(len(stations)),key=lambda n:sum(xyz[n][i]*center[i] for i in range(3)))
    s=stations[best];regions.append('{"%s",%.6ff,%.6ff}'%(cc,s['longitude'],s['latitude']))
(root/'include/directory_density.h').write_text('#pragma once\n#include <stdint.h>\nstatic const uint16_t DIRECTORY_DENSITY[648]={'+','.join(str(min(65535,n)) for n in bins)+'};\nstruct DirectoryRegion {const char* code;float lon,lat;};\nstatic const DirectoryRegion DIRECTORY_REGIONS[]={'+','.join(regions)+'};\n')
print(f'{len(data["stations"])} stations; {sum(bins)} mapped; {len(regions)} country anchors; density 1296 bytes')
