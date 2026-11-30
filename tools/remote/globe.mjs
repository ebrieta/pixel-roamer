import {clamp, clusters, dot, phase, project, radians, sunPosition, vector, viewBasis, wrap} from './solar.mjs';

const palettes = [
  [[17,47,64],[52,113,99],[7,17,30],[26,48,53],'#ffb454'],
  [[15,37,65],[44,70,103],[5,10,22],[19,26,44],'#f0c274'],
  [[36,40,47],[87,93,102],[9,10,13],[39,43,49],'#ff5a1f'],
  [[11,39,34],[25,99,66],[4,11,9],[14,41,32],'#45e898'],
];
const SIZE = 480, WIDTH = 1024, HEIGHT = 512;
const START = {lon:12, lat:21, zoom:1};

function landMask(land) {
  const canvas = document.createElement('canvas');
  canvas.width = WIDTH;
  canvas.height = HEIGHT;
  const ctx = canvas.getContext('2d', {willReadFrequently:true});
  for (const {geometry} of land.features) {
    const shapes = geometry.type === 'MultiPolygon' ? geometry.coordinates : [geometry.coordinates];
    for (const rings of shapes) {
      ctx.beginPath();
      for (const ring of rings) {
        ring.forEach(([lon,lat],i) => {
          const x = (lon + 180)/360*WIDTH, y = (90 - lat)/180*HEIGHT;
          if (i) ctx.lineTo(x,y);
          else ctx.moveTo(x,y);
        });
        ctx.closePath();
      }
      ctx.fill('evenodd');
    }
  }
  return ctx.getImageData(0,0,WIDTH,HEIGHT).data;
}

export class Globe {
  constructor(canvas, onCluster, onView) {
    this.canvas = canvas;
    canvas.width = canvas.height = SIZE;
    this.ctx = canvas.getContext('2d');
    this.surface = this.ctx.createImageData(SIZE,SIZE);
    this.view = {...START};
    this.points = [];
    this.theme = 0;
    this.pointers = new Map();
    this.onCluster = onCluster;
    this.onView = onView;
    this.attach();
    new ResizeObserver(() => this.invalidate()).observe(canvas);
    this.invalidate();
    this.solarTimer = setInterval(() => this.invalidate(),15000);
  }

  load(land, points) {
    this.land = landMask(land);
    this.points = points.map(([id,lon,lat]) => ({id, point:vector(lon,lat)}));
    this.invalidate();
  }

  invalidate() {
    if (this.pending) return;
    this.pending = requestAnimationFrame(() => {
      this.pending = 0;
      this.draw();
    });
  }

  setTheme(theme) {
    this.theme = Number(theme);
    this.invalidate();
  }

  focus(station) {
    this.selected = Number.isFinite(station?.lon) ? vector(station.lon,station.lat) : null;
    if (this.selected) Object.assign(this.view,{lon:station.lon,lat:station.lat});
    this.invalidate();
  }

  zoom(factor) {
    this.view.zoom = clamp(this.view.zoom*factor,.81,5.5);
    this.invalidate();
  }

  reset() {
    this.view = {...START};
    this.invalidate();
  }

  pan(x,y) {
    this.view.lon = wrap(this.view.lon+x);
    this.view.lat = clamp(this.view.lat+y,-89,89);
    this.invalidate();
  }

  attach() {
    const canvas = this.canvas;
    let distance = 0, moved = false;
    const gap = () => {
      const [a,b] = this.pointers.values();
      return b ? Math.hypot(a.x-b.x,a.y-b.y) : 0;
    };
    canvas.addEventListener('pointerdown', event => {
      if (event.button !== 0) return;
      if (!this.pointers.size) moved = false;
      this.pointers.set(event.pointerId,{x:event.clientX,y:event.clientY});
      distance = gap();
      if (distance) moved = true;
      canvas.setPointerCapture(event.pointerId);
    });
    canvas.addEventListener('pointermove', event => {
      const before = this.pointers.get(event.pointerId);
      if (!before) return;
      const dx = event.clientX-before.x, dy = event.clientY-before.y;
      if (!moved && Math.hypot(dx,dy)<3) return;
      moved = true;
      this.pointers.set(event.pointerId,{x:event.clientX,y:event.clientY});
      const after = gap();
      if (distance && after) this.zoom(after/distance);
      else {
        const speed = 145/(canvas.clientWidth*this.view.zoom);
        this.pan(-dx*speed,dy*speed);
      }
      distance = after;
    });
    canvas.addEventListener('pointerup', event => {
      if (!moved && this.pointers.has(event.pointerId)) this.pick(event);
      this.pointers.delete(event.pointerId);
      distance = gap();
    });
    for (const type of ['pointercancel','lostpointercapture']) canvas.addEventListener(type,event => {
      this.pointers.delete(event.pointerId);
      distance = gap();
    });
    canvas.addEventListener('wheel', event => {
      event.preventDefault();
      this.zoom(Math.exp(-clamp(event.deltaY,-250,250)*.0014));
    },{passive:false});
    canvas.addEventListener('keydown',event => {
      const step = 12/this.view.zoom;
      const actions = {ArrowLeft:()=>this.pan(-step,0),ArrowRight:()=>this.pan(step,0),
        ArrowUp:()=>this.pan(0,step),ArrowDown:()=>this.pan(0,-step),
        '+':()=>this.zoom(1.28),'=':()=>this.zoom(1.28),'-':()=>this.zoom(1/1.28)};
      if (Object.hasOwn(actions,event.key)) {
        event.preventDefault();
        actions[event.key]();
      }
    });
  }

