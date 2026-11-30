import {clamp} from './solar.mjs';

const $ = id => document.getElementById(id);
const label = status => ({
  recording:'Recording', complete:'Complete', partial:'Partial recording',
  interrupted:'Interrupted', missed:'Missed', failed:'Failed',
})[status] || status;

function node(tag,text) {
  const element = document.createElement(tag);
  if (text !== undefined) element.textContent = text;
  return element;
}

function action(text,callback) {
  const button = node('button',text);
  button.type = 'button';
  button.onclick = callback;
  return button;
}

function timeText(seconds) {
  const value = Math.max(0,Math.floor(seconds || 0));
  return `${Math.floor(value/60)}:${String(value%60).padStart(2,'0')}`;
}

function playback(row,run,notice) {
  const id = '/api/recordings/'+run.id;
  const audio = node('audio');
  audio.preload = 'none';
  audio.src = id+'/audio';
  audio.controls = true;
  audio.setAttribute('aria-label','Playback for '+run.name);

  const wave = node('canvas');
  wave.className = 'waveform';
  wave.width = 960;
  wave.height = 90;
  wave.tabIndex = 0;
  wave.setAttribute('aria-label','Recording waveform. Click or use arrow keys to seek.');
  const progress = node('small');
  const ctx = wave.getContext('2d');
  const duration = run.duration;
  function draw() {
    const palette = getComputedStyle(document.documentElement);
    const fill = palette.getPropertyValue('--accent'), line = palette.getPropertyValue('--line');
    ctx.clearRect(0,0,wave.width,wave.height);
    const peaks = run.peaks || [];
    const w = wave.width/Math.max(peaks.length,1);
    ctx.fillStyle = line;
    ctx.fillRect(0,wave.height/2,wave.width,1);
    for (let i=0;i<peaks.length;i++) {
      const h = Math.max(2,Math.min(wave.height-6,peaks[i]*(wave.height-6)));
      ctx.fillStyle = i*w/wave.width <= audio.currentTime/duration ? fill : line;
      ctx.fillRect(i*w,(wave.height-h)/2,Math.max(1,w-1),h);
    }
    const position = Math.min(wave.width-2,wave.width*audio.currentTime/duration);
    ctx.fillStyle = fill;
    ctx.fillRect(position,0,2,wave.height);
    progress.textContent = `${timeText(audio.currentTime)} / ${timeText(duration)}` +
      (peaks.length ? '' : ' · Waveform unavailable');
  }
  const seek = seconds => {
    audio.currentTime = clamp(seconds,0,duration);
    draw();
  };
  wave.onclick = event => seek(event.offsetX/wave.clientWidth*duration);
  wave.onkeydown = event => {
    if (!['ArrowLeft','ArrowRight'].includes(event.key)) return;
    event.preventDefault();
    seek(audio.currentTime+(event.key === 'ArrowLeft' ? -5 : 5));
  };
  for (const event of ['timeupdate','loadedmetadata','seeked']) audio.addEventListener(event,draw);
  draw();

  const clip = node('form');
  clip.className = 'inline clip-form';
  const bound = (name,title,value) => {
    const text = node('label',title), input = node('input');
    Object.assign(input,{name,type:'number',step:'any',min:'0',max:String(duration),
      value:String(value),required:true});
    text.append(input);
    clip.append(text);
    return input;
  };
  const start = bound('start','Start (seconds)',0);
  const end = bound('end','End (seconds)',Math.floor(Math.min(duration,30)*1000)/1000 || duration);
  const position = input => {input.value = String(Math.floor(audio.currentTime*1000)/1000);};
  const cut = node('button','Download clip');
  const download = node('a','Download full recording');
  download.href = id+'/download';
  download.download = run.file;
  clip.append(action('Mark start',() => position(start)),action('Mark end',() => position(end)),cut,download);
  clip.onsubmit = event => {
    event.preventDefault();
    if (Number(start.value) >= Number(end.value)) {
      notice('Clip end must be after the start');
      return;
    }
    const link = node('a');
    link.href = id+'/clip?'+new URLSearchParams({start:start.value,end:end.value});
    link.download = '';
    link.click();
  };
  row.append(wave,progress,audio,clip);
  return draw;
}

export function initRecordings(api,notice) {
  const form = $('schedule');
  let jobSignature, busy = false;
  const recordingRows = new Map();
  const changeTheme = new MutationObserver(() => {
    for (const row of recordingRows.values()) row.draw?.();
  });
  changeTheme.observe(document.documentElement,{attributeFilter:['data-theme']});
  const withNotice = fn => async event => {
    try {await fn(event);}
    catch (error) {notice(error.message);}
  };

  async function refresh() {
    if (busy) return;
    busy = true;
    try {
      const data = await api('/api/recordings');
      $('record-disabled').hidden = data.enabled;
      form.hidden = !data.enabled;
      const signature = JSON.stringify(data.jobs);
      if (jobSignature !== signature) {
        jobSignature = signature;
        $('jobs').replaceChildren(...data.jobs.map(job => {
          const row = node('li'), info = node('div');
          info.className = 'job-info';
          const details = node('div');
          details.append(node('strong',job.name),node('br'),node('small',
            new Date(job.nextAt*1000).toLocaleString()+
            ` · ${job.repeat === 'weekly' ? 'Weekly' : 'Once'} · ${job.duration/60} min · ${job.timezone}`));
          info.append(details,action('Cancel schedule',withNotice(async () => {
            await api('/api/recordings/cancel',{id:job.id});
            await refresh();
          })));
          row.append(info);
          return row;
        }));
      }
      for (const run of data.recordings) {
        const receipt = JSON.stringify(run);
        let row = recordingRows.get(run.id);
        if (row?.receipt === receipt) continue;
        const item = node('li');
        const detail = `${new Date(run.start*1000).toLocaleString()} · ${label(run.status)}`+
          (run.file ? ` · ${run.codec} · ${timeText(run.duration)}` : '')+
          (run.error ? ` · ${run.error}` : '');
        item.append(node('strong',run.name),node('br'),node('small',detail));
        const draw = run.file ? playback(item,run,notice) : null;
        if (row) row.item.replaceWith(item);
        else {
          const next = data.recordings.slice(data.recordings.indexOf(run)+1)
            .map(later => recordingRows.get(later.id)?.item).find(Boolean);
          $('recordings').insertBefore(item,next || null);
        }
        recordingRows.set(run.id,{receipt,item,draw});
      }
    } finally {
      busy = false;
    }
  }

  form.onsubmit = withNotice(async event => {
    event.preventDefault();
    const {name,url,start,minutes,repeat} = form.elements;
    const data = {name:name.value,url:url.value,start:new Date(start.value).getTime()/1000,
      duration:Number(minutes.value)*60,repeat:repeat.value,
      timezone:Intl.DateTimeFormat().resolvedOptions().timeZone || 'UTC'};
    await api('/api/recordings/schedule',data);
    name.value = '';
    notice('Recording scheduled');
    await refresh();
  });
  withNotice(refresh)();
  setInterval(withNotice(refresh),2000);
}
