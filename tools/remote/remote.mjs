import {Globe} from './globe.mjs';
import {initRecordings} from './recordings.mjs';

const $ = id => document.getElementById(id);
const fmt = new Intl.NumberFormat();
const themes = ['CLASSIC','NIGHT ORBIT','TE MONO','PHOSPHOR'];
let selected, searchVersion = 0, offset = 0, scope = 'directory', clusterIds = [], total = 0;
let noticeTimer, searchTimer, presetSignature, historySignature, device = {};
let pendingTheme = null, pendingUntil = 0, refreshing = false;
let favoriteStations = new Map();

try {
  favoriteStations = new Map(JSON.parse(localStorage.getItem('roamer-favorites-v026') || '[]'));
} catch {
  localStorage.removeItem('roamer-favorites-v026');
}

async function api(path, data) {
  const options = data === undefined ? {} : {
    method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data),
  };
  const response = await fetch(path,options);
  const result = await response.json();
  if (!response.ok) throw new Error(result.error || `Relay returned ${response.status}`);
  return result;
}

function notice(message) {
  const el = $('notice');
  el.textContent = message;
  el.hidden = false;
  clearTimeout(noticeTimer);
  noticeTimer = setTimeout(() => {el.hidden = true;},4400);
}

const act = action => async event => {
  try { await action(event); }
  catch (error) { notice(error.message); }
};

function el(tag,text) {
  const node = document.createElement(tag);
  if (text !== undefined) node.textContent = text;
  return node;
}

function button(text,action) {
  const node = el('button',text);
  node.type = 'button';
  node.onclick = act(action);
  return node;
}

function updateFavorite() {
  const saved = favoriteStations.has(selected?.id);
  $('favorite').setAttribute('aria-pressed',saved);
  $('favorite').textContent = saved ? 'Remove favorite' : 'Save favorite';
}

function choose(station, focus=true) {
  selected = station;
  $('selected').textContent = station.name;
  $('send').disabled = $('listen').disabled = $('favorite').disabled = !station.urls?.length;
  for (const row of $('stations').querySelectorAll('button')) {
    row.setAttribute('aria-current',row.dataset.id === station.id);
  }
  updateFavorite();
  if (focus) globe.focus(station);
  $('schedule').elements.url.value = station.urls?.[0] || '';
}

function stationRows(items) {
  const rows = items.map(station => {
    const li = el('li'), row = button('',() => choose(station));
    row.dataset.id = station.id;
    row.setAttribute('aria-current',station.id === selected?.id);
    row.append(el('strong',station.name),
      el('small',[station.city,station.cc,station.genre].filter(Boolean).join(' · ')));
    li.append(row);
    return li;
  });
  const list = $('stations');
  list.replaceChildren(...rows);
  list.scrollTop = 0;
}

function matchesFavorite(station, query) {
  const fields = [station.name,station.city,station.cc,station.country,station.genre].join(' ').toLowerCase();
  return query.get('q').toLowerCase().trim().split(/\s+/).every(term => fields.includes(term)) &&
    (station.city || '').toLowerCase().includes(query.get('city').trim().toLowerCase()) &&
    (station.genre || '').toLowerCase().includes(query.get('genre').trim().toLowerCase());
}

async function search() {
  const version = ++searchVersion;
  const query = new URLSearchParams(new FormData($('search')));
  query.set('offset',offset);
  let packet;
  if (scope === 'favorites') {
    const matches = [...favoriteStations.values()].filter(station => matchesFavorite(station,query));
    packet = {stations:matches.slice(offset,offset+24),total:matches.length};
  } else if (scope === 'cluster') {
    const ids = new URLSearchParams();
    for (const id of clusterIds.slice(offset,offset+24)) ids.append('id',id);
    packet = {...await api('/api/remote/stations?'+ids),total:clusterIds.length};
  } else {
    packet = await api('/api/remote/search?'+query);
  }
  if (version !== searchVersion) return;
  total = packet.total;
  stationRows(packet.stations);
  const word = scope === 'cluster' ? 'at this hotspot' :
    scope === 'favorites' ? (total === 1 ? 'favorite' : 'favorites') : (total === 1 ? 'match' : 'matches');
  $('results').textContent = fmt.format(total)+' '+word;
  $('return-search').hidden = scope !== 'cluster';
  $('favorites').setAttribute('aria-pressed',scope === 'favorites');
  $('prev').disabled = !offset;
  $('next').disabled = offset+24>=total;
}

