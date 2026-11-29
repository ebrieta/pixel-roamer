import assert from 'node:assert/strict';
import {clusters, dot, phase, project, sunPosition, unproject, vector, viewBasis} from '../tools/remote/solar.mjs';

const approx = (a,b,epsilon=1e-8) => assert.ok(Math.abs(a-b)<epsilon,`${a} != ${b}`);
const basis = viewBasis(121.47,31.23);
const center = project(vector(121.47,31.23),basis);
center.forEach((v,i) => approx(v,[0,0,1][i]));
assert.ok(project(vector(-58.53,-31.23),basis)[2]<-.999);
const [x,y] = project(vector(139.69,35.69),basis);
const [lon,lat] = unproject(x,y,basis);
approx(lon,139.69);
approx(lat,35.69);
assert.equal(unproject(1,1,basis),null);
const equinox = Date.parse('2024-03-20T12:00:00Z')/1000;
const [sunLon,sunLat] = sunPosition(equinox);
assert.ok(Math.abs(sunLat)<.4 && Math.abs(sunLon)<3);
assert.ok(sunPosition(Date.parse('2024-06-21T12:00:00Z')/1000)[1]>23);
const sun = vector(sunLon,sunLat);
approx(dot(sun,vector(sunLon+90,0)),0);
assert.equal(phase(dot(sun,vector(sunLon+90,0))),'twilight');
assert.equal(phase(dot(sun,vector(sunLon+180,-sunLat))),'night');
assert.equal(phase(dot(sun,sun)),'day');
const groups = clusters([
  {id:'center',point:vector(121.47,31.23)},
  {id:'near',point:vector(122,31)},
  {id:'back',point:vector(-58.53,-31.23)},
],basis,150,400,37);
assert.deepEqual(groups.map(g=>g.ids),[['center','near']]);
console.log('PASS globe projection, inverse, solar ephemeris, terminator and clustering');
