'use strict';

(async function loadRemote() {
  const {radians, wrap, clamp, dot, vector, sunPosition, viewBasis, phase} =
    await import('/remote/solar.mjs');
  const $ = id => document.getElementById(id);
  const root = document.documentElement;
  const audio = $('audio');
  const portrait = matchMedia('(max-width:800px)');
  const reducedMotion = matchMedia('(prefers-reduced-motion:reduce)');
  const lightLevels = 2048;
  const home = {lon:18, lat:29, level:0};
  const zoomScales = [1, 1.10, 1.31, 2.02, 3.60, 7.13, 12, 16];
  const maxLevel = zoomScales.length-1;
  const starZoom = 2.6, viewportZoom = 2.8, tuningZoom = 3.5;
  const GOLDEN_ANGLE = 2.39996323;
  const stationColors = ['#ffdfa8','#9ad8ff','#9ef0d6','#ffb28e','#d6c8ff','#b8d8f8'];
  const genreLabels = ['综合','电子','爵士','摇滚','古典','新闻'];
  const shortCountry = name => ({
    'The United Kingdom Of Great Britain And Northern Ireland':'United Kingdom',
    'The United States Of America':'United States',
    'The Russian Federation':'Russia',
    'The Netherlands':'Netherlands',
    'Taiwan, Republic Of China':'Taiwan',
    'Republic Of Korea':'South Korea',
    'The United Arab Emirates':'UAE',
  })[name] || name;
  const mapScale = level => {
    if (level<0) return 1.32**level;
    const low = Math.floor(level);
    const high = Math.min(maxLevel, low + 1);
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

  function clipText(ctx,text,maxW) {
    if (!text || ctx.measureText(text).width<=maxW) return text || '';
    let lo=0, hi=text.length;
    while (lo<hi) {
      const mid=(lo+hi+1)>>1;
      if (ctx.measureText(text.slice(0,mid)+'…').width<=maxW) lo=mid;
      else hi=mid-1;
    }
    return text.slice(0,Math.max(1,lo))+'…';
  }

  function sameBeacon(a,b) {
    return a===b || Boolean(a?.id && a.id===b?.id);
  }

  function smoothstep(low,high,value) {
    const t = clamp((value-low)/(high-low),0,1);
    return t*t*(3-2*t);
  }

  function glowSprite(size,stops) {
    const canvas = document.createElement('canvas');
    canvas.width = canvas.height = size;
    const ctx = canvas.getContext('2d');
    const center = size/2;
    const gradient = ctx.createRadialGradient(center,center,0,center,center,center);
    for (const [offset,color] of stops) gradient.addColorStop(offset,color);
    ctx.fillStyle = gradient;
    ctx.fillRect(0,0,size,size);
    return canvas;
  }

  function stationSeed(id) {
    let seed=2166136261;
    for (let i=0;i<id.length;i++) seed=Math.imul(seed^id.charCodeAt(i),16777619);
    return seed>>>0;
  }

  function stationCatalog(points) {
    points=points.filter(([,lon,lat]) => Number.isFinite(lon) && Number.isFinite(lat))
      .sort(([a],[b]) => a<b ? -1 : Number(a>b));
    const count=points.length;
    const lon=new Float32Array(count), lat=new Float32Array(count);
    const bucket=new Uint8Array(count), seed=new Uint32Array(count);
    const id=new Array(count), index=new Map(), cellTotals=new Map(), cellRanks=new Map();
    const cellKeys=new Int32Array(count);
    const position=new Float32Array(count*3), offset=new Float32Array(count*3);
    for (let i=0;i<count;i++) {
      const [,lo,la]=points[i];
      const cell=Math.floor((wrap(lo)+180)/.28)+1286*Math.floor((la+90)/.28);
      cellKeys[i]=cell;
      cellTotals.set(cell,(cellTotals.get(cell) || 0)+1);
    }
    for (let i=0;i<count;i++) {
      const [uid,lo,la,genre]=points[i];
      id[i]=uid;
      index.set(uid,i);
      lon[i]=lo;
      lat[i]=la;
      bucket[i]=stationColors[genre] ? genre : 0;
      seed[i]=stationSeed(uid);
      const cell=cellKeys[i];
      const total=cellTotals.get(cell) || 1;
      const rank=cellRanks.get(cell) || 0;
      cellRanks.set(cell,rank+1);
      // Stratified 2D Gaussian cloud: smoothly fills small cities (Shanghai ~25 stations)
      // and dense metros (London ~800 stations) with zero hard outer ring boundary.
      const base=vector(lo,la);
      position.set(base,3*i);
      if (total>1 && rank>0) {
        const sigma=.24+.13*Math.log2(Math.min(total,512));
        const u=clamp(((rank-.35)/Math.max(1,total-1))*.90+((seed[i]&1023)/1024)*.08,.015,.965);
        const spread=sigma*Math.sqrt(-2*Math.log(1-u))*.62;
        const angle=rank*GOLDEN_ANGLE+(((seed[i]>>>16)&1023)/1024)*.95;
        const [east,north]=viewBasis(lo,la);
        const dx=spread*radians*Math.cos(angle);
        const dy=spread*radians*Math.sin(angle);
        offset.set([
          east[0]*dx+north[0]*dy,
          east[1]*dx+north[1]*dy,
          east[2]*dx+north[2]*dy,
        ],3*i);
      }
    }
    return {id,lon,lat,bucket,seed,index,position,offset};
  }

  // Broad land tones are mapped to the globe so they stay in place as it rotates.
  const landTones = [
    [-42,74,17,'#c7eaff38'], [10,81,18,'#c7eaff26'],
    [12,24,24,'#c6a8743b'], [47,26,16,'#c6a8742b'], [132,-23,21,'#c6a87430'],
    [-116,42,17,'#a9b59824'], [-70,-24,12,'#a9b5982b'], [83,31,16,'#c2c7ac32'],
    [-63,-7,21,'#0d26233a'], [24,-3,15,'#0d262335'],
  ].map(([lon,lat,size,color]) => ({point:vector(lon,lat),size:size*radians,color}));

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

  const modes = ['orbital','radar','hybrid'];
  const workspace = document.querySelector('.workspace');
  const seededRandom = initial => {
    let seed = initial;
    return () => ((seed = (Math.imul(1664525,seed)+1013904223)>>>0)/4294967296);
  };

  function landAtlas(land) {
    const atlas = document.createElement('canvas');
    atlas.width = 2048;
    atlas.height = 1024;
    const ctx = atlas.getContext('2d');
    let landmass=0;
    for (const {geometry} of land.features) {
      const shapes = geometry.type==='MultiPolygon' ? geometry.coordinates : [geometry.coordinates];
      for (const shape of shapes) {
        landmass++;
        ctx.fillStyle=`rgb(${landmass & 255},${landmass >> 8},0)`;
        ctx.beginPath();
        for (const ring of shape) {
          ring.forEach(([lon,lat],i) => {
            const x = (lon+180)/360*atlas.width;
            const y = (90-lat)/180*atlas.height;
            if (i===0) ctx.moveTo(x,y);
            else ctx.lineTo(x,y);
          });
          ctx.closePath();
        }
        ctx.fill('evenodd');
      }
    }

    const {data} = ctx.getImageData(0,0,atlas.width,atlas.height);
    const radarDots = [];
    const pitch=1.45;
    for (let row=0;row*pitch<=172;row++) {
      const lat=-86+row*pitch;
      // Compress the longitude rows toward the poles while retaining the staggered pattern.
      const count=Math.round(360*Math.cos(lat*radians)**.28/pitch);
      const y=Math.floor((90-lat)/180*atlas.height);
      for (let i=0;i<count;i++) {
        const u=(i+(row%2 ? .75 : .25))/count;
        const x=Math.floor(u*atlas.width);
        if (data[4*(y*atlas.width+x)+3]>150) radarDots.push(vector(u*360-180,lat));
      }
    }
    const landAt=(lon,lat) => {
      const x=Math.floor((wrap(lon)+180)/360*atlas.width);
      const y=clamp(Math.floor((90-lat)/180*atlas.height),0,atlas.height-1);
      const i=4*(y*atlas.width+x);
      return data[i+3]>150 ? data[i]+256*data[i+1] : 0;
    };
    return {radarDots,landAt};
  }

  function cloudAtlas() {
    const canvas = document.createElement('canvas');
    canvas.width=512;
    canvas.height=256;
    const ctx=canvas.getContext('2d');
    const pixels=ctx.createImageData(canvas.width,canvas.height);
    const random=seededRandom(56527);
    const layers=[8,16,32,64,128].map(width => ({
      width,height:width/2,values:Float32Array.from({length:width*width/2},random),
    }));
    for (let y=0,i=0;y<canvas.height;y++) {
      for (let x=0;x<canvas.width;x++,i+=4) {
        let noise=0, weight=.49;
        for (const {width,height,values} of layers) {
          const u=x/canvas.width*width, v=y/canvas.height*(height-1);
          const a=Math.floor(u), b=Math.floor(v), next=(a+1)%width;
          const s=smoothstep(0,1,u-a), t=smoothstep(0,1,v-b);
          const top=values[b*width+a]*(1-s)+values[b*width+next]*s;
          const bottom=values[(b+1)*width+a]*(1-s)+values[(b+1)*width+next]*s;
          noise+=(top*(1-t)+bottom*t)*weight;
          weight*=.55;
        }
        const density=smoothstep(.42,.71,noise)*smoothstep(0,.12,Math.min(y,canvas.height-y)/canvas.height);
        pixels.data[i]=pixels.data[i+1]=pixels.data[i+2]=Math.round(255*density);
        pixels.data[i+3]=255;
      }
    }
    ctx.putImageData(pixels,0,0);
    return canvas;
  }

  // The orthographic ray shares the overlay's screen origin, scale and geographic basis.
  const earthFragment = `
    precision highp float;
    uniform vec2 center, pixelScale;
    uniform float radius, zoom, cloudShift, hasLiveClouds;
    uniform vec2 nightStep;
    uniform vec3 east, north, forward, sun;
    uniform sampler2D dayMap, nightMap, clouds, specMap, liveClouds;
    const float pi = 3.14159265359;

    float cityIntensity(vec2 uv) {
      vec3 sampleColor = texture2D(nightMap,uv).rgb;
      return max(max(sampleColor.r,sampleColor.g),sampleColor.b*0.7);
    }

    float cloudDensity(vec2 uv) {
      float polarFade = smoothstep(0.0,0.05,min(uv.y,1.0-uv.y));
      vec4 baseSample = texture2D(clouds,uv);
      float nasa = smoothstep(0.06,0.88,baseSample.r*baseSample.a)*polarFade;
      if (hasLiveClouds<0.5) return nasa;
      // Geostationary IR mosaics have clean live weather within ~48 deg of the equator,
      // but turn solid white over cold high-latitude land/poles; feather cleanly into NASA optical clouds.
      float latDist = abs(uv.y-0.5)*2.0;
      float liveZone = (1.0-smoothstep(0.40,0.56,latDist))*hasLiveClouds;
      vec4 liveSample = texture2D(liveClouds,uv);
      float live = smoothstep(0.46,0.94,liveSample.r*liveSample.a);
      return mix(nasa,max(live,nasa*0.28),liveZone*0.78);
    }

    void main() {
      vec2 p=(gl_FragCoord.xy-center)/pixelScale/radius;
      float distanceToCenter=length(p);
      if (distanceToCenter>1.065) discard;
      float aa=0.85/(radius*min(pixelScale.x,pixelScale.y));
      float edge=1.0-smoothstep(1.0-aa,1.0+aa,distanceToCenter);

      float limbSun=dot(p,sun.xy)/max(distanceToCenter,0.001);
      float limbDay=smoothstep(-0.04,0.62,limbSun);
      float altitude=max(0.0,distanceToCenter-1.0);
      float halo=limbDay*(0.40*exp(-altitude*228.0)+0.11*exp(-altitude*32.0))
        *(1.0-smoothstep(1.025,1.065,distanceToCenter));
      vec3 air=mix(vec3(0.16,0.37,0.82),vec3(0.63,0.83,1.0),limbDay);
      if (edge<=0.0) {
        gl_FragColor=vec4(air,halo);
        return;
      }

      // The near intersection of a ray parallel to the view axis with the unit sphere.
      vec2 surface=p/max(1.0,distanceToCenter);
      float depth=sqrt(max(0.0,1.0-dot(surface,surface)));
      vec3 normal=vec3(surface,depth);
      vec3 world=east*surface.x+north*surface.y+forward*depth;
      float longitude=atan(world.x,world.z);
      vec2 uv=vec2(fract(longitude/(2.0*pi)+0.5),
                   0.5-asin(clamp(world.y,-1.0,1.0))/pi);
      float light=dot(normal,sun);
      float dayFactor=smoothstep(-0.14,0.22,light);
      float nightMask=1.0-smoothstep(-0.12,0.14,light);
      float ocean=texture2D(specMap,uv).r;
      vec2 cloudUV=uv+vec2(cloudShift,0.0);
      float raw=cloudDensity(cloudUV);
      float wisps=pow(raw,1.45);
      float core=smoothstep(0.42,0.92,raw);

      float zoomDetail=smoothstep(2.2,9.0,zoom);
      float deepContrast=smoothstep(5.0,13.0,zoom);
      vec3 night=mix(vec3(0.025,0.048,0.115),vec3(0.008,0.018,0.055),ocean);
      night*=1.0-0.25*deepContrast;
      night+=vec3(0.022,0.048,0.105)*pow(raw,1.15)*(1.0-0.53*deepContrast);
      vec3 color=night*(1.0-dayFactor);
      if (dayFactor>0.0) {
        vec3 albedo=pow(texture2D(dayMap,uv).rgb,vec3(1.11))*vec3(0.91,0.96,1.04);
        vec3 localEast=vec3(cos(longitude),0.0,-sin(longitude));
        vec3 localNorth=cross(world,localEast);
        vec3 worldSun=east*sun.x+north*sun.y+forward*sun.z;
        vec2 towardSun=vec2(dot(localEast,worldSun),-dot(localNorth,worldSun));
        // Trace from the surface toward the sun so the shadow lands on the far side of the cloud.
        float shadow=cloudDensity(cloudUV+towardSun*0.0022);
        vec3 day=albedo*(1.0-0.23*shadow)*(0.47+0.53*sqrt(max(light,0.0)));
        float opacity=0.74*wisps+0.16*core;
        vec3 cloudTop=mix(vec3(0.74,0.82,0.92),vec3(0.92,0.95,0.98),core);
        day=mix(day,cloudTop*(0.52+0.48*max(light,0.0)),opacity);
        float glint=pow(max(reflect(-sun,normal).z,0.0),42.0)*ocean;
        day+=vec3(0.22,0.31,0.41)*glint*(1.0-opacity)*smoothstep(0.10,0.52,light);
        color+=day*dayFactor;
      }
      float termBand=smoothstep(-0.10,0.08,light)*(1.0-smoothstep(0.08,0.34,light));
      color+=vec3(1.0,0.78,0.60)*0.24*termBand*wisps;
      if (nightMask>0.0) {
        float baseCity=cityIntensity(uv);
        vec2 d=nightStep;
        float nearby=0.25*(
          cityIntensity(uv+vec2(d.x,0.0))+cityIntensity(uv-vec2(d.x,0.0))+
          cityIntensity(uv+vec2(0.0,d.y))+cityIntensity(uv-vec2(0.0,d.y))
        );
        // Temporally stable 8K mipmapped unsharp contrast (zero sub-pixel aliasing during pan/zoom).
        float sharpened=clamp(baseCity+(baseCity-nearby)*0.58*zoomDetail,0.0,1.0);
        float pinpoint=pow(smoothstep(0.03,0.95,sharpened),1.20);
        vec3 warmAmber=mix(vec3(1.0,0.72,0.30),vec3(0.98,0.78,0.46),deepContrast);
        vec3 gold=mix(warmAmber,vec3(1.0,0.95,0.84),
          smoothstep(0.46,0.94,pinpoint)*(1.0-0.42*deepContrast));
        float aura=pow(smoothstep(0.20,1.0,nearby),2.1)*(0.20-0.08*deepContrast);
        float cityFloor=pinpoint*(1.30-0.44*deepContrast);
        color+=(gold*cityFloor+vec3(1.0,0.64,0.22)*aura)*nightMask*(1.0-0.35*core);
      }
      float twilight=(light+0.10)*8.0;
      color+=vec3(0.017,0.044,0.10)*exp(-twilight*twilight);

      float fresnel=pow(1.0-depth,3.0)*smoothstep(-0.22,0.55,light);
      color+=vec3(0.11,0.28,0.61)*fresnel;
      color=mix(color,vec3(0.72,0.88,1.0),pow(1.0-depth,18.0)*limbDay*0.88);
      // Smoothly dissolve raster Earth into deep nocturnal velvet at high zoom so
      // optical bokeh station stars take center stage with zero stretched-bitmap blur.
      float starfieldDissolve=smoothstep(4.5,11.5,zoom);
      vec3 velvet=mix(vec3(0.022,0.030,0.036),vec3(0.014,0.020,0.026),ocean);
      color=mix(color,velvet,0.86*starfieldDissolve);
      float alpha=mix(halo,1.0,edge);
      gl_FragColor=vec4(mix(air,color,edge/max(alpha,0.001)),alpha);
    }`;

  class EarthSurface {
    constructor(canvas,gl,webgl2,invalidate) {
      this.canvas=canvas;
      this.gl=gl;
      this.webgl2=webgl2;
      this.invalidate=invalidate;
      this.coreImages=[];
      this.initialize();
      canvas.addEventListener('webglcontextlost',event => event.preventDefault());
      canvas.addEventListener('webglcontextrestored',() => {
        this.initialize();
        this.invalidate();
      });
      Promise.all([
        'earth_day.jpg','earth_night.jpg','earth_spec.jpg',
      ].map(name => this.decodeTexture(name))).then(images => {
        this.coreImages=images;
        if (!gl.isContextLost()) this.uploadCoreTextures();
        this.invalidate();
      }).catch(error => report('Earth texture loading failed · '+error.message));
      this.loadClouds();
    }

    async decodeTexture(name) {
      const image=new Image();
      image.src='/remote/textures/'+name;
      await image.decode();
      return image;
    }

    async loadClouds() {
      const base = this.decodeTexture('earth_clouds.jpg').then(image => {
        this.cloudImage = image;
        if (!this.gl.isContextLost()) this.uploadTexture(2,image);
        this.invalidate();
      }).catch(() => {});
      const live = this.decodeTexture('clouds-live.jpg').then(image => {
        this.liveCloudImage = image;
        if (!this.gl.isContextLost()) this.uploadTexture(4,image);
        this.invalidate();
      }).catch(() => {});
      await Promise.all([base,live]);
    }

    initialize() {
      const {gl,webgl2}=this;
      const shader=(type,source) => {
        const compiled=gl.createShader(type);
        gl.shaderSource(compiled,(webgl2 ? '#version 300 es\n' : '')+source);
        gl.compileShader(compiled);
        if (!gl.getShaderParameter(compiled,gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(compiled));
        return compiled;
      };
      const program=gl.createProgram();
      const vertex=shader(gl.VERTEX_SHADER,`
        ${webgl2 ? 'in' : 'attribute'} vec2 point;
        void main() { gl_Position=vec4(point,0.0,1.0); }
      `);
      const fragment=shader(gl.FRAGMENT_SHADER,webgl2
        ? 'out highp vec4 fragmentColor;\n'+earthFragment.replaceAll('texture2D','texture').replaceAll('gl_FragColor','fragmentColor')
        : earthFragment);
      gl.attachShader(program,vertex);
      gl.attachShader(program,fragment);
      gl.linkProgram(program);
      if (!gl.getProgramParameter(program,gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(program));
      gl.deleteShader(vertex);
      gl.deleteShader(fragment);
      gl.useProgram(program);
      gl.bindBuffer(gl.ARRAY_BUFFER,gl.createBuffer());
      gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([-1,-1,3,-1,-1,3]),gl.STATIC_DRAW);
      const point=gl.getAttribLocation(program,'point');
      gl.enableVertexAttribArray(point);
      gl.vertexAttribPointer(point,2,gl.FLOAT,false,0,0);
      this.uniforms=Object.fromEntries(['center','pixelScale','radius','zoom','nightStep','cloudShift','hasLiveClouds','east','north',
        'forward','sun'].map(name => [name,gl.getUniformLocation(program,name)]));
      this.textures=['dayMap','nightMap','clouds','specMap','liveClouds'].map((name,unit) => {
        gl.uniform1i(gl.getUniformLocation(program,name),unit);
        return gl.createTexture();
      });
      this.aniso=gl.getExtension('EXT_texture_filter_anisotropic') ||
        gl.getExtension('WEBKIT_EXT_texture_filter_anisotropic');
      this.maxAniso=this.aniso ? Math.min(8,gl.getParameter(this.aniso.MAX_TEXTURE_MAX_ANISOTROPY_EXT)) : 0;
      gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL,false);
      this.uploadTexture(2,this.cloudImage);
      this.uploadTexture(4,this.liveCloudImage);
      if (this.coreImages.length) this.uploadCoreTextures();
    }

    uploadCoreTextures() {
      const [day,night,spec]=this.coreImages;
      this.uploadTexture(0,day);
      this.uploadTexture(1,night);
      this.uploadTexture(3,spec);
    }

    uploadTexture(unit,image) {
      const {gl,aniso,maxAniso}=this;
      gl.activeTexture(gl.TEXTURE0+unit);
      gl.bindTexture(gl.TEXTURE_2D,this.textures[unit]);
      const maxTexSize=gl.getParameter(gl.MAX_TEXTURE_SIZE);
      let width=image?.naturalWidth || 1, height=image?.naturalHeight || 1;
      if (image && Math.max(width,height)>maxTexSize) {
        const ratio=maxTexSize/Math.max(width,height);
        const scaled=document.createElement('canvas');
        width=scaled.width=Math.max(1,Math.floor(width*ratio));
        height=scaled.height=Math.max(1,Math.floor(height*ratio));
        const ctx=scaled.getContext('2d');
        ctx.imageSmoothingQuality='high';
        ctx.drawImage(image,0,0,width,height);
        image=scaled;
      }
      if (image) {
        gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,image);
      } else {
        gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,1,1,0,gl.RGBA,gl.UNSIGNED_BYTE,new Uint8Array([0,0,0,255]));
      }
      const powerOfTwo=(width & (width-1))===0 && (height & (height-1))===0;
      const mipmaps=this.webgl2 || powerOfTwo;
      if (mipmaps) gl.generateMipmap(gl.TEXTURE_2D);
      gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,mipmaps ? gl.LINEAR_MIPMAP_LINEAR : gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MAG_FILTER,gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_WRAP_S,mipmaps ? gl.REPEAT : gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_WRAP_T,gl.CLAMP_TO_EDGE);
      if (aniso && maxAniso>1) gl.texParameterf(gl.TEXTURE_2D,aniso.TEXTURE_MAX_ANISOTROPY_EXT,maxAniso);
      if (unit===1) gl.uniform2f(this.uniforms.nightStep,.75/width,.75/height);
    }

    draw(view) {
      const {gl,uniforms:u,canvas}=this;
      if (!this.coreImages.length || gl.isContextLost()) return;
      const {cx,cy,radius,width,height,basis,viewSun,cloudShift,scale}=view;
      const sx=canvas.width/width, sy=canvas.height/height;
      gl.viewport(0,0,canvas.width,canvas.height);
      gl.uniform2f(u.center,cx*sx,canvas.height-cy*sy);
      gl.uniform2f(u.pixelScale,sx,sy);
      gl.uniform1f(u.radius,radius);
      gl.uniform1f(u.zoom,scale);
      gl.uniform1f(u.cloudShift,cloudShift);
      gl.uniform1f(u.hasLiveClouds,this.liveCloudImage ? 1.0 : 0.0);
      gl.uniform3fv(u.east,basis[0]);
      gl.uniform3fv(u.north,basis[1]);
      gl.uniform3fv(u.forward,basis[2]);
      gl.uniform3fv(u.sun,viewSun);
      gl.clear(gl.COLOR_BUFFER_BIT);
      gl.drawArrays(gl.TRIANGLES,0,3);
    }
  }

  class OrbitalGlobe {
    constructor(canvas) {
      this.canvas = canvas;
      this.ctx = canvas.getContext('2d');
      this.scene = $('globe-background');
      this.sceneCtx = this.scene.getContext('2d',{alpha:false});
      const surface = $('globe-earth');
      const options={antialias:false,depth:false,premultipliedAlpha:false};
      const gl2=surface.getContext('webgl2',options);
      const gl=gl2 || surface.getContext('webgl',options);
      if (gl) this.earth=new EarthSurface(surface,gl,Boolean(gl2),() => { this.invalidate=true; });
      else {
        surface.hidden=true;
        const clouds=cloudAtlas();
        this.cloudGlow=glowSprite(96,[[0,'#c1d4edb0'],[.38,'#c1d4ed68'],[1,'#c1d4ed00']]);
        const {width,height}=clouds;
        const {data}=clouds.getContext('2d').getImageData(0,0,width,height);
        this.cloudPatches=[];
        for (let y=16;y<height-12;y+=12) {
          for (let x=(y%24)/2;x<width;x+=22) {
            const opacity=data[4*(y*width+x)]/255;
            if (opacity>.13) this.cloudPatches.push({point:vector(x/width*360-180,90-y/height*180),opacity});
          }
        }
      }
      this.lighting = document.createElement('canvas');
      this.lightingCtx = this.lighting.getContext('2d');
      this.camera = {...home};
      this.target = {...home};
      this.velocity = [0,0];
      this.pointers = new Map();
      this.land = [];
      this.lights = [];
      this.visibleLights = [];
      this.radarDots = [];
      this.beacons = [];
      this.viewportStations = [];
      this.viewportTotal = 0;
      this.radioStars = [];
      this.nearby = [];
      // Pure optical Gaussian starlight & depth-of-field bokeh sprites (balanced for additive blending).
      this.stationSprites=stationColors.map(color => glowSprite(64,
        [[0,'#fffdf7d8'],[.10,color+'94'],[.26,color+'36'],[.54,color+'0d'],[1,color+'00']]));
      this.bokehSprites=stationColors.map(color => glowSprite(64,
        [[0,'#fff8eb70'],[.20,color+'46'],[.48,color+'19'],[.78,color+'05'],[1,color+'00']]));
      this.hits = [];
      this.invalidate = true;
      this.mode='orbital';
      this.lastInput=performance.now();
      this.motionTime=0;
      this.pulseTime=0;
      this.cloudShift=0;
      this.audioEnergy=0;
      this.graticule=[];
      for (let lat=-75;lat<=75;lat+=30) {
        this.graticule.push(Array.from({length:121},(_,i) => vector(i*3-180,lat)));
      }
      this.radarGraticule=[-60,-30,30,60].map(lat =>
        Array.from({length:121},(_,i) => vector(i*3-180,lat)));
      for (let lon=-180;lon<180;lon+=30) {
        const meridian=Array.from({length:61},(_,i) => vector(lon,i*3-90));
        this.graticule.push(meridian);
        this.radarGraticule.push(meridian);
      }
      const random=seededRandom(1327);
      this.stars=Array.from({length:540},() => Array.from({length:5},random));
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
      const mobile = portrait.matches;
      const openWidth=width-(mobile ? 30 : width>1140 ? 655 : 475);
      this.layout = {cx:width*.5-(mobile ? 0 : 5),
        cy:mobile ? Math.min(height*.43,height-170) : height*.53,
        radius:Math.max(90,Math.min(height*(mobile ? .31 : .367),openWidth*.51))};
      this.canvas.width = this.scene.width = Math.round(width*ratio);
      this.canvas.height = this.scene.height = Math.round(height*ratio);
      if (this.earth) {
        this.earth.canvas.width=Math.round(width*ratio);
        this.earth.canvas.height=Math.round(height*ratio);
      }
      this.ctx.setTransform(this.canvas.width/width,0,0,this.canvas.height/height,0,0);
      this.sceneCtx.setTransform(this.scene.width/width,0,0,this.scene.height/height,0,0);
      this.setLayout(true);
      if (this.colors) this.drawSpace(this.sceneCtx);
    }

    setLayout(immediate=false) {
      const end=this.zen ? {cx:this.width*.5,cy:this.height*.49,
        radius:Math.min(this.height*.465,this.width*.465)} : this.layout;
      if (immediate || reducedMotion.matches) {
        this.layoutX=end.cx;
        this.layoutY=end.cy;
        this.baseRadius=end.radius;
        this.layoutFlight=null;
      } else {
        this.layoutFlight={start:{cx:this.layoutX,cy:this.layoutY,radius:this.baseRadius},end,elapsed:0};
      }
      this.invalidate=true;
    }

    setLand(land) {
      const {radarDots,landAt}=landAtlas(land);
      this.radarDots=radarDots;
      this.landAt=landAt;
      this.land=ringsFrom(land);
      this.invalidate = true;
    }

    setStations({points}) {
      this.catalog=stationCatalog(points);
      this.invalidate=true;
    }

    get tuning() {
      return !this.zen && this.scale>=tuningZoom;
    }

    resetTuning() {
      this.tuneOrder=null;
      this.explicitLock=null;
      this.lockCandidate=undefined;
      this.settledLabels=null;
      this.snapped=false;
    }

    stationWorldPoint(station) {
      const i=this.catalog?.index.get(station?.id);
      if (i===undefined) return station?.point || null;
      const spread=smoothstep(starZoom,15,this.scale);
      const {position:p,offset:d}=this.catalog;
      const at=3*i;
      const a=p[at]+spread*d[at], b=p[at+1]+spread*d[at+1], c=p[at+2]+spread*d[at+2];
      const len=Math.hypot(a,b,c) || 1;
      return [a/len,b/len,c/len];
    }

    flyToTunedStation(station,duration=360) {
      const wp=this.stationWorldPoint(station);
      const [lon,lat]=wp ? pointAt(wp) : [station.lon,station.lat];
      this.flyTo(lon,lat,this.target.level,{lock:false,tuning:true,duration});
    }

    setLights({points,scale}) {
      this.lights = points.map(([x,y,z,strength],i) => {
        const seed = Math.imul(i+1,0x9e3779b1);
        const hash = Math.imul(seed^(seed>>>16),0x85ebca6b)>>>0;
        return {point:[x/scale,y/scale,z/scale],strength,
          jitterX:(hash & 65535)/65535-.5,jitterY:(hash>>>16)/65535-.5};
      });
      this.invalidate = true;
    }

    setPalette() {
      const style = getComputedStyle(root);
      this.colors = Object.fromEntries(['space','ocean','water','land','coast','rim','light','accent','signal','radar','radar-base','dust']
        .map(name => [name,style.getPropertyValue('--'+name).trim()]));
      const {light,rim,water,accent,signal} = this.colors;
      const rgb = color => color.slice(1).match(/../g).map(hex => parseInt(hex,16));
      if (!this.earth) {
        this.atmosphere = rgb(rim);
        this.solarColors = this.makeSolarColors(rgb(water));
      }
      if (!this.earth) {
        this.cityBloom = glowSprite(24,[[0,light+'76'],[.24,light+'3b'],[.56,light+'1c'],[1,light+'00']]);
        this.cityCore = glowSprite(12,[[0,'#fff9e7'],[.25,light],[.54,light+'aa'],[1,light+'00']]);
      }
      this.beaconGlow = [accent,signal].map(color =>
        glowSprite(24,[[0,color+'8a'],[.29,color+'53'],[.62,color+'18'],[1,color+'00']]));
      this.radarGlow=null;
      this.radarGlyphs=null;
      if (this.width) this.drawSpace(this.sceneCtx);
      this.invalidate = true;
    }

    makeSolarColors([r,g,b]) {
      const colors = new Float32Array((2*lightLevels+1)*5);
      const nightR = r*.24+1, nightG = g*.24+2, nightB = b*.34+4;
      for (let i=0;i<=2*lightLevels;i++) {
        const light = i/lightLevels-1;
        const diffuse = Math.max(0,light);
        const darkness = .65*(1-smoothstep(-.14,.065,light))+.42*(1-diffuse);
        const blue=.21*Math.exp(-(((light+.045)*9)**2));
        const shadow=Math.min(.84,darkness)*(1-blue);
        const offset=i*5;
        colors[offset]=nightR*shadow+50*blue;
        colors[offset+1]=nightG*shadow+84*blue;
        colors[offset+2]=nightB*shadow+228*blue;
        colors[offset+3]=shadow+blue;
        colors[offset+4] = .12+.65*smoothstep(-.24,.62,light);
      }
      return colors;
    }

    pan(x,y) {
      this.camera.lon = this.target.lon = wrap(this.camera.lon+x);
      this.camera.lat = this.target.lat = clamp(this.camera.lat+y,-89.8,89.8);
      this.invalidate = true;
    }

    zoom(amount) {
      this.target.level = clamp(this.target.level+amount,0,maxLevel);
    }

    flyToCity(lon,lat,destLevel=Math.max(3.2,this.target.level)) {
      this.flyTo(lon,lat,destLevel,{city:true});
    }

    flyTo(lon,lat,level,{lock=true,city=false,tuning=false,duration:customDuration}={}) {
      if (!tuning) this.resetTuning();
      this.interact();
      this.velocity = [0,0];
      this.target = {lon:wrap(lon),lat:clamp(lat,-89.8,89.8),level:clamp(level,0,maxLevel)};
      const from=vector(this.camera.lon,this.camera.lat);
      const to=vector(this.target.lon,this.target.lat);
      const distance=Math.acos(clamp(dot(from,to),-1,1))/radians;
      const duration=customDuration ?? (city ? 1750 : clamp(470+distance*6+Math.abs(level-this.camera.level)*50,470,1550));
      this.flight={from,to,level:this.camera.level,city,duration,startedAt:performance.now(),lock};
      this.drifting=false;
      if (reducedMotion.matches) this.finishFlight();
    }

    finishFlight() {
      if (this.flight.lock) this.lockAt=performance.now();
      this.camera={...this.target};
      this.flight=null;
      this.invalidate=true;
    }

    interact() {
      this.lastInput=performance.now();
    }

    cancelFlight() {
      if (!this.flight) return;
      this.target={...this.camera,level:Math.max(0,this.camera.level)};
      this.flight=null;
    }

    hit(x,y) {
      if (this.labelHits) {
        for (const entry of this.labelHits) {
          const {x:rx,y:ry,w,h}=entry.rect;
          if (x>=rx-6 && x<=rx+w+6 && y>=ry-5 && y<=ry+h+5) return entry;
        }
      }
      const ring=this.reticleHit;
      if (ring && (x-ring.x)**2+(y-ring.y)**2<28**2) return ring;
      let hit, nearest = Infinity;
      for (const candidate of this.hits) {
        const distance=(x-candidate.x)**2+(y-candidate.y)**2;
        if (distance<nearest && distance<(candidate.tolerance ?? 15)**2) {
          hit=candidate;
          nearest=distance;
        }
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
          if (event.pointerType==='mouse') {
            const hit=this.hit(event.offsetX,event.offsetY);
            this.hoveredHit=hit || null;
            canvas.style.cursor=hit?.deep ? 'pointer' : '';
            hoverBeacon(hit);
          }
          return;
        }
        this.hoveredHit=null;
        this.interact();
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
        if (this.pointers.has(event.pointerId)) this.interact();
        if (!moved && this.pointers.has(event.pointerId)) selectBeacon(this.hit(event.offsetX,event.offsetY));
        this.pointers.delete(event.pointerId);
        if (performance.now()-motionAt>95) this.velocity=[0,0];
        if (moved && !this.pointers.size) endManualOrbit();
      });
      for (const type of ['pointercancel','lostpointercapture']) {
        canvas.addEventListener(type,event => {
          if (!this.pointers.delete(event.pointerId)) return;
          this.interact();
          this.velocity=[0,0];
          if (!this.pointers.size) endManualOrbit();
        });
      }
      canvas.addEventListener('pointerleave',() => { this.hoveredHit=null; canvas.style.cursor=''; hoverBeacon(); });
      canvas.addEventListener('wheel',event => {
        event.preventDefault();
        beginManualOrbit();
        this.zoom(-clamp(event.deltaY,-185,185)*.004);
        endManualOrbit();
      },{passive:false});
      const orbitKey=event => {
        if (event.defaultPrevented || event.altKey || event.ctrlKey || event.metaKey) return;
        if (this.tuning && (event.key==='ArrowUp' || event.key==='ArrowDown')
            && stepTuning(event.key==='ArrowUp' ? -1 : 1)) {
          event.preventDefault();
          return;
        }
        if (this.tuning && event.key==='Enter' && this.locked) {
          event.preventDefault();
          action(() => tuneLockedStation(this.locked))();
          return;
        }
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
      };
      canvas.addEventListener('keydown',orbitKey);
      document.addEventListener('keydown',event => {
        if (event.target.closest?.('input,select,textarea,[contenteditable]') || $('slot-dialog').open) return;
        const arrow=event.key.startsWith('Arrow');
        const zoomKey=event.key==='+' || event.key==='=' || event.key==='-';
        const enterKey=event.key==='Enter' && this.tuning && this.locked && !event.target.closest?.('button,a');
        if (zoomKey || enterKey || arrow && (this.flight || this.tuning)) orbitKey(event);
      });
    }

    advance(delta,now) {
      if (this.layoutFlight) {
        const flight=this.layoutFlight;
        flight.elapsed+=delta;
        const t=reducedMotion.matches ? 1 : smoothstep(0,420,flight.elapsed);
        this.layoutX=flight.start.cx+(flight.end.cx-flight.start.cx)*t;
        this.layoutY=flight.start.cy+(flight.end.cy-flight.start.cy)*t;
        this.baseRadius=flight.start.radius+(flight.end.radius-flight.start.radius)*t;
        if (t===1) this.layoutFlight=null;
        this.invalidate=true;
      }
      if (this.flight) {
        const flight=this.flight;
        const t=clamp((now-flight.startedAt)/flight.duration,0,1);
        if (reducedMotion.matches || t===1) this.finishFlight();
        else {
          const progress=smoothstep(0,flight.city ? .78 : 1,t);
          [this.camera.lon,this.camera.lat]=pointAt(slerp(flight.from,flight.to,progress));
          if (flight.city) {
            const crest=Math.min(.34,flight.level);
            const pullOut=flight.level+(crest-flight.level)*smoothstep(0,.42,t);
            this.camera.level=pullOut+(this.target.level-crest)*smoothstep(.33,1,t);
          } else {
            this.camera.level=flight.level+(this.target.level-flight.level)*progress;
          }
          this.invalidate=true;
        }
        return;
      }
      this.drifting=!reducedMotion.matches && !ui.following && !this.pointers.size &&
        now-this.lastInput>8000 && this.camera.level<1.2 && this.target.level<1.2 && !ui.manual;
      if (this.drifting) this.pan(1.2*delta/1000*smoothstep(8000,9600,now-this.lastInput),0);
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
      this.advance(delta,now);
      if (!reducedMotion.matches) {
        this.motionTime+=delta;
        this.pulseTime+=delta*(.83+.60*this.audioEnergy);
      }
      const cloudShift=this.motionTime*.00000018;
      const cloudsMoved=!reducedMotion.matches && this.mode!=='radar' && cloudShift-this.cloudShift>.00007;
      if (cloudsMoved) this.cloudShift=cloudShift;
      this.audioEnergy+=(sampleAudio(now)-this.audioEnergy)*(1-Math.exp(-delta/150));
      const time = Date.now();
      if (!this.sun || Math.abs(time-this.solarAt)>12000) {
        this.sun = vector(...sunPosition(time/1000));
        this.solarAt = time;
        this.invalidate = true;
      }
      if (this.width && this.invalidate) {
        this.invalidate=false;
        this.scale=mapScale(this.camera.level);
        this.cx=this.layoutX;
        this.cy=this.layoutY;
        this.radius=this.baseRadius*this.scale;
        this.basis = viewBasis(this.camera.lon,this.camera.lat);
        this.viewSun = this.basis.map(axis => dot(axis,this.sun));
        if (!this.earth && this.mode!=='radar') this.projectLights();
        if (this.mode!=='orbital') this.cacheTelemetry();
        this.cacheCoast();
        this.projectStations();
        if (this.mode==='radar') this.drawRadarScope();
        else this.drawEarth();
        updateOrbit(this.camera,now);
      } else if (cloudsMoved && this.basis) {
        this.drawEarth();
      }
      if (this.width && this.basis) this.drawSignals(now,delta);
      drawSpectrum(now);
      requestAnimationFrame(time => this.tick(time));
    }

    drawEarth() {
      if (this.mode==='radar') return;
      if (this.earth) this.earth.draw(this);
      else this.drawSurface();
    }

    project(point) {
      return [
        this.cx+this.radius*dot(point,this.basis[0]),
        this.cy-this.radius*dot(point,this.basis[1]),
        dot(point,this.basis[2]),
      ];
    }

    cacheCoast() {
      this.coast=null;
      // Only show faint coastlines in Hybrid mode at mid zoom; keep Orbital & deep starfield pure.
      if (!this.earth || this.mode!=='hybrid' || !this.land.length) return;
      const fade=smoothstep(2.4,5.5,this.scale)*(1-smoothstep(7,12,this.scale));
      if (!fade) return;
      const path=new Path2D();
      const {width,height}=this;
      for (const ring of this.land) {
        let [px,py,pz]=this.project(ring.at(-1));
        let connected=false;
        for (const point of ring) {
          const [x,y,z]=this.project(point);
          const visible=pz>0 && z>0 && !(Math.max(px,x)<-1 || Math.min(px,x)>width+1
            || Math.max(py,y)<-1 || Math.min(py,y)>height+1);
          if (visible) {
            if (!connected) path.moveTo(px,py);
            path.lineTo(x,y);
          }
          connected=visible;
          px=x;
          py=y;
          pz=z;
        }
      }
      this.coast=path;
      this.coastOpacity=.14*fade;
    }

    projectStations() {
      this.radioStars=[];
      this.nearby=[];
      this.starById=new Map();
      if (this.scale<starZoom) return;
      const {catalog,cx,cy,radius,width,height}=this;
      const [east,north,forward]=this.basis;
      const spread=smoothstep(starZoom,15,this.scale);
      const onScreen=(x,y,z) => z>0 && x>=-24 && x<width+24 && y>=-24 && y<height+24;
      const projectIndex=(i,amount) => {
        const {position:p,offset:d}=catalog;
        const at=3*i;
        const a=p[at]+amount*d[at], b=p[at+1]+amount*d[at+1], c=p[at+2]+amount*d[at+2];
        const z=a*forward[0]+b*forward[1]+c*forward[2];
        if (z<=0) return;
        const x=cx+radius*(a*east[0]+b*east[1]+c*east[2]);
        if (x<-24 || x>=width+24) return;
        const y=cy-radius*(a*north[0]+b*north[1]+c*north[2]);
        if (y>=-24 && y<height+24) return {x,y};
      };
      const details=this.scale>=viewportZoom ? this.viewportStations : [];
      for (const station of details) {
        const i=catalog?.index.get(station.id);
        let x, y;
        if (i!==undefined) {
          const projected=projectIndex(i,spread);
          if (!projected) continue;
          x=projected.x; y=projected.y;
        } else {
          const [gx,gy,gz]=this.project(station.point);
          if (!onScreen(gx,gy,gz)) continue;
          x=gx; y=gy;
        }
        const hit={
          x,y,distance:(x-cx)**2+(y-cy)**2,station,id:station.id,bucket:station.bucket,
          seed:i===undefined ? stationSeed(station.id) : catalog.seed[i],deep:true,tolerance:12,
        };
        this.nearby.push(hit);
        this.starById.set(hit.id,hit);
      }
      this.nearby.sort((a,b) => a.distance-b.distance || a.seed-b.seed);
      if (catalog) {
        // Purely world-welded projection (zero screen-grid modulo culling) so stars never
        // strobe, teleport, or swarm when panning/zooming. Cap cleanly in deterministic order.
        const maxBg=this.mode==='radar' ? catalog.id.length : 2200;
        for (let i=0;i<catalog.id.length && this.radioStars.length<maxBg;i++) {
          if (this.starById.has(catalog.id[i])) continue;
          const point=projectIndex(i,spread);
          if (!point) continue;
          const hit={...point,index:i,id:catalog.id[i],bucket:catalog.bucket[i],
            seed:catalog.seed[i],deep:true,tolerance:9};
          this.radioStars.push(hit);
          this.starById.set(hit.id,hit);
        }
      }
    }

    drawRadioStars(ctx) {
      const fade=smoothstep(starZoom,viewportZoom+.6,this.scale);
      if (fade<=0) return;
      if (this.mode==='radar') {
        ctx.save();
        const ink=this.colors.radar;
        if (this.sweepAngle!==null) {
          for (const hit of this.radioStars) this.drawRadarPing(ctx,hit.x,hit.y,fade*.55,ink,false);
          for (const hit of this.nearby) this.drawRadarPing(ctx,hit.x,hit.y,fade,ink,(hit.seed&7)===0);
        }
        this.hits.push(...this.radioStars,...this.nearby);
        ctx.restore();
        return;
      }
      const bokehMix=smoothstep(5.5,14.5,this.scale);
      const {cx,cy}=this;
      const focusR=Math.min(this.width,this.height)*.26;
      const focusR2=focusR*focusR;
      ctx.save();
      ctx.globalCompositeOperation='lighter';
      // Ambient background radio stars: soft velvety starlight that never blows out to white.
      for (const {x,y,bucket,seed} of this.radioStars) {
        const d2=(x-cx)**2+(y-cy)**2;
        const dof=bokehMix*smoothstep(focusR2*.30,focusR2*3.0,d2);
        const variety=(seed&7)/7;
        const sprite=dof>.34 ? this.bokehSprites[bucket] : this.stationSprites[bucket];
        const size=(9+variety*6)*(1+.55*bokehMix)+dof*16;
        ctx.globalAlpha=fade*(.24+.18*variety)*(1-.28*dof);
        ctx.drawImage(sprite,x-size/2,y-size/2,size,size);
      }
      // Viewport-hydrated named stations: crisp luminous optical star cores with delicate halo.
      for (const {x,y,bucket,seed,distance} of this.nearby) {
        const dof=bokehMix*smoothstep(focusR2*.55,focusR2*3.2,distance);
        const variety=(seed&7)/7;
        const sprite=dof>.48 ? this.bokehSprites[bucket] : this.stationSprites[bucket];
        const size=(13+variety*7)*(1+.58*bokehMix)+dof*14;
        ctx.globalAlpha=fade*(.50+.28*variety)*(1-.24*dof);
        ctx.drawImage(sprite,x-size/2,y-size/2,size,size);
      }
      ctx.restore();
      this.hits.push(...this.radioStars);
      this.hits.push(...this.nearby);
    }

    stationAt(hit) {
      if (hit.station) return hit.station;
      const {id,index}=hit;
      const {lon,lat}=this.catalog;
      return hit.station=normalize({id,lon:lon[index],lat:lat[index],b:hit.bucket});
    }

    drawSpace(ctx) {
      const {width,height,colors}=this;
      const tactical=this.mode==='radar';
      ctx.fillStyle=tactical ? colors.space : '#000';
      ctx.fillRect(0,0,width,height);
      if (!tactical) {
        ctx.fillStyle='#b1c9f0';
        for (const [u,v,size,brightness] of this.stars.slice(0,126)) {
          ctx.globalAlpha=.12+.25*brightness**2;
          circle(ctx,u*width,v*height,.36+size**4*.43);
          ctx.fill();
        }
        ctx.globalAlpha=1;
        return;
      }
      const cx=this.layoutX, cy=this.layoutY;
      const ink=colors.radar;
      const vignette=ctx.createRadialGradient(cx,cy,0,cx,cy,Math.hypot(width,height)*.50);
      vignette.addColorStop(0,ink+'0b');
      vignette.addColorStop(.52,ink+'04');
      vignette.addColorStop(1,ink+'00');
      ctx.fillStyle=vignette;
      ctx.fillRect(0,0,width,height);
      if (this.radarGridWidth!==width || this.radarGridHeight!==height) {
        this.radarGridWidth=width;
        this.radarGridHeight=height;
        this.radarBackdrop=new Path2D();
        for (let y=16;y<height;y+=32) {
          for (let x=16;x<width;x+=32) {
            this.radarBackdrop.rect(x-1.5,y-.5,3,1);
            this.radarBackdrop.rect(x-.5,y-1.5,1,3);
          }
        }
      }
      ctx.fillStyle=ink+'0a';
      ctx.fill(this.radarBackdrop);
    }

    drawSurface() {
      const ctx=this.sceneCtx;
      const {width,height,cx,cy,radius,colors}=this;
      this.drawSpace(ctx);
      ctx.save();
      circle(ctx,cx,cy,radius);
      ctx.clip();
      const water = ctx.createRadialGradient(cx,cy,0,cx,cy,radius);
      water.addColorStop(0,colors.ocean);
      water.addColorStop(.65,colors.ocean);
      water.addColorStop(1,colors.water);
      ctx.fillStyle = water;
      ctx.fillRect(0,0,width,height);
      this.drawOceanReflection(ctx);
      this.drawLand(ctx);
      ctx.restore();

      this.drawLighting(ctx);
      this.drawFallbackClouds(ctx);
      this.drawNightLights(ctx);
    }

    drawFallbackClouds(ctx) {
      const {cx,cy,radius}=this;
      const angle=-this.cloudShift*2*Math.PI;
      const c=Math.cos(angle),s=Math.sin(angle);
      ctx.save();
      circle(ctx,cx,cy,radius);
      ctx.clip();
      for (const {point:[a,b,d],opacity} of this.cloudPatches) {
        const point=[a*c+d*s,b,d*c-a*s];
        const [x,y,z]=this.project(point);
        const daylight=smoothstep(-.03,.57,dot(point,this.sun));
        if (z<=0 || daylight===0) continue;
        const size=radius*.24;
        ctx.globalAlpha=opacity*daylight*smoothstep(0,.36,z)*.36;
        ctx.drawImage(this.cloudGlow,x-size/2,y-size/2,size,size);
      }
      ctx.restore();
    }

    drawOceanReflection(ctx) {
      // The sea mirrors the sun where the normal bisects the sun and view directions.
      const [sx,sy,sz] = this.viewSun;
      const strength = smoothstep(-.84,.52,sz);
      if (strength===0) return;
      const {cx,cy,radius,colors} = this;
      const scale = radius/Math.sqrt(2+2*sz);
      const x = cx+sx*scale, y = cy-sy*scale;
      const glint = ctx.createRadialGradient(x,y,0,x,y,radius*.47);
      glint.addColorStop(0,'#e8e4c475');
      glint.addColorStop(.22,colors.rim+'4e');
      glint.addColorStop(.56,colors.rim+'20');
      glint.addColorStop(1,colors.rim+'00');
      ctx.globalAlpha = strength;
      ctx.fillStyle = glint;
      ctx.fillRect(0,0,this.width,this.height);
      ctx.globalAlpha = 1;
    }

    // Follow the limb between each coast exit and re-entry. Only natural coastlines are stroked.
    projectLand() {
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
      return {fill,coast};
    }

    drawLand(ctx) {
      const {radius}=this;
      const {fill,coast}=this.projectLand();
      ctx.fillStyle = this.colors.land;
      ctx.fill(fill,'evenodd');
      if (this.land.length) {
        ctx.save();
        ctx.clip(fill,'evenodd');
        for (const {point,size,color} of landTones) {
          const [x,y,z] = this.project(point);
          if (z<=0) continue;
          const spread = radius*size;
          const tone = ctx.createRadialGradient(x,y,0,x,y,spread);
          tone.addColorStop(0,color);
          tone.addColorStop(1,color.slice(0,7)+'00');
          ctx.fillStyle = tone;
          ctx.fillRect(x-spread,y-spread,2*spread,2*spread);
        }
        ctx.restore();
      }
      ctx.lineWidth = 2;
      ctx.strokeStyle = this.colors.water+'70';
      ctx.stroke(coast);
      ctx.lineWidth = this.radius>this.baseRadius*2 ? .88 : .62;
      ctx.strokeStyle = this.colors.coast+'85';
      ctx.stroke(coast);
    }

    drawLighting(ctx) {
      const {cx,cy,radius,width,height,lighting,lightingCtx} = this;
      const halo = clamp(radius*.11,12,54);
      const extent = radius+halo;
      const left = Math.max(0,cx-extent), top = Math.max(0,cy-extent);
      const w = Math.min(width,cx+extent)-left, h = Math.min(height,cy+extent)-top;
      const scale = Math.min(1,512/Math.min(radius*2,Math.max(w,h)));
      const sw = Math.ceil(w*scale), sh = Math.ceil(h*scale);
      if (!this.lightingImage || sw!==lighting.width || sh!==lighting.height) {
        lighting.width=sw; lighting.height=sh;
        this.lightingImage=lightingCtx.createImageData(sw,sh);
      }
      const image = this.lightingImage, pixels = image.data;
      const [sx,sy,sz] = this.viewSun;
      const [rimR,rimG,rimB] = this.atmosphere;
      const solar = this.solarColors;
      const stepX = w/sw/radius, startX = (left-cx)/radius+stepX/2;
      const stepY = h/sh/radius, startY = (cy-top)/radius-stepY/2;
      const haloScale = radius/halo;

      for (let row=0,i=0;row<sh;row++) {
        const y = startY-row*stepY, yy = y*y, sunY = sy*y;
        for (let col=0;col<sw;col++,i+=4) {
          const x = startX+col*stepX, square = x*x+yy;
          const sunXY = sx*x+sunY;
          if (square>1) {
            const distance = Math.sqrt(square);
            const falloff = Math.max(0,1-(distance-1)*haloScale);
            const lit = smoothstep(-.29,.58,sunXY/distance);
            const near = falloff*falloff;
            const glow = falloff*.024+near*falloff*.14+near**4*.48;
            pixels[i]=rimR; pixels[i+1]=rimG; pixels[i+2]=rimB;
            pixels[i+3]=255*glow*(.12+.88*lit);
            continue;
          }

          const z = Math.sqrt(1-square);
          const index = 5*((lightLevels*(1+sunXY+sz*z)+.5)|0);
          const fresnel = (1-z)*(1-z);
          const scatter = fresnel*fresnel*solar[index+4], surface = 1-scatter;
          const opacity = surface*solar[index+3]+scatter;
          const inverse = 1/opacity;
          pixels[i]=(surface*solar[index]+rimR*scatter)*inverse;
          pixels[i+1]=(surface*solar[index+1]+rimG*scatter)*inverse;
          pixels[i+2]=(surface*solar[index+2]+rimB*scatter)*inverse;
          pixels[i+3]=255*opacity;
        }
      }
      lightingCtx.putImageData(image,0,0);
      ctx.save();
      circle(ctx,cx,cy,radius);
      ctx.clip();
      ctx.drawImage(lighting,left,top,w,h);
      ctx.restore();

      // The outer halo adds light to space and the stars beyond Earth's limb.
      ctx.save();
      ctx.beginPath();
      ctx.rect(left,top,w,h);
      ctx.moveTo(cx+radius,cy);
      ctx.arc(cx,cy,radius,0,2*Math.PI);
      ctx.clip('evenodd');
      ctx.globalCompositeOperation = 'screen';
      ctx.drawImage(lighting,left,top,w,h);
      ctx.restore();
    }

    cacheTelemetry() {
      const {mode,cx,cy,radius,width,height,basis}=this;
      this.grid=new Path2D();
      for (const line of mode==='radar' ? this.radarGraticule : this.graticule) {
        let visible=false;
        for (const point of line) {
          const [x,y,z]=this.project(point);
          if (z>.025) {
            if (visible) this.grid.lineTo(x,y);
            else this.grid.moveTo(x,y);
          }
          visible=z>.025;
        }
      }
      if (mode!=='radar') return;
      const {fill,coast}=this.projectLand();
      this.radarLand=fill;
      this.radarCoast=coast;
      this.radarEquatorPath=new Path2D();
      // Intersect the front hemisphere with the Earth's equatorial plane.
      const [east,north,forward]=basis;
      const equatorStart=Math.atan2(forward[0],forward[2])-Math.PI/2;
      for (let i=0;i<=90;i++) {
        const angle=equatorStart+Math.PI*i/90;
        const a=Math.sin(angle), b=Math.cos(angle);
        const x=cx+radius*(east[0]*a+east[2]*b);
        const y=cy-radius*(north[0]*a+north[2]*b);
        if (i===0) this.radarEquatorPath.moveTo(x,y);
        else this.radarEquatorPath.lineTo(x,y);
      }
      this.cacheRadarTerminator();
      this.dotPaths=[new Path2D(),new Path2D(),new Path2D()];
      for (const point of this.radarDots) {
        const depth=dot(point,forward);
        if (depth<.045) continue;
        const x=cx+radius*dot(point,east), y=cy-radius*dot(point,north);
        if (x<0 || y<0 || x>width || y>height) continue;
        const band=depth>.67 ? 2 : depth>.29 ? 1 : 0;
        const size=[.65,.85,1.1][band];
        this.dotPaths[band].rect(x-size/2,y-size/2,size,size);
      }
    }

    cacheRadarTerminator() {
      const {cx,cy,radius,viewSun:[sx,sy,sz]}=this;
      const terminator=this.radarTerminator=new Path2D();
      const night=this.radarNight=new Path2D();
      const horizontal=Math.hypot(sx,sy);
      if (horizontal<.00001) {
        if (sz<0) night.arc(cx,cy,radius,0,2*Math.PI);
        return;
      }
      const ux=sx/horizontal, uy=-sy/horizontal;
      // The orthonormal directions (-uy,ux,0) and (-sz*ux,-sz*uy,horizontal)
      // span the plane perpendicular to the Sun, in screen-oriented view coordinates.
      for (let i=0;i<=120;i++) {
        const t=Math.PI*i/120;
        const a=Math.cos(t), b=-sz*Math.sin(t);
        const x=cx+radius*(-uy*a+ux*b), y=cy+radius*(ux*a+uy*b);
        if (i===0) terminator.moveTo(x,y);
        else terminator.lineTo(x,y);
      }
      night.addPath(terminator);
      const rim=Math.atan2(uy,ux)-Math.PI/2;
      night.arc(cx,cy,radius,rim,rim-Math.PI,true);
      night.closePath();
    }

    drawTelemetry(ctx) {
      ctx.save();
      ctx.strokeStyle=this.colors.radar+'14';
      ctx.lineWidth=.66;
      ctx.stroke(this.grid);
      ctx.restore();
    }

    drawRadarScope() {
      const ctx=this.sceneCtx;
      const {cx,cy,radius,colors}=this;
      const ink=colors.radar;
      // Redraw the stationary scope only when projection, lighting or palette changes.
      this.drawSpace(ctx);
      ctx.save();
      circle(ctx,cx,cy,radius);
      ctx.clip();
      const matte=ctx.createRadialGradient(cx,cy,radius*.08,cx,cy,radius);
      matte.addColorStop(0,colors['radar-base']);
      matte.addColorStop(1,colors['radar-base']+'82');
      ctx.fillStyle=matte;
      ctx.fillRect(0,0,this.width,this.height);
      ctx.fillStyle=ink+'10';
      ctx.fill(this.radarLand,'evenodd');
      ctx.fillStyle='#00000030';
      ctx.fill(this.radarNight);
      ctx.strokeStyle=ink+'1c';
      ctx.lineWidth=.65;
      ctx.stroke(this.grid);
      ctx.setLineDash([4,5]);
      ctx.strokeStyle=ink+'34';
      ctx.stroke(this.radarEquatorPath);
      ctx.strokeStyle=ink+'44';
      ctx.lineWidth=.9;
      ctx.stroke(this.radarTerminator);
      ctx.setLineDash([2,6]);
      ctx.strokeStyle=ink+'18';
      for (const range of [.33,.66]) {
        circle(ctx,cx,cy,radius*range);
        ctx.stroke();
      }
      ctx.setLineDash([]);
      ctx.beginPath();
      for (const [dx,dy] of [[1,0],[-1,0],[0,1],[0,-1]]) {
        ctx.moveTo(cx+dx*24,cy+dy*24);
        ctx.lineTo(cx+dx*radius,cy+dy*radius);
        ctx.moveTo(cx+dx*6,cy+dy*6);
        ctx.lineTo(cx+dx*13,cy+dy*13);
      }
      ctx.stroke();
      this.dotPaths.forEach((path,i) => {
        ctx.fillStyle=ink+['3c','55','70'][i];
        ctx.fill(path);
      });
      ctx.lineJoin='round';
      ctx.strokeStyle=ink+'24';
      ctx.lineWidth=2.6;
      ctx.stroke(this.radarCoast);
      ctx.strokeStyle=ink+'7a';
      ctx.lineWidth=.95;
      ctx.stroke(this.radarCoast);
      if (!this.zen && this.scale>=starZoom) this.drawRadarStarField(ctx,ink);
      ctx.restore();

      const fade=this.radarBezelFade=1-smoothstep(1.32,1.65,this.scale);
      ctx.lineWidth=.8;
      ctx.strokeStyle=ink+'50';
      circle(ctx,cx,cy,radius);
      ctx.stroke();
      if (!fade) return;
      ctx.save();
      ctx.globalAlpha=fade;
      for (const [offset,opacity] of [[4,'3a'],[12,'20']]) {
        ctx.strokeStyle=ink+opacity;
        circle(ctx,cx,cy,radius+offset);
        ctx.stroke();
      }
      ctx.font='9px ui-monospace, monospace';
      ctx.textAlign='center';
      ctx.textBaseline='middle';
      ctx.strokeStyle=ink+'88';
      ctx.beginPath();
      for (let degrees=0;degrees<360;degrees+=5) {
        const angle=(degrees-90)*radians;
        const dx=Math.cos(angle), dy=Math.sin(angle);
        const outer=radius+11;
        const inner=outer-(degrees%30===0 ? 6 : degrees%15===0 ? 4.2 : 2.2);
        ctx.moveTo(cx+inner*dx,cy+inner*dy);
        ctx.lineTo(cx+outer*dx,cy+outer*dy);
        if (degrees%30===0) {
          ctx.fillStyle=ink+(degrees%90===0 ? 'b8' : '78');
          ctx.fillText(String(degrees).padStart(3,'0'),cx+(radius+20)*dx,cy+(radius+20)*dy);
        }
      }
      ctx.stroke();
      ctx.restore();
    }

    drawRadarSweep(ctx) {
      this.sweepAngle=null;
      if (reducedMotion.matches) return;
      const {cx,cy,radius,colors}=this;
      const ink=colors.radar;
      const angle=this.sweepAngle=(this.pulseTime*.00052)%(2*Math.PI);
      const sweep=ctx.createConicGradient(angle,cx,cy);
      for (const [stop,alpha] of [[0,'00'],[.84,'00'],[.92,'0b'],[.975,'1f'],[1,'38']]) {
        sweep.addColorStop(stop,ink+alpha);
      }
      ctx.save();
      ctx.fillStyle=sweep;
      circle(ctx,cx,cy,radius);
      ctx.fill();
      const dx=Math.cos(angle), dy=Math.sin(angle);
      ctx.beginPath();
      ctx.moveTo(cx,cy);
      ctx.lineTo(cx+radius*dx,cy+radius*dy);
      ctx.strokeStyle=ink+'22';
      ctx.lineWidth=3.5;
      ctx.stroke();
      ctx.strokeStyle=ink+'88';
      ctx.lineWidth=1.2;
      ctx.stroke();
      if (this.radarBezelFade) {
        ctx.globalAlpha=this.radarBezelFade;
        ctx.beginPath();
        ctx.moveTo(cx+(radius+5)*dx,cy+(radius+5)*dy);
        ctx.lineTo(cx+(radius+12)*dx,cy+(radius+12)*dy);
        ctx.strokeStyle=ink+'c8';
        ctx.stroke();
      }
      ctx.restore();
    }

    radarBlipGlow(ink) {
      return this.radarGlow ??= glowSprite(24,[[0,ink+'ae'],[.28,ink+'60'],[.62,ink+'14'],[1,ink+'00']]);
    }

    radarDiamond(ctx,x,y,r) {
      ctx.beginPath();
      ctx.moveTo(x,y-r);
      ctx.lineTo(x+r,y);
      ctx.lineTo(x,y+r);
      ctx.lineTo(x-r,y);
      ctx.closePath();
      ctx.fill();
    }

    radarBrackets(ctx,x,y,r,length) {
      ctx.beginPath();
      for (const dx of [-1,1]) {
        for (const dy of [-1,1]) {
          ctx.moveTo(x+dx*(r-length),y+dy*r);
          ctx.lineTo(x+dx*r,y+dy*r);
          ctx.lineTo(x+dx*r,y+dy*(r-length));
        }
      }
      ctx.stroke();
    }

    drawRadarStarField(ctx,ink) {
      const fade=smoothstep(starZoom,viewportZoom+.6,this.scale);
      if (!this.radarGlyphs) {
        this.radarGlyphs=[1.1,1.65].map(width => {
          const sprite=glowSprite(24,[[0,ink+'60'],[.28,ink+'35'],[.62,ink+'0b'],[1,ink+'00']]);
          const paint=sprite.getContext('2d');
          const core=4*width;
          paint.fillStyle=ink;
          paint.fillRect(12-core/2,12-core/2,core,core);
          return sprite;
        });
      }
      const [ambient,named]=this.radarGlyphs;
      for (const [hits,sprite,alpha] of [[this.radioStars,ambient,.26],[this.nearby,named,.65]]) {
        ctx.globalAlpha=fade*alpha;
        for (const {x,y} of hits) ctx.drawImage(sprite,x-3,y-3,6,6);
      }
      ctx.globalAlpha=1;
    }

    drawRadarPing(ctx,x,y,fade,ink,ring=true) {
      if (this.sweepAngle===null) return;
      const tau=2*Math.PI;
      const lag=(this.sweepAngle-Math.atan2(y-this.cy,x-this.cx)+tau)%tau;
      if (lag>=.85) return;
      const ping=(1-lag/.85)**2.4;
      if (ping<.015) return;
      ctx.globalAlpha=fade*ping*.75;
      const size=8+ping*6;
      ctx.drawImage(this.radarBlipGlow(ink),x-size/2,y-size/2,size,size);
      if (ring) {
        ctx.globalAlpha=fade*ping*.55;
        ctx.strokeStyle=ink;
        ctx.lineWidth=.8;
        circle(ctx,x,y,5+(1-ping)*14);
        ctx.stroke();
      }
      ctx.globalAlpha=1;
    }

    drawLock(ctx,x,y,now,color,playing) {
      if (this.mode!=='orbital') this.drawReticle(ctx,x,y,now,color);
      if (!playing) return;
      for (let i=0;i<2;i++) {
        const wave=reducedMotion.matches ? .22+i*.45 : (this.pulseTime/1740+i/2)%1;
        ctx.strokeStyle=color;
        ctx.globalAlpha=.37*(1-wave)**1.45;
        ctx.lineWidth=.85;
        circle(ctx,x,y,5+wave*(19+6*this.audioEnergy));
        ctx.stroke();
      }
      ctx.globalAlpha=1;
    }

    drawReticle(ctx,x,y,now,color) {
      const t=reducedMotion.matches ? 1 : clamp((now-(this.lockAt ?? -400))/400,0,1);
      const ease=1-(1-t)**3;
      const spread=15+12*(1-ease);
      const length=5+3*ease;
      ctx.strokeStyle=color;
      ctx.lineWidth=1.08;
      ctx.globalAlpha=.60+.31*ease;
      ctx.beginPath();
      for (const a of [-1,1]) {
        for (const b of [-1,1]) {
          ctx.moveTo(x+a*(spread-length),y+b*spread);
          ctx.lineTo(x+a*spread,y+b*spread);
          ctx.lineTo(x+a*spread,y+b*(spread-length));
        }
      }
      ctx.stroke();
      ctx.globalAlpha=1;
    }

    projectLights() {
      const {width,height,radius,baseRadius} = this;
      const magnification = 1+.26*smoothstep(1,4,radius/baseRadius);
      // Break up the strict 1.5-degree source grid within each light's screen-space footprint.
      const dither = Math.min(radius*.018,7);
      this.visibleLights = [];
      for (let i=0;i<this.lights.length;i++) {
        const {point,strength,jitterX,jitterY} = this.lights[i];
        const depth = dot(point,this.basis[2]);
        if (depth<=0) continue;
        const darkness = 1-smoothstep(-.24,.09,dot(point,this.sun));
        if (darkness<=0) continue;
        const x = this.cx+radius*dot(point,this.basis[0])+jitterX*dither*depth;
        const y = this.cy-radius*dot(point,this.basis[1])+jitterY*dither*depth;
        if (x<-10 || x>width+10 || y<-10 || y>height+10) continue;
        const size = (1+strength*.8)*magnification;
        const bloom = (9+strength*5.8)*magnification;
        this.visibleLights.push({
          x,y,size,bloom,
          metro:strength>=2,alpha:darkness*smoothstep(.025,.24,depth),
        });
      }
    }

    drawNightLights(ctx) {
      ctx.save();
      circle(ctx,this.cx,this.cy,this.radius);
      ctx.clip();
      ctx.globalCompositeOperation='lighter';
      for (const light of this.visibleLights) {
        const {x,y,size,bloom,alpha,metro}=light;
        if (metro) {
          ctx.globalAlpha=alpha*.60;
          ctx.drawImage(this.cityBloom,x-bloom/2,y-bloom/2,bloom,bloom);
        }
        ctx.globalAlpha=alpha*.84;
        ctx.drawImage(this.cityCore,x-size/2,y-size/2,size,size);
      }
      ctx.restore();
    }

    updateTuning(now,delta) {
      const caption=$('region-caption');
      this.reticleHit=null;
      this.labelHits=[];
      if (!this.tuning) {
        this.locked=null;
        this.reticle=null;
        this.labelAlpha=0;
        this.settledLabels=null;
        this.snapped=false;
        caption.hidden=true;
        return;
      }
      const {cx,cy}=this;
      const moving=this.pointers.size>0 || Math.hypot(...this.velocity)>.012
        || Boolean(this.flight) || Math.abs(this.target.level-this.camera.level)>.035;
      if (moving) {
        this.movedAt=now;
        this.settledLabels=null;
      }
      const settled=!moving && now-(this.movedAt || 0)>160;
      const targetAlpha=settled ? 1 : 0;
      const prevAlpha=this.labelAlpha || 0;
      this.labelAlpha=reducedMotion.matches ? targetAlpha
        : prevAlpha+(targetAlpha-prevAlpha)*(1-Math.exp(-delta/(settled ? 170 : 70)));

      const nearestHit=this.nearby[0] || null;
      const nearest=nearestHit?.station ?? null;
      if (this.explicitLock) this.locked=this.explicitLock;
      else if (nearest) {
        const curStar=this.locked ? this.starById.get(this.locked.id) : null;
        const curDist=curStar ? (curStar.x-cx)**2+(curStar.y-cy)**2 : Infinity;
        // Distance hysteresis prevents rapid lock flickering between two neighboring stations.
        const shouldSwitch=!this.locked || !curStar || nearestHit.distance<curDist*.55;
        if (shouldSwitch) {
          if (!sameBeacon(nearest,this.lockCandidate)) {
            this.lockCandidate=nearest;
            this.candidateAt=now;
          } else if (now-this.candidateAt>=150 || !this.locked) {
            if (!sameBeacon(this.locked,nearest)) this.settledLabels=null;
            this.locked=nearest;
          }
        }
      } else {
        this.locked=null;
      }

      // Magnetic FM-dial detent: after panning/scrolling settles, smoothly glide the camera
      // so the nearest real station star lands dead-center inside the transparent watch-dial reticle.
      if (settled && !this.explicitLock && !this.snapped && nearestHit && this.locked) {
        const snapDist=Math.sqrt(nearestHit.distance);
        this.snapped=true;
        if (snapDist>2.5 && snapDist<96) {
          this.locked=this.explicitLock=nearestHit.station;
          this.settledLabels=null;
          this.flyToTunedStation(nearestHit.station,320);
          onDialDetent(nearestHit.station);
        } else if (snapDist<=2.5) {
          onDialDetent(this.locked);
        }
      }

      // Keep the compass reticle calmly anchored at screen center (no rubber-band snapping).
      this.reticle={x:cx,y:cy};
      if (this.locked) this.reticleHit={x:cx,y:cy,station:this.locked,deep:true,isReticle:true};
      const country=shortCountry(this.locked?.country || '');
      const place=[this.locked?.city,country].filter((v,i,a) => v && a.indexOf(v)===i).join(' · ')
        || this.locked?.cc || '';
      const sub=`附近 ${this.viewportTotal.toLocaleString()} 个台 · ↑↓ 逐台`;
      const key=place+'|'+sub;
      if (caption.dataset.key!==key) {
        caption.dataset.key=key;
        caption.replaceChildren(
          ...(place ? [element('strong',place,'region-place')] : []),
          element('span',sub,'region-sub'),
        );
      }
      caption.hidden=!this.viewportLoaded;
    }

    drawRadarReticle(ctx,x,y,lockedStar,hovered,playing) {
      const ink=this.colors.radar;
      const reticleHovered=Boolean(hovered?.isReticle);
      ctx.lineWidth=.9;
      if (lockedStar) {
        const dist=Math.hypot(lockedStar.x-x,lockedStar.y-y);
        if (dist>26 && dist<160) {
          ctx.strokeStyle=ink+'55';
          ctx.beginPath();
          ctx.moveTo(x+(lockedStar.x-x)*20/dist,y+(lockedStar.y-y)*20/dist);
          ctx.lineTo(lockedStar.x,lockedStar.y);
          ctx.stroke();
          this.radarBrackets(ctx,lockedStar.x,lockedStar.y,5,2);
        }
      }
      const hoverStar=hovered?.deep && !reticleHovered
        ? this.starById.get(hovered.station?.id || hovered.id) : null;
      if (hoverStar && hoverStar!==lockedStar) {
        ctx.strokeStyle=ink+'df';
        this.radarBrackets(ctx,hoverStar.x,hoverStar.y,6,3);
      }
      ctx.shadowColor='#000e';
      ctx.shadowBlur=4;
      ctx.strokeStyle=ink+(reticleHovered ? 'ff' : 'eb');
      ctx.lineWidth=1.2;
      this.radarBrackets(ctx,x,y,17,6);
      ctx.strokeStyle=ink+'92';
      ctx.lineWidth=.8;
      circle(ctx,x,y,7);
      ctx.stroke();
      ctx.beginPath();
      for (const [dx,dy] of [[1,0],[-1,0],[0,1],[0,-1]]) {
        ctx.moveTo(x+dx*10,y+dy*10);
        ctx.lineTo(x+dx*25,y+dy*25);
      }
      ctx.stroke();
      ctx.shadowBlur=0;
      if (playing && !reducedMotion.matches) {
        const wave=(this.pulseTime/1850)%1;
        ctx.globalAlpha=.38*(1-wave)**1.4;
        ctx.strokeStyle=ink;
        circle(ctx,x,y,20+wave*(24+8*this.audioEnergy));
        ctx.stroke();
        ctx.globalAlpha=1;
      }
    }

    drawRadarLockLabel(ctx,x,y,station,hovered,playing) {
      const ink=this.colors.radar;
      const left=x+35;
      const maxWidth=Math.min(245,this.width-left-12);
      const genres=['GENERAL','ELECTRONIC','JAZZ','ROCK','CLASSICAL','NEWS'];
      const genre=genres[station.bucket] || genres[0];
      const status=playing ? `ACTIVE · ${genre}` : `TRK LOCK · ${genre} · CLICK TO TUNE`;
      ctx.save();
      ctx.shadowColor='#000c';
      ctx.shadowBlur=6;
      ctx.font='10px ui-monospace, monospace';
      const tag=clipText(ctx,status,maxWidth);
      ctx.fillStyle=ink+(hovered || playing ? 'ff' : 'bd');
      ctx.fillText(tag,left,y-9);
      const tagWidth=ctx.measureText(tag).width;
      ctx.font='600 14px ui-monospace, monospace';
      const name=clipText(ctx,station.name,maxWidth);
      ctx.fillStyle=ink;
      ctx.fillText(name,left,y+10);
      const nameWidth=ctx.measureText(name).width;
      ctx.restore();
      return {x:left-4,y:y-22,w:Math.ceil(Math.max(tagWidth,nameWidth))+10,h:44};
    }

    drawTuning(ctx) {
      this.labelHits=[];
      if (!this.reticle) return;
      const {x,y}=this.reticle;
      const radar=this.mode==='radar';
      const ink=this.colors.radar;
      const locked=this.locked;
      const lockedStar=locked ? this.starById.get(locked.id) : null;
      const hovered=this.hoveredHit;
      const reticleHovered=Boolean(hovered?.isReticle);
      const active=activeStation();
      const lockedPlaying=Boolean(locked && active && sameBeacon(locked,active) &&
        (ui.output!=='browser' ? ui.device.playing : !audio.paused));
      ctx.save();
      if (radar) this.drawRadarReticle(ctx,x,y,lockedStar,hovered,lockedPlaying);
      else {
        // Transparent optical viewfinder: NO fake static lamp glued inside the reticle.
        // Only highlight the actual real station star (in its true genre tint) and show a
        // delicate tether if it is still gliding toward center.
        if (lockedStar) {
          const dist=Math.hypot(lockedStar.x-x,lockedStar.y-y);
          const tint=stationColors[locked.bucket ?? 0];
          if (dist>18 && dist<160) {
            ctx.beginPath();
            ctx.moveTo(x,y);
            ctx.lineTo(lockedStar.x,lockedStar.y);
            ctx.strokeStyle=tint+'40';
            ctx.lineWidth=.8;
            ctx.stroke();
          }
          ctx.save();
          ctx.globalCompositeOperation='lighter';
          ctx.globalAlpha=.85;
          ctx.drawImage(this.stationSprites[locked.bucket ?? 0],lockedStar.x-15,lockedStar.y-15,30,30);
          ctx.restore();
          ctx.strokeStyle=tint+(dist<18 ? 'c0' : '85');
          ctx.lineWidth=1;
          circle(ctx,lockedStar.x,lockedStar.y,dist<18 ? 6.5 : 7.5);
          ctx.stroke();
        }
        // Subtle hovered-star highlight ring when cursor hovers any non-locked star or label.
        if (hovered?.deep && !hovered.isReticle) {
          const hStar=this.starById.get(hovered.station?.id || hovered.id);
          if (hStar && (!lockedStar || hStar.id!==lockedStar.id)) {
            const tint=stationColors[hStar.bucket ?? 0];
            ctx.save();
            ctx.globalCompositeOperation='lighter';
            ctx.globalAlpha=.82;
            ctx.drawImage(this.stationSprites[hStar.bucket ?? 0],hStar.x-14,hStar.y-14,28,28);
            ctx.restore();
            ctx.strokeStyle=tint+'cc';
            ctx.lineWidth=1;
            circle(ctx,hStar.x,hStar.y,8.5);
            ctx.stroke();
          }
        }
        // Live acoustic pulse ring when the locked station is playing.
        if (lockedPlaying && !reducedMotion.matches) {
          const wave=(this.pulseTime/1850)%1;
          ctx.strokeStyle='rgba(235,94,56,'+(.42*(1-wave)**1.4).toFixed(3)+')';
          ctx.lineWidth=1;
          circle(ctx,x,y,18+wave*(24+8*this.audioEnergy));
          ctx.stroke();
        }
        // Braun/Leica open-arc watch-dial reticle: 36 fine radial ticks + crisp open white ring + vermilion dot.
        for (let i=0;i<36;i++) {
          const angle=i*Math.PI/18;
          const c=Math.cos(angle),s=Math.sin(angle);
          const major=i%3===0;
          ctx.beginPath();
          ctx.moveTo(x+21.5*c,y+21.5*s);
          ctx.lineTo(x+(major ? 27.5 : 25)*c,y+(major ? 27.5 : 25)*s);
          ctx.strokeStyle=major
            ? (reticleHovered ? 'rgba(255,255,255,0.68)' : 'rgba(255,255,255,0.46)')
            : 'rgba(255,255,255,0.20)';
          ctx.lineWidth=major ? 1 : .75;
          ctx.stroke();
        }
        const spin=lockedPlaying && !reducedMotion.matches ? (this.pulseTime*.00045)%(2*Math.PI) : 0;
        ctx.beginPath();
        ctx.arc(x,y,17,-.28+spin,1.58*Math.PI+spin);
        ctx.strokeStyle=reticleHovered ? '#ffffff' : 'rgba(255,255,255,0.90)';
        ctx.lineWidth=reticleHovered ? 2.1 : 1.75;
        ctx.lineCap='round';
        ctx.stroke();
        // Signature vermilion tuning dot perched in the open gap.
        const dotAngle=-.74+spin;
        ctx.fillStyle='#eb5e38';
        circle(ctx,x+17*Math.cos(dotAngle),y+17*Math.sin(dotAngle),3.3);
        ctx.fill();

      }

      ctx.textBaseline='middle';
      const used=[{x:x-34,y:y-34,w:68,h:68}];
      const overlaps=(a,b) => a.x<b.x+b.w+8 && a.x+a.w+8>b.x
        && a.y<b.y+b.h+6 && a.y+a.h+6>b.y;
      // Boxless clickable typography to the right of the reticle.
      if (radar && locked?.name) {
        const rect=this.drawRadarLockLabel(ctx,x,y,locked,reticleHovered,lockedPlaying);
        used.push(rect);
        this.labelHits.push({x,y,rect,station:locked,deep:true,isReticle:true});
      } else if (locked?.name) {
        ctx.save();
        ctx.shadowColor='rgba(0,0,0,0.92)';
        ctx.shadowBlur=8;
        const labelX=x+36;
        const maxW=Math.max(120,Math.min(250,this.width-labelX-24));
        const stateWord=lockedPlaying ? '正在播放' : '已锁定';
        const hintWord=lockedPlaying ? '' : (ui.online && ui.output==='adv' ? ' · 点击推送' : ' · 点击试听');
        const genreWord=` · ${genreLabels[locked.bucket] || '综合'}${hintWord}`;
        ctx.font='500 11px system-ui,-apple-system,sans-serif';
        ctx.fillStyle=lockedPlaying ? '#ff7c57' : '#eb7654';
        ctx.fillText(stateWord,labelX,y-10);
        const lockW=ctx.measureText(stateWord).width;
        ctx.fillStyle=reticleHovered ? 'rgba(235,244,252,0.90)' : 'rgba(205,216,226,0.72)';
        ctx.fillText(genreWord,labelX+lockW,y-10);
        const tagW=lockW+ctx.measureText(genreWord).width;
        ctx.font='500 16px system-ui,-apple-system,sans-serif';
        const shownName=clipText(ctx,locked.name,maxW);
        const nameW=Math.ceil(ctx.measureText(shownName).width);
        ctx.fillStyle=reticleHovered ? '#ffffff' : 'rgba(248,251,255,0.96)';
        ctx.fillText(shownName,labelX,y+10);
        ctx.restore();
        const lockRect={x:labelX-4,y:y-22,w:Math.max(nameW,tagW)+12,h:44};
        used.push(lockRect);
        this.labelHits.push({x,y,rect:lockRect,station:locked,deep:true,isReticle:true});
      }

      // Fade clickable boxless nearby labels in ONLY after camera settles so panning stays 100% serene.
      const alpha=this.labelAlpha || 0;
      if (alpha>.02) {
        ctx.font=radar ? '11px ui-monospace, monospace' : '400 12px system-ui,-apple-system,sans-serif';
        if (!this.settledLabels) {
          const placed=[];
          const seen=new Set([locked?.name?.trim().toLowerCase()]);
          const bounds=portrait.matches
            ? {left:12,right:this.width-12,top:148,bottom:this.height-96}
            : {left:Math.max(12,this.cx-this.width*.24),right:Math.min(this.width-12,this.cx+this.width*.24),
              top:138,bottom:this.height-66};
          const maxR=Math.min(this.width*.38,this.height*.34)**2;
          for (const hit of this.nearby) {
            const name=hit.station.name;
            const key=name?.trim().toLowerCase();
            if (!key || seen.has(key)) continue;
            if (hit.distance>maxR) break;
            if (lockedStar && Math.hypot(hit.x-lockedStar.x,hit.y-lockedStar.y)<12) continue;
            const shown=clipText(ctx,name,164);
            const w=Math.ceil(ctx.measureText(shown).width)+4;
            // Short, subtle diagonal offset like RoamDial (16-24 px diagonal tick).
            const dirs=[[1,-1],[1,1],[-1,1],[-1,-1]];
            let box;
            for (const [dx,dy] of dirs) {
              const offset=radar ? 25 : 16;
              const left=dx>0 ? hit.x+offset : hit.x-offset-w;
              const top=hit.y+dy*15-8;
              const candidate={x:left,y:top,w,h:17,dx,dy};
              if (left<bounds.left || left+w>bounds.right || top<bounds.top || top+17>bounds.bottom
                  || used.some(other => overlaps(candidate,other))) continue;
              box=candidate;
              break;
            }
            if (!box) continue;
            used.push(box);
            seen.add(key);
            placed.push({hit,box,shown,w});
            if (placed.length===5) break;
          }
          this.settledLabels=placed;
        }
        ctx.save();
        ctx.globalAlpha=alpha;
        ctx.shadowColor='rgba(0,0,0,0.95)';
        ctx.shadowBlur=6;
        for (const {hit,box,shown,w} of this.settledLabels) {
          const isHov=Boolean(hovered && sameBeacon(hovered.station,hit.station));
          const anchorX=box.dx>0 ? box.x-3 : box.x+w+3;
          const anchorY=box.y+9;
          ctx.beginPath();
          ctx.moveTo(hit.x,hit.y);
          if (radar) ctx.lineTo(hit.x+box.dx*Math.abs(anchorY-hit.y),anchorY);
          ctx.lineTo(anchorX,anchorY);
          ctx.strokeStyle=radar ? ink+(isHov ? 'ec' : '62')
            : isHov ? 'rgba(255,240,210,0.88)' : 'rgba(220,232,244,0.38)';
          ctx.lineWidth=isHov ? 1.15 : .8;
          ctx.stroke();
          ctx.fillStyle=radar ? ink+(isHov ? 'ff' : 'd4') : isHov ? '#ffffff' : 'rgba(234,242,250,0.88)';
          ctx.fillText(shown,box.x,box.y+9);
          this.labelHits.push({x:hit.x,y:hit.y,rect:box,station:hit.station,deep:true,isLabel:true});
        }
        ctx.restore();
      }
      ctx.restore();
    }

    drawSignals(now,delta) {
      const {ctx,width,height,colors,mode}=this;
      const zen=this.zen, tactical=mode==='radar';
      ctx.clearRect(0,0,width,height);
      const interest=zen ? null : hover;
      if (interest) this.hoverStation=interest;
      const before=this.hoverAmount || 0;
      const hovered=interest ? 1 : 0;
      this.hoverAmount=reducedMotion.matches ? hovered : before+(hovered-before)*(1-Math.exp(-delta/85));
      if (tactical) this.drawRadarSweep(ctx);
      else if (!zen && mode==='hybrid') this.drawTelemetry(ctx);
      const active=activeStation();
      const focused=pinned?.point ? pinned : active?.point ? active : ui.selected;
      const signal=tactical ? colors.radar : colors.signal;
      const broadcasting=active?.point && (ui.output!=='browser' ||
        !audio.paused && audio.readyState>=HTMLMediaElement.HAVE_CURRENT_DATA);
      if (broadcasting && !zen) {
        const id=active.urls.find(url => url===ui.device.url) || active.urls[0] || active.name;
        if (this.activeKey!==id) {
          this.arcOrigin=this.lastActivePoint;
          this.lastActivePoint=active.point;
          this.activeKey=id;
          if (!this.flight) this.lockAt=now;
        }
        this.drawArc(ctx,active.point,signal);
      }
      this.hits=[];
      if (this.coast) {
        ctx.lineWidth=.8;
        ctx.strokeStyle=`rgba(130,180,235,${this.coastOpacity})`;
        ctx.stroke(this.coast);
      }
      if (!zen && this.scale>=starZoom) this.drawRadioStars(ctx);
      const stations=zen || this.scale>=viewportZoom ? [] : this.beacons;
      for (const station of stations) {
        if (!station.point || sameBeacon(station,focused)) continue;
        const [x,y,z]=this.project(station.point);
        if (z<=0 || x<0 || x>width || y<0 || y>height) continue;
        this.hits.push({x,y,station});
        if (focused?.point && dot(station.point,focused.point)>.999995) continue;
        const growth=sameBeacon(station,this.hoverStation) ? this.hoverAmount : 0;
        const hub=station.count>1;
        const majorHub=station.count>=10;
        const halo=(hub ? 8 : 6)+growth*5;
        if (tactical) {
          ctx.drawImage(this.radarBlipGlow(signal),x-halo,y-halo,2*halo,2*halo);
          ctx.fillStyle=signal;
          this.radarDiamond(ctx,x,y,2.1+growth);
          ctx.strokeStyle=signal+(growth>.12 ? 'bf' : '72');
          ctx.lineWidth=.8;
          if (majorHub || growth>.04) this.radarBrackets(ctx,x,y,5.5+growth*3,2.5);
          this.drawRadarPing(ctx,x,y,1,signal);
          continue;
        }
        const color=majorHub ? '#ffd398' : colors.accent;
        ctx.globalCompositeOperation='lighter';
        ctx.drawImage(this.beaconGlow[0],x-halo,y-halo,2*halo,2*halo);
        ctx.globalCompositeOperation='source-over';
        const size=majorHub ? 1.9 : hub ? 1.65 : 1.35;
        ctx.fillStyle=color;
        circle(ctx,x,y,size);
        ctx.fill();
        if (hub || growth>.04) {
          ctx.strokeStyle=color+(growth>.12 ? 'bf' : '38');
          ctx.lineWidth=.8;
          circle(ctx,x,y,5.5+growth*3);
          ctx.stroke();
        }
        if (majorHub) {
          ctx.strokeStyle=color+'55';
          circle(ctx,x,y,8+growth*3);
          ctx.stroke();
        }
        if (growth>.04) {
          ctx.beginPath();
          ctx.moveTo(x+7,y-7);
          ctx.lineTo(x+12+growth*7,y-12-growth*7);
          ctx.lineTo(x+22+growth*7,y-12-growth*7);
          ctx.stroke();
        }
      }
      if (focused?.point && !zen && !(this.tuning && this.starById.has(focused.id))) {
        const star=this.starById.get(focused.id);
        const [gx,gy,z]=this.project(focused.point);
        const {x,y}=star || {x:gx,y:gy};
        const playing=Boolean(broadcasting && dot(active.point,focused.point)>.999995);
        if (z>0 && x>=0 && x<=width && y>=0 && y<=height && (!star || playing)) {
          if (!star) this.hits.push({x,y,station:focused});
          const aura=12+(playing ? 8*this.audioEnergy : 0);
          if (tactical) {
            ctx.drawImage(this.radarBlipGlow(signal),x-aura,y-aura,2*aura,2*aura);
            ctx.fillStyle=signal;
            this.radarDiamond(ctx,x,y,2.1);
            if (!star) this.drawRadarPing(ctx,x,y,1,signal);
          } else {
            ctx.drawImage(this.beaconGlow[1],x-aura,y-aura,2*aura,2*aura);
            ctx.fillStyle='#f6fff8';
            circle(ctx,x,y,2.1);
            ctx.fill();
          }
          this.drawLock(ctx,x,y,now,signal,playing);
        }
      }
      this.updateTuning(now,delta);
      this.drawTuning(ctx);
      if (pinned && !beaconCard.hidden) {
        const hit=this.starById.get(pinned.id) || this.hits.find(entry => sameBeacon(entry.station,pinned));
        if (hit) placeBeacon(hit);
        else if (!this.flight) closeBeacon();
      }
    }

    drawArc(ctx,point,color) {
      const {cx,cy,radius,basis} = this;
      const scale = radius/this.baseRadius;
      const east = dot(point,basis[0])*scale, north = dot(point,basis[1])*scale;
      const eastOffset = Math.abs(east)>.25 ? -.14*Math.sign(east) : -.51;
      const northOffset = north<-.25 ? .58 : -.58;
      const origin = basis[2].map((value,i) => value+
        (eastOffset*basis[0][i]+northOffset*basis[1][i])/scale);
      const length = Math.hypot(...origin);
      const previous=this.arcOrigin;
      const start=previous && dot(previous,point)<.995 && dot(previous,basis[2])>.22
        ? previous : origin.map(axis => axis/length);
      const altitude = .16+.08*(1-clamp(dot(start,point),0,1));
      const orbitAt = t => {
        const height = 1+Math.sin(Math.PI*t)*altitude;
        const ground = slerp(start,point,t);
        const east = height*dot(ground,basis[0]), north = height*dot(ground,basis[1]);
        return {
          x:cx+radius*east, y:cy-radius*north,
          visible:dot(ground,basis[2])>=0 || east*east+north*north>1,
        };
      };
      const from = orbitAt(0), to = orbitAt(1);
      const gradient = ctx.createLinearGradient(from.x,from.y,to.x,to.y);
      gradient.addColorStop(0,color+'18');
      gradient.addColorStop(.4,color+'b0');
      gradient.addColorStop(.77,'#eefff8');
      gradient.addColorStop(1,color);
      ctx.save();
      ctx.lineCap = 'round';
      ctx.lineJoin = 'round';
      ctx.globalCompositeOperation = 'lighter';
      ctx.beginPath();
      let visible = false;
      for (let i=0;i<=52;i++) {
        const p = orbitAt(i/52);
        if (p.visible) {
          if (visible) ctx.lineTo(p.x,p.y);
          else ctx.moveTo(p.x,p.y);
        }
        visible = p.visible;
      }
      ctx.strokeStyle = color+'31';
      ctx.lineWidth=3.8+3.8*this.audioEnergy;
      ctx.stroke();
      ctx.strokeStyle = gradient;
      ctx.lineWidth = 1.25;
      ctx.stroke();

      const motion = !reducedMotion.matches;
      if (motion) {
        const progress=(this.pulseTime/1590)%1;
        for (let i=6;i>=0;i--) {
          const t = progress-i*.013;
          if (t<0) continue;
          const p = orbitAt(t);
          if (!p.visible) continue;
          ctx.globalAlpha = (1-i/7)*Math.min(1,(1-progress)*22);
          ctx.drawImage(this.beaconGlow[1],p.x-7,p.y-7,14,14);
          ctx.fillStyle = '#effff9';
          circle(ctx,p.x,p.y,1.85-i*.16);
          ctx.fill();
        }
        ctx.globalAlpha = 1;
      }
      ctx.restore();
    }
  }

  const ui = {
    output:'adv', device:{}, now:{}, slots:[], tracks:[], relay:{},
    selected:null, preview:null, browserVolume:.5, browserMuted:false,
    following:false, manual:false, online:false,
  };
  let globe, pinned, hover, hoverTimer, noticeTimer, followTimer, slotSource;
  let positionTimer, positionKey, positionRequest, readoutAt=0, driftQueryAt=0;
  let pageOffset=0, stationTotal=0, randomRequest;
  let deviceStation;
  let searchTimer, searchRequest, searchOffset=0, searchTotal=0, banks;
  let previewAttempt=0, fft, audioContext, audioSource, spectrumData;
  let lastSpectrum=0, fftAt=0, energyTarget=0, lastHistoryCheck=0, reconnectCheck;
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
    const bucket=station.bucket ?? station.b;
    return {
      id:station.id, name:station.name || station.n || station.url,
      city:station.city, country:station.country || station.cc, cc:station.cc || station.country,
      genre:station.genre || station.g, bucket:stationColors[bucket] ? bucket : 0, bitrate:station.bitrate ?? station.br ?? 128,
      urls:station.urls || station.u || (station.url ? [station.url] : []),
      lon, lat, timezone:station.timezone, slot:station.slot, count:station.c ?? station.cluster ?? 1,
      point:Number.isFinite(lon) && Number.isFinite(lat) ? vector(lon,lat) : null,
    };
  }

  function activeStation() {
    if (ui.output==='browser' && ui.preview) return ui.preview;
    if (ui.output!=='adv' || !ui.online || !ui.device.playing) return null;
    if (ui.selected?.point && ui.selected.urls.includes(ui.device.url)) return ui.selected;
    return deviceStation || globe.beacons.find(station => station.urls.includes(ui.device.url));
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

  function selectStation(station,{keepOrbit=false}={}) {
    ui.selected=station;
    if (ui.following || keepOrbit) return;
    if (station.point) {
      globe.flyToCity(station.lon,station.lat);
    } else if (station.slot && (station.id || station.name)) {
      const inputAt=globe.lastInput;
      // ADV presets store stream metadata. Recover the position from the catalog.
      const lookup=station.id
        ? '/api/remote/stations?'+new URLSearchParams({id:station.id})
        : '/api/remote/search?'+new URLSearchParams({q:station.name});
      api(lookup).then(({stations}) => {
        const match=stations.find(entry => station.id===entry.id ||
          entry.urls.some(url => station.urls.includes(url)));
        if (!match) return;
        const {point,lon,lat}=normalize(match);
        if (!point) return;
        Object.assign(station,{point,lon,lat});
        if (ui.selected===station && !ui.following && globe.lastInput===inputAt) globe.flyToCity(lon,lat);
      }).catch(() => {});
    }
  }

  async function playStation(station,output=ui.output,options) {
    selectStation(station,options);
    if (output==='browser') await playPreview(station);
    else await sendToADV(station,{slot:station.slot});
  }

  function stationCard(station,{focus=false,clear=false,keepOrbit=false,label=station.name}={}) {
    const card = element('article',null,'station');
    const name = button(label || 'Unnamed station',() => playStation(station,ui.output,{keepOrbit}),'Play on selected output');
    name.className='station-main';
    name.disabled=!station.urls.length;
    card.append(name,element('small',[station.city,station.country,station.genre,
      station.bitrate ? station.bitrate+' kbps' : ''].filter(Boolean).join(' · ')));
    const controls = element('div',null,'mini-actions');
    controls.append(
      button('Preview',() => playStation(station,'browser',{keepOrbit})),
      button('Send to ADV',() => { selectStation(station,{keepOrbit}); return sendToADV(station); }),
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
    globe.cancelFlight();
    globe.resetTuning();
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
      const target=globe.target;
      if (target.lon!==wrap(lon) || target.lat!==clamp(lat,-89.8,89.8) || target.level!==clamp(zoom,0,maxLevel)) {
        globe.flyTo(lon,lat,zoom,{lock:false});
      }
    }
  }

  function renderFollow() {
    toggle('follow',ui.following);
    $('follow').lastChild.textContent=ui.following && ui.manual ? ' Follow paused' : ' Follow ADV';
  }

  function updateOrbit(camera,now) {
    const {lon,lat,level}=camera;
    if (now-readoutAt>70 || !readoutAt) {
      readoutAt=now;
      const signed=(value,positive,negative) => Math.abs(value).toFixed(1)+'°'+(value>=0 ? positive : negative);
      $('coordinates').textContent=`${signed(lat,'N','S')}  ${signed(lon,'E','W')}`;
      $('zoom-label').textContent=globe.scale.toFixed(1)+'×';
      $('zoom-out').disabled=level<.005;
      $('zoom-in').disabled=level>maxLevel-.005;
    }
    const deep=globe.scale>=viewportZoom;
    if (deep!==globe.deep) {
      globe.deep=deep;
      document.querySelector('.pager').hidden=deep;
      if (!deep) {
        globe.viewportStations=[];
        globe.viewportTotal=0;
        globe.viewportLoaded=false;
      }
    }
    if (globe.zen || globe.flight) {
      if (positionTimer || positionRequest) {
        clearTimeout(positionTimer);
        positionTimer=null;
        positionRequest?.abort();
        positionKey=null;
      }
      return;
    }
    if (globe.drifting) {
      if (now-driftQueryAt<2500 || pageOffset>0) return;
      driftQueryAt=now;
    }
    // The API takes a spherical cap. Enclose the farthest corner of the orthographic viewport.
    const corner=Math.hypot(Math.max(globe.cx,globe.width-globe.cx),Math.max(globe.cy,globe.height-globe.cy));
    const radius=clamp(Math.asin(Math.min(1,corner/globe.radius))/radians,.4,55);
    const key=deep
      ? ['viewport',lon.toFixed(2),lat.toFixed(2),radius.toFixed(1)].join('/')
      : ['hubs',lon.toFixed(2),lat.toFixed(2),Math.round(level)].join('/');
    if (key===positionKey) return;
    positionKey=key;
    pageOffset=0;
    clearTimeout(positionTimer);
    positionRequest?.abort();
    positionTimer=setTimeout(action(() => {
      positionTimer=null;
      return deep ? requestViewport(radius) : requestBeacons();
    }),globe.drifting ? 0 : deep ? 140 : 180);
  }

  async function requestPosition(path,query) {
    positionRequest?.abort();
    const request=positionRequest=new AbortController();
    try {
      const result=await api(path+'?'+query,undefined,request.signal);
      if (!request.signal.aborted) return result;
    } finally {
      if (positionRequest===request) positionRequest=null;
    }
  }

  async function requestViewport(radius) {
    const {lon,lat}=globe.camera;
    const q=new URLSearchParams({lon:lon.toFixed(3),lat:lat.toFixed(3),radius:radius.toFixed(2),limit:320});
    const result=await requestPosition('/api/remote/viewport',q);
    if (!result || !globe.deep) return;
    globe.viewportTotal=result.total;
    globe.viewportStations=result.stations.map(item => ({...normalize(item),detailsLoaded:true}))
      .filter(station => station.point);
    globe.viewportLoaded=true;
    globe.settledLabels=null;
    globe.invalidate=true;
  }

  function renderBeaconPage() {
    $('previous-beacons').disabled=pageOffset===0;
    $('next-beacons').disabled=pageOffset+24>=stationTotal;
    $('beacon-page').textContent=stationTotal ? `${pageOffset+1}–${Math.min(stationTotal,pageOffset+24)}` : '—';
  }

  async function requestBeacons() {
    const {lon,lat,level}=globe.camera;
    const q=new URLSearchParams({lon:lon.toFixed(3),lat:lat.toFixed(3),zoom:Math.round(level),offset:pageOffset,limit:24});
    const result=await requestPosition('/api/device/region',q);
    if (!result || globe.deep) return;
    stationTotal=result.total;
    globe.beacons=result.stations.map(normalize);
    renderBeaconPage();
  }

  async function pageBeacons(delta) {
    if (globe.deep) return;
    const requested = pageOffset+delta*24;
    if (requested<0 || requested>=stationTotal) return;
    clearTimeout(positionTimer);
    positionTimer=null;
    pageOffset=requested;
    closeBeacon();
    await requestBeacons();
  }

  function isActivelyListening() {
    if (ui.output==='browser') return Boolean(ui.preview && !audio.paused);
    return Boolean(ui.online && ui.device.playing);
  }

  async function tuneLockedStation(station) {
    if (!station) return;
    await loadStationDetails(station);
    if (!station.urls?.length) return;
    const output=(ui.output==='adv' && !ui.online) ? 'browser' : ui.output;
    await playStation(station,output,{keepOrbit:true});
  }

  let detentTuneTimer;
  function onDialDetent(station) {
    if (!station || !isActivelyListening()) return;
    const active=activeStation();
    if (active && sameBeacon(active,station)) return;
    clearTimeout(detentTuneTimer);
    detentTuneTimer=setTimeout(action(() => {
      if (sameBeacon(globe.locked,station) && isActivelyListening()) {
        return tuneLockedStation(station);
      }
    }),260);
  }

  function stepTuning(direction) {
    const stations=globe.tuneOrder ||= globe.nearby.map(hit => hit.station);
    if (!stations.length) {
      globe.tuneOrder=null;
      return false;
    }
    const current=stations.findIndex(station => sameBeacon(station,globe.locked));
    const index=current<0 ? (direction>0 ? 0 : stations.length-1)
      : (current+direction+stations.length)%stations.length;
    const station=stations[index];
    closeBeacon();
    globe.locked=globe.explicitLock=station;
    globe.settledLabels=null;
    globe.snapped=true;
    if (ui.following) {
      ui.manual=true;
      renderFollow();
      endManualOrbit();
    }
    globe.flyToTunedStation(station,340);
    onDialDetent(station);
    return true;
  }

  function placeBeacon({x,y,deep}) {
    const {offsetWidth:w,offsetHeight:h}=beaconCard;
    if (deep && globe.tuning && globe.reticle) {
      // Dock compact card cleanly below the watch-dial reticle so the reticle and right-side title stay clear.
      beaconCard.style.left=clamp(globe.reticle.x-w/2,8,globe.width-w-8)+'px';
      beaconCard.style.top=clamp(globe.reticle.y+46,portrait.matches ? 117 : 81,globe.height-h-54)+'px';
      return;
    }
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

  function renderBeacon(station,keepOrbit) {
    $('beacon-time').textContent=beaconTime(station);
    const card = stationCard(station,{focus:true,keepOrbit});
    if (station.count>1) {
      card.lastElementChild.before(element('small',station.count.toLocaleString()+' stations in this hotspot','beacon-count'));
    }
    $('beacon-station').replaceChildren(card);
  }

  async function loadStationDetails(station) {
    if (!station.id || station.detailsLoaded) return;
    station.detailsRequest ||= api('/api/remote/stations?'+new URLSearchParams({id:station.id}))
      .then(({stations:[full]}) => {
        if (!full) return;
        const {lon,lat,point,count,bucket}=station;
        Object.assign(station,normalize(full),{lon,lat,point,count,bucket,detailsLoaded:true});
      }).finally(() => { station.detailsRequest=null; });
    await station.detailsRequest;
  }

  async function showBeacon(hit) {
    const station=globe.stationAt(hit);
    if (station.name) {
      renderBeacon(station,hit.deep);
      beaconCard.hidden=false;
      placeBeacon(hit);
    }
    await loadStationDetails(station);
    if (station.name && (hover===station || pinned===station)) {
      renderBeacon(station,hit.deep);
      beaconCard.hidden=false;
      placeBeacon(globe.starById.get(station.id) || hit);
    }
  }

  function hoverBeacon(hit) {
    if (globe.zen || pinned) return;
    clearTimeout(hoverTimer);
    if (!hit || hit.deep) {
      if (hover) hoverTimer=setTimeout(closeBeacon,310);
      return;
    }
    if (sameBeacon(hit.station,hover)) return;
    hover=hit.station;
    action(showBeacon)(hit);
  }

  function selectBeacon(hit) {
    if (globe.zen) return;
    if (!hit) { closeBeacon(); return; }
    const station=globe.stationAt(hit);
    if (!hit.deep && sameBeacon(pinned,station)) { closeBeacon(); return; }
    clearTimeout(hoverTimer);
    pinned=station;
    if (hit.deep) {
      globe.tuneOrder=null;
      globe.locked=globe.explicitLock=station;
      globe.settledLabels=null;
      globe.snapped=true;
      if (hit.isReticle) {
        // Clicking the reticle or locked title tunes & plays immediately!
        action(() => tuneLockedStation(station))();
      } else {
        // Clicking any nearby label or star smoothly glides the watch-dial reticle right onto it.
        if (ui.following) {
          ui.manual=true;
          renderFollow();
          endManualOrbit();
        }
        globe.flyToTunedStation(station,360);
        if (isActivelyListening()) action(() => tuneLockedStation(station))();
      }
    } else if (pinned.point && !ui.following) globe.flyToCity(pinned.lon,pinned.lat);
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
    $('play').setAttribute('aria-label',$('play').title);
    $('zen-play').textContent=$('play').textContent;
    $('zen-play').setAttribute('aria-label',$('play').title);
    $('zen-station').textContent=$('station-name').textContent;
    $('zen-track').textContent=title || '';
    $('zen-track').hidden=!title;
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

  function sampleAudio(now) {
    const preview=ui.output==='browser' && ui.preview && !audio.paused && audio.readyState>=2;
    if (preview && fft) {
      if (now-fftAt>=32) {
        fftAt=now;
        fft.getByteFrequencyData(spectrumData);
        let power=0;
        for (let i=1;i<=30;i++) power+=spectrumData[i]*(i<8 ? 2 : 1);
        energyTarget=power/(37*255);
      }
      return energyTarget;
    }
    if (ui.output==='adv' && ui.online && ui.device.playing) {
      return .24+.11*Math.sin(now*.0023)+.065*Math.sin(now*.0051+.9);
    }
    return 0;
  }

  function drawSpectrum(now) {
    if (now-lastSpectrum<32 || globe.zen || !$('twin').open) return;
    lastSpectrum=now;
    const preview=ui.output==='browser' && ui.preview && !audio.paused;
    const adv=ui.output==='adv' && ui.online && ui.device.playing;
    const {width,height}=spectrum.canvas;
    spectrum.clearRect(0,0,width,height);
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
    const location=ui.now.location;
    deviceStation=location ? normalize({...location,url:ui.device.url,name:ui.device.station || ui.now.station})
      : null;
    advanceClock();
    if (randomRequest && Date.now()-randomRequest.at>15000) randomRequest=null;
    if (randomRequest && ui.online && ui.device.playing &&
        (ui.device.url!==randomRequest.url || !randomRequest.playing)) {
      randomRequest=null;
      const {lon,lat}=deviceStation || ui.device;
      if (!ui.following && [lon,lat].every(Number.isFinite)) globe.flyToCity(lon,lat);
    }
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
      const {url,playing}=ui.device;
      const request={url,playing,at:Date.now()};
      randomRequest=request;
      try { await command({cmd:'random'}); }
      catch (error) {
        if (randomRequest===request) randomRequest=null;
        throw error;
      }
      return;
    }
    const {station}=await api('/api/device/random');
    if (!station) throw new Error('No random station available');
    await playStation(normalize(station),'browser');
  }

  const styleButtons=document.querySelectorAll('[data-globe-style]');
  const zenPanels=[...workspace.querySelectorAll('.masthead,.readout,.map-strip,.panels')];
  const stylePreference='roamer.globeStyleV2';

  function setGlobeStyle(mode,persist=true) {
    const previous=globe.mode;
    globe.mode=modes.includes(mode) ? mode : 'orbital';
    if (previous!==globe.mode && (previous==='radar' || globe.mode==='radar')) globe.settledLabels=null;
    workspace.dataset.style=globe.mode;
    styleButtons.forEach(button => button.setAttribute('aria-pressed',
      String(button.dataset.globeStyle===globe.mode)));
    if (persist) {
      try { localStorage.setItem(stylePreference,globe.mode); } catch {}
    }
    if (globe.earth) globe.earth.canvas.hidden=globe.mode==='radar';
    globe.drawSpace(globe.sceneCtx);
    globe.invalidate=true;
  }

  function setZen(show) {
    if (show===globe.zen) return;
    globe.zen=show;
    workspace.dataset.zen=String(show);
    toggle('zen',show);
    zenPanels.forEach(panel => panel.inert=show);
    $('zen-controls').inert=!show;
    closeBeacon();
    globe.interact();
    globe.setLayout();
    const target=globe.target;
    if (show) {
      globe.beforeZenLevel=target.level;
      if (target.level>0) globe.flyTo(target.lon,target.lat,0,{lock:false});
    } else if (globe.beforeZenLevel!==target.level) {
      globe.flyTo(target.lon,target.lat,globe.beforeZenLevel,{lock:false});
    }
    requestAnimationFrame(() => {
      if (globe.zen===show) (show ? globe.canvas : $('zen')).focus({preventScroll:true});
    });
  }

  globe=new OrbitalGlobe($('globe'));
  globe.setPalette();
  let savedMode;
  try { savedMode=localStorage.getItem(stylePreference); } catch {}
  setGlobeStyle(savedMode,false);
  styleButtons.forEach(button => button.onclick=() => setGlobeStyle(button.dataset.globeStyle));
  $('zen').onclick=() => setZen(true);
  $('zen-exit').onclick=() => setZen(false);
  $('zen-play').onclick=() => $('play').click();
  $('zen-random').onclick=() => $('random').click();
  for (const event of ['pointerdown','wheel','keydown']) {
    document.addEventListener(event,() => globe.interact(),{capture:true,passive:true});
  }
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
    globe.interact();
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
  $('home').onclick=() => { beginManualOrbit(); globe.flyTo(home.lon,home.lat,home.level); endManualOrbit(); };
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
      if (globe.zen) setZen(false);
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
        || (event.target.closest?.('input,select,textarea') || event.target.isContentEditable) || $('slot-dialog').open) return;
    const key=event.key.toLowerCase();
    if (key==='escape') {
      if (globe.zen) setZen(false);
      else closeBeacon();
    }
    if (key==='enter' && globe.tuning && globe.locked && !event.target.closest?.('button,a,summary')) {
      event.preventDefault();
      const station=globe.locked;
      await loadStationDetails(station);
      if (station.urls.length) await playStation(station,ui.output,{keepOrbit:true});
    }
    if (key==='b' && !globe.zen) await pageBeacons(event.shiftKey ? -1 : 1);
    if (key==='v') setGlobeStyle(modes[(modes.indexOf(globe.mode)+1)%modes.length]);
    if (key==='f') setZen(!globe.zen);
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
  action(async () => globe.setStations(await api('/api/remote/globe')))();
  if (!globe.earth) action(async () => globe.setLights(await api('/api/geo/lights')))();
  action(requestSearch)();
})().catch(error => {
  const notice=document.getElementById('notice');
  notice.textContent=error.message;
  notice.hidden=false;
});
