import {readFileSync} from "node:fs";
import assert from "node:assert/strict";
const bytes=readFileSync(new URL("../simulator/roamer.wasm",import.meta.url));
const index=readFileSync(new URL("../simulator/index.html",import.meta.url),'utf8');
assert.deepEqual(Buffer.from(index.match(/id="wasm-data"[^>]*>([^<]+)/)[1],'base64'),bytes);
const {instance}=await WebAssembly.instantiate(
  bytes,
  {env:{sinf:Math.sin,cosf:Math.cos,sqrtf:Math.sqrt,fmodf:(a,b)=>a%b,atan2f:Math.atan2}}
);
const c=instance.exports;
const hash=()=>{
  c.roamer_render();
  let h=2166136261;
  for(const p of new Uint8Array(c.memory.buffer,c.roamer_pixels(),32400)){
    assert(p<16);h=Math.imul(h^p,16777619)>>>0;
  }
  return h;
};
c.roamer_init();
const start=hash();
c.roamer_orbit(360,0);assert.equal(hash(),start);
c.roamer_input(2);assert.notEqual(hash(),start);
c.roamer_select(11);c.roamer_input(5);assert.equal(c.roamer_selected(),0);
c.roamer_input(8);assert.equal(c.roamer_favorites(),1);
c.roamer_input(7);assert.equal(c.roamer_mode(),1);
assert.notEqual(hash(),start);
for(let scene=0;scene<2;scene++){
  for(let i=0;i<360;i+=9){c.roamer_orbit(9,3);hash();}
  c.roamer_input(7);
}
console.log(`PASS: WASM controls, scene changes, palette sweep; initial_hash=${start.toString(16)}`);

c.roamer_init();
for(let i=0;i<648;i++)c.roamer_density_set(i,65535);
for(let zoom=0;zoom<8;zoom++){c.roamer_zoom(1);for(let i=0;i<36;i++){c.roamer_orbit(10,0);hash();}}
c.roamer_zoom(-100);
const dense=hash();c.roamer_density_set(-1,99);c.roamer_density_set(648,99);assert.equal(hash(),dense);
for(let i=0;i<648;i++)c.roamer_density_set(i,0);assert.notEqual(hash(),dense);
console.log('PASS bounded density grid, invalid cell guard, all zoom levels');

for(const name of ['volume','audio_codec','network_status','directory_notice','pixel_at','dirty_x'])
  assert.equal(typeof c['roamer_'+name],'function',name);
const snapshot=()=>Array.from(new Uint8Array(c.memory.buffer,c.roamer_pixels(),32400));
c.roamer_init();c.roamer_render();assert.equal(c.roamer_dirty_x(),0);
const original=snapshot();
c.roamer_volume(80,1);c.roamer_audio_codec(1);c.roamer_network_status(1);c.roamer_directory_notice(4);
c.roamer_render();assert.equal(c.roamer_dirty_x(),135);
const partial=snapshot();
assert.notDeepEqual(partial,original);
for(let i=0;i<partial.length;i++){
  assert.equal(partial[i],c.roamer_pixel_at(i));
  if(i%240<135)assert.equal(partial[i],original[i]);
}
c.roamer_orbit(360,0);c.roamer_render();assert.equal(c.roamer_dirty_x(),0);
assert.deepEqual(snapshot(),partial);
c.roamer_input(15);c.roamer_render();assert.equal(c.roamer_dirty_x(),0);
c.roamer_input(15);c.roamer_render();assert.deepEqual(snapshot(),partial);
console.log('PASS offline WASM embedding, six new exports, partial render and help recovery');
