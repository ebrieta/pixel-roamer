// Headless Chrome acceptance of the real remote and a local ICY source. Requires Node 22+ and Chrome.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {access, mkdir, mkdtemp, readFile, rm, writeFile} from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import {createInterface} from 'node:readline';
import {fileURLToPath} from 'node:url';
import {setTimeout as sleep} from 'node:timers/promises';

const root = fileURLToPath(new URL('../',import.meta.url));
const output = path.resolve(process.argv[2] || path.join(root,'verification/v0.26'));
const chrome = process.env.CHROME || (process.platform === 'darwin'
  ? '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome' : 'google-chrome');
const viewportList = [
  {name:'desktop',width:1440,height:1000,mobile:false},
  {name:'tablet',width:768,height:1024,mobile:true},
  {name:'mobile',width:390,height:844,mobile:true},
  {name:'small-mobile',width:320,height:720,mobile:true},
];

function eventually(callback,message,duration=12000) {
  return (async () => {
    const deadline = Date.now()+duration;
    while (Date.now()<deadline) {
      const result = await callback();
      if (result) return result;
      await sleep(65);
    }
    throw new Error(message);
  })();
}

async function service(process) {
  const lines = createInterface({input:process.stdout});
  try {
    return await Promise.race([
      new Promise(resolve => lines.once('line',line=>resolve(JSON.parse(line)))),
      new Promise((_,reject) => process.once('exit',code=>reject(new Error(`Fixture exited: ${code}`)))),
      sleep(15000,null,{ref:false}).then(() => {throw new Error('Fixture startup timed out');}),
    ]);
  } finally {
    lines.close();
  }
}

class CDP {
  constructor(url) {
    this.ws = new WebSocket(url);
    this.nextId = 1;
    this.pending = new Map();
    this.events = [];
    this.ready = new Promise((resolve,reject) => {
      this.ws.addEventListener('open',resolve,{once:true});
      this.ws.addEventListener('error',reject,{once:true});
    });
    this.ws.addEventListener('message',event => {
      const message = JSON.parse(event.data);
      if (message.id) {
        const callbacks = this.pending.get(message.id);
        if (!callbacks) return;
        this.pending.delete(message.id);
        if (message.error) callbacks.reject(new Error(message.error.message));
        else callbacks.resolve(message.result);
      } else this.events.push(message);
    });
    this.ws.addEventListener('close',() => {
      for (const {reject} of this.pending.values()) reject(new Error('Chrome CDP disconnected'));
    });
  }

  async command(method,params={}) {
    await this.ready;
    const id = this.nextId++;
    return new Promise((resolve,reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`Chrome command timed out: ${method}`));
      },30000);
      this.pending.set(id,{
        resolve:value=>{clearTimeout(timer);resolve(value);},
        reject:error=>{clearTimeout(timer);reject(error);},
      });
      this.ws.send(JSON.stringify({id,method,params}));
    });
  }

  async js(expression) {
    const result = await this.command('Runtime.evaluate',{
      expression,awaitPromise:true,returnByValue:true,userGesture:true,
    });
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description || result.exceptionDetails.text);
    return result.result.value;
  }

  async run(fn,...args) {
    return this.js(`(${fn})(...${JSON.stringify(args)})`);
  }

  async wait(fn,message,...args) {
    return eventually(()=>this.run(fn,...args),message);
  }

  async screenshot(filename) {
    const {data} = await this.command('Page.captureScreenshot',{format:'png',fromSurface:true});
    await writeFile(path.join(output,filename),Buffer.from(data,'base64'));
  }

  zeroErrors() {
    const errors = this.events.filter(({method,params}) =>
      method==='Runtime.exceptionThrown' ||
      (method==='Runtime.consoleAPICalled' && (params.type==='error' || params.type==='assert')) ||
      (method==='Log.entryAdded' && params.entry.level==='error'));
    assert.deepEqual(errors,[]);
  }
}

async function input(cdp,selector,value) {
  await cdp.run((selector,value) => {
    const el = document.querySelector(selector);
    el.value = value;
    el.dispatchEvent(new Event('input',{bubbles:true}));
    el.dispatchEvent(new Event('change',{bubbles:true}));
  },selector,value);
}

async function click(cdp,selector) {
  await cdp.run(selector => document.querySelector(selector).click(),selector);
}

