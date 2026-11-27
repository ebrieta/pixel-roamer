(async()=>{
  const root=document.getElementById('pixel-roamer-preview');
  const canvas=root.querySelector('canvas'),ctx=canvas.getContext('2d');
  const status=root.querySelector('.status'),detail=root.querySelector('.source-status');
  const selector=root.querySelector('.station-picker'),refresh=root.querySelector('.refresh');
  const audioButton=root.querySelector('[data-action="10"]');
  const live=location.protocol==='http:'&&['127.0.0.1','localhost'].includes(location.hostname);
  if(document.getElementById('station-data').textContent.includes('__CATALOG_JSON__')){location.replace('index.html');return;}
  const seed=JSON.parse(document.getElementById('station-data').textContent);
  const buttons=[...root.querySelectorAll('button')];buttons.forEach(b=>b.disabled=true);
  let catalogue=seed,core,audio=null,intended=false,actual=false,drag=null,generation=0,retries=0,retryTimer=null,healthTimer=null,connectTimer=null;
  let aimMode=false,pinned=false,playingStation=null,dwellId=null,dwellTimer=null,dwellTick=null,dwellStarted=0;
  let savedIds=new Set(),audioState=0,exploreToken=0,pageOffset=0,query='',total=seed.stations.length,matched=0,searchTimer;
  const search=root.querySelector('.directory-search'),directoryInfo=root.querySelector('.directory-info');
  const encoder=new TextEncoder();
  const volumeInput=root.querySelector('.volume'),favoriteFilter=root.querySelector('.favorites-filter');
  const volumeGains=[0,31,72,123,184,256,338,430,532,645,768].map(gain=>gain/1024);
  let volumeStep=5,muted=false,streamCodec='MP3';
  const savedStations=new Map();
  let favoritesOnly=false,browseData=seed,favoriteOffset=0;
  const current=()=>catalogue.stations[core.roamer_selected()];
  const stateNames=['待播放','连接中','预缓冲','正在播放','重新缓冲','切换线路','已停止','连接失败'];
  const image=ctx.createImageData(240,135);
  let framePending=false,clockTimer;
  const clockFormats=new Map();
  function localMinute(station){
    if(!station.hasGeo||!station.timezone)return -1;
    try{
      if(!clockFormats.has(station.timezone))clockFormats.set(station.timezone,new Intl.DateTimeFormat('en-GB',{timeZone:station.timezone,hour:'2-digit',minute:'2-digit',hourCycle:'h23'}));
      const parts=clockFormats.get(station.timezone).formatToParts(new Date());
      return Number(parts.find(p=>p.type==='hour').value)*60+Number(parts.find(p=>p.type==='minute').value);
    }catch{return -1;}
  }
  function cancelDwell(){clearTimeout(dwellTimer);clearInterval(dwellTick);dwellId=null;}
  function updateDwell(target){
    const candidate=target>=0?catalogue.stations[target]:null;
    if(!aimMode||!intended||pinned||drag||!candidate||candidate.id===playingStation?.id){cancelDwell();return;}
    if(dwellId===candidate.id)return;
    cancelDwell();dwellId=candidate.id;dwellStarted=Date.now();
    dwellTick=setInterval(()=>render(false),50);
    dwellTimer=setTimeout(()=>{
      const id=dwellId;cancelDwell();
      if(intended&&!pinned&&!drag&&core.roamer_target()>=0&&catalogue.stations[core.roamer_target()].id===id){core.roamer_pick_target();start();}
    },900);
  }
  function render(announce=true){
    const target=core.roamer_target();
    if(aimMode&&core.roamer_mode()===0&&target>=0)core.roamer_pick_target();
    const aim=root.querySelector('.aim-status');
    if(aim){
      const lon=core.roamer_longitude(),lat=core.roamer_latitude();
      const point=`${Math.abs(lat).toFixed(2)}°${lat>=0?'N':'S'} · ${Math.abs(lon).toFixed(2)}°${lon>=0?'E':'W'}`;
      let distance='';
      if(target>=0){const station=catalogue.stations[target],rad=Math.PI/180;
        const h=Math.sin((station.latitude-lat)*rad/2)**2+Math.cos(lat*rad)*Math.cos(station.latitude*rad)*Math.sin((station.longitude-lon)*rad/2)**2;
        const km=6371*2*Math.asin(Math.sqrt(Math.min(1,Math.max(0,h))));distance=`距准星 ${km<10?km.toFixed(1):Math.round(km)} km`;
      }
      aim.textContent=core.roamer_mode()?'星空为艺术布局；切换地球可用地理准星定位':`准星 ${point} · `+(target>=0?`附近：${catalogue.stations[target].name} · ${distance} · ${pinned?"收听已固定":intended?"停稳片刻自动调台":"按 Space 开始收听"}`:'附近暂无电台，拖动或缩小继续寻找');
    }
    updateDwell(target);
    core.roamer_station_info(localMinute(current()),current().bitrate||0);
    const receiving=current().id===playingStation?.id&&intended;
    core.roamer_volume?.(volumeStep*10,+muted);
    core.roamer_audio_codec?.(+(receiving?streamCodec!=='MP3':/^AAC/.test(current().codec)));
    core.roamer_audio_status(current().id===playingStation?.id?audioState:0,-1,0);core.roamer_render();
    const pixels=new Uint8Array(core.memory.buffer,core.roamer_pixels(),32400);
    const colors=new Uint32Array(core.memory.buffer,core.roamer_palette(),16);
    const dirtyX=core.roamer_dirty_x?.()??0;
    for(let y=0;y<135;y++)for(let i=y*240+dirtyX;i<(y+1)*240;i++){
      const c=colors[pixels[i]],p=i*4;
      image.data[p]=c>>16;image.data[p+1]=(c>>8)&255;image.data[p+2]=c&255;image.data[p+3]=255;
    }
    ctx.putImageData(image,0,0);
    if(dwellId){
      const steps=Math.min(16,Math.floor((Date.now()-dwellStarted)/900*16));ctx.fillStyle='#ffb454';
      for(let i=0;i<steps;i++){const a=i*Math.PI/8-Math.PI/2;ctx.fillRect(Math.round(67+Math.cos(a)*10),Math.round(67+Math.sin(a)*10),1,1);}
    }
    const nowPlaying=root.querySelector('.now-playing');
    if(nowPlaying)nowPlaying.textContent=playingStation?`${stateNames[audioState]}：${playingStation.name}${pinned?' · 已固定':''}`:'尚未播放';
    const pin=root.querySelector('.pin-station');if(pin){pin.setAttribute('aria-pressed',String(pinned));pin.textContent=pinned?'L · 取消固定':'L · 固定当前电台';}

    const s=current(),saved=savedIds.has(s.id);
    root.querySelector('[data-action="8"]').setAttribute('aria-pressed',String(saved));
    root.querySelector('[data-action="7"] small').textContent=core.roamer_mode()?'地球':'星空';
    audioButton.querySelector('small').textContent=intended?'停止':'播放';
    audioButton.setAttribute('aria-label',intended?'停止播放':'播放当前电台');
    selector.value=s.id;canvas.style.maxWidth=actual?'240px':'480px';
    root.querySelector('.scale').textContent=actual?'放大预览':'1:1 像素';
    root.querySelector('.scale').setAttribute('aria-pressed',String(actual));
    const label=(core.roamer_mode()?'星空':'地球')+' · '+s.name+' · '+stateNames[s.id===playingStation?.id?audioState:0];
    canvas.setAttribute('aria-label',label);
    root.querySelector('.catalogue-meta').textContent=(favoritesOnly?savedStations.size+' 个收藏':total+' 个目录电台')+' · 当前页 '+catalogue.stations.length+' 个 · '+(live?'在线试听':'缓存目录');
    root.querySelector('.location-note').textContent=s.country+' · '+(s.hasGeo?'坐标来自电台目录':'目录无坐标；可在星空中选择');
    if(announce)status.textContent=label;
  }
  function scheduleRender(){if(!framePending){framePending=true;requestAnimationFrame(()=>{framePending=false;render(false);});}}
  function setState(value,message){audioState=value;if(message)detail.textContent=message;render();}
  function persist(){try{localStorage.setItem('pixel-roamer-v3',JSON.stringify({id:current().id,savedIds:[...savedIds],savedStations:[...savedStations.values()],mode:core.roamer_mode(),actual,volumeStep}));}catch{}}
  function changeVolume(step){
    volumeStep=Math.max(0,Math.min(10,step));
    volumeInput.value=String(volumeStep);
    volumeInput.setAttribute('aria-valuetext',muted?'静音':(volumeStep*10)+'%');
    if(audio){audio.volume=volumeGains[volumeStep];audio.muted=muted;}
    render();persist();
  }
  function browsePages(){
    root.querySelector('.page-prev').disabled=pageOffset===0;
    root.querySelector('.page-next').disabled=pageOffset+24>=matched;
  }
  function showFavorites(offset=0){
    favoriteOffset=Math.max(0,Math.min(offset,Math.floor((savedStations.size-1)/24)*24));
    installCatalogue({stations:[...savedStations.values()].slice(favoriteOffset,favoriteOffset+24)},current().id,true);
    root.querySelector('.page-prev').disabled=favoriteOffset===0;
    root.querySelector('.page-next').disabled=favoriteOffset+24>=savedStations.size;
    directoryInfo.textContent='仅看收藏 · '+savedStations.size+' 台';
  }
  function toggleFavorites(){
    if(!favoritesOnly&&!savedStations.size){directoryInfo.textContent='暂无收藏。按 F 收藏当前电台。';return;}
    ++exploreToken;clearTimeout(searchTimer);cancelDwell();aimMode=false;
    favoritesOnly=!favoritesOnly;
    favoriteFilter?.setAttribute('aria-pressed',String(favoritesOnly));
    if(favoritesOnly)showFavorites();
    else {
      installCatalogue(browseData,current().id,true);
      browsePages();
      directoryInfo.textContent='当前目录';
      if(live)explore(pageOffset);
    }
  }
  function updateMask(){let mask=0;catalogue.stations.forEach((s,i)=>{if(savedIds.has(s.id))mask|=1<<i;});core.roamer_set_favorites(mask);}
  function installCatalogue(data,preferred,preserveCamera=false){
    const oldLon=core.roamer_longitude(),oldLat=core.roamer_latitude();
    if(!data||!Array.isArray(data.stations)||!data.stations.length||data.stations.length>24)throw Error('电台目录格式无效');
    catalogue=data;
    for(const station of data.stations)if(savedIds.has(station.id))savedStations.set(station.id,station);
    core.roamer_catalog_begin(data.stations.length);
    const memory=new Uint8Array(core.memory.buffer),scratch=core.roamer_scratch();
    function put(text,offset){const bytes=encoder.encode(String(text).slice(0,40));memory.fill(0,scratch+offset,scratch+offset+64);memory.set(bytes,scratch+offset);return scratch+offset;}
    data.stations.forEach((s,i)=>core.roamer_station_set(i,put(s.displayName,0),put(s.displayCountry,64),put(s.genre,128),s.longitude,s.latitude,+s.hasGeo));
    selector.replaceChildren(...data.stations.map(s=>{const option=document.createElement('option');option.value=s.id;option.textContent=(s.availability==='verified'?'✓ ':'待检 · ')+s.name+' · '+s.countryCode;return option;}));
    const i=data.stations.findIndex(s=>s.id===preferred);core.roamer_select(i>=0?i:0);if(preserveCamera)core.roamer_orbit(oldLon-core.roamer_longitude(),oldLat-core.roamer_latitude());updateMask();render();
  }
  async function explore(offset=0){
    if(!live||favoritesOnly)return;
    const token=++exploreToken;
    directoryInfo.textContent='加载当前区域…';
    try{
      const url='/api/explore?'+new URLSearchParams({q:query,offset,zoom:core.roamer_mode()?0:core.roamer_zoom_level(),verify:intended?0:1,lon:core.roamer_longitude(),lat:core.roamer_latitude()});
      const response=await fetch(url);if(!response.ok)throw Error('目录暂时不可用');
      const data=await response.json();if(token!==exploreToken)return;
      total=data.total;matched=data.matched;pageOffset=data.offset;
      if(!data.stations.length){catalogue.stations.forEach((s,i)=>core.roamer_station_set(i,core.roamer_scratch()+511,core.roamer_scratch()+511,core.roamer_scratch()+511,0,0,0));for(let i=0;i<648;i++)core.roamer_density_set(i,0);directoryInfo.textContent='当前视野暂无合适电台，请缩小或拖动到其他区域。保留列表供搜索/播放。';render();return;}
      browseData=data;aimMode=!query;installCatalogue(data,current().id,true);persist();
      data.density.forEach((n,i)=>core.roamer_density_set(i,n));render();
      directoryInfo.textContent=`${query?'搜索':'视野内'}候选 ${matched} 台 · 本页 ${data.verified||0} 台通过音频检查 · ${data.checking||0} 台检查中；放大展开局部电台`;
      if(data.checking){clearTimeout(searchTimer);searchTimer=setTimeout(()=>explore(pageOffset),4000);}
      browsePages();
    }catch(e){if(token===exploreToken)directoryInfo.textContent=e.message+'，保留缓存。';}
  }
  function release(){
    cancelDwell();generation++;clearTimeout(retryTimer);clearTimeout(connectTimer);clearInterval(healthTimer);
    if(audio){audio.onplaying=audio.onwaiting=audio.onerror=audio.onended=null;audio.pause();audio.removeAttribute('src');audio.load();audio=null;}
  }
  function stop(){intended=false;release();setState(6,'已停止。选择电台后按播放。');}
  function start(reset=true){
    const s=reset?current():playingStation;
    if(reset)retries=0;release();intended=true;playingStation={...s};const token=generation;
    streamCodec=/^AAC/.test(s.codec)?'AAC':'MP3';
    const element=audio=new Audio();element.preload='none';element.volume=volumeGains[volumeStep];element.muted=muted;
    element.src=live?'/stream/'+encodeURIComponent(s.id):s.urls[retries%s.urls.length];
    let failed=false,played=false;
    function failure(){
      if(token!==generation||!intended||failed)return;failed=true;clearTimeout(connectTimer);
      if(retries<2){retries++;setState(5,'连接中断，正在重试兼容线路…');retryTimer=setTimeout(()=>start(false),Math.min(4000,1000*2**(retries-1)));}
      else {intended=false;release();setState(7,'该电台当前无法播放。可换台、重试或刷新目录。'+(!live?' 启动本地预览服务可使用备用源代理。':''));}
    }
    element.onplaying=()=>{if(token===generation){played=true;clearTimeout(connectTimer);setState(3,'正在接收 '+streamCodec+' 音频 · '+s.bitrate+'kbps（目录标注）');}};
    element.onwaiting=()=>{if(token===generation)setState(played?4:2,played?'音频数据暂时不足，正在缓冲…':'正在等待音频数据…');};
    element.onerror=element.onended=failure;
    connectTimer=setTimeout(failure,60000);
    setState(1,live?'正在连接；线路失败时自动尝试同台备用源…':'直接连接缓存源；源被浏览器限制时请启动本地预览服务。');
    element.play().catch(error=>{
      if(token!==generation)return;
      if(error.name==='NotAllowedError'){intended=false;release();setState(6,'浏览器需要一次手动播放，请再次按播放。');}
      else failure();
    });
    if(live)healthTimer=setInterval(async()=>{
      try{
        const response=await fetch('/api/health/'+encodeURIComponent(s.id));const h=await response.json();
        if(token!==generation||!intended)return;
        if(h.state==='connecting'||h.state==='switching')detail.textContent='正在尝试线路 '+(h.route||1)+'/'+(h.routeCount||s.urls.length)+(h.reason?' · '+h.reason:'');
        else if(h.state==='receiving'&&audioState===3){
          streamCodec=h.codec==='AAC'?'AAC':'MP3';
          detail.textContent='实际 '+h.bitrate+'kbps '+streamCodec+' · 线路 '+h.route+'/'+h.routeCount;
          render(false);
        }
      }catch{}
    },1000);
  }
  function action(id){
    if([1,2,3,4,11,12].includes(id)){cancelDwell();aimMode=!favoritesOnly;}
    if([5,6].includes(id))aimMode=false;
    if(core.roamer_mode()===0&&core.roamer_target()<0&&(id===9||(id===10&&!intended&&aimMode))){detail.textContent='准星附近暂无候选电台，请拖动或缩小地图。';return;}
    const before=core.roamer_selected();
    if(id===10){intended?stop():start();return;}
    core.roamer_input(id);
    if(id===8){
      const s=current();
      if(savedIds.delete(s.id))savedStations.delete(s.id);
      else {savedIds.add(s.id);savedStations.set(s.id,s);}
      if(favoritesOnly){
        if(savedStations.size)showFavorites(favoriteOffset);
        else {toggleFavorites();directoryInfo.textContent='暂无收藏。按 F 收藏当前电台。';}
        persist();return;
      }
      updateMask();
    }
    if(before!==core.roamer_selected()){
      if(intended)start();else{audioState=0;detail.textContent='已选择真实电台，按播放开始收听。';}
    }
    render();persist();
    if(live&&[1,2,3,4,11,12].includes(id)){clearTimeout(searchTimer);searchTimer=setTimeout(()=>explore(0),450);}
  }
  try{
    const bytes=Uint8Array.from(atob(document.getElementById('wasm-data').textContent.trim()),c=>c.charCodeAt(0));
    const {instance}=await WebAssembly.instantiate(bytes,{env:{sinf:Math.sin,cosf:Math.cos,sqrtf:Math.sqrt,fmodf:(a,b)=>a%b,atan2f:Math.atan2}});
    core=instance.exports;core.roamer_init();
    let saved={};try{saved=JSON.parse(localStorage.getItem('pixel-roamer-v3'))||{};}catch{}
    savedIds=new Set(Array.isArray(saved.savedIds)?saved.savedIds.filter(x=>typeof x==='string'):[]);
    actual=saved.actual===true;if(saved.mode===1)core.roamer_input(7);
    if(Array.isArray(saved.savedStations)){
      for(const station of saved.savedStations)
        if(station&&savedIds.has(station.id)&&Array.isArray(station.urls)&&station.urls.length)
          savedStations.set(station.id,station);
    }
    if(Number.isInteger(saved.volumeStep))volumeStep=Math.max(0,Math.min(10,saved.volumeStep));
    else if(Number.isFinite(+saved.volume)&&saved.volume!==undefined)
      volumeStep=volumeGains.reduce((best,gain,i)=>Math.abs(gain-saved.volume)<Math.abs(volumeGains[best]-saved.volume)?i:best,5);
    volumeInput.value=String(volumeStep);
    installCatalogue(seed,saved.id);detail.textContent=live?'目录已加载，按播放收听真实电台。':'缓存的真实电台目录；可直接播放，或启动本地服务获得源切换功能。';
    buttons.forEach(b=>b.disabled=false);refresh.disabled=!live;
    root.querySelectorAll('[data-action]').forEach(b=>b.addEventListener('click',()=>action(+b.dataset.action)));
    selector.addEventListener('change',()=>{aimMode=false;const i=catalogue.stations.findIndex(s=>s.id===selector.value);core.roamer_select(i);intended?start():setState(0,'按播放收听当前电台。');render();persist();});
    refresh.addEventListener('click',async()=>{
      if(intended){detail.textContent='请先停止播放，再刷新目录。';return;}
      refresh.disabled=true;detail.textContent='正在刷新 Radio Browser 目录…';
      try{const response=await fetch('/api/catalog?refresh=1');const data=await response.json();if(!response.ok)throw Error(data.error);await explore(0);persist();detail.textContent='目录已刷新；播放时会检查音频数据。';}
      catch(error){detail.textContent=error.message||'刷新失败，保留缓存目录。';}
      finally{refresh.disabled=false;}
    });
    if(search){
      search.disabled=!live;
      search.addEventListener('input',()=>{clearTimeout(searchTimer);query=search.value;searchTimer=setTimeout(()=>explore(0),350);});
      root.querySelector('.nearby').addEventListener('click',()=>explore(0));
      root.querySelector('.page-prev').addEventListener('click',()=>favoritesOnly?showFavorites(favoriteOffset-24):explore(Math.max(0,pageOffset-24)));
      root.querySelector('.page-next').addEventListener('click',()=>favoritesOnly?showFavorites(favoriteOffset+24):explore(pageOffset+24));
    }
    root.querySelector('.pin-station')?.addEventListener('click',()=>{pinned=!pinned;cancelDwell();render();});
    favoriteFilter?.addEventListener('click',toggleFavorites);
    volumeInput.addEventListener('input',event=>changeVolume(+event.target.value));
    root.querySelector('.scale').addEventListener('click',()=>{actual=!actual;render();persist();});
    const keys={ArrowLeft:1,ArrowRight:2,ArrowUp:3,ArrowDown:4,n:5,p:6,g:7,f:8,Enter:9,' ':10,'+':11,'=':11,'-':12};
    root.addEventListener('keydown',e=>{if(e.ctrlKey||e.metaKey||e.altKey||e.target.matches('input,select,textarea'))return;if(['h','?','Escape'].includes(e.key.toLowerCase()==='h'?'h':e.key)){const help=root.querySelector('.help-panel');if(help){e.preventDefault();help.open=e.key==='Escape'?false:!help.open;}return;}if(e.key==='['||e.key===']'){e.preventDefault();changeVolume(volumeStep+(e.key===']'?1:-1));return;}if(e.key.toLowerCase()==='m'){e.preventDefault();if(!e.repeat){muted=!muted;changeVolume(volumeStep);}return;}if(e.target.tagName==='BUTTON'&&(e.key==='Enter'||e.key===' '))return;if(e.key.toLowerCase()==='l'){e.preventDefault();pinned=!pinned;cancelDwell();render();return;}const id=keys[e.key]??keys[e.key.toLowerCase()];if(id){e.preventDefault();action(id);}});
    canvas.addEventListener('pointerdown',e=>{if(e.button!==0)return;canvas.focus();cancelDwell();aimMode=!favoritesOnly;drag={x:e.clientX,y:e.clientY};canvas.setPointerCapture(e.pointerId);});
    canvas.addEventListener('pointermove',e=>{if(!drag)return;cancelDwell();const scale=240/canvas.getBoundingClientRect().width;core.roamer_orbit((drag.x-e.clientX)*scale*1.2/(1.6**core.roamer_zoom_level()),(e.clientY-drag.y)*scale*1.2/(1.6**core.roamer_zoom_level()));drag={x:e.clientX,y:e.clientY};scheduleRender();});
    ['pointerup','pointercancel','lostpointercapture'].forEach(name=>canvas.addEventListener(name,()=>{drag=null;render();if(live){clearTimeout(searchTimer);searchTimer=setTimeout(()=>explore(0),450);}}));
    canvas.addEventListener('dblclick',e=>{
      if(core.roamer_mode())return;aimMode=!favoritesOnly;
      const bounds=canvas.getBoundingClientRect(),px=(e.clientX-bounds.left)*240/bounds.width,py=(e.clientY-bounds.top)*135/bounds.height;
      if(px<0||px>134||py<0||py>134)return;
      const radius=[39,60,100,160,256,410,656,1050][core.roamer_zoom_level()],x=(px-67)/radius,y=(67-py)/radius;
      if(x*x+y*y>1)return;
      const z=Math.sqrt(1-x*x-y*y),a=core.roamer_latitude()*Math.PI/180;
      const worldY=y*Math.cos(a)+z*Math.sin(a),worldZ=z*Math.cos(a)-y*Math.sin(a);
      const lat=Math.atan2(worldY,Math.sqrt(x*x+worldZ*worldZ))*180/Math.PI;
      core.roamer_orbit(Math.atan2(x,worldZ)*180/Math.PI,lat-core.roamer_latitude());core.roamer_zoom(1);render();
      clearTimeout(searchTimer);searchTimer=setTimeout(()=>explore(0),450);
    });
    canvas.addEventListener('wheel',e=>{e.preventDefault();cancelDwell();aimMode=!favoritesOnly;core.roamer_zoom(e.deltaY<0?1:-1);scheduleRender();if(live){clearTimeout(searchTimer);searchTimer=setTimeout(()=>explore(0),450);}},{passive:false});
    clockTimer=setInterval(()=>render(false),15000);
    window.addEventListener('pagehide',()=>{clearInterval(clockTimer);release();});
    if(live&&search)await explore(0);
  }catch(error){status.textContent='预览启动失败：'+error.message;console.error(error);}
})();
