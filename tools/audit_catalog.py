"""Audit direct radio streams and generate a curated Cardputer seed catalog."""
import argparse
from collections import Counter, defaultdict, deque
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
import json
import math
from pathlib import Path
import re
import sys
import tempfile
import threading
import time
import unicodedata
from urllib.parse import urlsplit, urlunsplit

import catalog

TEMPLATE = Path(__file__).with_name('remote') / 'audit.html'


def timestamp():
    return datetime.now(timezone.utc).isoformat(timespec='seconds')


def canonical_url(url):
    if not catalog.valid_url(url) or any(c.isspace() for c in url):
        return None
    parts = urlsplit(url)
    hostname = parts.hostname
    host = f'[{hostname}]' if ':' in hostname else hostname
    port = parts.port
    default = 443 if parts.scheme == 'https' else 80
    if port and port != default:
        host += f':{port}'
    return urlunsplit((parts.scheme, host, parts.path or '/', parts.query, ''))


class RateLimit:
    """No-burst request spacing globally and per hostname, including redirects."""
    def __init__(self, rate, host_rate, *, clock=time.monotonic, sleep=time.sleep):
        if not all(math.isfinite(value) and value > 0 for value in (rate, host_rate)):
            raise ValueError('Request rates must be finite and positive')
        self.interval = 1 / rate
        self.host_interval = 1 / host_rate
        self.clock, self.sleep = clock, sleep
        self.lock = threading.Lock()
        self.next_global = 0.
        self.next_host = {}

    def wait(self, url):
        host = urlsplit(url).hostname
        while True:
            with self.lock:
                now = self.clock()
                delay = max(self.next_global, self.next_host.get(host, 0.)) - now
                if delay <= 0:
                    self.next_global = now + self.interval
                    self.next_host[host] = now + self.host_interval
                    return
            self.sleep(delay)


class ProbeObserver:
    def __init__(self, url, limiter):
        self.limiter = limiter
        self.started = None
        self.route = {'url': url, 'redirects': [], 'status': None, 'finalUrl': None,
                      'contentType': None, 'icy': {}, 'warnings': [], 'firstPacketMs': None,
                      'codec': None, 'bitrate': None, 'ok': False}

    def before_request(self, url):
        self.limiter.wait(url)
        if self.started is None:
            self.started = time.monotonic()

    def redirect(self, old, code, new):
        self.route['redirects'].append({'from': old, 'status': code, 'to': new})
        self.route.update(status=code, finalUrl=old)

    def response(self, response):
        headers = response.headers
        self.route.update(status=response.status, finalUrl=response.url,
                          contentType=headers.get('Content-Type'), headersMs=self.elapsed())
        for header in ('icy-name', 'icy-genre', 'icy-br', 'icy-metaint'):
            value = headers.get(header)
            if value is not None:
                self.route['icy'][header] = value[:160]
        for header, limit, minimum in (('icy-br', 1000, 1), ('icy-metaint', 1048576, 0)):
            value = self.route['icy'].get(header)
            if value is not None and (not re.fullmatch(r'[0-9]{1,8}', value.strip())
                                      or not minimum <= int(value) <= limit):
                self.route['warnings'].append(f'Invalid {header}')

    def elapsed(self):
        return round(1000 * (time.monotonic() - self.started), 1) if self.started is not None else None

    def first_packet(self):
        self.route['firstPacketMs'] = self.elapsed()


def probe(url, limiter, timeout, allow_private=False):
    observer = ProbeObserver(url, limiter)
    try:
        response, frames, _, bitrate = catalog.verified_stream(
            url, timeout, allow_private, icy_metadata=True, direct=True, observer=observer)
        response.close()
        observer.route.update(ok=True, codec=frames.codec, bitrate=bitrate)
        icy_br = observer.route['icy'].get('icy-br', '').strip()
        if re.fullmatch(r'[0-9]{1,4}', icy_br) and abs(int(icy_br)-bitrate) > max(12, bitrate*.25):
            observer.route['warnings'].append('ICY bitrate differs from sampled audio frames')
    except (OSError, ValueError, catalog.SourceError) as exc:
        observer.route['error'] = str(exc)[:180]
    observer.route['elapsedMs'] = observer.elapsed()
    return observer.route