const globe = new Globe($('globe'), act(async ids => {
  scope = 'cluster';
  clusterIds = ids;
  offset = 0;
  await search();
  if (ids.length === 1) $('stations').querySelector('button')?.click();
}), ({lon,lat,zoom},phase,now) => {
  const cardinal = (v, positive, negative) => Math.abs(v).toFixed(1)+'°'+(v<0 ? negative : positive);
  $('coordinates').textContent = `${cardinal(lat,'N','S')}  ${cardinal(lon,'E','W')}  ·  ${zoom.toFixed(1)}×`;
  $('solar-clock').textContent = `${new Date(now).toISOString().slice(11,16)} UTC · ${phase.toUpperCase()}`;
});

$('zoom-in').onclick = () => globe.zoom(1.28);
$('zoom-out').onclick = () => globe.zoom(1/1.28);
$('reset').onclick = () => globe.reset();
$('search').onsubmit = event => event.preventDefault();
$('search').oninput = () => {
  if (scope === 'cluster') scope = 'directory';
  offset = 0;
  ++searchVersion;
  clearTimeout(searchTimer);
  searchTimer = setTimeout(act(search),115);
};
$('favorites').onclick = act(async () => {
  scope = scope === 'favorites' ? 'directory' : 'favorites';
  offset = 0;
  await search();
});
$('return-search').onclick = act(async () => {scope = 'directory';offset = 0;await search();});
$('prev').onclick = act(async () => {offset = Math.max(0,offset-24);await search();});
$('next').onclick = act(async () => {if (offset+24<total) offset+=24;await search();});
$('favorite').onclick = act(async () => {
  if (favoriteStations.has(selected.id)) favoriteStations.delete(selected.id);
  else favoriteStations.set(selected.id,selected);
  localStorage.setItem('roamer-favorites-v026',JSON.stringify([...favoriteStations]));
  updateFavorite();
  if (scope === 'favorites') {offset = 0;await search();}
});
$('manual').onsubmit = act(event => {
  event.preventDefault();
  const url = new URL(event.target.elements.url.value.trim());
  if (!['http:','https:'].includes(url.protocol) || url.username || url.password) {
    throw new Error('Enter an HTTP or HTTPS stream URL');
  }
  choose({id:url.href,name:url.hostname,deviceName:url.hostname.slice(0,24),urls:[url.href],bitrate:128});
});

async function command(cmd,fields={}, show=true) {
  await api('/api/remote/cmd',{cmd,...fields});
  if (show) notice('Command queued for Cardputer');
}

$('send').onclick = act(async () => {
  await command('tune',{url:selected.urls[0],name:selected.deviceName || selected.name.slice(0,24),
    country:selected.cc || '',bitrate:Math.min(320, Math.max(0, selected.bitrate || 128))});
});
$('listen').onclick = act(async () => {
  const audio = $('live-audio');
  if (!audio.paused && audio.dataset.station === selected.id) {
    audio.pause();
    return;
  }
  audio.hidden = false;
  audio.dataset.station = selected.id;
  for (const url of selected.urls) {
    audio.src = '/relay?browser=1&url='+encodeURIComponent(url);
    try { await audio.play(); return; }
    catch (error) { if (error.name === 'AbortError') return; }
  }
  throw new Error('Could not play this station in the browser');
});
$('stop').onclick = act(() => command('stop'));
$('clear-history').onclick = act(async () => {await api('/api/history/clear',{});await refresh();});
for (const node of document.querySelectorAll('[data-cmd]')) {
  node.onclick = act(() => command(node.dataset.cmd,node.dataset.value ? {value:Number(node.dataset.value)} : {}));
}
$('eq').onchange = act(event => command('eq',{value:event.target.value}));
$('sleep').onchange = act(event => command('sleep',{value:Number(event.target.value)}));

function theme(value) {
  $('theme').value = value;
  if (document.documentElement.dataset.theme === String(value)) return;
  document.documentElement.dataset.theme = value;
  globe.setTheme(value);
}
$('theme').onchange = act(async event => {
  const value = Number(event.target.value);
  localStorage.setItem('roamer-theme-v026',value);
  theme(value);
  if ($('device').classList.contains('online') && Array.isArray(device.presets)) {
    pendingTheme = value;
    pendingUntil = Date.now()+5000;
    await command('theme',{value},false);
  }
});
const initialTheme = Number(localStorage.getItem('roamer-theme-v026'));
theme(themes[initialTheme] ? initialTheme : 0);

