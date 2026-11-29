// Matches the low-order solar ephemeris and twilight thresholds in include/solar_time.h.
export const radians = Math.PI / 180;
export const wrap = value => ((value + 180) % 360 + 360) % 360 - 180;
export const clamp = (value, min, max) => Math.max(min, Math.min(max, value));
export const dot = (a, b) => a[0]*b[0] + a[1]*b[1] + a[2]*b[2];

export function vector(lon, lat) {
  const l = lon*radians, b = lat*radians, c = Math.cos(b);
  return [c*Math.sin(l), Math.sin(b), c*Math.cos(l)];
}

export function sunPosition(epoch) {
  const days = (epoch - 946728000) / 86400;
  const mean = wrap(280.460 + .9856474*days);
  const anomaly = wrap(357.528 + .9856003*days)*radians;
  const ecliptic = (mean + 1.915*Math.sin(anomaly) + .020*Math.sin(2*anomaly))*radians;
  const obliquity = 23.439*radians;
  const lat = Math.asin(Math.sin(obliquity)*Math.sin(ecliptic))/radians;
  const ascension = Math.atan2(Math.cos(obliquity)*Math.sin(ecliptic), Math.cos(ecliptic))/radians;
  const utc = (epoch % 86400 + 86400) % 86400;
  return [wrap(180 - utc/240 - wrap(mean - ascension)), lat];
}

export function viewBasis(lon, lat) {
  const l = lon*radians, b = lat*radians;
  return [[Math.cos(l), 0, -Math.sin(l)],
          [-Math.sin(b)*Math.sin(l), Math.cos(b), -Math.sin(b)*Math.cos(l)],
          vector(lon, lat)];
}

export function project(point, basis) {
  return basis.map(axis => dot(point, axis));
}

export function unproject(x, y, basis) {
  if (x*x+y*y > 1) return null;
  const z = Math.sqrt(1-x*x-y*y);
  const p = basis[0].map((v,i) => v*x+basis[1][i]*y+basis[2][i]*z);
  return [Math.atan2(p[0],p[2])/radians, Math.asin(clamp(p[1],-1,1))/radians];
}

export function phase(illumination) {
  return illumination > .08 ? 'day' : illumination < -.10 ? 'night' : 'twilight';
}

export function clusters(points, basis, radius, size, cell=23) {
  const cells = new Map(), center = size/2;
  for (const {id, point} of points) {
    const [east,north,depth] = project(point,basis);
    if (depth <= .045) continue;
    const x = center + radius*east, y = center - radius*north;
    if (x < 0 || y < 0 || x >= size || y >= size) continue;
    const key = `${Math.floor(x/cell)},${Math.floor(y/cell)}`;
    const group = cells.get(key) || {x:0,y:0,ids:[]};
    group.x += x;
    group.y += y;
    group.ids.push(id);
    cells.set(key,group);
  }
  return [...cells.values()].map(({x,y,ids}) => ({x:x/ids.length,y:y/ids.length,ids}));
}
