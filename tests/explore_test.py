"""Scale and geographic edge cases; no network required."""
import sys,pathlib,unittest,copy
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]/'tools'))
from preview_server import Store
class ExploreTests(unittest.TestCase):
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