def load_stations(paths):
    merged = {}
    for path in paths:
        data = json.loads(path.read_text(encoding='utf-8'))
        for station in data['stations']:
            uid, name = station.get('id'), station.get('name')
            if not isinstance(uid, str) or not uid or not isinstance(name, str) or not name:
                continue
            item = merged.setdefault(uid, dict(station, urls=[]))
            for url in station.get('urls', []):
                clean = canonical_url(url)
                if clean and clean not in item['urls']:
                    item['urls'].append(clean)
            if not item.get('hasGeo') and station.get('hasGeo'):
                item.update(hasGeo=True, latitude=station['latitude'], longitude=station['longitude'])
    return list(merged.values())


def ordered_routes(stations):
    groups = defaultdict(deque)
    seen = set()
    for station in stations:
        for url in station['urls']:
            if url not in seen:
                seen.add(url)
                groups[urlsplit(url).hostname].append(url)
    hosts = deque(groups.values())
    while hosts:
        group = hosts.popleft()
        yield group.popleft()
        if group:
            hosts.append(group)


def audit(stations, *, workers=32, rate=16, host_rate=1, timeout=6,
          allow_private=False, progress=None):
    if not 1 <= workers <= 128 or not math.isfinite(timeout) or not .1 <= timeout <= 60:
        raise ValueError('Workers must be 1–128 and timeout .1–60 seconds')
    limiter = RateLimit(rate, host_rate)
    started = timestamp()
    routes = list(ordered_routes(stations))
    def inspect(url):
        return probe(url, limiter, timeout, allow_private)
    with ThreadPoolExecutor(max_workers=workers, thread_name_prefix='roamer-audit') as pool:
        results = {}
        for count, result in enumerate(pool.map(inspect, routes), 1):
            results[result['url']] = result
            if progress and (count % 250 == 0 or count == len(routes)):
                progress(count, len(routes))
    health = [{'id': s['id'], 'name': s['name'], 'country': s.get('countryCode', ''),
               'routes': s['urls'], 'ok': any(results[url]['ok'] for url in s['urls'])}
              for s in stations]
    good = sum(result['ok'] for result in results.values())
    return {'version': 1, 'startedAt': started, 'finishedAt': timestamp(),
            'summary': {'stations': len(stations), 'healthyStations': sum(s['ok'] for s in health),
                        'routes': len(routes), 'healthyRoutes': good, 'failedRoutes': len(routes)-good,
                        'codecs': dict(Counter(r['codec'] for r in results.values() if r['ok']))},
            'stations': health, 'routes': list(results.values())}


def curate(stations, report, limit, *, excluded_ids=()):
    results = {route['url']: route for route in report['routes']}
    excluded = set(excluded_ids)
    candidates = []
    for station in stations:
        if station['id'] in excluded or len(station['id'].encode()) > 39:
            continue
        qualified = []
        for url in station['urls']:
            route = results.get(url)
            if not route or not route['ok'] or not 32 <= route['bitrate'] <= 128:
                continue
            final = canonical_url(route['finalUrl'])
            if final and len(final.encode()) <= 383:
                quality = (not final.startswith('https://'), len(route['warnings']),
                           route['firstPacketMs'] if route['firstPacketMs'] is not None else math.inf)
                qualified.append((quality, final, route))
        qualified.sort(key=lambda item: (item[0], item[1]))
        if not qualified:
            continue
        quality, _, best = qualified[0]
        urls = list(dict.fromkeys(final for _, final, route in qualified if route['codec']==best['codec']))[:3]
        item = dict(station, urls=urls, codec=best['codec'], bitrate=best['bitrate'])
        for key in ('name', 'countryCode', 'country'):
            item[key] = ''.join(ch for ch in str(item.get(key, '')) if ch.isprintable())
        item['displayName'] = catalog.ascii_label(item.get('displayName') or item['name']) or 'RADIO'
        item['displayCountry'] = catalog.ascii_label(item.get('displayCountry') or item['countryCode']) or '??'
        item['genre'] = catalog.ascii_label(item.get('genre', '')) or 'RADIO'
        lon, lat = (item.get(k) for k in ('longitude', 'latitude'))
        valid = all(type(v) in (int, float) for v in (lon,lat)) and -180<=lon<=180 and -90<=lat<=90
        if not item.get('hasGeo') or not valid:
            item.update(hasGeo=False, longitude=0, latitude=0)
        uid = item['id']
        if not item['name'] or not uid.isprintable():
            continue
        # Favor verified HTTPS, alternate routes, reliable headers and fast first audio.
        candidates.append(((quality[0], -len(urls), quality[1], quality[2], not item['hasGeo'], uid), item))
    used_urls, used_names, used_ids = set(), set(), set()
    curated = []
    for _, station in sorted(candidates, key=lambda entry: entry[0]):
        normalized = unicodedata.normalize('NFKC', station['name']).casefold()
        key = (' '.join(normalized.split()), station['countryCode'].casefold())
        if station['id'] in used_ids or key in used_names or used_urls.intersection(station['urls']):
            continue
        used_ids.add(station['id'])
        used_names.add(key)
        used_urls.update(station['urls'])
        curated.append(station)
        if len(curated) == limit:
            break
    return {'version': 4, 'provider': 'Pixel Roamer audit', 'fetchedAt': report['finishedAt'], 'stations': curated}


