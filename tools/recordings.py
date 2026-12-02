"""Durable relay recording schedules and frame-aligned MP3/ADTS file exports."""
from array import array
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timedelta, timezone
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading
import time
import unicodedata
from uuid import uuid4
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError

import catalog

AUDIO_TYPES = {'MP3': 'audio/mpeg', 'AAC': 'audio/aac'}
EXTENSIONS = {'MP3': '.mp3', 'AAC': '.aac'}
MAX_DURATION = 4 * 3600
MAX_BYTES = 512 * 1024 * 1024
WORKERS = 2


def weekly_after(anchor, zone, after):
    """Keep the original weekday and wall-clock time across DST transitions."""
    local = datetime.fromtimestamp(anchor, zone)
    now = datetime.fromtimestamp(after, zone)
    weeks = max(1, (now.date() - local.date()).days // 7)
    candidate = (local + timedelta(weeks=weeks)).timestamp()
    if candidate <= after:
        candidate = (local + timedelta(weeks=weeks + 1)).timestamp()
    return candidate


def audio_header(codec, data, offset):
    if codec == 'AAC':
        info = catalog.adts_header(data, offset)
        return (info[0], 1024 / info[1]) if info else None
    info = catalog.mp3_header(data, offset)
    return (info[0], (1152 if info[3] == 3 else 576) / info[2]) if info else None


def audio_blocks(chunks, codec):
    """Yield contiguous complete-frame blocks with duration and alignment errors."""
    buffer = bytearray()
    lookahead = 7 if codec == 'AAC' else 4
    for chunk in chunks:
        buffer.extend(chunk)
        offset = 0
        seconds = 0.
        while len(buffer) - offset >= lookahead:
            frame = audio_header(codec, buffer, offset)
            if frame is None:
                if offset:
                    yield bytes(buffer[:offset]), seconds
                raise catalog.SourceError('lost audio frame alignment')
            length, duration = frame
            if offset + length > len(buffer):
                break
            offset += length
            seconds += duration
        if offset:
            yield bytes(buffer[:offset]), seconds
            del buffer[:offset]


def clip_span(file, codec, start, end):
    """Return byte bounds for an interval rounded outward to audio frames."""
    elapsed = 0.
    first = None
    header_size = 7 if codec == 'AAC' else 4
    while elapsed < end:
        offset = file.tell()
        header = file.read(header_size)
        if not header:
            break
        frame = audio_header(codec, header, 0)
        if frame is None:
            raise ValueError('Recording contains a damaged frame')
        length, duration = frame
        elapsed += duration
        if first is None and elapsed > start:
            first = offset
        file.seek(offset + length)
    if first is None or first >= file.tell():
        raise ValueError('Clip is outside the recorded audio')
    return first, file.tell()


def waveform(path, duration):
    """Peak envelope of decoded, downmixed audio. FFmpeg reads only a local file."""
    ffmpeg = shutil.which('ffmpeg')
    if not ffmpeg:
        return []
    peaks = []
    bins = 200
    samples = max(16, math.ceil(duration * 8000 / bins))
    command = [ffmpeg, '-v', 'error', '-nostdin', '-protocol_whitelist', 'file,pipe',
               '-f', 'aac' if path.suffix == '.aac' else 'mp3', '-i', str(path),
               '-vn', '-ac', '1', '-ar', '8000', '-f', 's16le', 'pipe:1']
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as process:
        while raw := process.stdout.read(samples * 2):
            data = array('h')
            data.frombytes(raw[:len(raw) & ~1])
            if sys.byteorder != 'little':
                data.byteswap()
            peaks.append(round(max(map(abs, data), default=0) / 32768, 3))
    return peaks


def storage_stem(name, start, uid):
    label = unicodedata.normalize('NFKD', name).encode('ascii', 'ignore').decode()
    label = re.sub(r'[^a-zA-Z0-9]+', '-', label).strip('-').lower()[:60] or 'program'
    stamp = datetime.fromtimestamp(start, timezone.utc).strftime('%Y%m%dT%H%M%SZ')
    return f'{stamp}-{label}-{uid[:12]}'


class Recorder:
    def __init__(self, directory, *, allow_private=False, clock=time.time):
        self.directory = Path(directory).resolve()
        self.media = self.directory / 'recordings'
        self.media.mkdir(parents=True, exist_ok=True)
        self.path = self.directory / 'schedule.json'
        self.allow_private = allow_private
        self.clock = clock
        self.lock = threading.RLock()
        self.wake = threading.Event()
        self.stop = threading.Event()
        self.pool = ThreadPoolExecutor(max_workers=WORKERS, thread_name_prefix='roamer-recording')
        state = json.loads(self.path.read_text(encoding='utf-8')) if self.path.exists() else {}
        self.jobs = state.get('jobs', {})
        self.runs = state.get('recordings', {})
        self.active = set()
        for run in self.runs.values():
            if run['status'] == 'recording':
                self._recover(run)
        if state:
            self._save()
        self.thread = threading.Thread(target=self._loop, name='roamer-scheduler', daemon=True)
        self.thread.start()

    def _save(self):
        tmp = self.path.with_suffix('.tmp')
        with tmp.open('w', encoding='utf-8') as file:
            json.dump({'jobs': self.jobs, 'recordings': self.runs}, file, ensure_ascii=False)
            file.flush()
            os.fsync(file.fileno())
        tmp.replace(self.path)

    def _recover(self, run):
        run.update(status='interrupted', error='Relay stopped before the recording finished')
        for codec, suffix in EXTENSIONS.items():
            target = self.media / (run['stem'] + suffix)
            source = target if target.exists() else target.with_suffix(suffix + '.part')
            if not source.exists():
                continue
            with source.open('r+b') as file:
                size, duration = 0, 0.
                try:
                    for block, seconds in audio_blocks(iter(lambda: file.read(16384), b''), codec):
                        size += len(block)
                        duration += seconds
                except catalog.SourceError:
                    pass
                file.truncate(size)
            if size:
                source.replace(target)
                run.update(file=target.name, codec=codec, duration=duration, bytes=size, peaks=[])
            else:
                source.unlink()
            break

    def _loop(self):
        while not self.stop.is_set():
            self.wake.clear()
            try:
                self.tick()
            except OSError as exc:
                print(f'[recording] cannot save schedule: {exc}', file=sys.stderr, flush=True)
                self.wake.wait(5)
            self.wake.wait(.25)

    def add(self, data):
        name = data.get('name')
        url = data.get('url')
        start = data.get('start')
        duration = data.get('duration')
        repeat = data.get('repeat', 'once')
        zone = data.get('timezone', 'UTC')
        now = self.clock()
        if not isinstance(name, str) or not 1 <= len(name.strip()) <= 100 or not name.isprintable():
            raise ValueError('Enter a program name of up to 100 characters')
        if not catalog.valid_url(url) or any(ch.isspace() for ch in url):
            raise ValueError('Enter a direct HTTP(S) MP3 or AAC stream URL')
        if type(start) not in (int, float) or not now - 5 <= start <= now + 366 * 86400:
            raise ValueError('Choose a start time within the next year')
        if type(duration) is not int or not 1 <= duration <= MAX_DURATION:
            raise ValueError('Duration must be from 1 second to 4 hours')
        if repeat not in ('once', 'weekly') or not isinstance(zone, str) or len(zone) > 80:
            raise ValueError('Choose once or weekly and supply an IANA time zone')
        try:
            ZoneInfo(zone)
        except (ValueError, ZoneInfoNotFoundError):
            raise ValueError('Unknown IANA time zone') from None
        uid = uuid4().hex
        job = dict(id=uid, name=name.strip(), url=url, start=start, nextAt=start,
                   duration=duration, repeat=repeat, timezone=zone)
        with self.lock:
            self.jobs[uid] = job
            try:
                self._save()
            except OSError:
                self.jobs.pop(uid)
                raise
        self.wake.set()
        return job.copy()

    def cancel(self, uid):
        with self.lock:
            if not isinstance(uid, str) or uid not in self.jobs:
                raise KeyError('Unknown recording schedule')
            job = self.jobs.pop(uid)
            try:
                self._save()
            except OSError:
                self.jobs[uid] = job
                raise

    def snapshot(self):
        with self.lock:
            return {'enabled': True,
                    'jobs': sorted((job.copy() for job in self.jobs.values() if job['nextAt'] is not None),
                                   key=lambda job: job['nextAt']),
                    'recordings': sorted((run.copy() for run in self.runs.values()),
                                         key=lambda run: run['start'], reverse=True)}

    def get(self, uid):
        with self.lock:
            run = self.runs.get(uid)
            if not run or not run.get('file'):
                raise KeyError('Recording file is unavailable')
            return run.copy(), self.media / run['file']

    def tick(self):
        with self.lock:
            now = self.clock()
            due = sorted((job for job in self.jobs.values()
                          if job['nextAt'] is not None and job['nextAt'] <= now),
                         key=lambda job: job['nextAt'])
            for job in due:
                start = job['nextAt']
                missed = start + job['duration'] <= now
                if not missed and len(self.active) >= WORKERS:
                    continue
                uid = uuid4().hex
                run = dict(id=uid, job=job['id'], name=job['name'], start=start,
                           stem=storage_stem(job['name'], start, uid),
                           status='missed' if missed else 'recording')
                if missed:
                    run['error'] = 'Relay was unavailable during the program window'
                self.runs[uid] = run
                if job['repeat'] == 'weekly':
                    job['nextAt'] = weekly_after(job['start'], ZoneInfo(job['timezone']), now)
                else:
                    job['nextAt'] = None
                try:
                    self._save()
                except OSError:
                    self.runs.pop(uid)
                    job['nextAt'] = start
                    raise
                if not missed:
                    self.active.add(uid)
                    self.pool.submit(self._record, run.copy(), job.copy(), start + job['duration'] - now)

    def _capture(self, job, run, duration):
        deadline = time.monotonic() + duration
        size, seconds = 0, 0.
        codec = None
        target = temp = None
        error = ''
        last_drop = ''
        # Reopen on upstream drops within the original wall-clock window. A new
        # validated response starts on a frame boundary.
        while not self.stop.is_set() and time.monotonic() < deadline:
            try:
                timeout = min(5, max(.05, deadline - time.monotonic()))
                response, icy, prefix, _ = catalog.verified_stream(
                    job['url'], timeout, self.allow_private, icy_metadata=True, direct=True)
                with response:
                    if codec and codec != icy.codec:
                        error = 'Upstream codec changed during recording'
                        break
                    if not codec:
                        codec = icy.codec
                        target = self.media / (run['stem'] + EXTENSIONS[codec])
                        temp = target.with_suffix(target.suffix + '.part')
                    def chunks():
                        yield prefix
                        while not self.stop.is_set():
                            remaining = deadline - time.monotonic()
                            if remaining <= 0:
                                return
                            try:
                                try:response.fp.raw._sock.settimeout(max(.05, min(5, remaining)))
                                except AttributeError:pass
                                raw = response.read1(16384)
                            except (OSError, ValueError):
                                if time.monotonic() >= deadline:
                                    return
                                raise
                            if not raw:
                                raise catalog.SourceError('upstream disconnected')
                            yield icy.feed(raw)
                    with temp.open('ab') as file:
                        for block, length in audio_blocks(chunks(), codec):
                            if size + len(block) > MAX_BYTES:
                                error = 'Recording reached the file size limit'
                                break
                            file.write(block)
                            size += len(block)
                            seconds += length
                    if not error:
                        # Cleanly reached the scheduled deadline (recovered from any earlier drop).
                        last_drop = ''
                        break
                    if error == 'Recording reached the file size limit':
                        break
            except (OSError, ValueError, catalog.SourceError) as exc:
                last_drop = str(exc)[:180]
                self.stop.wait(min(.35, max(0, deadline - time.monotonic())))
        if not error and last_drop:
            error = last_drop
        status = 'complete'
        if self.stop.is_set():
            status, error = 'interrupted', 'Relay stopped before the recording finished'
        elif error:
            status = 'partial' if size else 'failed'
        elif not size:
            status, error = 'failed', 'No validated MP3 or AAC frames received'
        result = dict(status=status, error=error)
        if size:
            temp.replace(target)
            try:
                peaks = waveform(target, seconds)
            except OSError:
                peaks = []
            result.update(file=target.name, codec=codec, duration=seconds, bytes=size, peaks=peaks)
        elif temp:
            temp.unlink(missing_ok=True)
        return result

    def _record(self, run, job, duration):
        try:
            result = self._capture(job, run, duration)
        except Exception as exc:
            result = dict(status='failed', error=str(exc)[:180])
        with self.lock:
            self.runs[run['id']].update(result)
            try:
                self._save()
            except OSError as exc:
                print(f'[recording] cannot save recording: {exc}', file=sys.stderr, flush=True)
            finally:
                self.active.discard(run['id'])
                self.wake.set()

    def close(self):
        self.stop.set()
        self.wake.set()
        self.thread.join()
        self.pool.shutdown(wait=True)
