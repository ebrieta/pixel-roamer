"""Build offline coordinate-to-IANA metadata. Install tzfpy to regenerate.
No network/timezone lookups occur during playback. Unknown/new coordinates stay unknown.
"""
import json,pathlib
from tzfpy import get_tz
root=pathlib.Path(__file__).resolve().parents[1]
rows={}
for filename in ['global-catalog.json','catalog.json']:
 data=json.loads((root/'assets'/filename).read_text())
 for s in data['stations']:
  if s.get('hasGeo'):
   zone=get_tz(s['longitude'],s['latitude'])
   if zone:rows[s['id']]={'longitude':s['longitude'],'latitude':s['latitude'],'timezone':zone}
  if filename=='catalog.json':s['timezone']=rows.get(s['id'],{}).get('timezone','')
 if filename=='catalog.json':(root/'assets'/filename).write_text(json.dumps(data,ensure_ascii=False,indent=2))
(root/'assets/station-timezones.json').write_text(json.dumps(rows,separators=(',',':')))
assert get_tz(139.69,35.68)=='Asia/Tokyo'
assert get_tz(-74.006,40.713)=='America/New_York'
print('Mapped',len(rows),'station timezones')