def atomic_write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile('w', encoding='utf-8', dir=path.parent, delete=False) as file:
        temp = Path(file.name)
        try:
            file.write(text)
            file.close()
            temp.replace(path)
        finally:
            temp.unlink(missing_ok=True)


def report_html(report):
    # Prevent remote metadata from terminating the inert JSON script element.
    payload = json.dumps(report, ensure_ascii=False, separators=(',', ':')).replace('<', '\\u003c')
    return TEMPLATE.read_text(encoding='utf-8').replace('<!-- AUDIT_DATA -->', payload)


def write_outputs(directory, report, curated):
    atomic_write(directory/'health.json', json.dumps(report, ensure_ascii=False, separators=(',', ':'))+'\n')
    atomic_write(directory/'health.html', report_html(report))
    if curated['stations']:
        atomic_write(directory/'firmware/catalog.json', json.dumps(curated, ensure_ascii=False, indent=2)+'\n')
        atomic_write(directory/'firmware/stations_data.h', catalog.render_catalog_header(curated))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--catalog', action='append', type=Path,
                        help='Additional normalized catalog JSON (repeatable)')
    parser.add_argument('--output', type=Path, default=catalog.ROOT/'relay-data'/'audit')
    parser.add_argument('--workers', type=int, default=32)
    parser.add_argument('--rate', type=float, default=16, help='Requests per second globally')
    parser.add_argument('--host-rate', type=float, default=1, help='Requests per second per hostname')
    parser.add_argument('--timeout', type=float, default=6)
    parser.add_argument('--limit', type=int, help='Stop after this many input stations for a smoke test')
    parser.add_argument('--firmware-limit', type=int, default=12, help='Seed stations to export (1–24)')
    parser.add_argument('--input-only', action='store_true', help='Use only explicitly supplied catalogs')
    args = parser.parse_args()
    if not 1 <= args.firmware_limit <= catalog.MAX_STATIONS or (args.limit is not None and args.limit < 1):
        parser.error('Station limit must be positive and the firmware limit must be 1–24')
    if args.input_only and not args.catalog:
        parser.error('--input-only requires --catalog')
    bundled = [] if args.input_only else [catalog.ROOT/'assets'/name for name in ('catalog.json', 'global-catalog.json')]
    try:
        stations = load_stations(bundled + (args.catalog or []))[:args.limit]
        banks = json.loads((catalog.ROOT/'assets/preset-banks.json').read_text(encoding='utf-8'))
        excluded = {entry['id'] for bank in banks for entry in bank['stations']}
        report = audit(stations, workers=args.workers, rate=args.rate, host_rate=args.host_rate,
                       timeout=args.timeout,
                       progress=lambda done, count: print(f'Audited {done:,}/{count:,} routes',
                                                          file=sys.stderr, flush=True))
        curated = curate(stations, report, args.firmware_limit, excluded_ids=excluded)
        write_outputs(args.output, report, curated)
    except (OSError, ValueError, KeyError) as exc:
        parser.exit(1, f'Audit failed: {exc}\n')
    print(f"Audited {len(stations):,} stations; {report['summary']['healthyStations']:,} healthy. "
          f"Exported {len(curated['stations'])} firmware seeds to {args.output}.")
    if not curated['stations']:
        print('No eligible seeds in this run. Existing firmware exports, if present, are from an earlier audit.',
              file=sys.stderr)


if __name__ == '__main__':
    main()