function fillMeter(id, data, label) {
  const meter = $(id+'-buffer');
  meter.value = data?.capacity ? Math.min(100,100*data.buffered/data.capacity) : 0;
  $(id+'-health').textContent = data?.capacity ?
    `${Math.round(meter.value)}% · ${label}` : 'Awaiting telemetry';
}

function showPresets(slots) {
  const signature = JSON.stringify(slots);
  if (signature === presetSignature) return;
  presetSignature = signature;
  $('preset-hint').textContent = slots ?
    'Save the current device station to a slot, or recall a saved station.' :
    'Waiting for preset data from the Cardputer.';
  $('presets').replaceChildren(...Array.from({length:9},(_, index) => {
    const li = el('li'), value = index+1, name = slots?.[index];
    const recall = button('Recall',() => command('presetRecall',{value}));
    const save = button('Save',() => command('presetSave',{value}));
    const clear = button('Clear',() => command('presetClear',{value}));
    recall.disabled = clear.disabled = !name;
    save.disabled = !slots;
    li.append(el('span',`${value} · ${name || (slots ? 'Empty' : '—')}`),recall,save,clear);
    return li;
  }));
}

async function copyTrack(title) {
  if (navigator.clipboard) {
    await navigator.clipboard.writeText(title);
  } else {
    const field = el('textarea');
    field.value = title;
    field.setAttribute('readonly','');
    field.style.cssText = 'position:fixed;opacity:0';
    document.body.append(field);
    try {
      field.select();
      if (!document.execCommand('copy')) throw new Error('Select the track title to copy it');
    } finally {
      field.remove();
    }
  }
  notice('Track title copied');
}

async function refresh() {
  if (refreshing) return;
  refreshing = true;
  try {
    const [now,history] = await Promise.all([api('/api/nowplaying'),api('/api/history')]);
    renderStatus(now,history);
  } finally {
    refreshing = false;
  }
}

function renderStatus(now,history) {
  device = now.device || {};
  const online = Boolean(now.deviceSeenAt && Date.now()/1000-now.deviceSeenAt<40);
  $('device').classList.toggle('online',online);
  $('device').textContent = online ? 'Cardputer linked' : 'Waiting for Cardputer';
  $('now-station').textContent = now.station || device.station || 'Idle';
  $('now-title').textContent = now.title || 'Waiting for ICY metadata';
  const eq = typeof device.eq === 'number' ? ['FLAT','VOICE','WARM'][device.eq] : device.eq;
  const sleep = Math.min(60,Math.ceil(device.sleepMin/15)*15);
  $('device-details').textContent = online ? [
    device.vol !== undefined && `Vol ${device.vol}`,
    device.muted && 'Muted',eq,device.sleepMin > 0 && `Sleep ${device.sleepMin} min`,
    device.rec && 'SD recording',
  ].filter(Boolean).join(' · ') : '';
  if (online && eq && document.activeElement !== $('eq')) $('eq').value = eq;
  if (online && Number.isFinite(sleep) && document.activeElement !== $('sleep')) $('sleep').value = sleep;
  document.querySelector('[data-cmd="mute"]').setAttribute('aria-pressed',online && Boolean(device.muted));
  document.querySelector('[data-cmd="rec"]').setAttribute('aria-pressed',online && Boolean(device.rec));
  fillMeter('device',online ? device : null,`${device.underruns || 0} refills · ${device.reconnects || 0} reconnects`);
  fillMeter('relay',now.relay,`${now.relay?.bitrate || 0} kbps · ${now.relay?.reconnects || 0} reconnects · ${now.relay?.state || ''}`);
  if (online && Array.isArray(device.presets) && themes[device.theme] && (pendingTheme === null || device.theme === pendingTheme || Date.now()>pendingUntil)) {
    pendingTheme = null;
    theme(device.theme);
  }
  showPresets(online ? device.presets || null : null);
  const signature = JSON.stringify(history.items);
  if (signature !== historySignature) {
    historySignature = signature;
    $('clear-history').disabled = !history.items.length;
    $('history').replaceChildren(...history.items.map(track => {
      const item = el('li'), text = el('div');
      text.append(el('strong',track.title),el('br'),
        el('small',`${new Date(track.ts*1000).toLocaleTimeString()} · ${track.station}`));
      item.append(text,button('Copy',() => copyTrack(track.title)));
      return item;
    }));
  }
}

act(async () => {
  const [data, land] = await Promise.all([api('/api/remote/globe'),api('/remote/land.json')]);
  $('world-count').textContent = fmt.format(data.total)+' stations';
  globe.load(land,data.points);
})();
act(search)();
act(refresh)();
setInterval(act(refresh),2000);

initRecordings(api,notice);
