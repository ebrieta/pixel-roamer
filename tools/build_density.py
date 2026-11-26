"""Compile a small global density grid and country lookup from cached metadata."""
import json
import math
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
# Bound known bad labels before using coordinates as directory search anchors.
# UM has no reliably located broadcaster in this snapshot.
REGION_BOUNDS = {
    'AS': (-172, -168, -15, -10),
    'BQ': (-69, -62, 11, 18),
    'CN': (73, 135, 18, 54),
    'UM': (),
}
# City coordinates cover large countries and gaps in the geotagged directory.
CITY_ANCHORS = [
    ('CN', 116.4074, 39.9042), ('CN', 121.4737, 31.2304),
    ('US', -77.0369, 38.9072), ('US', -104.9903, 39.7392),
    ('DE', 13.4050, 52.5200), ('NL', 4.9041, 52.3676),
    ('JP', 139.6917, 35.6895), ('GB', -0.1276, 51.5072),
]


def unit_vector(lon, lat):
    lon, lat = math.radians(lon), math.radians(lat)
    return math.cos(lat)*math.cos(lon), math.cos(lat)*math.sin(lon), math.sin(lat)


def build(stations):
    bins, countries = [0]*648, {}
    for station in stations:
        if not station['hasGeo']:
            continue
        lon, lat = station['longitude'], station['latitude']
        if not (-180 <= lon <= 180 and -90 <= lat <= 90):
            continue
        cc = station['countryCode']
        if cc in REGION_BOUNDS:
            bounds = REGION_BOUNDS[cc]
            if not bounds or not (bounds[0] <= lon <= bounds[1] and bounds[2] <= lat <= bounds[3]):
                continue
        x, y = min(35, int((lon+180)/10)), min(17, int((lat+90)/10))
        bins[y*36+x] += 1
        if len(cc) == 2 and cc.isascii() and cc.isalpha():
            countries.setdefault(cc, []).append((lon, lat))
    regions = list(CITY_ANCHORS)
    for cc, points in sorted(countries.items()):
        # A single point wins outright. Two unit vectors tie by symmetry.
        best = 0
        if len(points) > 2:
            vectors = [unit_vector(*point) for point in points]
            center = tuple(math.fsum(axis)/len(points) for axis in zip(*vectors))
            # Round the bounded scores so libm noise cannot decide symmetric
            # ties. max() keeps the first catalog entry when scores tie.
            best = max(range(len(points)), key=lambda n: round(
                math.fsum(a*b for a, b in zip(vectors[n], center)), 12))
        regions.append((cc, *points[best]))
    return bins, regions


def main():
    stations = json.loads((ROOT/'assets/global-catalog.json').read_text())['stations']
    bins, regions = build(stations)
    density = ','.join(str(min(65535, n)) for n in bins)
    anchors = ','.join('{"%s",%.6ff,%.6ff}' % region for region in regions)
    (ROOT/'include/directory_density.h').write_text(
        '#pragma once\n#include <stdint.h>\n'
        f'static const uint16_t DIRECTORY_DENSITY[648]={{{density}}};\n'
        'struct DirectoryRegion {const char* code;float lon,lat;};\n'
        f'static const DirectoryRegion DIRECTORY_REGIONS[]={{{anchors}}};\n')
    print(f'{len(stations)} stations; {sum(bins)} mapped; {len(regions)} country anchors; density 1296 bytes')


if __name__ == '__main__':
    main()
