'use strict';

(async function loadRemote() {
  const {radians, wrap, clamp, dot, vector, sunPosition, viewBasis, phase} =
    await import('/remote/solar.mjs');
  const $ = id => document.getElementById(id);
  const root = document.documentElement;
  const audio = $('audio');
  const portrait = matchMedia('(max-width:800px)');
  const reducedMotion = matchMedia('(prefers-reduced-motion:reduce)');
  const home = {lon:18, lat:29, level:0};
  const zoomScales = [1, 1.10, 1.31, 2.02, 3.60, 7.13, 14.1, 27];
  const mapScale = level => {
    const low = Math.floor(level);
    const high = Math.min(7, low + 1);
    return zoomScales[low] * (zoomScales[high] / zoomScales[low]) ** (level - low);
  };

  function pointAt(point) {
    return [Math.atan2(point[0], point[2]) / radians, Math.asin(clamp(point[1],-1,1)) / radians];
  }

  function slerp(from, to, progress) {
    const cosine = clamp(dot(from, to), -1, 1);
    const angle = Math.acos(cosine);
    if (angle < .00001) return to;
    let tangent = to.map((value,i) => value - cosine*from[i]);
    let length = Math.hypot(...tangent);
    if (length < .00001) {
      const axis = Math.abs(from[1]) < .9 ? [0,1,0] : [1,0,0];
      tangent = axis.map((value,i) => value - dot(from,axis)*from[i]);
      length = Math.hypot(...tangent);
    }
    return from.map((value,i) => Math.cos(angle*progress)*value + Math.sin(angle*progress)*tangent[i]/length);
  }

  function element(tag, content, className) {
    const node = document.createElement(tag);
    if (content != null) node.textContent = content;
    if (className) node.className = className;
    return node;
  }

  function circle(ctx,x,y,radius) {
    ctx.beginPath();
    ctx.arc(x,y,radius,0,2*Math.PI);
  }

  function ringsFrom(land) {
    const rings = [];
    for (const {geometry} of land.features) {
      const shapes = geometry.type === 'MultiPolygon' ? geometry.coordinates : [geometry.coordinates];
      for (const shape of shapes) {
        for (const ring of shape) {
          const points = [];
          for (let i=0; i<ring.length-1; i++) {
            const [lon,lat] = ring[i];
            const [nextLon,nextLat] = ring[i+1];
            const steps = Math.max(1,Math.ceil(Math.max(Math.abs(wrap(nextLon-lon)),Math.abs(nextLat-lat))/3));
            for (let step=0; step<steps; step++) {
              points.push(vector(lon+wrap(nextLon-lon)*step/steps,lat+(nextLat-lat)*step/steps));
            }
          }
          if (points.length>=3) rings.push(points);
        }
      }
    }
    return rings;
  }

  class OrbitalGlobe {
    constructor(canvas) {
      this.canvas = canvas;
      this.ctx = canvas.getContext('2d');
      this.scene = document.createElement('canvas');
      this.sceneCtx = this.scene.getContext('2d');
      this.shadow = document.createElement('canvas');
      this.shadowCtx = this.shadow.getContext('2d');
      this.camera = {...home};
      this.target = {...home};
      this.velocity = [0,0];
      this.pointers = new Map();
      this.land = [];
      this.lights = [];
      this.beacons = [];
      this.hits = [];
      this.invalidate = true;
      let seed = 1327;
      const uniform = () => ((seed = (Math.imul(1664525, seed)+1013904223)>>>0)/4294967296);
      this.stars = Array.from({length:265},() => [uniform(),uniform(),uniform(),uniform()]);
      this.attach();
      new ResizeObserver(() => this.resize()).observe(canvas);
      this.resize();
      requestAnimationFrame(now => this.tick(now));
    }

    resize() {
      const width = this.canvas.clientWidth, height = this.canvas.clientHeight;
      const ratio = Math.min(2,devicePixelRatio || 1);
      if (!width || !height) return;
      this.width = width;
      this.height = height;
      this.ratio = ratio;
      const mobile = portrait.matches;
      this.cx = width*.5 - (mobile ? 0 : 5);
      this.cy = mobile ? Math.min(height*.43,height-170) : height*.53;
      const openWidth = width - (mobile ? 30 : width > 1140 ? 655 : 475);
      this.baseRadius = Math.max(95,Math.min(height*(mobile ? .31 : .367),openWidth*.51));
      this.canvas.width = this.scene.width = Math.round(width*ratio);
      this.canvas.height = this.scene.height = Math.round(height*ratio);
      this.ctx.setTransform(ratio,0,0,ratio,0,0);
      this.sceneCtx.setTransform(ratio,0,0,ratio,0,0);
      this.invalidate = true;
    }

    setLand(land) {
      this.land = ringsFrom(land);
      this.invalidate = true;
    }

    setLights({points,scale}) {
      this.lights = points.map(([x,y,z,strength]) => ({point:[x/scale,y/scale,z/scale],strength}));
    }

    setPalette() {
      const style = getComputedStyle(root);
      this.colors = Object.fromEntries(['space','ocean','water','land','coast','rim','light','accent','signal']
        .map(name => [name,style.getPropertyValue('--'+name).trim()]));
      this.invalidate = true;
    }

    pan(x,y) {
      this.camera.lon = this.target.lon = wrap(this.camera.lon+x);
      this.camera.lat = this.target.lat = clamp(this.camera.lat+y,-89.8,89.8);
      this.invalidate = true;
    }

    zoom(amount) {
      this.target.level = clamp(this.target.level+amount,0,7);
    }

    go(lon,lat,level=this.target.level) {
      this.velocity = [0,0];
      this.target = {lon:wrap(lon),lat:clamp(lat,-89.8,89.8),level:clamp(level,0,7)};
    }

    hit(x,y) {
      let hit, tolerance = 15;
      for (const candidate of this.hits) {
        const distance = Math.hypot(x-candidate.x,y-candidate.y);
        if (distance<tolerance) { hit=candidate; tolerance=distance; }
      }
      return hit;
    }

    attach() {
      const canvas = this.canvas;
      let moved = false, motionAt = 0;
      const gap = () => {
        const [a,b] = this.pointers.values();
        return b ? Math.hypot(a.x-b.x,a.y-b.y) : 0;
      };
      canvas.addEventListener('pointerdown',event => {
        if (event.button!==0 || this.pointers.size>=2) return;
        if (!this.pointers.size) moved = false;
        else { moved = true; beginManualOrbit(); }
        this.velocity = [0,0];
        this.pointers.set(event.pointerId,{x:event.offsetX,y:event.offsetY});
        canvas.setPointerCapture(event.pointerId);
      });
      canvas.addEventListener('pointermove',event => {
        const before = this.pointers.get(event.pointerId);
        if (!before) {
          if (event.pointerType==='mouse') hoverBeacon(this.hit(event.offsetX,event.offsetY));
          return;
        }
        const dx = event.offsetX-before.x, dy = event.offsetY-before.y;
        if (!moved && Math.hypot(dx,dy)<3) return;
        if (!moved) beginManualOrbit();
        moved = true;
        const distance = gap();
        this.pointers.set(event.pointerId,{x:event.offsetX,y:event.offsetY});
        const next = gap();
        if (distance && next) this.zoom(Math.log(next/distance)/.47);
        else {
          const speed = 47/(this.baseRadius*mapScale(this.camera.level));
          this.velocity = [-dx*speed,dy*speed];
          this.pan(...this.velocity);
          motionAt = performance.now();
        }
      });
      canvas.addEventListener('pointerup',event => {
        if (!moved && this.pointers.has(event.pointerId)) selectBeacon(this.hit(event.offsetX,event.offsetY));
        this.pointers.delete(event.pointerId);
        if (performance.now()-motionAt>95) this.velocity=[0,0];
        if (moved && !this.pointers.size) endManualOrbit();
      });
      for (const type of ['pointercancel','lostpointercapture']) {
        canvas.addEventListener(type,event => {
          if (!this.pointers.delete(event.pointerId)) return;
          this.velocity=[0,0];
          if (!this.pointers.size) endManualOrbit();
        });
      }
      canvas.addEventListener('pointerleave',() => hoverBeacon());
      canvas.addEventListener('wheel',event => {
        event.preventDefault();
        beginManualOrbit();
        this.zoom(-clamp(event.deltaY,-185,185)*.004);
        endManualOrbit();
      },{passive:false});
      canvas.addEventListener('keydown',event => {
        const step = 10/mapScale(this.camera.level);
        const actions = {
          ArrowLeft:() => this.pan(-step,0), ArrowRight:() => this.pan(step,0),
          ArrowUp:() => this.pan(0,step), ArrowDown:() => this.pan(0,-step),
          '+':() => this.zoom(1), '=':() => this.zoom(1), '-':() => this.zoom(-1),
        };
        if (!Object.hasOwn(actions,event.key)) return;
        event.preventDefault();
        beginManualOrbit();
        actions[event.key]();
        endManualOrbit();
      });
    }

    advance(delta) {
      if (!this.pointers.size && Math.hypot(...this.velocity)>.003 && !reducedMotion.matches) {
        this.pan(this.velocity[0]*delta/16,this.velocity[1]*delta/16);
        this.velocity = this.velocity.map(value => value*Math.exp(-delta/115));
      }
      const {lon,lat,level} = this.camera;
      const target = this.target;
      const easing = reducedMotion.matches ? 1 : 1-Math.exp(-delta/88);
      const angular = Math.hypot(wrap(target.lon-lon),target.lat-lat);
      if (angular>.0002) {
        const progress = angular>.025 ? easing : 1;
        [this.camera.lon,this.camera.lat] = pointAt(slerp(vector(lon,lat),vector(target.lon,target.lat),progress));
        this.invalidate = true;
      }
      if (Math.abs(target.level-level)>.0002) {
        this.camera.level = Math.abs(target.level-level)<.003 ? target.level : level+(target.level-level)*easing;
        this.invalidate = true;
      }
    }

    tick(now) {
      const delta = clamp(now-(this.previousFrame || now-16),1,40);
      this.previousFrame = now;
      if (!this.colors) this.setPalette();
      this.advance(delta);
      const time = Date.now();
      if (!this.sun || time-this.solarAt>12000) {
        this.sun = vector(...sunPosition(time/1000));
        this.solarAt = time;
        this.invalidate = true;
      }
      if (this.width && this.invalidate) {
        this.invalidate=false;
        this.radius = this.baseRadius*mapScale(this.camera.level);
        this.basis = viewBasis(this.camera.lon,this.camera.lat);
        this.drawSurface();
        updateOrbit(this.camera);
      }
      if (this.width && this.basis) this.drawSignals(now);
      drawSpectrum(now);
      requestAnimationFrame(time => this.tick(time));
    }

    project(point) {
      return [
        this.cx+this.radius*dot(point,this.basis[0]),
        this.cy-this.radius*dot(point,this.basis[1]),
        dot(point,this.basis[2]),
      ];
    }

    drawSurface() {
      const ctx = this.sceneCtx;
      const {width,height,cx,cy,radius,colors} = this;
      ctx.fillStyle = colors.space;
      ctx.fillRect(0,0,width,height);
      const nebula = ctx.createRadialGradient(cx,cy,0,cx,cy,Math.max(width,height)*.58);
      nebula.addColorStop(0,colors.water+'e8');
      nebula.addColorStop(.65,colors.water+'38');
      nebula.addColorStop(1,colors.space+'00');
      ctx.fillStyle = nebula;
      ctx.fillRect(0,0,width,height);
      for (const [u,v,size,brightness] of this.stars) {
        const x = ((u+1+this.camera.lon*.0003)%1)*width;
        const y = ((v+1+this.camera.lat*.00026)%1)*height;
        ctx.fillStyle = brightness>.8 ? colors.light : '#b8d5e6';
        ctx.globalAlpha = .22 + .53*brightness;
        ctx.fillRect(x,y,.5+1.05*size,.5+1.05*size);
      }
      ctx.globalAlpha = 1;
      const halo = ctx.createRadialGradient(cx,cy,radius*.91,cx,cy,radius*1.18);
      halo.addColorStop(0,colors.rim+'00');
      halo.addColorStop(.32,colors.rim+'49');
      halo.addColorStop(.48,colors.rim+'17');
      halo.addColorStop(1,colors.rim+'00');
      ctx.fillStyle = halo;
      circle(ctx,cx,cy,radius*1.18);
      ctx.fill();

      ctx.save();
      circle(ctx,cx,cy,radius);
      ctx.clip();
      const water = ctx.createRadialGradient(cx-radius*.22,cy-radius*.22,0,cx,cy,radius);
      water.addColorStop(0,colors.ocean);
      water.addColorStop(.72,colors.ocean);
      water.addColorStop(1,colors.water);
      ctx.fillStyle = water;
      ctx.fillRect(0,0,width,height);
      this.drawLand(ctx);
      this.drawGraticule(ctx);
      this.drawTerminator(ctx);
      const rim = ctx.createRadialGradient(cx,cy,radius*.78,cx,cy,radius);
      rim.addColorStop(0,colors.rim+'00');
      rim.addColorStop(.88,colors.rim+'22');
      rim.addColorStop(1,colors.rim+'ae');
      ctx.fillStyle = rim;
      ctx.fillRect(0,0,width,height);
      ctx.restore();
      ctx.strokeStyle = colors.rim+'9b';
      ctx.lineWidth = 1;
      circle(ctx,cx,cy,radius+.3);
      ctx.stroke();
    }

    // Follow the limb between each coast exit and re-entry. Only natural coastlines are stroked.
    drawLand(ctx) {
      const {cx,cy,radius} = this;
      const fill = new Path2D(), coast = new Path2D();
      const limb = (a,b) => {
        const weight = a[2]/(a[2]-b[2]);
        return Math.atan2(a[1]+(b[1]-a[1])*weight-cy,a[0]+(b[0]-a[0])*weight-cx);
      };
      const angularDelta = (a,b) => Math.atan2(Math.sin(b-a),Math.cos(b-a));
      for (const ring of this.land) {
        const points = ring.map(point => this.project(point));
        const first = points.findIndex(point => point[2]>=0);
        if (first<0) continue;
        let previous = points[first], edgeAngle = 0, arcTravel = 0, lastAngle = 0;
        fill.moveTo(previous[0],previous[1]);
        coast.moveTo(previous[0],previous[1]);
        for (let i=1;i<=points.length;i++) {
          const p = points[(first+i)%points.length];
          if (p[2]>=0) {
            if (previous[2]<0) {
              const angle = limb(previous,p);
              arcTravel += angularDelta(lastAngle,angle);
              fill.arc(cx,cy,radius,edgeAngle,edgeAngle+arcTravel,arcTravel<0);
              coast.moveTo(cx+radius*Math.cos(angle),cy+radius*Math.sin(angle));
            }
            fill.lineTo(p[0],p[1]);
            coast.lineTo(p[0],p[1]);
          } else {
            const angle = Math.atan2(p[1]-cy,p[0]-cx);
            if (previous[2]>=0) {
              edgeAngle = limb(previous,p);
              const x = cx+radius*Math.cos(edgeAngle), y = cy+radius*Math.sin(edgeAngle);
              fill.lineTo(x,y);
              coast.lineTo(x,y);
              lastAngle = edgeAngle;
              arcTravel = 0;
            }
            arcTravel += angularDelta(lastAngle,angle);
            lastAngle = angle;
          }
          previous = p;
        }
        fill.closePath();
      }
      ctx.fillStyle = this.colors.land;
      ctx.fill(fill,'evenodd');
      ctx.lineWidth = this.radius>this.baseRadius*2 ? 1.05 : .7;
      ctx.strokeStyle = this.colors.coast+'c0';
      ctx.stroke(coast);
    }

    drawGraticule(ctx) {
      const drawLine = (coord, parallel) => {
        let visible = false;
        for (let value=parallel ? -180 : -90; value<=(parallel ? 180 : 90); value+=3) {
          const [x,y,z] = this.project(parallel ? vector(value,coord) : vector(coord,value));
          if (z>.015) {
            if (visible) ctx.lineTo(x,y);
            else ctx.moveTo(x,y);
          }
          visible = z>.015;
        }
      };
      ctx.strokeStyle = this.colors.coast+'45';
      ctx.lineWidth = .56;
      ctx.beginPath();
      for (let lat=-60;lat<=60;lat+=30) drawLine(lat,true);
      for (let lon=-180;lon<180;lon+=30) drawLine(lon,false);
      ctx.stroke();
    }

    drawTerminator(ctx) {
      const {cx,cy,radius,width,height,shadow,shadowCtx} = this;
      const left = Math.max(0,cx-radius), top = Math.max(0,cy-radius);
      const w = Math.min(width,cx+radius)-left, h = Math.min(height,cy+radius)-top;
      if (w<=0 || h<=0) return;
      const factor = Math.max(2,Math.max(w,h)/246);
      const sw = Math.max(1,Math.ceil(w/factor)), sh = Math.max(1,Math.ceil(h/factor));
      if (sw!==shadow.width || sh!==shadow.height) {
        shadow.width=sw; shadow.height=sh;
        this.shadowImage=shadowCtx.createImageData(sw,sh);
      }
      const image = this.shadowImage || (this.shadowImage=shadowCtx.createImageData(sw,sh));
      const pixels = image.data;
      const [sx,sy,sz] = this.basis.map(axis => dot(axis,this.sun));
      for (let row=0,i=0;row<sh;row++) {
        const y = (cy-top-(row+.5)*h/sh)/radius;
        for (let col=0;col<sw;col++,i+=4) {
          const x = (left+(col+.5)*w/sw-cx)/radius;
          const square = x*x+y*y;
          const z = Math.sqrt(Math.max(0,1-square));
          const daylight = sx*x+sy*y+sz*z;
          const night = clamp((.09-daylight)/.29,0,1);
          const twilight = Math.max(0,1-Math.abs(daylight+.008)/.064);
          pixels[i]=3+twilight*31;
          pixels[i+1]=9+twilight*22;
          pixels[i+2]=20+twilight*14;
          pixels[i+3]=square>1.025 ? 0 : 166*night+26*twilight;
        }
      }
      shadowCtx.putImageData(image,0,0);
      ctx.drawImage(shadow,left,top,w,h);
    }

    drawSignals(now) {
      const ctx = this.ctx;
      const {width,height,colors} = this;
      ctx.drawImage(this.scene,0,0,width,height);
      ctx.fillStyle = colors.light;
      for (let i=0;i<this.lights.length;i++) {
        const {point,strength} = this.lights[i];
        const [x,y,z] = this.project(point);
        const darkness = clamp((.15-dot(point,this.sun))/.36,0,1);
        if (z<=0 || darkness<=0 || x<0 || x>width || y<0 || y>height) continue;
        const shimmer = reducedMotion.matches ? .83 : .79+.17*Math.sin(now*.002+i*2.51);
        ctx.globalAlpha = darkness*shimmer*(.29+strength*.20);
        const size = .4+strength*.25;
        ctx.fillRect(x-size*.5,y-size*.5,size,size);
        if (strength===3) {
          ctx.globalAlpha *= .27;
          ctx.fillRect(x-1.3,y-1.3,2.6,2.6);
        }
      }
      ctx.globalAlpha = 1;
      const active = activeStation();
      if (active?.point) this.drawArc(ctx,active.point,now);
      this.hits = [];
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.font = 'bold 8px ui-monospace, monospace';
      for (const station of this.beacons) {
        const [x,y,z] = this.project(station.point);
        if (z<=0 || x<0 || x>width || y<0 || y>height) continue;
        this.hits.push({x,y,station});
        const selected = station.id===active?.id || station.id===pinned?.id;
        const color = selected ? colors.signal : colors.accent;
        const radius = station.count>1 ? 7.3 : 2.5;
        ctx.fillStyle = color+'29';
        circle(ctx,x,y,radius+3);
        ctx.fill();
        ctx.fillStyle = color;
        if (station.count>1) {
          ctx.strokeStyle=color+'bf';
          ctx.lineWidth=.8;
          circle(ctx,x,y,radius);
          ctx.stroke();
          ctx.fillText(station.count>99 ? '99+' : station.count,x,y+.4);
        } else {
          circle(ctx,x,y,radius);
          ctx.fill();
        }
      }
      if (pinned && !$('beacon-card').hidden) {
        const hit = this.hits.find(entry => entry.station.id===pinned.id);
        if (hit) placeBeacon(hit);
        else closeBeacon();
      }
    }

    drawArc(ctx,point,now) {
      let start = this.basis[2];
      if (dot(start,point)>.998) start = vector(this.camera.lon-15/mapScale(this.camera.level),this.camera.lat);
      ctx.strokeStyle = this.colors.signal+'c5';
      ctx.lineWidth = 1.5;
      ctx.shadowColor = this.colors.signal;
      ctx.shadowBlur = 8;
      ctx.beginPath();
      let visible = false;
      for (let i=0;i<=36;i++) {
        const [x,y,z] = this.project(slerp(start,point,i/36));
        if (z>0) {
          if (visible) ctx.lineTo(x,y);
          else ctx.moveTo(x,y);
        }
        visible = z>0;
      }
      ctx.stroke();
      ctx.shadowBlur = 0;
      const [x,y,z] = this.project(point);
      if (z<=0) return;
      ctx.fillStyle=this.colors.signal;
      circle(ctx,x,y,3);
      ctx.fill();
      for (let i=0;i<3;i++) {
        const wave = reducedMotion.matches ? .25+i*.21 : (now/1700+i/3)%1;
        ctx.strokeStyle=this.colors.signal;
        ctx.globalAlpha=.85*(1-wave);
        ctx.lineWidth=1;
        circle(ctx,x,y,5+wave*22);
        ctx.stroke();
      }
      ctx.globalAlpha=1;
    }
  }

  const ui = {
    output:'adv', device:{}, now:{}, slots:[], tracks:[], relay:{},
    selected:null, preview:null, browserVolume:.5, browserMuted:false,
    following:false, manual:false, online:false,
  };
  let globe, pinned, hover, hoverTimer, noticeTimer, followTimer, slotSource;
  let positionTimer, positionKey, positionRequest, pageOffset=0, stationTotal=0;
  let searchTimer, searchRequest, searchOffset=0, searchTotal=0, banks;
  let previewAttempt=0, fft, audioContext, audioSource, spectrumData;
  let lastSpectrum=0, lastHistoryCheck=0, reconnectCheck;
  const beaconCard = $('beacon-card');
  const spectrum = $('spectrum').getContext('2d');

  async function api(path, data, signal) {
    const options = data===undefined ? {} : {
      method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(data),
    };
    const response = await fetch(path,{...options,signal});
    const payload = await response.json();
    if (!response.ok) throw new Error(payload.error || `Request failed (${response.status})`);
    return payload;
  }

  const command = data => api('/api/remote/cmd',data);
  function report(message) {
    clearTimeout(noticeTimer);
    $('notice').textContent = message;
    $('notice').hidden = false;
    noticeTimer = setTimeout(() => { $('notice').hidden=true; },4000);
  }

  function action(callback) {
    return async (...args) => {
      try { return await callback(...args); }
      catch (error) { if (error.name!=='AbortError') report(error.message); }
    };
  }

  function button(label, handler, title) {
    const node = element('button',label);
    node.type='button';
    node.onclick=action(handler);
    if (title) node.title=title;
    return node;
  }

  function toggle(id,on) {
    $(id).setAttribute('aria-pressed',String(Boolean(on)));
  }

  function normalize(station) {
    const lon = station.lon ?? station.lo, lat = station.lat ?? station.la;
    return {
      id:station.id, name:station.name || station.n || station.url,
      city:station.city, country:station.country || station.cc, cc:station.cc || station.country,
      genre:station.genre || station.g, bitrate:station.bitrate ?? station.br ?? 128,
      urls:station.urls || station.u || (station.url ? [station.url] : []),
      lon, lat, timezone:station.timezone, slot:station.slot, count:station.c ?? 1,
      point:Number.isFinite(lon) && Number.isFinite(lat) ? vector(lon,lat) : null,
    };
  }

  function activeStation() {
    if (ui.output==='browser' && ui.preview) return ui.preview;
    if (!ui.device.playing) return null;
    if (ui.selected?.urls.includes(ui.device.url)) return ui.selected;
    return globe.beacons.find(station => station.urls.includes(ui.device.url))
      || (ui.now.location ? normalize(ui.now.location) : null);
  }

  function payloadFor(type,station,slot) {
    const clean = (value, limit) => Array.from(String(value || '').replace(/[\p{C}\r\n]/gu,'')).slice(0,limit).join('');
    const data = {
      cmd:type, url:station.urls[0], name:clean(station.name,100),
      country:clean(station.cc,36),
      bitrate:clamp(Math.trunc(station.bitrate || 128),0,320),
    };
    if (slot) data.slot=slot;
    const encoder = new TextEncoder();
    const size = () => encoder.encode(JSON.stringify({seq:999999999999,cmd:data,title:''})).length;
    while (size()>511 && data.name) data.name=Array.from(data.name).slice(0,-1).join('');
    while (size()>511 && data.country) data.country=Array.from(data.country).slice(0,-1).join('');
    return data;
  }

  function selectOutput(output) {
    ui.output = output;
    toggle('output-adv',output==='adv');
    toggle('output-browser',output==='browser');
    renderDevice();
  }

  function soundGraph() {
    const AudioContext = window.AudioContext || window.webkitAudioContext;
    if (!AudioContext || fft) return;
    audioContext = new AudioContext();
    audioSource = audioContext.createMediaElementSource(audio);
    fft = audioContext.createAnalyser();
    fft.fftSize = 512;
    fft.smoothingTimeConstant = .72;
    audioSource.connect(fft);
    fft.connect(audioContext.destination);
    spectrumData = new Uint8Array(fft.frequencyBinCount);
  }

  function stopPreview() {
    previewAttempt++;
    ui.preview = null;
    audio.pause();
    audio.removeAttribute('src');
    audio.load();
    renderDevice();
  }

  async function playPreview(station) {
    if (!station.urls.length) throw new Error('This station has no stream URL');
    soundGraph();
    if (audioContext?.state==='suspended') audioContext.resume().catch(() => {});
    const attempt = ++previewAttempt;
    ui.preview = station;
    selectOutput('browser');
    if (portrait.matches) $('twin').open=true;
    audio.volume = ui.browserVolume;
    audio.muted = ui.browserMuted;
    for (const url of station.urls) {
      if (attempt!==previewAttempt) return;
      audio.src = '/relay?preview=1&url='+encodeURIComponent(url);
      try {
        await audio.play();
        if (attempt===previewAttempt) renderDevice();
        return;
      } catch (error) {
        if (attempt!==previewAttempt) return;
        if (error.name==='NotAllowedError') {
          stopPreview();
          throw new Error('Browser blocked audio. Press play to retry.');
        }
      }
    }
    stopPreview();
    throw new Error('The browser could not open this stream');
  }

  async function sendToADV(station,{handoff=false,slot}={}) {
    if (!station?.urls.length) throw new Error('Choose a station first');
    if (slot) await command({cmd:'preset',value:slot});
    else await command(payloadFor('tune',station));
    if (handoff || ui.output==='adv') {
      if (ui.preview) stopPreview();
      selectOutput('adv');
    }
    ui.selected=station;
    report(`Sent to ADV · ${station.name}`);
  }

  async function playStation(station,output=ui.output) {
    ui.selected = station;
    if (station.point && !ui.following) globe.go(station.lon,station.lat);
    if (output==='browser') await playPreview(station);
    else await sendToADV(station,{slot:station.slot});
  }

  function stationCard(station,{focus=false,clear=false,label=station.name}={}) {
    const card = element('article',null,'station');
    const name = button(label || 'Unnamed station',() => playStation(station),'Play on selected output');
    name.className='station-main';
    name.disabled=!station.urls.length;
    card.append(name,element('small',[station.city,station.country,station.genre,
      station.bitrate ? station.bitrate+' kbps' : ''].filter(Boolean).join(' · ')));
    const controls = element('div',null,'mini-actions');
    controls.append(
      button('Preview',() => playStation(station,'browser')),
      button('Send to ADV',() => sendToADV(station)),
      button('+ Slot',() => chooseSlot(station),'Save to a memory slot'),
    );
    if (!station.urls.length) [...controls.children].forEach(node => { node.disabled=true; });
    if (focus) controls.append(button('Focus ADV',() => command({
      cmd:'focus',lon:station.lon,lat:station.lat,zoom:Math.round(globe.camera.level),
    })));
    if (clear) controls.append(button('×',() => clearSlot(station.slot),'Clear this memory slot'));
    card.append(controls);
    return card;
  }

  function list(id,nodes,empty) {
    $(id).replaceChildren(...(nodes.length ? nodes : [element('p',empty,'empty')]));
  }

  function beginManualOrbit() {
    ui.manual=true;
    clearTimeout(followTimer);
    closeBeacon();
    renderFollow();
  }

  function endManualOrbit() {
    clearTimeout(followTimer);
    followTimer=setTimeout(() => {
      ui.manual=false;
      syncCamera();
      renderFollow();
    },1100);
  }

  function syncCamera() {
    const {lon,lat,zoom} = ui.device;
    if (ui.following && !ui.manual && ui.online && [lon,lat,zoom].every(Number.isFinite)) {
      if (globe.target.lon!==wrap(lon) || globe.target.lat!==lat || globe.target.level!==zoom) globe.go(lon,lat,zoom);
    }
  }

  function renderFollow() {
    toggle('follow',ui.following);
    $('follow').lastChild.textContent=ui.following && ui.manual ? ' Follow paused' : ' Follow ADV';
  }

  function updateOrbit(camera) {
    const {lon,lat,level} = camera;
    const signed = (value,positive,negative) => Math.abs(value).toFixed(1)+'°'+(value>=0 ? positive : negative);
    $('coordinates').textContent = `${signed(lat,'N','S')}  ${signed(lon,'E','W')}`;
    $('zoom-label').textContent = mapScale(level).toFixed(1)+'×';
    $('zoom-out').disabled=level<.005;
    $('zoom-in').disabled=level>6.995;
    const key = [lon.toFixed(2),lat.toFixed(2),Math.round(level)].join('/');
    if (key===positionKey) return;
    positionKey=key;
    pageOffset=0;
    clearTimeout(positionTimer);
    positionRequest?.abort();
    positionTimer=setTimeout(action(requestBeacons),180);
  }

  function renderBeaconPage() {
    $('previous-beacons').disabled=pageOffset===0;
    $('next-beacons').disabled=pageOffset+24>=stationTotal;
    $('beacon-page').textContent=stationTotal ? `${pageOffset+1}–${Math.min(stationTotal,pageOffset+24)}` : '—';
  }

  async function requestBeacons() {
    positionRequest?.abort();
    positionRequest=new AbortController();
    const {lon,lat,level}=globe.camera;
    const q=new URLSearchParams({lon:lon.toFixed(3),lat:lat.toFixed(3),zoom:Math.round(level),offset:pageOffset,limit:24});
    const result=await api('/api/device/region?'+q,undefined,positionRequest.signal);
    stationTotal=result.total;
    globe.beacons=result.stations.map(normalize);
    renderBeaconPage();
  }

  async function pageBeacons(delta) {
    const requested = pageOffset+delta*24;
    if (requested<0 || requested>=stationTotal) return;
    pageOffset=requested;
    closeBeacon();
    await requestBeacons();
  }

  function placeBeacon({x,y}) {
    const {offsetWidth:w,offsetHeight:h}=beaconCard;
    beaconCard.style.left=clamp(x+14,8,globe.width-w-8)+'px';
    beaconCard.style.top=clamp(y+12,portrait.matches ? 117 : 81,globe.height-h-8)+'px';
  }

  const clock = (date,timeZone='UTC') => new Intl.DateTimeFormat(navigator.language,{
    hour:'2-digit',minute:'2-digit',hourCycle:'h23',timeZone,
  }).format(date);

  function beaconTime(station) {
    const light=phase(dot(station.point,globe.sun));
    const now=Date.now();
    if (station.timezone) {
      try { return `${clock(now,station.timezone)} LOCAL · ${light.toUpperCase()}`; }
      catch (error) { if (!(error instanceof RangeError)) throw error; }
    }
    return `${clock(now+station.lon*240000)} SOLAR · ${light.toUpperCase()}`;
  }

  async function showBeacon(hit) {
    const station=hit.station;
    $('beacon-time').textContent=beaconTime(station);
    $('beacon-station').replaceChildren(stationCard(station,{focus:true}));
    beaconCard.hidden=false;
    placeBeacon(hit);
    if (!station.id || station.detailsLoaded) return;
    const data=await api('/api/remote/stations?'+new URLSearchParams({id:station.id}));
    const full=data.stations[0];
    station.detailsLoaded=true;
    if (!full) return;
    Object.assign(station,normalize(full),{count:station.count});
    if (!$('beacon-card').hidden && (hover===station || pinned===station)) {
      $('beacon-time').textContent=beaconTime(station);
      $('beacon-station').replaceChildren(stationCard(station,{focus:true}));
    }
  }

  function hoverBeacon(hit) {
    if (pinned || hit?.station===hover) return;
    clearTimeout(hoverTimer);
    if (!hit) {
      hoverTimer=setTimeout(closeBeacon,310);
      return;
    }
    hover=hit.station;
    action(showBeacon)(hit);
  }

  function selectBeacon(hit) {
    if (!hit || pinned===hit.station) { closeBeacon(); return; }
    clearTimeout(hoverTimer);
    pinned=hit.station;
    action(showBeacon)(hit);
  }

  function closeBeacon() {
    clearTimeout(hoverTimer);
    pinned=null;
    hover=null;
    beaconCard.hidden=true;
  }

  function chosenStation() {
    if (ui.output==='browser') return ui.preview || ui.selected;
    if (ui.device.playing && ui.device.url) {
      if (ui.selected?.urls.includes(ui.device.url)) return ui.selected;
      return normalize({...ui.now.location,name:ui.device.station,url:ui.device.url});
    }
    return ui.selected;
  }

  function chooseSlot(station=chosenStation()) {
    if (!station?.urls.length) throw new Error('Choose a station first');
    slotSource=station;
    $('slot-title').textContent=`Save ${station.name} to memory`;
    $('slot-choices').replaceChildren(...Array.from({length:9},(_,index) => button(
      index+1,async () => { await saveSlot(index+1,slotSource); $('slot-dialog').close(); },
      ui.slots[index]?.occupied ? `Replace ${ui.slots[index].name}` : `Save in slot ${index+1}`,
    )));
    $('slot-dialog').showModal();
  }

  async function saveSlot(slot,station=chosenStation()) {
    if (!station?.urls.length) throw new Error('Choose a station first');
    await command(payloadFor('save_preset',station,slot));
    renderPresets((await api('/api/device/presets')).slots);
    report(`Saved ${station.name} in slot ${slot}`);
  }

  async function clearSlot(slot) {
    await command({cmd:'clear_preset',slot});
    renderPresets((await api('/api/device/presets')).slots);
    report(`Cleared slot ${slot}`);
  }

  function useSlot(slot,shift=false) {
    const entry=ui.slots[slot-1];
    if (shift || !entry?.occupied) return saveSlot(slot);
    return playStation(normalize(entry));
  }

  function renderPresets(slots) {
    if (!slots || JSON.stringify(ui.slots)===JSON.stringify(slots)) return;
    ui.slots=slots;
    const memory=[], rows=[];
    for (const entry of slots) {
      const slot=entry.slot;
      const key=button(slot,event => useSlot(slot,event.shiftKey),
        entry.occupied ? `${entry.name} · Shift-click to replace · Right-click to clear` : 'Save the current station');
      key.setAttribute('aria-label',`Slot ${slot}, ${entry.occupied ? entry.name : 'empty'}`);
      key.classList.toggle('occupied',entry.occupied);
      key.oncontextmenu=action(event => { event.preventDefault(); if (entry.occupied) return clearSlot(slot); });
      memory.push(key);
      if (entry.occupied) {
        const row=stationCard(normalize(entry),{clear:true,label:`${slot} · ${entry.name}`});
        rows.push(row);
      } else {
        const row=element('article',null,'station');
        row.append(button(`${slot} · Empty · + Save current`,() => saveSlot(slot)));
        rows.push(row);
      }
    }
    $('memory').replaceChildren(...memory);
    $('preset-results').replaceChildren(...rows);
  }

  async function requestSearch() {
    searchRequest?.abort();
    searchRequest=new AbortController();
    const query=new URLSearchParams({q:$('search').value,offset:searchOffset});
    const result=await api('/api/remote/search?'+query,undefined,searchRequest.signal);
    searchTotal=result.total;
    $('search-count').textContent=`${searchTotal.toLocaleString()} stations`;
    $('search-prev').disabled=searchOffset===0;
    $('search-next').disabled=searchOffset+24>=searchTotal;
    list('search-results',result.stations.map(station => stationCard(normalize(station))),'No matching stations');
  }

  async function requestBanks() {
    if (!banks) {
      banks=await api('/api/banks');
      $('banks').replaceChildren(...banks.map((bank,index) => new Option(bank.name,index)));
    }
    const bank=banks[Number($('banks').value)];
    if (!bank) return;
    list('bank-results',bank.stations.map(station =>
      stationCard(normalize({...station,name:station.label || station.name}))),'No streams in this bank');
  }

  async function copyText(text) {
    if (navigator.clipboard && window.isSecureContext) await navigator.clipboard.writeText(text);
    else {
      const input=element('textarea');
      input.value=text;
      input.style.position='fixed';
      input.style.opacity='0';
      document.body.append(input);
      input.select();
      const copied=document.execCommand('copy');
      input.remove();
      if (!copied) throw new Error('Clipboard unavailable');
    }
    report('Track copied');
  }

  function renderHistory(items) {
    lastHistoryCheck=Date.now();
    ui.tracks=items;
    $('history-count').textContent=`${items.length}/100 recent tracks`;
    $('clear-history').disabled=!items.length;
    if ($('directory-history').hidden) return;
    list('history-results',items.map(({title,station,ts}) => {
      const row=element('article',null,'station');
      const controls=element('div',null,'mini-actions');
      controls.append(button('Copy',() => copyText(title)));
      row.append(element('strong',title,'station-main'),
        element('small',`${station} · ${new Date(ts*1000).toLocaleString()}`),controls);
      return row;
    }),'No tracks logged yet');
  }

  async function requestHistory() {
    renderHistory((await api('/api/history')).items);
  }

  function renderHealth(health) {
    ui.relay=health;
    if ($('directory-relay').hidden) return;
    const {catalogCount,catalogUpdatedAt,activeRelays,bufferedBytes,bufferCapacity,reconnects,
      transcodeKbps,refreshHours}=health;
    const fields = [
      ['Stations',catalogCount?.toLocaleString() ?? '—'],
      ['Catalog updated',catalogUpdatedAt ? new Date(typeof catalogUpdatedAt==='number'
        ? catalogUpdatedAt*1000 : catalogUpdatedAt).toLocaleString() : '—'],
      ['Active streams',activeRelays ?? '—'],
      ['Relay buffer',bufferCapacity ? `${clamp(Math.round(bufferedBytes/bufferCapacity*100),0,100)}% · ${Math.round(bufferedBytes/1024)} KiB` : 'Idle'],
      ['Reconnects',reconnects ?? '—'],
      ['Audio',transcodeKbps ? transcodeKbps+' kbps MP3' : 'Passthrough'],
      ['Scheduled refresh',refreshHours ? 'Every '+refreshHours+' h' : 'Off'],
    ];
    $('relay-health').replaceChildren(...fields.flatMap(([name,value]) => [element('dt',name),element('dd',value)]));
  }

  function applyTheme(theme) {
    if (theme==null) return;
    const aliases = {classic:0,'night orbit':1,night:1,te:2,'te mono':2,phosphor:3};
    const index = aliases[String(theme).toLowerCase()] ?? Number(theme);
    if (!Number.isInteger(index) || index<0 || index>3 || root.dataset.theme===String(index)) return;
    root.dataset.theme=index;
    for (const key of document.querySelectorAll('[data-theme-key]')) {
      key.setAttribute('aria-pressed',String(Number(key.dataset.themeKey)===index));
    }
    globe.setPalette();
  }

  function renderDevice() {
    const {device,now,preview,online}=ui;
    const browser=ui.output==='browser';
    const play=browser ? !!preview && !audio.paused : online && device.playing;
    const previewMeta = preview?.urls.includes(now.preview?.url) ? now.preview : null;
    const title = browser ? previewMeta?.title : (online && device.playing ? now.title : '');
    const station = browser ? preview?.name : (online && device.playing ? device.station || now.station : '');
    $('station-name').textContent=station || (ui.selected ? ui.selected.name : 'Awaiting signal');
    const track=$('track');
    if (track.textContent!==(title || '—')) track.textContent=title || '—';
    const overflow=track.scrollWidth-track.parentElement.clientWidth;
    track.classList.toggle('scrolling',overflow>0);
    track.style.setProperty('--scroll',-overflow+'px');
    const status=$('online');
    status.className=online ? 'online' : 'offline';
    status.lastChild.textContent=online ? ' ONLINE' : ' OFFLINE';
    const health=browser ? previewMeta?.relay : online && device.playing ? now.relay : null;
    const ratio=health?.capacity ? Math.round(100*health.buffered/health.capacity) : null;
    const pct=browser ? ratio : online ? (device.bufPct ?? (device.capacity
      ? Math.round(100*device.buffered/device.capacity) : ratio)) : null;
    const buffer=Number.isFinite(pct) ? clamp(pct,0,100) : null;
    $('buffer').value=buffer ?? 0;
    $('buffer-label').textContent='BUFFER · '+(buffer===null ? '—' : buffer+'%');
    $('badge-relay').classList.toggle('lit',health?.state==='streaming');
    $('badge-sd').classList.toggle('lit',online && !!device.sd);
    $('badge-record').classList.toggle('lit',online && !!device.rec);
    $('badge-sleep').classList.toggle('lit',online && !!device.sleepMin);
    const bars=online && Number.isFinite(device.rssi) ? [-95,-82,-70,-55].filter(min => device.rssi>=min).length : 0;
    [...$('signal').children].forEach((node,index) => node.classList.toggle('lit',index<bars));
    $('signal').setAttribute('aria-label',online && Number.isFinite(device.rssi) ? `Wi-Fi ${device.rssi} dBm` : 'Wi-Fi signal unavailable');
    $('play').textContent=play ? '■' : '▶';
    $('play').title=play ? 'Stop' : 'Play';
    $('handoff').hidden=!preview;
    const volume=browser ? Math.round(100*ui.browserVolume) : device.vol ?? 50;
    if (document.activeElement!==$('volume')) $('volume').value=volume;
    toggle('mute',browser ? ui.browserMuted : device.muted);
    toggle('record',device.rec);
    const eq=typeof device.eq==='number' ? ['FLAT','VOICE','WARM'][device.eq] : device.eq;
    if (eq && document.activeElement!==$('eq')) $('eq').value=eq;
    if (document.activeElement!==$('sleep')) {
      const mins=device.sleepMin || 0;
      $('sleep').value=mins ? String(clamp(Math.ceil(mins/15)*15,15,60)) : '0';
    }
  }

  function drawSpectrum(now) {
    if (now-lastSpectrum<32 || !$('twin').open) return;
    lastSpectrum=now;
    const preview=ui.output==='browser' && ui.preview && !audio.paused;
    const adv=ui.output==='adv' && ui.online && ui.device.playing;
    const {width,height}=spectrum.canvas;
    spectrum.clearRect(0,0,width,height);
    if (preview && fft) fft.getByteFrequencyData(spectrumData);
    for (let i=0;i<22;i++) {
      const value=preview && fft ? spectrumData[Math.round(2+1.31*i+i*i*.17)]/255
        : adv ? .18+.64*Math.abs(Math.sin(now*.0043+i*1.62)*Math.cos(now*.0018+i*.72)) : 0;
      const barHeight=Math.max(2,Math.round(value*height*.91));
      spectrum.globalAlpha=.26+value*.74;
      spectrum.fillStyle=globe.colors.signal;
      spectrum.fillRect(i*10,height-barHeight,7,barHeight);
    }
    spectrum.globalAlpha=1;
  }

  function advanceClock() {
    $('utc').textContent=clock(Date.now())+' UTC';
    const online=Date.now()/1000-(ui.device.lastSeenAt || 0)<48;
    if (online!==ui.online) {
      ui.online=online;
      if (online) { applyTheme(ui.device.theme); syncCamera(); }
      renderDevice();
    }
  }

  function acceptState(packet) {
    ui.device=packet.device || {};
    ui.now=packet.nowplaying || {};
    advanceClock();
    if (ui.online) { applyTheme(ui.device.theme); syncCamera(); }
    renderDevice();
    renderPresets(packet.presets);
    if (packet.relay) renderHealth(packet.relay);
    if (!$('directory-history').hidden && packet.historyCount!==ui.tracks.length
        && Date.now()-lastHistoryCheck>300) action(requestHistory)();
  }

  function connectEvents() {
    const source=new EventSource('/api/events');
    source.addEventListener('state',event => acceptState(JSON.parse(event.data)));
    source.addEventListener('history',event => renderHistory(JSON.parse(event.data).items));
    source.addEventListener('presets',event => renderPresets(JSON.parse(event.data).slots));
    function feedStatus(live) {
      $('feed-led').classList.toggle('live',live);
      $('feed-status').textContent=live ? 'LIVE FEED' : 'RECONNECTING';
    }
    source.onopen=() => {
      clearInterval(reconnectCheck);
      reconnectCheck=undefined;
      feedStatus(true);
      if (!$('directory-history').hidden) action(requestHistory)();
    };
    source.onerror=() => {
      feedStatus(false);
      if (reconnectCheck) return;
      reconnectCheck=setInterval(action(async () => {
        const [now,stored,relay]=await Promise.all([
          api('/api/nowplaying'),api('/api/device/presets'),api('/api/relay/health'),
        ]);
        acceptState({nowplaying:now,device:{...now.device,lastSeenAt:now.deviceSeenAt},presets:stored.slots,relay});
      }),2500);
    };
  }

  function selectTab(key) {
    for (const node of document.querySelectorAll('[role="tab"]')) {
      const active=node.id==='tab-'+key;
      node.setAttribute('aria-selected',String(active));
      node.tabIndex=active ? 0 : -1;
      $(node.getAttribute('aria-controls')).hidden=!active;
    }
    if (key==='banks') action(requestBanks)();
    if (key==='history') action(requestHistory)();
    if (key==='relay') action(async () => renderHealth(await api('/api/relay/health')))();
  }

  function customStation() {
    const input=$('custom-url');
    if (!input.reportValidity()) return null;
    const url=new URL(input.value.trim());
    if (!['http:','https:'].includes(url.protocol) || url.username || url.password) {
      throw new Error('Enter a public HTTP or HTTPS stream URL');
    }
    return normalize({url:input.value.trim(),name:url.hostname});
  }

  async function randomStation() {
    if (ui.output==='adv') {
      await command({cmd:'random'});
      return;
    }
    const {station}=await api('/api/device/random');
    if (!station) throw new Error('No random station available');
    await playStation(normalize(station),'browser');
  }

  globe=new OrbitalGlobe($('globe'));
  globe.setPalette();
  if (portrait.matches) {
    $('drawer').open=false;
    $('twin').open=false;
  }
  for (const [id,other] of [['drawer','twin'],['twin','drawer']]) {
    $(id).addEventListener('toggle',() => {
      if (portrait.matches && $(id).open) $(other).open=false;
      if (id==='twin' && $(id).open) renderDevice();
    });
  }
  portrait.addEventListener('change',() => {
    $('drawer').open=!portrait.matches;
    $('twin').open=!portrait.matches;
    globe.resize();
  });
  $('follow').onclick=() => {
    ui.following=!ui.following;
    ui.manual=false;
    clearTimeout(followTimer);
    syncCamera();
    renderFollow();
  };
  $('beacon-close').onclick=closeBeacon;
  beaconCard.addEventListener('pointerenter',() => clearTimeout(hoverTimer));
  beaconCard.addEventListener('pointerleave',() => { if (!pinned) hoverTimer=setTimeout(closeBeacon,310); });
  $('zoom-in').onclick=() => { beginManualOrbit(); globe.zoom(1); endManualOrbit(); };
  $('zoom-out').onclick=() => { beginManualOrbit(); globe.zoom(-1); endManualOrbit(); };
  $('home').onclick=() => { beginManualOrbit(); globe.go(home.lon,home.lat,home.level); endManualOrbit(); };
  $('previous-beacons').onclick=action(() => pageBeacons(-1));
  $('next-beacons').onclick=action(() => pageBeacons(1));

  for (const tab of document.querySelectorAll('[role="tab"]')) {
    const key=tab.id.slice(4);
    tab.tabIndex=key==='search' ? 0 : -1;
    tab.onclick=() => selectTab(key);
    tab.addEventListener('keydown',event => {
      const keys=['search','banks','presets','history','relay'];
      const current=keys.indexOf(key);
      const position={ArrowLeft:(current+4)%5,ArrowRight:(current+1)%5,Home:0,End:4}[event.key];
      if (position===undefined) return;
      event.preventDefault();
      selectTab(keys[position]);
      $('tab-'+keys[position]).focus();
    });
  }
  $('search').oninput=() => {
    searchOffset=0;
    searchRequest?.abort();
    clearTimeout(searchTimer);
    searchTimer=setTimeout(action(requestSearch),140);
  };
  $('search-prev').onclick=action(() => { searchOffset=Math.max(0,searchOffset-24); return requestSearch(); });
  $('search-next').onclick=action(() => { if (searchOffset+24<searchTotal) searchOffset+=24; return requestSearch(); });
  $('banks').onchange=action(requestBanks);
  $('clear-history').onclick=action(async () => {
    await api('/api/history/clear',{});
    renderHistory([]);
  });
  $('custom').onsubmit=action(async event => {
    event.preventDefault();
    const station=customStation();
    if (station) await playStation(station);
  });
  $('custom-send').onclick=action(async () => {
    const station=customStation();
    if (station) await sendToADV(station);
  });
  $('refresh-catalog').onclick=action(async () => {
    const result=await api('/api/catalog/refresh',{});
    report(result.started ? 'Catalog refresh started' : 'Catalog refresh is already running');
  });
  $('output-adv').onclick=() => { if (ui.preview) stopPreview(); selectOutput('adv'); };
  $('output-browser').onclick=() => selectOutput('browser');
  $('handoff').onclick=action(() => sendToADV(ui.preview,{handoff:true}));
  $('slot-close').onclick=() => $('slot-dialog').close();
  $('play').onclick=action(async () => {
    if (ui.output==='browser' && ui.preview) stopPreview();
    else if (ui.output==='adv' && ui.device.playing) await command({cmd:'stop'});
    else if (chosenStation()) await playStation(chosenStation());
    else {
      $('drawer').open=true;
      selectTab('search');
      $('search').focus();
    }
  });
  $('random').onclick=action(randomStation);
  $('volume').oninput=() => {
    if (ui.output!=='browser') return;
    ui.browserVolume=Number($('volume').value)/100;
    audio.volume=ui.browserVolume;
  };
  $('volume').onchange=action(() => {
    if (ui.output==='adv') return command({cmd:'volume',value:Number($('volume').value)});
  });
  $('mute').onclick=action(() => {
    if (ui.output==='adv') return command({cmd:'mute',value:!ui.device.muted});
    ui.browserMuted=!ui.browserMuted;
    audio.muted=ui.browserMuted;
    renderDevice();
  });
  $('eq').onchange=action(() => command({cmd:'eq',value:$('eq').value}));
  $('sleep').onchange=action(() => command({cmd:'sleep',value:Number($('sleep').value)}));
  $('record').onclick=action(() => command({cmd:'rec',value:!ui.device.rec}));
  for (const key of document.querySelectorAll('[data-theme-key]')) {
    key.onclick=action(async () => {
      const theme=Number(key.dataset.themeKey);
      await command({cmd:'theme',value:theme});
      applyTheme(theme);
    });
  }
  document.addEventListener('keydown',action(async event => {
    if (event.defaultPrevented || event.repeat || event.altKey || event.ctrlKey || event.metaKey
        || event.target.matches('input,select,textarea,[contenteditable=true]') || $('slot-dialog').open) return;
    const key=event.key.toLowerCase();
    if (key==='escape') closeBeacon();
    if (key==='b') await pageBeacons(1);
    if (key==='v') await pageBeacons(-1);
    if (key==='x') await randomStation();
    const digit=/^(?:Digit|Numpad)([1-9])$/.exec(event.code)?.[1] || (/^[1-9]$/.test(key) ? key : null);
    if (digit) await useSlot(Number(digit),event.shiftKey);
  }));
  for (const name of ['playing','pause','waiting','volumechange']) audio.addEventListener(name,renderDevice);
  connectEvents();
  advanceClock();
  setInterval(advanceClock,1000);
  setInterval(action(async () => {
    if (!$('directory-relay').hidden && $('drawer').open) renderHealth(await api('/api/relay/health'));
  }),3500);
  action(async () => globe.setLand(await api('/api/geo/land')))();
  action(async () => globe.setLights(await api('/api/geo/lights')))();
  action(requestSearch)();
})().catch(error => {
  const notice=document.getElementById('notice');
  notice.textContent=error.message;
  notice.hidden=false;
});