async function checkOverflow(cdp,viewport,state) {
  const actual = await cdp.run(() => ({
    viewport:window.innerWidth,
    width:document.documentElement.clientWidth,
    document:document.documentElement.scrollWidth,
    body:document.body.scrollWidth,
  }));
  assert.equal(actual.viewport,viewport.width,`${viewport.name}, ${state} viewport`);
  assert.equal(actual.document,actual.width,`${viewport.name}, ${state} root overflow`);
  assert.equal(actual.body,actual.width,`${viewport.name}, ${state} body overflow`);
}

async function drag(cdp,viewport) {
  const box = await cdp.run(() => {
    const {x,y,width,height} = document.querySelector('#globe').getBoundingClientRect();
    return {x:Math.round(x+width*.4),y:Math.round(y+height*.4)};
  });
  if (viewport.mobile) {
    const point = x => ({x,y:box.y,id:1});
    await cdp.command('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[point(box.x)]});
    await cdp.command('Input.dispatchTouchEvent',{type:'touchMove',touchPoints:[point(box.x+38)]});
    await cdp.command('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]});
    const touch = (x,y,id) => ({x,y,id});
    const first = touch(box.x,box.y,2), second = touch(box.x+24,box.y,3);
    const zoomBefore = await cdp.run(()=>document.querySelector('#coordinates').textContent.split('·')[1].trim());
    await cdp.command('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[first,second]});
    await cdp.command('Input.dispatchTouchEvent',{type:'touchMove',
      touchPoints:[touch(box.x-12,box.y,2),touch(box.x+42,box.y,3)]});
    await cdp.command('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]});
    await cdp.wait(before=>document.querySelector('#coordinates').textContent.split('·')[1].trim()!==before,
      `${viewport.name} pinch zoom did not change map scale`,zoomBefore);
  } else {
    for (const [type,x,buttons] of [['mousePressed',box.x,1],
        ['mouseMoved',box.x+38,1],['mouseReleased',box.x+38,0]]) {
      await cdp.command('Input.dispatchMouseEvent',{type,x,y:box.y,
        button:type==='mouseMoved'?'none':'left',buttons,clickCount:1});
    }
  }
}

async function viewport(cdp,address,source,metrics) {
  await cdp.command('Emulation.setDeviceMetricsOverride',{
    width:metrics.width,height:metrics.height,deviceScaleFactor:1,mobile:metrics.mobile,
  });
  await cdp.command('Emulation.setTouchEmulationEnabled',{enabled:metrics.mobile,maxTouchPoints:5});
  await cdp.command('Page.navigate',{url:address+'/remote'});
  await cdp.wait(()=>document.querySelector('#world-count')?.textContent.includes('stations') &&
    document.querySelector('#stations button') && document.querySelector('#recordings .waveform'),
  `${metrics.name} catalog or recording did not load`);
  await checkOverflow(cdp,metrics,'initial');
  if (['desktop','mobile','small-mobile'].includes(metrics.name))
    await cdp.screenshot(`remote-${metrics.name}.png`);

  const startPosition = await cdp.run(()=>document.querySelector('#coordinates').textContent.split('·')[0]);
  await drag(cdp,metrics);
  await cdp.wait(before=>document.querySelector('#coordinates').textContent.split('·')[0]!==before,
    'Globe drag did not update the coordinates',startPosition);
  await click(cdp,'#reset');
  await click(cdp,'#zoom-in');
  await cdp.wait(()=>document.querySelector('#coordinates').textContent.includes('1.3×'),'Zoom control failed');
  for (const theme of ['1','2','3','0']) {
    await input(cdp,'#theme',theme);
    assert.equal(await cdp.run(()=>document.documentElement.dataset.theme),theme);
    await checkOverflow(cdp,metrics,`theme ${theme}`);
  }
  await input(cdp,'#search input[name="q"]','Tokyo Jazz Fixture');
  await input(cdp,'#search input[name="city"]','tokyo');
  await input(cdp,'#search input[name="genre"]','jazz');
  await cdp.wait(()=>document.querySelector('#results').textContent==='1 match' &&
    document.querySelector('#stations button')?.innerText.includes('Tokyo Jazz Fixture'),'Search failed');
  await click(cdp,'#stations button');
  if (metrics.name==='desktop') {
    await cdp.wait(()=>document.querySelector('#coordinates').textContent.includes('139.7°E'),
      'Station selection did not center the globe');
    const {x,y} = await cdp.run(() => {
      const rect = document.querySelector('#globe').getBoundingClientRect();
      return {x:rect.x+rect.width/2,y:rect.y+rect.height/2};
    });
    for (const type of ['mousePressed','mouseReleased']) {
      await cdp.command('Input.dispatchMouseEvent',{type,x,y,button:'left',clickCount:1});
    }
    await cdp.wait(()=>document.querySelector('#results').textContent.includes('at this hotspot'),
      'Globe hotspot did not open a station cluster');
    await click(cdp,'#return-search');
    await cdp.wait(()=>document.querySelector('#results').textContent==='1 match','Directory did not restore');
    await click(cdp,'#stations button');
  }
  await click(cdp,'#favorite');
  await click(cdp,'#favorites');
  await cdp.wait(()=>document.querySelector('#results').textContent==='1 favorite','Favorite did not save');
  await click(cdp,'#favorite');
  await cdp.wait(()=>document.querySelector('#results').textContent==='0 favorites','Favorite did not clear');
  await click(cdp,'#favorites');
  await click(cdp,'#send');
  const tune = await (await fetch(address+'/api/device/poll?since=0')).json();
  assert.equal(tune.cmd?.cmd,'tune');
  assert.equal(tune.cmd.url,source);
  const formName = `Chrome ${metrics.name} weekly`;
  const formUrl = await cdp.run(()=>document.querySelector('#schedule input[name="url"]').value);
  assert.equal(formUrl,source);
  await cdp.run(name => {
    const form = document.querySelector('#schedule');
    const local = new Date(Date.now()+86400000);
    local.setMinutes(local.getMinutes()-local.getTimezoneOffset());
    form.elements.start.value = local.toISOString().slice(0,19);
    form.elements.name.value = name;
    form.elements.repeat.value = 'weekly';
    form.requestSubmit();
  },formName);
  await cdp.wait(name=>document.querySelector('#jobs').innerText.includes(name),'Recording form did not submit',formName);
  await checkOverflow(cdp,metrics,'with scheduled show and waveform');
  if (metrics.name==='desktop') {
    await cdp.command('Browser.setDownloadBehavior',{behavior:'allow',downloadPath:output});
    await cdp.run(()=>document.querySelector('#live-audio').parentNode.scrollIntoView());
    await click(cdp,'#listen');
    await cdp.wait(()=>document.querySelector('#live-audio').currentTime>.1,'Browser live playback failed');
    await cdp.wait(()=>document.querySelector('#history').children.length>0,'Live ICY history unavailable');
    await cdp.run(()=>{
      const live = document.querySelector('#live-audio');
      live.pause();
      live.removeAttribute('src');
      live.load();
    });
    await cdp.run(()=>document.querySelector('#record-title').scrollIntoView({block:'start'}));
    await cdp.run(()=>document.querySelector('#recordings audio').play());
    await cdp.wait(()=>document.querySelector('#recordings audio').currentTime>.8,'Recording playback failed');
    await cdp.screenshot('remote-recordings.png');
    await cdp.run(()=>{
      const clip = document.querySelector('.clip-form');
      clip.elements.start.value = '.25';
      clip.elements.end.value = '.85';
      clip.requestSubmit();
    });
    const packet = await (await fetch(address+'/api/recordings')).json();
    const archive = packet.recordings.find(run=>run.name==='Tokyo Jazz Archive');
    assert.ok(archive.peaks.length,'Chrome fixture must contain a decoded waveform');
    const clipFile = path.join(output,archive.file.replace(/\.mp3$/,'-clip.mp3'));
    await eventually(()=>access(clipFile).then(()=>true,()=>false),'Clip download did not complete');
    assert.ok((await readFile(clipFile)).length>3000);
    await rm(clipFile);
  }
  await click(cdp,'#jobs li button');
  await cdp.wait(name=>!document.querySelector('#jobs').innerText.includes(name),'Cancel schedule failed',formName);
  cdp.zeroErrors();
  console.log(`PASS ${metrics.name} ${metrics.width}×${metrics.height}: zero console errors or horizontal overflow; theme, globe, search, tune, favorites, schedule`);
}

async function linkedDevice(cdp,base) {
  await cdp.command('Emulation.setTouchEmulationEnabled',{enabled:false});
  await cdp.command('Emulation.setDeviceMetricsOverride',{width:1440,height:1000,deviceScaleFactor:1,mobile:false});
  const report = async state => {
    const response = await fetch(base+'/api/device/state',{
      method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(state),
    });
    assert.ok(response.ok);
  };
  const poll = async () => (await fetch(base+'/api/device/poll?since=0')).json();
  const presets = ['Tokyo Jazz',...Array(8).fill(null)];
  await report({playing:true,station:'Tokyo Jazz',theme:1,buffered:32768,capacity:65536,
    underruns:2,reconnects:3,presets,vol:40,eq:2,muted:true,rec:false,sleepMin:11});
  await cdp.command('Page.navigate',{url:base+'/remote'});
  await cdp.wait(()=>document.documentElement.dataset.theme==='1' &&
    document.querySelector('#presets li')?.innerText.includes('Tokyo Jazz') &&
    document.querySelector('#device-buffer').value===50,'Device theme, buffer or preset did not sync');
  assert.equal(await cdp.run(()=>document.querySelector('#eq').value),'WARM');
  const before = (await poll()).seq;
  await click(cdp,'#presets li:first-child button:first-of-type');
  await eventually(async () => {
    const packet = await poll();
    return packet.seq>before && packet.cmd?.cmd==='presetRecall' && packet.cmd.value===1;
  },'Recall command failed');
  await input(cdp,'#theme','3');
  await eventually(async ()=>(await poll()).cmd?.cmd==='theme','Theme command did not reach device');
  assert.equal((await poll()).cmd.value,3);
  await report({theme:3});
  await cdp.wait(()=>document.documentElement.dataset.theme==='3','Phosphor theme did not persist');
  await cdp.run(()=>document.querySelector('#mem-title').scrollIntoView());
  await cdp.screenshot('remote-linked.png');
  cdp.zeroErrors();
  console.log('PASS linked device theme, NVS preset recall and buffer telemetry');
}

await mkdir(output,{recursive:true});
const profile = await mkdtemp(path.join(os.tmpdir(),'roamer-chrome-'));
const fixture = spawn(process.env.PYTHON || 'python3',[path.join(root,'tests/fixtures/remote_chrome.py')],
  {stdio:['pipe','pipe','inherit']});
let browser, cdp;
try {
  const {base,source} = await service(fixture);
  browser = spawn(chrome,['--headless=new','--disable-gpu','--no-first-run','--no-default-browser-check',
    '--autoplay-policy=no-user-gesture-required','--no-sandbox','--remote-debugging-port=0',
    `--user-data-dir=${profile}`,'about:blank'],{stdio:'ignore'});
  browser.on('error',error=>{console.error(error.message);});
  const portFile = path.join(profile,'DevToolsActivePort');
  const port = await eventually(async () => (await readFile(portFile,'utf8').catch(()=>'' )).split('\n')[0],
    'Chrome did not open a debugging socket');
  const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  cdp = new CDP(targets.find(target=>target.type==='page').webSocketDebuggerUrl);
  for (const domain of ['Runtime','Log','Page']) await cdp.command(domain+'.enable');
  for (const metrics of viewportList) await viewport(cdp,base,source,metrics);
  await linkedDevice(cdp,base);
  await cdp.command('Emulation.clearDeviceMetricsOverride');
  await cdp.command('Emulation.setDeviceMetricsOverride',{width:1440,height:900,deviceScaleFactor:1,mobile:false});
  await cdp.command('Page.navigate',{url:base+'/audit'});
  await cdp.wait(()=>document.querySelector('#routes tr')?.innerText.includes('Tokyo Jazz Fixture'),
    'Audit report did not render its offline result');
  await input(cdp,'#status','bad');
  await cdp.wait(()=>document.querySelector('#range').textContent==='No matching routes','Audit status filter failed');
  await input(cdp,'#status','ok');
  await cdp.screenshot('catalog-health.png');
  cdp.zeroErrors();
  console.log('PASS live ICY browser audio, decoded recording waveform/playback, downloaded clip and Web audit');
} finally {
  cdp?.ws.close();
  browser?.kill();
  fixture.stdin.end();
  if (browser && browser.exitCode===null) {
    await Promise.race([new Promise(resolve=>browser.once('exit',resolve)),sleep(2500)]);
  }
  await rm(profile,{recursive:true,force:true,maxRetries:5,retryDelay:100});
}
