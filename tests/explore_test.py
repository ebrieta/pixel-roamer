"""Scale and geographic edge cases; no network required."""
import json,math,re,sys,pathlib,unittest
from unittest.mock import patch
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]/'tools'))
from preview_server import Store
from build_density import build,unit_vector
class ExploreTests(unittest.TestCase):
    def test_firmware_country_anchors(self):
        root=pathlib.Path(__file__).resolve().parents[1]
        header=(root/'include/directory_density.h').read_text()
        anchors=[(cc,float(lon),float(lat)) for cc,lon,lat in re.findall(
            r'\{"([A-Z]{2})",([-\d.]+)f,([-\d.]+)f\}',header)]
        _,generated=build(json.loads((root/'assets/global-catalog.json').read_text())['stations'])
        self.assertEqual(anchors,[(cc,round(lon,6),round(lat,6)) for cc,lon,lat in generated])
        self.assertIn(('GY',-58.141188,6.802949),anchors)
        self.assertNotIn('UM',{cc for cc,_,_ in anchors})
        self.assertTrue(all(lon< -168 and lat< -10 for code,lon,lat in anchors if code=='AS'))
        for city,code,lon,lat in [
            ('Washington DC','US',-77.01,38.89),('Denver','US',-104.98,39.75),
            ('Amsterdam','NL',4.92,52.36),('Beijing','CN',116.42,39.91),
            ('Shanghai','CN',121.46,31.22),('Berlin','DE',13.40,52.51),
            ('Tokyo','JP',139.70,35.68),('London','GB',-0.12,51.50),
        ]:
            point=unit_vector(lon,lat)
            closest=max(anchors,key=lambda a:sum(x*y for x,y in zip(point,unit_vector(a[1],a[2]))))
            with self.subTest(city=city):self.assertEqual(closest[0],code)
        self.assertTrue(all(lat>18 for code,_,lat in anchors if code=='CN'))
        self.assertTrue(all(lon< -62 for code,lon,_ in anchors if code=='BQ'))

    def test_country_anchor_ties_follow_catalog_order(self):
        angle=math.degrees(math.acos(0.8))
        points=[(angle,0),(-angle,0),(180,0)]
        stations=[dict(countryCode='ZZ',hasGeo=True,longitude=lon,latitude=lat)
                  for lon,lat in points]
        # Simulate libm rounding the first vector's x component one ULP lower.
        # The first two points tie mathematically, with or without the third.
        vectors=[(math.nextafter(0.8,0),0.6,0),(0.8,-0.6,0),(-1,0,0)]
        for count in (2,3):
            with self.subTest(count=count), patch('build_density.unit_vector',side_effect=vectors[:count]):
                _,anchors=build(stations[:count])
                self.assertIn(('ZZ',angle,0),anchors)

    def test_scale_pages_and_dateline(self):
        stations=[dict(id=str(i),name='Station '+str(i),country='Test',genre='JAZZ',hasGeo=True,latitude=(i%170)-85,longitude=(i%360)-180,urls=['https://example.com/live']) for i in range(20000)]
        stations.extend([dict(stations[0],id='east',longitude=179.9,latitude=0),dict(stations[0],id='west',longitude=-179.9,latitude=0),dict(stations[0],id='unknown',hasGeo=False)])
        store=Store(dict(stations=stations));first=store.explore(longitude=180,latitude=0)
        self.assertEqual(first['total'],20003);self.assertEqual(len(first['stations']),24)
        self.assertEqual(sum(first['density']),20002);self.assertEqual(len(first['density']),648)
        self.assertEqual({s['id'] for s in first['stations'][:2]},{'east','west'})
        second=store.explore(offset=24,longitude=180,latitude=0)
        self.assertFalse({s['id'] for s in first['stations']} & {s['id'] for s in second['stations']})
        self.assertEqual(store.explore(query='DOES NOT EXIST')['matched'],0)
        self.assertEqual(store.explore(query='jazz')['matched'],20003)
        # Coordinates at inclusive boundaries cannot escape the density array.
        store=Store(dict(stations=[dict(stations[0],latitude=90,longitude=180)]))
        self.assertEqual(store.explore()['density'][-1],1)
        first['stations'][0]['name']='mutated'
        self.assertNotEqual(stations[0]['name'],'mutated')
    def test_viewport_diversity_and_playability(self):
        import time
        base=dict(country='Test',genre='JAZZ',hasGeo=True,urls=['https://example.com/live'])
        stations=[dict(base,id=str(i),name='Dense',longitude=0,latitude=0) for i in range(30)]
        stations += [dict(base,id='edge'+str(i),name='Edge',longitude=lon,latitude=lat) for i,(lon,lat) in enumerate([(-30,20),(30,20),(-30,-20),(30,-20)])]
        store=Store(dict(stations=stations))
        page=store.explore(zoom=1)
        self.assertEqual(sum(s['id'].startswith('edge') for s in page['stations']),4)
        self.assertEqual(store.explore(zoom=7)['matched'],30)
        store.checks['0']={'ok':False,'expires':time.monotonic()+60}
        store.checks['1']={'ok':True,'expires':time.monotonic()+60}
        page=store.explore(zoom=7)
        self.assertNotIn('0',[s['id'] for s in page['stations']])
        self.assertEqual(page['stations'][0]['id'],'1')
        self.assertEqual(page['stations'][0]['availability'],'verified')
        self.assertFalse(store.explore(longitude=180,zoom=7)['stations'])
if __name__=='__main__':unittest.main()
