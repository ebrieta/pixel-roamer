// Controller test with real WASM and mocked DOM/media. No browser or audio device.
import {readFileSync} from 'node:fs';
import vm from 'node:vm';
import {execFileSync} from 'node:child_process';
import assert from 'node:assert/strict';
const base=new URL('../',import.meta.url);
const html=execFileSync('python3',['-c','from build_preview import render_page; print(render_page())'],{cwd:new URL('tools/',base),encoding:'utf8'});
const seed=JSON.parse(html.match(/<script id="station-data" type="application\/json">([\s\S]*?)<\/script>/)[1]);
const bytes=readFileSync(new URL('simulator/roamer.wasm',base));
class Element {
  constructor(){this.listeners={};this.attributes={};this.value='';this.textContent='';this.style={};this.disabled=false;this.small={textContent:''};}
  addEventListener(name,fn){this.listeners[name]=fn;}
  setAttribute(name,value){this.attributes[name]=value;}
  querySelector(name){if(name==='small')return this.small;throw Error(name);}
  replaceChildren(...items){this.children=items;}
}
const selectors=['canvas','.preset-bank','.status','.source-status','.station-picker','.refresh','.scale','.volume','.catalogue-meta','.location-note','.aim-status','.pin-station','.now-playing','.directory-search','.directory-info','.nearby','.page-prev','.page-next'];
const elements=Object.fromEntries(selectors.map(s=>[s,new Element()]));elements['.volume'].value='0.25';
const buttons=Array.from({length:12},(_,i)=>{let e=new Element();e.dataset={action:String(i+1)};return e;});
const root=new Element();
root.querySelector=s=>s.startsWith('[data-action=')?buttons[Number(s.match(/"(\d+)"/)[1])-1]:elements[s];
root.querySelectorAll=s=>s==='button'?[...buttons,elements['.refresh'],elements['.scale']]:buttons;
elements.canvas.getContext=()=>({createImageData:()=>({data:new Uint8ClampedArray(32400*4)}),putImageData:()=>{},fillRect:()=>{}});
const stored=new Map(),timers=new Map();let timerId=0,media=[],refreshes=0,overrideExplore=null;
class FakeAudio {
  constructor(){media.push(this);this.src='';}
  async play(){queueMicrotask(()=>this.onplaying?.());}
  pause(){this.paused=true;}
  removeAttribute(){this.src='';}
  load(){}
}
const document={getElementById:id=>id==='pixel-roamer-preview'?root:id==='station-data'?{textContent:JSON.stringify(seed)}:{textContent:bytes.toString('base64')},createElement:()=>new Element()};
const context={document,console,URLSearchParams,Uint8Array,Uint8ClampedArray,Uint32Array,TextEncoder,TextDecoder,WebAssembly,Audio:FakeAudio,
  atob:s=>Buffer.from(s,'base64').toString('binary'),location:{protocol:'http:',hostname:'127.0.0.1'},
  localStorage:{getItem:k=>stored.get(k)||null,setItem:(k,v)=>stored.set(k,v)},
  window:{addEventListener(){}},requestAnimationFrame:fn=>fn(),
  setTimeout:(fn,ms)=>{const id=++timerId;timers.set(id,{fn,ms});return id;},clearTimeout:id=>timers.delete(id),
  setInterval:()=>++timerId,clearInterval(){},
  fetch:async path=>{if(path.includes('refresh=1'))refreshes++;return {ok:true,json:async()=>path.includes('/health/')?{state:'receiving',bitrate:128,route:1,routeCount:2}:path.includes('/api/explore')?(overrideExplore||{...seed,stations:refreshes?[...seed.stations].reverse():seed.stations,total:12000,matched:12000,mapped:8000,offset:0,density:Array(648).fill(0)}):seed};}
};
vm.runInNewContext(readFileSync(new URL('simulator/player.js',base),'utf8'),context);
const settle=()=>new Promise(resolve=>setTimeout(resolve,35));await settle();
assert(elements['.aim-status'].textContent.includes('准星'));
assert.equal(buttons[9].disabled,false);assert.equal(media.length,0,'never autoplay on page load');
elements['.station-picker'].value=seed.stations[0].id;elements['.station-picker'].listeners.change();
await buttons[9].listeners.click();await settle();
assert(media.at(-1).src.endsWith('/stream/'+seed.stations[0].id));assert(elements['.status'].textContent.includes('正在播放'));
const bank=elements['.preset-bank'];
bank.value='1';bank.listeners.change();
assert.equal(elements['.station-picker'].children.length,seed.banks[0].stations.length);
assert.equal(media.length,1);assert(media[0].src.endsWith(seed.stations[0].id));
bank.value='0';bank.listeners.change();
buttons[4].listeners.click();await settle();
assert.equal(media.length,1,'N/P only browses while playing');
assert(media[0].src.endsWith(seed.stations[0].id));
buttons[9].listeners.click();await settle();
assert.equal(media.length,2);assert.equal(media[0].src,'');assert(media[1].src.endsWith(seed.stations[1].id));
buttons[7].listeners.click();const selectedId=seed.stations[1].id;
assert(JSON.parse(stored.get('pixel-roamer-v3')).savedIds.includes(selectedId));
await elements['.refresh'].listeners.click();assert.equal(refreshes,0,'do not refresh the directory while playing');
buttons[9].listeners.click();assert.equal(media.at(-1).src,'');
bank.value='region';bank.listeners.change();await settle();
await elements['.refresh'].listeners.click();await settle();
assert.equal(refreshes,1);assert.equal(elements['.station-picker'].value,selectedId);assert.equal(buttons[7].attributes['aria-pressed'],'true','favorites follow UUID across a reordered catalogue');
buttons[9].listeners.click();await settle();const old=media.at(-1);
old.onerror();old.onerror();const retry=[...timers.values()].filter(t=>t.ms===1000);assert.equal(retry.length,1,'deduplicate a media error and rejected play promise');
retry[0].fn();await settle();assert.notEqual(media.at(-1),old);
// Browse a new page while the old stream keeps playing.
const countBefore=media.length,oldSource=media.at(-1).src;
overrideExplore={...seed,stations:[{...seed.stations[2],hasGeo:true,latitude:seed.stations[1].latitude,longitude:seed.stations[1].longitude}],total:12000,matched:1,mapped:1,offset:0,density:Array(648).fill(0)};
await elements['.nearby'].listeners.click();await settle();
assert.equal(media.length,countBefore,'browsing must not immediately interrupt audio');
assert.equal(media.at(-1).src,oldSource);
assert(elements['.now-playing'].textContent.includes(seed.stations[1].name));
assert(![...timers.values()].some(t=>t.ms===900),'default browsing keeps current audio');
elements['.pin-station'].listeners.click();
const dwell=[...timers.values()].find(t=>t.ms===900);assert(dwell);dwell.fn();await settle();
assert(media.at(-1).src.endsWith(seed.stations[2].id),'dwell tunes the new candidate');
buttons[9].listeners.click();assert(elements['.status'].textContent.includes('已停止'));
assert(elements['.catalogue-meta'].textContent.includes('12000'));
console.log('PASS player controller: real WASM, no autoplay, station retune, stop, UUID favorites after refresh, bounded retry');
