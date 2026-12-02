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
  const zoomScales = [1, 1.10, 1.31, 2.02, 3.60, 7.13, 14.1, 27];
  const mapScale = level => {
    if (level<0) return 1.32**level;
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
    ctx.fillStyle = '#fff';
    for (const {geometry} of land.features) {
      const shapes = geometry.type==='MultiPolygon' ? geometry.coordinates : [geometry.coordinates];
      for (const shape of shapes) {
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
    const dots = [];
    for (let lat=-86;lat<=86;lat+=2.1) {
      const count = Math.max(1,Math.round(360*Math.cos(lat*radians)/2.1));
      const y = Math.floor((90-lat)/180*atlas.height);
      for (let i=0;i<count;i++) {
        const x = Math.floor((i+.5)/count*atlas.width);
        if (data[4*(y*atlas.width+x)+3]>150) dots.push(vector((i+.5)/count*360-180,lat));
      }
    }
    return dots;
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
    uniform float radius, cloudShift;
    uniform vec3 east, north, forward, sun;
    uniform sampler2D dayMap, nightMap, clouds, specMap;
    const float pi = 3.14159265359;

    float cityIntensity(vec2 uv) {
      vec3 sampleColor = texture2D(nightMap,uv).rgb;
      // Clean 4K Black Marble has pitch-black oceans/land and crisp warm-gold city filaments.
      return max(max(sampleColor.r,sampleColor.g),sampleColor.b*0.7);
    }

    float cloudDensity(vec2 uv) {
      vec4 sampleColor = texture2D(clouds,uv);
      float raw = sampleColor.r*sampleColor.a;
      // Strip faint ocean floor in daily satellite JPEGs so only crisp real clouds appear.
      return smoothstep(0.16,0.88,raw);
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
      vec2 uv=vec2(fract(atan(world.x,world.z)/(2.0*pi)+0.5),
                   0.5-asin(clamp(world.y,-1.0,1.0))/pi);
      float light=dot(normal,sun);
      float dayFactor=smoothstep(-0.14,0.22,light);
      float nightMask=1.0-smoothstep(-0.12,0.14,light);
      float ocean=texture2D(specMap,uv).r;
      vec2 cloudUV=uv+vec2(cloudShift,0.0);
      float vapor=cloudDensity(cloudUV);

      vec3 night=mix(vec3(0.025,0.048,0.115),vec3(0.008,0.018,0.055),ocean);
      night+=vec3(0.031,0.060,0.110)*pow(vapor,0.84);
      vec3 color=night*(1.0-dayFactor);
      if (dayFactor>0.0) {
        vec3 albedo=pow(texture2D(dayMap,uv).rgb,vec3(1.11))*vec3(0.91,0.96,1.04);
        float shadow=cloudDensity(cloudUV+vec2(-0.0015,0.0015));
        vec3 day=albedo*(1.0-0.23*shadow)*(0.47+0.53*sqrt(max(light,0.0)));
        day=mix(day,vec3(0.83,0.89,0.96)*(0.52+0.48*max(light,0.0)),0.81*pow(vapor,1.15));
        float glint=pow(max(reflect(-sun,normal).z,0.0),42.0)*ocean;
        day+=vec3(0.22,0.31,0.41)*glint*(1.0-vapor)*smoothstep(0.10,0.52,light);
        color+=day*dayFactor;
      }
      if (nightMask>0.0) {
        float raw=cityIntensity(uv);
        // Preserve diamond-sharp coastal webs and pinpoint towns without blowing out midtones.
        float pinpoint=pow(smoothstep(0.03,0.96,raw),1.16);
        vec2 d=vec2(0.65/4096.0,0.65/2048.0);
        float microHalo=0.25*(
          cityIntensity(uv+vec2(d.x,0.0))+cityIntensity(uv-vec2(d.x,0.0))+
          cityIntensity(uv+vec2(0.0,d.y))+cityIntensity(uv-vec2(0.0,d.y))
        );
        vec3 warmAmber=vec3(1.0,0.72,0.30);
        vec3 hotCore=vec3(1.0,0.96,0.86);
        vec3 gold=mix(warmAmber,hotCore,smoothstep(0.45,0.95,pinpoint));
        float aura=pow(smoothstep(0.22,1.0,microHalo),2.1)*0.20;
        color+=(gold*(pinpoint*1.32)+vec3(1.0,0.64,0.22)*aura)*nightMask;
      }
      float twilight=(light+0.10)*8.0;
      color+=vec3(0.017,0.044,0.10)*exp(-twilight*twilight);

      float fresnel=pow(1.0-depth,3.0)*smoothstep(-0.22,0.55,light);
      color+=vec3(0.11,0.28,0.61)*fresnel;
      color=mix(color,vec3(0.72,0.88,1.0),pow(1.0-depth,18.0)*limbDay*0.88);
      float alpha=mix(halo,1.0,edge);
      gl_FragColor=vec4(mix(air,color,edge/max(alpha,0.001)),alpha);
    }`;

  class EarthSurface {
    constructor(canvas,gl,webgl2,invalidate) {
      this.canvas=canvas;
      this.gl=gl;
      this.webgl2=webgl2;
      this.invalidate=invalidate;
      this.images=[];
      this.initialize();
      canvas.addEventListener('webglcontextlost',event => event.preventDefault());
      canvas.addEventListener('webglcontextrestored',() => {
        this.initialize();
        this.invalidate();
      });
      Promise.all([
        '/remote/textures/earth_day.jpg',
        '/remote/textures/earth_night.jpg',
        '/remote/textures/clouds-live.jpg',
        '/remote/textures/earth_spec.jpg',
      ].map(async src => {
        const image=new Image();
        image.src=src;
        await image.decode();
        return image;
      })).then(images => {
        this.images=images;
        if (!gl.isContextLost()) this.uploadTextures();
        this.invalidate();
      }).catch(error => report('Earth texture loading failed · '+error.message));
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
      this.uniforms=Object.fromEntries(['center','pixelScale','radius','cloudShift','east','north',
        'forward','sun'].map(name => [name,gl.getUniformLocation(program,name)]));
      this.samplers=['dayMap','nightMap','clouds','specMap'].map(name => gl.getUniformLocation(program,name));
      if (this.images.length) this.uploadTextures();
    }

    uploadTextures() {
      const gl=this.gl;
      const aniso=gl.getExtension('EXT_texture_filter_anisotropic') ||
        gl.getExtension('WEBKIT_EXT_texture_filter_anisotropic');
      const maxAniso=aniso ? Math.min(8,gl.getParameter(aniso.MAX_TEXTURE_MAX_ANISOTROPY_EXT)) : 0;
      gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL,false);
      this.images.forEach((image,unit) => {
        gl.activeTexture(gl.TEXTURE0+unit);
        gl.bindTexture(gl.TEXTURE_2D,gl.createTexture());
        gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,image);
        gl.generateMipmap(gl.TEXTURE_2D);
        gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,gl.LINEAR_MIPMAP_LINEAR);
        gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MAG_FILTER,gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_WRAP_S,gl.REPEAT);
        gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_WRAP_T,gl.CLAMP_TO_EDGE);
        if (aniso && maxAniso>1) gl.texParameterf(gl.TEXTURE_2D,aniso.TEXTURE_MAX_ANISOTROPY_EXT,maxAniso);
        gl.uniform1i(this.samplers[unit],unit);
      });
    }

    draw(view) {
      const {gl,uniforms:u,canvas}=this;
      if (!this.images.length || gl.isContextLost()) return;
      const {cx,cy,radius,width,height,basis,viewSun,cloudShift}=view;
      const sx=canvas.width/width, sy=canvas.height/height;
      gl.viewport(0,0,canvas.width,canvas.height);
      gl.uniform2f(u.center,cx*sx,canvas.height-cy*sy);
      gl.uniform2f(u.pixelScale,sx,sy);
      gl.uniform1f(u.radius,radius);
      gl.uniform1f(u.cloudShift,cloudShift);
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
      this.dots = [];
      this.beacons = [];
      this.hits = [];
      this.invalidate = true;
      this.mode='orbital';
      this.lastInput=performance.now();
      this.motionTime=0;
      this.pulseTime=0;
      this.cloudShift=0;
      this.audioEnergy=0;
      this.graticules=[15,30].map(step => {
        const lines=[];
        for (let lat=-75;lat<=75;lat+=step) {
          lines.push(Array.from({length:121},(_,i) => vector(i*3-180,lat)));
        }
        for (let lon=-180;lon<180;lon+=step) {
          lines.push(Array.from({length:61},(_,i) => vector(lon,i*3-90)));
        }
        return lines;
      });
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
        this.cx=end.cx;
        this.cy=end.cy;
        this.baseRadius=end.radius;
        this.layoutFlight=null;
      } else {
        this.layoutFlight={start:{cx:this.cx,cy:this.cy,radius:this.baseRadius},end,elapsed:0};
      }
      this.invalidate=true;
    }

    setLand(land) {
      this.dots=landAtlas(land);
      if (!this.earth) this.land=ringsFrom(land);
      this.invalidate = true;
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
      this.target.level = clamp(this.target.level+amount,0,7);
    }

    flyToCity(lon,lat,destLevel=Math.max(3.2,this.target.level)) {
      this.flyTo(lon,lat,destLevel,{city:true});
    }

    flyTo(lon,lat,level,{lock=true,city=false}={}) {
      this.interact();
      this.velocity = [0,0];
      this.target = {lon:wrap(lon),lat:clamp(lat,-89.8,89.8),level:clamp(level,0,7)};
      const from=vector(this.camera.lon,this.camera.lat);
      const to=vector(this.target.lon,this.target.lat);
      const distance=Math.acos(clamp(dot(from,to),-1,1))/radians;
      const duration=city ? 1750 : clamp(470+distance*6+Math.abs(level-this.camera.level)*50,470,1550);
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
      canvas.addEventListener('pointerleave',() => hoverBeacon());
      canvas.addEventListener('wheel',event => {
        event.preventDefault();
        beginManualOrbit();
        this.zoom(-clamp(event.deltaY,-185,185)*.004);
        endManualOrbit();
      },{passive:false});
      const orbitKey=event => {
        if (event.defaultPrevented || event.altKey || event.ctrlKey || event.metaKey) return;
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
        if (!this.flight || !event.key.startsWith('Arrow') ||
            event.target.closest?.('input,select,textarea,[contenteditable]') || $('slot-dialog').open) return;
        orbitKey(event);
      });
    }

    advance(delta,now) {
      if (this.layoutFlight) {
        const flight=this.layoutFlight;
        flight.elapsed+=delta;
        const t=reducedMotion.matches ? 1 : smoothstep(0,420,flight.elapsed);
        this.cx=flight.start.cx+(flight.end.cx-flight.start.cx)*t;
        this.cy=flight.start.cy+(flight.end.cy-flight.start.cy)*t;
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
        this.radius=this.baseRadius*mapScale(this.camera.level);
        this.basis = viewBasis(this.camera.lon,this.camera.lat);
        this.viewSun = this.basis.map(axis => dot(axis,this.sun));
        if (!this.earth && this.mode!=='radar') this.projectLights();
        if (this.mode!=='orbital') this.cacheTelemetry();
        this.drawEarth();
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
      for (const [x,y,size,opacity] of [[.46,.47,.55,'24'],[.68,.28,.42,'1a'],[.26,.79,.32,'12']]) {
        const haze=ctx.createRadialGradient(width*x,height*y,0,width*x,height*y,Math.max(width,height)*size);
        haze.addColorStop(0,colors.dust+opacity);
        haze.addColorStop(.46,colors.dust+'09');
        haze.addColorStop(1,colors.dust+'00');
        ctx.fillStyle=haze;
        ctx.fillRect(0,0,width,height);
      }
      const tone=.69;
      for (const [u,v,size,brightness,tint] of this.stars) {
        const x=u*width,y=v*height;
        const radius=.25+size**4*.82;
        const alpha=(.12+.65*brightness**2)*tone;
        ctx.fillStyle=tint>.83 ? '#ffe0b5' : tint<.43 ? '#9ebce9' : '#e2e9f4';
        if (size>.92 && brightness>.79) {
          ctx.globalAlpha=alpha*.12;
          circle(ctx,x,y,3);
          ctx.fill();
        }
        ctx.globalAlpha=alpha;
        circle(ctx,x,y,radius);
        ctx.fill();
      }
      ctx.globalAlpha=1;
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
      for (const line of this.graticules[mode==='radar' ? 0 : 1]) {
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
      this.dotPaths=[new Path2D(),new Path2D(),new Path2D()];
      if (mode==='radar') {
        for (const point of this.dots) {
          const depth=dot(point,basis[2]);
          if (depth<.035) continue;
          const x=cx+radius*dot(point,basis[0]), y=cy-radius*dot(point,basis[1]);
          if (x<0 || y<0 || x>width || y>height) continue;
          const band=depth>.67 ? 2 : depth>.29 ? 1 : 0;
          const size=clamp(radius*.00265,.68,1.35)*(0.53+band*.235);
          this.dotPaths[band].rect(Math.round(x)-size,Math.round(y)-size,2*size,2*size);
        }
      }
    }

    drawTelemetry(ctx) {
      const {cx,cy,radius,baseRadius,colors,mode,motionTime}=this;
      const tactical=mode==='radar';
      const ink=colors.radar;
      ctx.save();
      ctx.strokeStyle=ink+(tactical ? '39' : '14');
      ctx.lineWidth=.66;
      ctx.stroke(this.grid);
      if (!tactical) { ctx.restore(); return; }
      this.dotPaths.forEach((path,i) => {
        ctx.fillStyle=ink+['47','82','b7'][i];
        ctx.fill(path);
      });
      if (radius>baseRadius*1.7) { ctx.restore(); return; }

      const bezel=radius+9;
      for (const [offset,opacity] of [[-4,'57'],[7,'43']]) {
        ctx.strokeStyle=ink+opacity;
        circle(ctx,cx,cy,bezel+offset);
        ctx.stroke();
      }
      for (const [step,length,opacity] of [[3,2,'56'],[15,5,'b5']]) {
        ctx.strokeStyle=ink+opacity;
        ctx.beginPath();
        const inner=bezel+5-length, outer=bezel+5;
        for (let degrees=0;degrees<360;degrees+=step) {
          if (step===3 && degrees%15===0) continue;
          const c=Math.cos(degrees*radians), s=Math.sin(degrees*radians);
          ctx.moveTo(cx+inner*c,cy+inner*s);
          ctx.lineTo(cx+outer*c,cy+outer*s);
        }
        ctx.stroke();
      }
      if (!reducedMotion.matches) {
        const angle=this.pulseTime*.00042;
        const sweep=ctx.createConicGradient(angle,cx,cy);
        sweep.addColorStop(0,'transparent');
        sweep.addColorStop(.83,'transparent');
        sweep.addColorStop(.987,ink+'21');
        sweep.addColorStop(1,ink+'39');
        ctx.fillStyle=sweep;
        circle(ctx,cx,cy,radius);
        ctx.fill();
        ctx.strokeStyle=ink+'56';
        ctx.beginPath();
        ctx.arc(cx,cy,bezel+7,angle-.34,angle);
        ctx.stroke();
      }

      for (const [index,tilt,minor,offset] of [[0,-.38,.39,.19],[1,.61,.61,.52]]) {
        const c=Math.cos(tilt),s=Math.sin(tilt);
        const orbit=phase => {
          const u=(1.13+index*.035)*Math.cos(phase), v=minor*Math.sin(phase);
          return [u*c-v*s,u*s+v*c];
        };
        for (const front of [false,true]) {
          ctx.beginPath();
          let connected=false;
          for (let i=0;i<=72;i++) {
            const angle=i*Math.PI/72+Number(front)*Math.PI;
            const [x,y]=orbit(angle);
            if (!front && x*x+y*y<1) { connected=false; continue; }
            if (connected) ctx.lineTo(cx+radius*x,cy+radius*y);
            else ctx.moveTo(cx+radius*x,cy+radius*y);
            connected=true;
          }
          ctx.strokeStyle=ink+(front ? '62' : '31');
          ctx.stroke();
        }
        const travel=(offset+motionTime*(index ? -.000026 : .000042)+1000)%1*Math.PI*2;
        const [east,north]=orbit(travel);
        if (travel>=Math.PI || east*east+north*north>=1) {
          const x=cx+radius*east,y=cy+radius*north;
          ctx.drawImage(this.beaconGlow[1],x-8,y-8,16,16);
          ctx.fillStyle=ink;
          ctx.fillRect(x-1.5,y-1.5,3,3);
        }
      }
      ctx.restore();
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

    drawSignals(now,delta) {
      const {ctx,width,height,colors,mode}=this;
      const zen=this.zen, tactical=mode==='radar';
      ctx.clearRect(0,0,width,height);
      const interest=zen ? null : hover;
      if (interest) this.hoverPoint=interest.point;
      const before=this.hoverAmount || 0;
      const hovered=interest ? 1 : 0;
      this.hoverAmount=reducedMotion.matches ? hovered : before+(hovered-before)*(1-Math.exp(-delta/85));
      if (tactical) {
        const {cx,cy,radius}=this;
        const matte=ctx.createRadialGradient(cx,cy,radius*.08,cx,cy,radius);
        matte.addColorStop(0,colors['radar-base']);
        matte.addColorStop(1,colors['radar-base']+'82');
        ctx.fillStyle=matte;
        circle(ctx,cx,cy,radius);
        ctx.fill();
      }
      if (tactical || !zen && mode==='hybrid') this.drawTelemetry(ctx);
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
      const stations=zen ? [] : this.beacons;
      for (const station of stations) {
        if (!station.point) continue;
        const [x,y,z]=this.project(station.point);
        if (z<=0 || x<0 || x>width || y<0 || y>height) continue;
        this.hits.push({x,y,station});
        if (focused?.point && dot(station.point,focused.point)>.999995) continue;
        const growth=station.point===this.hoverPoint ? this.hoverAmount : 0;
        const color=tactical ? colors.radar : colors.accent;
        const hub=station.count>1;
        const halo=(hub ? 8 : 6)+growth*5;
        ctx.globalCompositeOperation='lighter';
        ctx.drawImage(this.beaconGlow[0],x-halo,y-halo,2*halo,2*halo);
        ctx.globalCompositeOperation='source-over';
        const size=hub ? (tactical ? 2 : 1.65) : 1.35;
        ctx.fillStyle=color;
        if (tactical) {
          ctx.save();
          ctx.translate(x,y);
          ctx.rotate(Math.PI/4);
          ctx.fillRect(-size,-size,2*size,2*size);
          ctx.restore();
        } else {
          circle(ctx,x,y,size);
          ctx.fill();
        }
        if (hub || growth>.04) {
          ctx.strokeStyle=color+(growth>.12 ? 'bf' : tactical ? '6c' : '38');
          ctx.lineWidth=.8;
          circle(ctx,x,y,5.5+growth*3);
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
      if (focused?.point && !zen) {
        const [x,y,z]=this.project(focused.point);
        if (z>0 && x>=0 && x<=width && y>=0 && y<=height) {
          if (!zen && !this.hits.some(entry => entry.station.id && entry.station.id===focused.id)) {
            this.hits.push({x,y,station:focused});
          }
          const playing=Boolean(broadcasting && dot(active.point,focused.point)>.999995);
          const aura=12+(playing ? 8*this.audioEnergy : 0);
          ctx.drawImage(this.beaconGlow[1],x-aura,y-aura,2*aura,2*aura);
          ctx.fillStyle='#f6fff8';
          circle(ctx,x,y,2.1);
          ctx.fill();
          this.drawLock(ctx,x,y,now,signal,playing);
        }
      }
      if (pinned && !beaconCard.hidden) {
        const hit=this.hits.find(entry => entry.station===pinned || entry.station.id && entry.station.id===pinned.id);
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

  function selectStation(station) {
    ui.selected=station;
    if (ui.following) return;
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

  async function playStation(station,output=ui.output) {
    selectStation(station);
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
      button('Send to ADV',() => { selectStation(station); return sendToADV(station); }),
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
      if (target.lon!==wrap(lon) || target.lat!==clamp(lat,-89.8,89.8) || target.level!==zoom) {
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
    if (now-readoutAt>70 || !readoutAt || !globe.drifting && !globe.flight && !globe.pointers.size) {
      readoutAt=now;
      const signed=(value,positive,negative) => Math.abs(value).toFixed(1)+'°'+(value>=0 ? positive : negative);
      $('coordinates').textContent=`${signed(lat,'N','S')}  ${signed(lon,'E','W')}`;
      $('zoom-label').textContent=(globe.radius/globe.baseRadius).toFixed(1)+'×';
      $('zoom-out').disabled=level<.005;
      $('zoom-in').disabled=level>6.995;
    }
    if (globe.zen || globe.flight) return;
    if (globe.drifting) {
      if (now-driftQueryAt<2500 || pageOffset>0) return;
      driftQueryAt=now;
    }
    const key=[lon.toFixed(2),lat.toFixed(2),Math.max(0,Math.round(level))].join('/');
    if (key===positionKey) return;
    positionKey=key;
    pageOffset=0;
    clearTimeout(positionTimer);
    positionRequest?.abort();
    positionTimer=setTimeout(action(requestBeacons),globe.drifting ? 0 : 180);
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

  function renderBeacon(station) {
    $('beacon-time').textContent=beaconTime(station);
    const card = stationCard(station,{focus:true});
    if (station.count>1) {
      card.lastElementChild.before(element('small',station.count.toLocaleString()+' stations in this hotspot','beacon-count'));
    }
    $('beacon-station').replaceChildren(card);
  }

  async function showBeacon(hit) {
    const station=hit.station;
    renderBeacon(station);
    beaconCard.hidden=false;
    placeBeacon(hit);
    if (!station.id || station.detailsLoaded) return;
    const data=await api('/api/remote/stations?'+new URLSearchParams({id:station.id}));
    const full=data.stations[0];
    station.detailsLoaded=true;
    if (!full) return;
    Object.assign(station,normalize(full),{count:station.count});
    if (!$('beacon-card').hidden && (hover===station || pinned===station)) {
      renderBeacon(station);
    }
  }

  function hoverBeacon(hit) {
    if (globe.zen || pinned || hit?.station===hover) return;
    clearTimeout(hoverTimer);
    if (!hit) {
      hoverTimer=setTimeout(closeBeacon,310);
      return;
    }
    hover=hit.station;
    action(showBeacon)(hit);
  }

  function selectBeacon(hit) {
    if (globe.zen) return;
    if (!hit || pinned===hit.station) { closeBeacon(); return; }
    clearTimeout(hoverTimer);
    pinned=hit.station;
    if (pinned.point && !ui.following) globe.flyToCity(pinned.lon,pinned.lat);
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
    globe.mode=modes.includes(mode) ? mode : 'orbital';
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
  if (!globe.earth) action(async () => globe.setLights(await api('/api/geo/lights')))();
  action(requestSearch)();
})().catch(error => {
  const notice=document.getElementById('notice');
  notice.textContent=error.message;
  notice.hidden=false;
});
