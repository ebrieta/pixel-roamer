"""Offline Web Remote catalog and v0.26 device protocol integration."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'tools'))

import preview_server
from relay_server_test import json_request, start_server


def main():
    stations = [
        dict(id='jazz', name='Blue Hour', country='Japan', countryCode='JP',
             city='Tokyo', genre='Jazz, Blues', hasGeo=True, latitude=35.69, longitude=139.69,
             bitrate=64, urls=['https://example.test/jazz']),
        dict(id='rock', name='BBC Rock', country='United Kingdom', countryCode='GB',
             genre='Rock', hasGeo=False, urls=['https://example.test/rock']),
        dict(id='unknown', name='Unknown FM', country='', genre='Jazz', hasGeo=False, urls=[]),
    ]
    server = preview_server.create_server(('127.0.0.1', 0), preview_server.Store({'stations': stations}))
    base = start_server(server)
    try:
        globe = json_request(base, '/api/remote/globe')
        assert globe['total'] == 3
        assert {row[0] for row in globe['points']} == {'jazz', 'rock'}
        assert all(len(row) == 4 and 0 <= row[3] <= 5 for row in globe['points'])
        vp = json_request(base, '/api/remote/viewport?lon=139.69&lat=35.69&radius=8&limit=20')
        assert vp['total'] == 1 and vp['stations'][0]['id'] == 'jazz' and vp['stations'][0]['b'] == 2
        json_request(base, '/api/remote/viewport?lon=999&lat=0', status=400)
        for query, expected in (
            ('q=blue+japan&city=toKyo&genre=jazz', ['jazz']),
            ('city=london', ['rock']),
            ('genre=jazz', ['jazz', 'unknown']),
            ('q=BBC&genre=jazz', []),
            ('q=Blue&offset=1', []),
        ):
            result = json_request(base, '/api/remote/search?' + query)
            assert [s['id'] for s in result['stations']] == expected, result
        result = json_request(base, '/api/remote/stations?id=unknown&id=absent&id=rock')
        assert [s['id'] for s in result['stations']] == ['unknown', 'rock']
        assert result['stations'][1]['approximate']
        for cmd, value in [('presetSave', 1), ('presetRecall', 9), ('presetClear', 4), ('theme', 3)]:
            data = dict(cmd=cmd, value=value)
            seq = json_request(base, '/api/remote/cmd', data)['seq']
            assert json_request(base, f'/api/device/poll?since={seq-1}')['cmd'] == data
        for cmd, value in [('presetSave', 0), ('presetRecall', 10), ('presetClear', True), ('theme', 4)]:
            json_request(base, '/api/remote/cmd', dict(cmd=cmd, value=value), status=400)
        state = dict(theme=3, presets=['Blue Hour'] + [None] * 8,
                     buffered=16384, capacity=65536, underruns=2, reconnects=1)
        assert json_request(base, '/api/device/state', state)['ok']
        assert json_request(base, '/api/nowplaying')['device'] == state
        json_request(base, '/api/device/state', {'presets': ['bad']}, status=400)
    finally:
        server.shutdown()
        server.server_close()
    print('PASS remote directory filters, hotspot lookup and preset/telemetry protocol')


if __name__ == '__main__':
    main()
