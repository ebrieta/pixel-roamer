"""Bake public-domain Natural Earth land into flash-resident sphere samples.
Usage: python tools/generate_world.py assets/ne_110m_land.geojson
Build-only dependency: Pillow. Firmware has no geographic library dependency.
"""
import json
import math
import pathlib
import sys
from PIL import Image, ImageDraw

root = pathlib.Path(__file__).resolve().parents[1]
source = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else root / "assets/ne_110m_land.geojson"
data = json.loads(source.read_text())
mask = Image.new("1", (1440, 720))
draw = ImageDraw.Draw(mask)
coast = set()
for feature in data["features"]:
    geom = feature["geometry"]
    polygons = geom["coordinates"] if geom["type"] == "MultiPolygon" else [geom["coordinates"]]
    for polygon in polygons:
        for index, ring in enumerate(polygon):
            draw.polygon([((lon + 180) * 4, (90 - lat) * 4) for lon, lat in ring], fill=index == 0)
            for lon, lat in ring:
                coast.add((round(lon * 2) / 2, round(lat * 2) / 2))

def xyz(lon, lat):
    a, b = math.radians(lon), math.radians(lat)
    return tuple(round(v * 32767) for v in (math.cos(b) * math.sin(a), math.sin(b), math.cos(b) * math.cos(a)))

land = []
for latitude in range(-88, 90, 2):
    count = max(1, round(180 * math.cos(math.radians(latitude))))
    for i in range(count):
        longitude = -180 + 360 * i / count
        if mask.getpixel((min(1439, int((longitude + 180) * 4)), int((90 - latitude) * 4))):
            land.append(xyz(longitude, latitude))

out = ["// Generated from Natural Earth 1:110m land. Public domain.",
       "#pragma once", "#include <stdint.h>",
       "struct WorldPoint { int16_t x, y, z; };"]
grid = [xyz(a,b) for b in range(-60,61,30) for a in range(-180,180,4)]
grid += [xyz(a,b) for a in range(-180,180,30) for b in range(-88,90,4)]
for name, points in (("LAND", land), ("COAST", [xyz(*p) for p in sorted(coast)]), ("GRID",grid)):
    out.append("static const WorldPoint " + name + "[] = {")
    out.extend("  {%d,%d,%d}," % p for p in points)
    out.append("};")
(root / "include/world_data.h").write_text("\n".join(out) + "\n")
print(f"land={len(land)}, coast={len(coast)}, map={(len(land)+len(coast))*6} bytes; grid={len(grid)*6} bytes")