  pick(event) {
    const rect = this.canvas.getBoundingClientRect();
    const x = (event.clientX-rect.left)*SIZE/rect.width, y = (event.clientY-rect.top)*SIZE/rect.height;
    let best, distance = Math.max(12, 8*SIZE/rect.width);
    for (const group of this.groups || []) {
      const d = Math.hypot(group.x-x,group.y-y);
      if (d<distance) { best = group; distance = d; }
    }
    if (best) this.onCluster(best.ids);
  }

  draw() {
    const {lon,lat,zoom} = this.view, radius = SIZE*.443*zoom, center = SIZE/2;
    const basis = viewBasis(lon,lat), now = Date.now();
    const sun = vector(...sunPosition(now/1000)), localSun = project(sun,basis);
    this.onView(this.view,phase(dot(sun,basis[2])),now);
    const [ocean,ground,darkOcean,darkGround,accent] = palettes[this.theme];
    const pixels = this.surface.data;
    const [right,up,front] = basis;
    for (let row=0; row<SIZE; row++) {
      const y = (center-row-.5)/radius;
      for (let col=0; col<SIZE; col++) {
        const x = (col+.5-center)/radius, square = x*x+y*y, i = (row*SIZE+col)*4;
        if (square>=1) {pixels[i+3]=0;continue;}
        const z = Math.sqrt(1-square);
        const wx = right[0]*x+up[0]*y+front[0]*z;
        const wy = up[1]*y+front[1]*z;
        const wz = right[2]*x+up[2]*y+front[2]*z;
        const longitude = Math.atan2(wx,wz)/radians, latitude = Math.asin(clamp(wy,-1,1))/radians;
        const tx = Math.floor((longitude+180)*WIDTH/360)%WIDTH;
        const ty = Math.min(HEIGHT-1,Math.floor((90-latitude)*HEIGHT/180));
        const land = (this.land?.[(ty*WIDTH+tx)*4+3] || 0)/255;
        const daylight = x*localSun[0]+y*localSun[1]+z*localSun[2];
        const light = clamp((daylight+.10)/.18,0,1);
        const shade = (.74+.26*z)*(.86+.14*clamp(daylight,0,1));
        const edge = Math.max(0,1-Math.abs(daylight)/.027)*7 + (1-z)**5*22;
        const grid = Math.abs(wrap(longitude*12))/12 < .19/zoom ||
          Math.abs(wrap(latitude*12))/12 < .19/zoom ? 10 : 0;
        for (let channel=0; channel<3; channel++) {
          const day = ocean[channel]*(1-land)+ground[channel]*land;
          const night = darkOcean[channel]*(1-land)+darkGround[channel]*land;
          pixels[i+channel] = (night+(day-night)*light)*shade+edge+grid;
        }
        pixels[i+3] = clamp((1-Math.sqrt(square))*radius,0,1)*255;
      }
    }
    const ctx = this.ctx;
    ctx.putImageData(this.surface,0,0);
    ctx.strokeStyle = accent;
    ctx.globalAlpha = .46;
    ctx.beginPath();
    ctx.arc(center,center,radius,0,2*Math.PI);
    ctx.stroke();
    ctx.globalAlpha = 1;

    const cell = clamp(19*SIZE/this.canvas.clientWidth,18,40);
    this.groups = clusters(this.points,basis,radius,SIZE,cell);
    ctx.fillStyle = accent;
    for (const {x,y,ids} of this.groups) {
      const r = Math.min(6,1.55+Math.log2(ids.length)*.63);
      ctx.globalAlpha = .15;
      ctx.beginPath(); ctx.arc(x,y,r+3,0,2*Math.PI); ctx.fill();
      ctx.globalAlpha = .85;
      ctx.beginPath(); ctx.arc(x,y,r,0,2*Math.PI); ctx.fill();
    }
    ctx.globalAlpha = 1;
    if (this.selected) {
      const [x,y,z] = project(this.selected,basis);
      if (z>0) {
        ctx.lineWidth = 2;
        ctx.beginPath(); ctx.arc(center+x*radius,center-y*radius,10,0,2*Math.PI); ctx.stroke();
        ctx.lineWidth = 1;
      }
    }
  }
}
