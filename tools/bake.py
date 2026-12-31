#!/usr/bin/env python3
"""bake.py - turn public map data into the files pathwire loads from data/.

    python3 -m venv v && v/bin/pip install numpy pillow rasterio scipy shapely pyshp pyarrow
    v/bin/python tools/bake.py all                    everything the repository ships
    v/bin/python tools/bake.py layer NAME LAT0 LAT1 LON0 LON1 PER_DEGREE
                                                      any other box, as fine as you like
    v/bin/python tools/bake.py mountains              the ranges on the far side
    v/bin/python tools/bake.py mountain NAME LAT0 LAT1 LON0 LON1 PER_DEGREE
                                                      any other box, where the ground is steep
    v/bin/python tools/bake.py surf                   how far out from the beach the sea is, after the layers
    v/bin/python tools/bake.py roads | buildings      vectors only (roads and the bridges near the interstate: some 10 minutes the first time, and 8 GB to look through)

pathwire loads every data/*.pwl it finds and the finest one under a point
wins, so baking a new box is all it takes to sharpen a place.

Where it comes from is in data/CREDITS.txt.
"""
import os, re, struct, sys, zlib
from concurrent.futures import ThreadPoolExecutor
from urllib.request import urlopen
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'data')
CACHE = os.environ.get('PW_CACHE', os.path.join(HERE, '..', 'cache'))
TERR = 'https://s3.amazonaws.com/elevation-tiles-prod/terrarium/%d/%d/%d.png'
WC = 'https://esa-worldcover.s3.eu-central-1.amazonaws.com/v200/2021/map/ESA_WorldCover_10m_2021_v200_%s_Map.tif'
NE = os.environ.get('PW_NE', os.path.join(CACHE, 'natural-earth-vector'))   # a clone of nvkelso/natural-earth-vector
OVERTURE = 'overturemaps-us-west-2/release/' + os.environ.get('PW_OVERTURE', '2026-12-16.0')

# name: lat0 lat1 lon0 lon1 samples-per-degree
LAYERS = {
    'virginia':  (36.40, 39.60, -83.80, -75.00, 400),     # ~250 m
    'corridor':  (36.80, 39.05, -77.75, -76.10, 1600),    # ~65 m, shipyard to DC
    'peninsula': (36.90, 37.50, -77.00, -76.20, 3600),    # ~30 m, James City County and the shipyard
    'shipyard':  (36.965, 37.015, -76.475, -76.410, 10800),  # ~10 m
    'outer_banks': (35.80, 36.60, -76.60, -75.20, 1600),  # ~65 m, Duck and the sounds, up to the state line
    'duck':      (36.130, 36.240, -75.790, -75.725, 10800),  # ~10 m, the town of Duck
    'kill_devil': (35.985, 36.050, -75.700, -75.635, 10800),  # ~10 m, Kill Devil Hills, where the Wrights flew
    'washington': (38.866, 38.912, -77.067, -76.998, 10800),  # ~10 m, the middle of Washington
}

# the far side: heights from the Copernicus DEM, radar from 2010 to 2015. Over 11 of the 8000 m summits its highest
# sample is 87 m short on average; the terrain tiles' is 106 m short.
MOUNTAINS = {
    'high_asia':     (26.0, 46.0, 66.0, 106.0, 100),      # ~1 km: Hindu Kush to Sichuan, Himalaya to Tian Shan
    'himalaya':      (27.2, 29.2, 82.5, 89.0, 400),       # ~250 m, Dhaulagiri to Kangchenjunga
    'karakoram':     (34.8, 37.0, 73.5, 78.0, 400),       # and Nanga Parbat
    'pamir':         (37.5, 39.7, 71.0, 76.0, 400),
    'tian_shan':     (41.3, 43.0, 78.0, 82.0, 400),
    'namcha_barwa':  (29.2, 30.2, 94.4, 95.6, 400),       # and the Tsangpo gorge
    'gongga':        (29.2, 30.1, 101.4, 102.4, 400),
    'everest':       (27.70, 28.20, 86.50, 87.20, 1600),  # ~65 m, Cho Oyu to Makalu
    'k2':            (35.55, 36.00, 76.20, 76.90, 1600),  # and the Gasherbrums
    # ~65 m, one summit or a few
    'kangchenjunga': (27.55, 27.85, 88.00, 88.30, 1600),
    'annapurna':     (28.48, 28.82, 83.35, 84.15, 1600),  # and Dhaulagiri
    'manaslu':       (28.40, 28.65, 84.45, 84.70, 1600),
    'shishapangma':  (28.25, 28.45, 85.65, 85.90, 1600),
    'nanga_parbat':  (35.10, 35.35, 74.40, 74.75, 1600),
    'rakaposhi':     (36.05, 36.25, 74.35, 74.65, 1600),
    'kailash':       (30.95, 31.15, 81.20, 81.45, 1600),
    'kongur':        (38.20, 38.70, 75.00, 75.45, 1600),  # and Muztagh Ata
    'ismoil_somoni': (38.80, 39.05, 71.90, 72.15, 1600),
    'khan_tengri':   (41.95, 42.30, 79.95, 80.30, 1600),  # and Jengish Chokusu
    'gongga_shan':   (29.50, 29.70, 101.75, 102.00, 1600),
    'aoraki':        (-43.70, -43.45, 169.95, 170.35, 1600),
    'puncak_jaya':   (-4.15, -4.00, 137.05, 137.30, 1600),
    'low_s_peak':    (6.00, 6.15, 116.45, 116.70, 1600),
    'fuji':          (35.25, 35.47, 138.60, 138.87, 1600),
    'klyuchevskaya': (55.95, 56.20, 160.40, 160.85, 1600),
    # the farther ranges
    'southern_alps': (-45.0, -42.5, 167.5, 172.0, 400),   # New Zealand
    'papua':         (-4.6, -3.6, 136.6, 138.6, 400),     # Puncak Jaya
    'kinabalu':      (5.8, 6.4, 116.2, 116.9, 400),
    'japan_alps':    (35.0, 37.0, 137.2, 139.2, 400),     # and Fuji
    'kamchatka':     (55.5, 56.5, 159.8, 161.3, 400),     # Klyuchevskaya
}

# ---------------------------------------------------------------- the layer file
def write_layer(name, kind, lat1, lon0, per, a, scale=1.0):
    """kind: h height (int16 * scale m), s how far out from the beach (the same), w water cover 0..255, c land cover class.
    Row 0 is the north edge; sample i sits at (i + .5) / per degrees."""
    a = np.asarray(a)
    h, w = a.shape
    if kind in 'hs':
        q = np.round(a / scale).clip(-32000, 32000).astype(np.int16)
        d = q.copy(); d[1:] = q[1:] - q[:-1]                     # delta up, then left
        e = d.copy(); e[:, 1:] = d[:, 1:] - d[:, :-1]
        u = e.view(np.uint16)
        raw = (u & 255).astype(np.uint8).tobytes() + (u >> 8).astype(np.uint8).tobytes()
    else:
        raw = a.astype(np.uint8).tobytes()
    z = zlib.compress(raw, 9)
    fn = os.path.join(OUT, '%s.%s.pwl' % (name, kind))
    with open(fn, 'wb') as f:
        f.write(struct.pack('<4sIiidddd', b'PWL1', ord(kind), w, h, lat1, lon0, per, scale))
        f.write(struct.pack('<QQ', len(raw), len(z))); f.write(z)
    print('%-28s %6d x %-6d %8.2f MB' % (os.path.basename(fn), w, h, len(z) / 1e6), flush=True)

def grid(lat0, lat1, lon0, lon1, per):
    w, h = round((lon1 - lon0) * per), round((lat1 - lat0) * per)
    return lat1 - (np.arange(h) + .5) / per, lon0 + (np.arange(w) + .5) / per

# ---------------------------------------------------------------- elevation
def tile(z, x, y):
    from PIL import Image
    fn = os.path.join(CACHE, 'terr', '%d_%d_%d.png' % (z, x, y))
    if not os.path.exists(fn):
        os.makedirs(os.path.dirname(fn), exist_ok=True)
        for k in range(5):
            try: b = urlopen(TERR % (z, x, y), timeout=30).read(); break
            except Exception:
                if k == 4: raise
        open(fn + '.tmp', 'wb').write(b); os.rename(fn + '.tmp', fn)
    r = np.asarray(Image.open(fn).convert('RGB')).astype(np.float32)
    return r[..., 0] * 256 + r[..., 1] + r[..., 2] / 256 - 32768

def elevation(lat, lon, per):
    z = 0
    while 256 * 2 ** z / 360 < per * .8 and z < 14: z += 1
    n = 2 ** z
    fx = (lon + 180) / 360 * n * 256 - .5
    s = np.sin(np.radians(np.clip(lat, -85.05, 85.05)))
    fy = (.5 - np.log((1 + s) / (1 - s)) / (4 * np.pi)) * n * 256 - .5
    x0, x1 = int(np.floor(fx.min())) // 256, int(np.floor(fx.max()) + 1) // 256
    y0, y1 = max(0, int(np.floor(fy.min())) // 256), min(n - 1, int(np.floor(fy.max()) + 1) // 256)
    m = np.zeros(((y1 - y0 + 1) * 256, (x1 - x0 + 1) * 256), np.float32)
    jobs = [(x, y) for y in range(y0, y1 + 1) for x in range(x0, x1 + 1)]
    print('  z%d, %d elevation tiles' % (z, len(jobs)), flush=True)
    def one(j):
        x, y = j; m[(y - y0) * 256:(y - y0 + 1) * 256, (x - x0) * 256:(x - x0 + 1) * 256] = tile(z, x % n, y)
    with ThreadPoolExecutor(24) as p: list(p.map(one, jobs))
    fx = np.clip(fx - x0 * 256, 0, m.shape[1] - 1.001); fy = np.clip(fy - y0 * 256, 0, m.shape[0] - 1.001)
    ix, iy = fx.astype(int), fy.astype(int); tx, ty = (fx - ix).astype(np.float32), (fy - iy).astype(np.float32)[:, None]
    a = m[iy][:, ix] * (1 - tx) + m[iy][:, ix + 1] * tx
    b = m[iy + 1][:, ix] * (1 - tx) + m[iy + 1][:, ix + 1] * tx
    return a * (1 - ty) + b * ty

DEM = 'https://copernicus-dem-%dm.s3.eu-central-1.amazonaws.com/%s/%s.tif'

def copernicus(lat0, lat1, lon0, lon1, per):
    """Each sample is the mean of the ground in its cell, so a sharp summit comes out lower than it is.
    Where there is no tile (sea, and a few countries) the answer is nan."""
    import rasterio
    from rasterio.enums import Resampling
    from rasterio.transform import from_origin
    from rasterio.warp import reproject
    m, arc, full = (30, 10, 3600) if per > 600 else (90, 30, 1200)
    k = full
    while k % 2 == 0 and k / 2 >= per * 3: k //= 2                # no finer than it takes
    a, b, c, d = int(np.floor(lat0 - .01)), int(np.ceil(lat1 + .01)), int(np.floor(lon0 - .01)), int(np.ceil(lon1 + .01))
    big = np.full(((b - a) * k, (d - c) * k), np.nan, np.float32)
    jobs = [(la, lo) for la in range(a, b) for lo in range(c, d)]
    print('  %d tiles of %d m, read at %d per degree' % (len(jobs), m, k), flush=True)
    def one(j):
        la, lo = j
        n = 'Copernicus_DSM_COG_%d_%s%02d_00_%s%03d_00_DEM' % (arc, 'NS'[la < 0], abs(la), 'EW'[lo < 0], abs(lo))
        try: s = rasterio.open('/vsicurl/' + DEM % (m, n, n))
        except rasterio.errors.RasterioIOError as e:
            if '404' in str(e) or 'does not exist' in str(e): return 0
            raise                                                 # a tile that is there but would not come
        with s: big[(b - 1 - la) * k:(b - la) * k, (lo - c) * k:(lo - c + 1) * k] = s.read(1, out_shape=(k, k), resampling=Resampling.average)
        return 1
    with rasterio.Env(GDAL_DISABLE_READDIR_ON_OPEN='EMPTY_DIR', CPL_VSIL_CURL_ALLOWED_EXTENSIONS='.tif', GDAL_HTTP_MAX_RETRY=4):
        with ThreadPoolExecutor(16) as p: got = sum(p.map(one, jobs))
    if got < len(jobs): print('  %d of them are not there' % (len(jobs) - got), flush=True)
    out = np.full((round((lat1 - lat0) * per), round((lon1 - lon0) * per)), np.nan, np.float32)
    e = .5 / full                                                 # their tiles hang half a sample over to the north west
    reproject(big, out, src_transform=from_origin(c - e, b + e, 1 / k, 1 / k), dst_transform=from_origin(lon0, lat1, 1 / per, 1 / per),
              src_crs='EPSG:4326', dst_crs='EPSG:4326', src_nodata=np.nan, dst_nodata=np.nan,
              resampling=Resampling.average if k >= per * 2 else Resampling.bilinear)
    return out

# ---------------------------------------------------------------- land cover and water (ESA WorldCover)
CLS = {0: 0, 10: 1, 20: 2, 30: 3, 40: 4, 50: 5, 60: 6, 70: 7, 80: 8, 90: 9, 95: 10, 100: 11}
LUT = np.zeros(256, np.uint8)
for k, v in CLS.items(): LUT[k] = v

def wcname(la, lo): return '%s%02d%s%03d' % ('NS'[la < 0], abs(la), 'EW'[lo < 0], abs(lo))

def cover(lat0, lat1, lon0, lon1, per):
    import rasterio
    from rasterio.windows import from_bounds
    os.environ.setdefault('CURL_CA_BUNDLE', os.environ.get('SSL_CERT_FILE', '/etc/ssl/certs/ca-certificates.crt'))
    w, h = round((lon1 - lon0) * per), round((lat1 - lat0) * per)
    cls = np.zeros((h, w), np.uint8); wat = np.full((h, w), 255, np.uint8)
    tiles = [(la, lo) for la in range(int(np.floor(lat0 / 3)) * 3, int(np.ceil(lat1)), 3)
                      for lo in range(int(np.floor(lon0 / 3)) * 3, int(np.ceil(lon1)), 3)]
    strips = []
    for la, lo in tiles:                                         # in half-degree rows so they run side by side
        for k in range(6):
            a, b = max(lat0, la + k * .5), min(lat1, la + (k + 1) * .5)
            c, d = max(lon0, lo), min(lon1, lo + 3)
            if a < b and c < d: strips.append((la, lo, a, b, c, d))
    def one(s):
        la, lo, a, b, c, d = s
        try: src = rasterio.open('/vsicurl/' + WC % wcname(la, lo))
        except rasterio.errors.RasterioIOError: return            # no tile: open ocean
        r0, r1 = round((lat1 - b) * per), round((lat1 - a) * per); c0, c1 = round((c - lon0) * per), round((d - lon0) * per)
        k = max(1, min(4, int(12000 / per)))                      # oversample, then vote and average
        with src: t = src.read(1, window=from_bounds(c, a, d, b, src.transform), out_shape=((r1 - r0) * k, (c1 - c0) * k))
        t = LUT[t].reshape(r1 - r0, k, c1 - c0, k).transpose(0, 2, 1, 3).reshape(r1 - r0, c1 - c0, k * k)
        wat[r0:r1, c0:c1] = np.round(((t == 8) | (t == 0)).mean(2) * 255)
        n = np.stack([(t == i).sum(2) if i else np.zeros(t.shape[:2], int) for i in range(12)], 2)
        cls[r0:r1, c0:c1] = n.argmax(2)
    with rasterio.Env(GDAL_DISABLE_READDIR_ON_OPEN='EMPTY_DIR', CPL_VSIL_CURL_ALLOWED_EXTENSIONS='.tif', GDAL_HTTP_MAX_RETRY=4):
        with ThreadPoolExecutor(12) as p: list(p.map(one, strips))
    return cls, wat

def flatten(e, w):
    """Water is level: tidal water at 0 (piers, ships and cranes are in the elevation data), each pond at its own median."""
    from scipy import ndimage
    lab, n = ndimage.label(w > 127)
    if not n: return e
    big = np.flatnonzero(np.bincount(lab.ravel())[1:] >= 6) + 1
    med = np.zeros(n + 1, np.float32); keep = np.zeros(n + 1, bool)
    med[big] = ndimage.median(e, lab, big); keep[big] = True
    med[med < 1.5] = 0
    m = keep[lab]
    e = e.copy(); e[m] = med[lab][m]
    e[~m & (e < .5)] = .5                                         # and dry land is above it
    return e

def layer(name, lat0, lat1, lon0, lon1, per):
    la, lo = grid(lat0, lat1, lon0, lon1, per)
    c, w = cover(lat0, lat1, lon0, lon1, per)
    write_layer(name, 'h', lat1, lon0, per, flatten(elevation(la, lo, per), w), 0.25)
    write_layer(name, 'c', lat1, lon0, per, c); write_layer(name, 'w', lat1, lon0, per, w)

def mountain(name, lat0, lat1, lon0, lon1, per):
    """Like layer(), but rivers here run downhill, so water keeps the height it has (lakes are level already)."""
    la, lo = grid(lat0, lat1, lon0, lon1, per)
    c, w = cover(lat0, lat1, lon0, lon1, per)
    e = copernicus(lat0, lat1, lon0, lon1, per)
    hole = np.isnan(e)
    if hole.any(): e[hole] = elevation(la, lo, per)[hole]
    e[(w > 127) & (e < 1.5)] = 0                                  # the sea
    e[(w <= 127) & (e < .5) & (e > -5)] = .5                      # but Turfan really is below it
    print('  highest %.0f m at %.4f %.4f' % (e.max(), la[e.argmax() // e.shape[1]], lo[e.argmax() % e.shape[1]]), flush=True)
    write_layer(name, 'h', lat1, lon0, per, e, 2.0 if per < 200 else 1.0)
    write_layer(name, 'c', lat1, lon0, per, c); write_layer(name, 'w', lat1, lon0, per, w)

# ---------------------------------------------------------------- the whole world, crude
def geoj(name):
    import json, subprocess
    return json.loads(subprocess.check_output(['git', '-C', NE, 'show', 'HEAD:geojson/%s.geojson' % name]))['features']

def world():
    import rasterio
    from rasterio.features import rasterize
    from rasterio.transform import from_origin
    per = 12
    la, lo = grid(-90, 90, -180, 180, per)
    k = 90                                                        # water at 1/30 degree, 3x3 oversampled
    T = from_origin(-180, 90, 1 / k, 1 / k)
    m = rasterize([f['geometry'] for f in geoj('ne_10m_land') + geoj('ne_10m_minor_islands')], (180 * k, 360 * k), transform=T, dtype='uint8')
    m &= 1 - rasterize([f['geometry'] for f in geoj('ne_10m_lakes') if f['geometry']], (180 * k, 360 * k), transform=T, dtype='uint8')
    w = 255 - np.round(m.reshape(180 * k // 3, 3, 360 * k // 3, 3).mean((1, 3)) * 255)
    write_layer('world', 'w', 90, -180, k // 3, w)
    e = elevation(la, lo, per)
    i = ((90 - la) * k).astype(int).clip(0, 180 * k - 1); j = ((lo + 180) * k).astype(int).clip(0, 360 * k - 1)
    e[(m[i][:, j] == 0) & (e < 5)] = 0                             # sea level wherever the ocean is
    write_layer('world', 'h', 90, -180, per, e, 4.0)
    per = 30
    cls = np.zeros((180 * per, 360 * per), np.uint8)
    os.environ.setdefault('CURL_CA_BUNDLE', os.environ.get('SSL_CERT_FILE', '/etc/ssl/certs/ca-certificates.crt'))
    jobs = [(a, b) for a in range(-60, 84, 3) for b in range(-180, 180, 3)
            if m[(87 - a) * k:(90 - a) * k, (b + 180) * k:(b + 183) * k].any()]
    print('  %d cover tiles' % len(jobs), flush=True)
    def one(j):
        a, b = j
        try:
            with rasterio.open('/vsicurl/' + WC % wcname(a, b)) as s: t = s.read(1, out_shape=(3 * per, 3 * per))
        except rasterio.errors.RasterioIOError: return
        cls[(87 - a) * per:(90 - a) * per, (b + 180) * per:(b + 183) * per] = LUT[t]
    with rasterio.Env(GDAL_DISABLE_READDIR_ON_OPEN='EMPTY_DIR', CPL_VSIL_CURL_ALLOWED_EXTENSIONS='.tif', GDAL_HTTP_MAX_RETRY=4):
        with ThreadPoolExecutor(48) as p: list(p.map(one, jobs))
    cls[150 * per:] = 7                                           # Antarctica is not in WorldCover: ice
    write_layer('world', 'c', 90, -180, per, cls)

# ---------------------------------------------------------------- roads and rivers: data/lines.pwv
# classes: 0 motorway 1 trunk 2 primary 3 secondary 4 tertiary 5 street 6 river 7 state line 8 county line 9 rail
def overture(theme, typ, box, cols, f=None, near=None):               # near: only what touches this shape
    import pyarrow.dataset as ds, pyarrow.fs as pf, pyarrow.compute as pc
    fs = pf.S3FileSystem(anonymous=True, region='us-west-2', proxy_options=os.environ.get('HTTPS_PROXY') or None, tls_ca_file_path=os.environ.get('SSL_CERT_FILE') or None)
    d = ds.dataset('%s/theme=%s/type=%s/' % (OVERTURE, theme, typ), filesystem=fs, format='parquet')
    b = lambda k: pc.field('bbox', k)
    g = (b('xmin') < box[3]) & (b('xmax') > box[2]) & (b('ymin') < box[1]) & (b('ymax') > box[0])
    r = []
    for b in d.scanner(columns=cols, filter=g if f is None else g & f, batch_readahead=4, fragment_readahead=16).to_batches():
        if near is not None and len(b): import shapely; b = b.take(np.flatnonzero(shapely.intersects(near, shapely.from_wkb(b.column('geometry').to_numpy(zero_copy_only=False)))))
        r += b.to_pylist()
    return r

# ---------------------------------------------------------------- tags of single ways, out of the whole planet
# Overture leaves out how many lanes a road has. OpenStreetMap's planet file is on S3 in id order, so
# the blocks that hold the ways wanted can be found by halving, without the other 90 GB.
PLANET = 'https://osm-planet-us-west-2.s3.us-west-2.amazonaws.com/planet/pbf/' + os.environ.get('PW_PLANET', '2026/planet-261207.osm.pbf')

def varint(b, p):
    v = s = 0
    while True:
        c = b[p]; p += 1; v |= (c & 127) << s; s += 7
        if c < 128: return v, p

def fields(b, p, e):                                              # protobuf: number, value or (from, to)
    while p < e:
        k, p = varint(b, p)
        if k & 7 == 0: v, p = varint(b, p); yield k >> 3, v
        elif k & 7 == 2: n, p = varint(b, p); yield k >> 3, (p, p + n); p += n
        else: p += 4 if k & 7 == 5 else 8

def part(a, n):
    from urllib.request import Request
    for k in range(5):
        try: return urlopen(Request(PLANET, headers={'Range': 'bytes=%d-%d' % (a, a + n - 1)}), timeout=60).read()
        except Exception:
            if k == 4: raise

def block(job):
    """The first block of ways at or after `at`: where it starts and ends, its first and last id, and the tags of those in ids."""
    at, end, ids = job
    b, q = b'', at
    while True:                                                    # blocks start with a length and this
        i = b.find(b'\n\x07OSMData', 4)
        if i > 0: break
        if q >= end: return None
        b += part(q, 1 << 21); q += 1 << 21
    n = struct.unpack('>I', b[i - 4:i])[0]; z = dict(fields(b, i, i + n))[3]; p = i + n
    if len(b) < p + z: b += part(q, p + z - len(b))
    f = dict(fields(b, p, p + z)); r = zlib.decompress(b[f[3][0]:f[3][1]])
    strs, first, last, got = [], None, None, {}
    for k, v in fields(r, 0, len(r)):
        if k == 1: strs = [x for _, x in fields(r, *v)]
        if k != 2: continue
        for kk, w in fields(r, *v):
            if kk in (1, 2): return at + i - 4, at + p + z, 0, 0, {}            # nodes: too early
            if kk == 4: return at + i - 4, at + p + z, 1 << 60, 1 << 60, {}     # relations: too late
            if kk != 3: continue
            wid = varint(r, w[0] + 1)[0]
            first = wid if first is None else first; last = wid
            if wid in ids:
                g = {k: v for k, v in fields(r, *w) if k in (2, 3)}; kv = []
                for m in (2, 3):
                    t, x = [], g.get(m, (0, 0))
                    while x[0] < x[1]: v, y = varint(r, x[0]); x = (y, x[1]); t.append(r[slice(*strs[v])].decode())
                    kv.append(t)
                got[wid] = dict(zip(*kv))
    return at + i - 4, at + p + z, first, last, got

def way_tags(ids):
    from concurrent.futures import ProcessPoolExecutor
    from urllib.request import Request
    size = int(urlopen(Request(PLANET, method='HEAD'), timeout=60).headers['Content-Length'])
    todo, tags, n = [(size // 2, size, sorted(ids))], {}, 0
    with ProcessPoolExecutor(min(16, 4 * (os.cpu_count() or 1))) as pool:       # mostly waiting
        while todo:                                                # each round halves every stretch that still has ids in it
            mid = [a if not n or b - a < 6 << 20 else a + (b - a) // 2 for a, b, _ in todo]   # a stretch starts where a block does
            res = list(pool.map(block, [(m, b, frozenset(w)) for m, (a, b, w) in zip(mid, todo)], chunksize=1)); nxt = []
            for m, (a, b, w), x in zip(mid, todo, res):
                lo = 0 if not n else a
                if x is None: x = (m, b, 1 << 60, 1 << 60, {})
                tags.update(x[4])
                l, r = [i for i in w if i < x[2]], [i for i in w if i > x[3]]
                if l and m > lo: nxt.append((lo, m, l))
                if r and x[1] < b: nxt.append((x[1], b, r))
            todo = nxt; n += 1
            print('  round %d: %d of %d ways, %d stretches left' % (n, len(tags), len(ids), len(todo)), flush=True)
    return tags

def cached(key, fn):
    import hashlib, pickle
    p = os.path.join(CACHE, 'ov_' + hashlib.md5(repr((OVERTURE, key)).encode()).hexdigest() + '.pkl')
    if not os.path.exists(p):
        r = fn(); pickle.dump(r, open(p + '.tmp', 'wb')); os.rename(p + '.tmp', p)
    return pickle.load(open(p, 'rb'))

STATES = (36.3, 39.6, -83.9, -75.0)
CORR = LAYERS['corridor'][:4]
LOCAL = [(37.10, 37.46, -76.95, -76.55), (36.95, 37.05, -76.50, -76.38), (38.86, 38.92, -77.08, -76.98), (37.51, 37.57, -77.47, -77.40), LAYERS['duck'][:4], LAYERS['kill_devil'][:4]]
WHOLE = {64, 95, 395, 664, 295, 495, 195}                          # interstates whose lanes are looked up, and those of whatever joins them

def numbers(r, net): return {int(x['ref']) for x in r['routes'] or [] if x.get('network') == net and (x.get('ref') or '').isdigit()}

def title(routes, names, ref=''):
    """What the signs call it. A stretch with two interstate numbers has both: I-95 / I-495.
    ref is what the way itself says ("I 95;US 17"): the route has holes in it where the road does not."""
    i, e = numbers({'routes': routes}, 'US:I'), numbers({'routes': routes}, 'US:I:Express')
    for k, x in re.findall(r'\bI[ -](\d+)( EXPR)?\s*(?=;|$)', ref): (e if x else i).add(int(k))
    nm = (names or {}).get('primary') or ''
    x = re.match(r'(?:I[- ]?)?(\d+) Express', nm)
    if e or (x and not i): return 'I-%d Express' % (min(e) if e else int(x[1]))
    if i: return ' / '.join('I-%d' % k for k in sorted(i))
    rt = sorted([x for x in routes if x.get('ref')], key=lambda x: {'US:US': 1}.get(x.get('network') or '', 2))
    if rt: return {'US:US': 'US ', 'US:VA': 'VA ', 'US:NC': 'NC '}.get(rt[0].get('network') or '', '') + rt[0]['ref']
    return nm

def way_ids(r): return [(int(x['record_id'][1:].split('@')[0]), x['between']) for x in r['sources'] or [] if (x.get('record_id') or '')[:1] == 'w']

def pieces(r, also=()):
    """A road cut wherever its number, its lanes or its standing change, and at `also`: points, routes, flags, the way it came from and where along it is."""
    import shapely.wkb
    q = np.asarray(shapely.wkb.loads(r['geometry']).coords)[:, :2]; ways = way_ids(r)
    s = np.concatenate([[0], np.cumsum(np.hypot(np.diff(q[:, 0]) * np.cos(np.radians(q[0, 1])), np.diff(q[:, 1])))]); total = s[-1] * 111000; s /= s[-1]
    cut = sorted({0., 1.} | {k for b in [x['between'] for x in (r['routes'] or []) + (r['road_flags'] or [])] + [b for _, b in ways] + [also] for k in b or []})
    near = lambda k: s[abs(s - k).argmin()] if abs(s - k).min() * total < 1.5 else k      # cuts are at corners; where along is only good to a metre
    cut = sorted({near(k) for k in cut}); at = lambda k: np.array([np.interp(k, s, q[:, 0]), np.interp(k, s, q[:, 1])])
    for a, b in zip(cut, cut[1:]):
        m = (a + b) / 2; on = lambda x: not x or x[0] <= m <= x[1]
        yield (np.vstack([at(a), q[(s > a) & (s < b)], at(b)]), [x for x in r['routes'] or [] if on(x['between'])],
               {v for x in r['road_flags'] or [] if on(x['between']) for v in x['values']}, next((i for i, x in ways if on(x)), 0), m)

def tunnels(rows, least=150):
    """The roads' tunnels: id -> where along it. Shorter ones are underpasses, open at both ends, and the ground is dug for those."""
    import shapely, shapely.ops
    g, at = [], []
    for r in rows:
        for f in r['road_flags'] or [] if 'road_flags' in r else []:
            if 'is_tunnel' in f['values']: a, b = f['between'] or (0., 1.); q = shapely.ops.substring(shapely.from_wkb(r['geometry']), a, b, normalized=True); g.append(shapely.transform(q, lambda p, c=np.cos(np.radians(q.centroid.y)): p * (111320 * c, 110990))); at.append((r['id'], (a, b)))
    if not g: return {}
    u, out = shapely.union_all([x.buffer(1) for x in g]), {}
    for p in u.geoms if hasattr(u, 'geoms') else [u]:
        if np.hypot(p.bounds[2] - p.bounds[0], p.bounds[3] - p.bounds[1]) >= least:
            for x, (i, b) in zip(g, at):
                if x.intersects(p): out.setdefault(i, []).append(b)
    return out

def tags_of(got):
    """way id -> its tags, for the interstates in WHOLE and every ramp and express lane within some 400 m of them"""
    import shapely, shapely.wkb
    mw = [r for r in got if r['class'] == 'motorway']; g = [shapely.wkb.loads(r['geometry']) for r in mw]
    t = shapely.STRtree([x for r, x in zip(mw, g) if (numbers(r, 'US:I') | numbers(r, 'US:I:Express')) & WHOLE])
    ids = sorted({i for k in set(t.query(g, 'dwithin', .004)[0].tolist()) for i, _ in way_ids(mw[k])})
    tags = cached(('ways', PLANET, ids), lambda: way_tags(ids))
    print('  lanes known for %d of %d ways' % (sum('lanes' in t for t in tags.values()), len(ids)), flush=True)
    return tags

RANK = {'motorway': 0, 'trunk': 1, 'primary': 2, 'secondary': 3, 'tertiary': 4, 'residential': 5, 'unclassified': 5, 'living_street': 5, 'pedestrian': 5, 'service': 5, 'standard_gauge': 9, 'subway': 9}
def lanes_of(r, flags, t):                                         # a motorway's lanes, and is it a ramp
    ramp = r['subclass'] == 'link' or 'is_link' in flags; n = re.match(r'[1-9]\d*', t.get('lanes', '')); return min(15, int(n[0])) if n else 1 if ramp else 2, int(ramp)

OLD_TOWN = (37.2660, 37.2780, -76.7115, -76.6880)                     # Williamsburg
def plain(r):
    """Roads nobody painted a line on: half as wide as they are, in half metres; 0 for the rest. The Colonial Parkway is 30 ft of river gravel in concrete, and the old streets of
    Williamsburg look like dirt."""
    import shapely.wkb
    n = (r['names'] or {}).get('primary') or ''
    if n == 'Colonial Parkway' and r['subclass'] != 'link': return 9
    if r['class'] not in ('living_street', 'pedestrian'): return 0
    x0, y0, x1, y1 = shapely.wkb.loads(r['geometry']).bounds; return (11 if 'Duke of Gloucester' in n else 7) if y0 > OLD_TOWN[0] and y1 < OLD_TOWN[1] and x0 > OLD_TOWN[2] and x1 < OLD_TOWN[3] else 0

def network(got):
    """every road and railway within some 400 m of the way from the shipyard to DC, and of the motorways beside it"""
    import shapely, shapely.wkb, pyarrow.compute as pc
    mw = [r for r in got if r['class'] == 'motorway']; g = np.array([shapely.wkb.loads(r['geometry']) for r in mw]); x, y = shapely.get_coordinates(shapely.centroid(g)).T
    way = np.array([bool((numbers(r, 'US:I') | numbers(r, 'US:I:Express')) & {64, 95, 395, 664}) for r in mw]) & shapely.intersects(g, shapely.box(-77.75, 36.93, -76.10, 38.93)) \
        & (y > 36.965) & ((y > 37.52) | (y < 37.62) & (x < -76.37) & (x > -77.52) & ((x > -77.36) | (y > 37.525)))
    about = lambda k, m: shapely.union_all(shapely.buffer(shapely.simplify(g[k], 1e-4), m, quad_segs=3))
    b = about(way, .006); shapely.prepare(b); by = about(shapely.intersects(b, g) | way, .004); shapely.prepare(by); x0, y0, x1, y1 = by.bounds
    def fetch():
        rs = overture('transportation', 'segment', (y0, y1, x0, x1), ['id', 'class', 'subclass', 'names', 'routes', 'road_flags', 'rail_flags', 'level_rules', 'sources', 'connectors', 'geometry'], pc.field('class').isin(list(RANK)), by)
        return [r for r in rs if r['class'] != 'service' or any('is_bridge' in f['values'] for f in r['road_flags'] or [])]
    return cached(('network', 1, [round(x, 4) for x in by.bounds]), fetch), by

def read_layer(name, kind):
    b = open(os.path.join(OUT, '%s.%s.pwl' % (name, kind)), 'rb').read(); _, _, w, h, lat1, lon0, per, scale = struct.unpack('<4sIiidddd', b[:48]); r = np.frombuffer(zlib.decompress(b[64:]), np.uint8); n = w * h
    if kind not in 'hs': return r.reshape(h, w).copy(), lat1, lon0, per, 1.
    return np.cumsum(np.cumsum((r[:n].astype(np.uint16) | r[n:].astype(np.uint16) << 8).reshape(h, w), 1, dtype=np.uint16), 0, dtype=np.uint16).astype(np.int16) * scale, lat1, lon0, per, scale

# ---------------------------------------------------------------- how far it is to the beach
SURF = {'coast': (35.80, 36.92, -76.10, -75.20, 1600), 'duck': (36.130, 36.240, -75.790, -75.725, 10800), 'kill_devil': (35.985, 36.050, -75.700, -75.635, 10800)}      # Cape Henry to below Oregon Inlet; two towns

def surf():
    """Where breakers are: metres out from the beach, less than 0 up the sand, -40 where there is no open sea. Run it after the layers it looks at."""
    from scipy import ndimage
    L = [read_layer(n, 'w') for n in ('duck_beach', 'first_flight', 'duck', 'kill_devil', 'peninsula', 'corridor', 'outer_banks', 'virginia')]       # finest first, blended as pathwire blends them
    def wet(la, lo):
        have = np.zeros((len(la), len(lo)), np.float32); s = have.copy()
        for a, lat1, lon0, per, _ in L:
            y, x = (lat1 - la) * per, (lo - lon0) * per; j, i = np.nonzero((y > 0) & (y < a.shape[0]))[0], np.nonzero((x > 0) & (x < a.shape[1]))[0]
            if not len(j) or not len(i): continue
            y, x = y[j], x[i]; k = np.clip(np.minimum(np.minimum(y, a.shape[0] - y)[:, None], np.minimum(x, a.shape[1] - x)[None]) / 12, 0, 1) * (1 - have[j[0]:j[-1] + 1, i[0]:i[-1] + 1])
            s[j[0]:j[-1] + 1, i[0]:i[-1] + 1] += k * ndimage.map_coordinates(a.astype(np.float32), np.meshgrid(y - .5, x - .5, indexing='ij'), order=1, mode='nearest'); have[j[0]:j[-1] + 1, i[0]:i[-1] + 1] += k
        return s > 127.5 * have
    lat0, lat1, lon0, lon1, per = SURF['coast']; la, lo = grid(lat0, lat1, lon0, lon1, per); d = 111000 / per, 111000 / per * np.cos(np.radians(36.3)); w = wet(la, lo)
    w[:, -20:] = 1; w[(la > 36.88)[:, None] & (lo < -76.0)[None]] = 0              # Chesapeake Bay has no swell
    n, _ = ndimage.label(ndimage.distance_transform_edt(w, d) > 1500); wide = n == n[len(la) // 2, -1]
    sea = w & (ndimage.distance_transform_edt(~wide, d) < 1800); far = lat1, lon0, per, sea      # not up the inlets, nor the sounds behind them
    for name, (a0, a1, o0, o1, p) in SURF.items():
        k = 4 if name == 'coast' else 5; la, lo = grid(a0, a1, o0, o1, p * k); y, x = ((far[0] - la) * far[2]).astype(int), ((lo - far[1]) * far[2]).astype(int); step = 111000 / p / k, 111000 / p / k * np.cos(np.radians((a0 + a1) / 2))
        w = wet(la, lo); s = w & ndimage.binary_dilation(far[3], iterations=2)[np.ix_(y, x)]; m, _ = ndimage.label(s); s = m == m[len(la) // 2, -1]
        d = np.where(s, ndimage.distance_transform_edt(w, step).clip(0, 1500), -ndimage.distance_transform_edt(~s, step).clip(0, 40)); d[w & ~s] = -40
        h, v = len(la) // k, len(lo) // k; write_layer(name, 's', a1, o0, p, d[:h * k, :v * k].reshape(h, k, v, k).mean((1, 3)), .1)
    for name, field in (('duck', 'duck'), ('kill_devil', 'kill_devil'), ('outer_banks', 'coast')):  # a map this coarse has the dune start in the water: no steeper than a beach is, 1 in 9
        g, lat1, lon0, per, scale = read_layer(name, 'h'); f, a1, o0, q, _ = read_layer(field, 's'); la, lo = lat1 - (np.arange(g.shape[0]) + .5) / per, lon0 + (np.arange(g.shape[1]) + .5) / per
        d = ndimage.map_coordinates(f, np.meshgrid((a1 - la) * q - .5, (lo - o0) * q - .5, indexing='ij'), order=1, mode='nearest'); m = (d > -39) & (d < 0) & (g > -d / 9 + .05)
        g[m] = -d[m] / 9 + .05; print('  %s: %d places by the sea brought down' % (name, m.sum())); write_layer(name, 'h', lat1, lon0, per, g, scale)

def river_under(pts):
    """The satellite took bridges for land. Where there is water on both sides of one, there is water under it. pts: lon lat along every bridge."""
    from scipy import ndimage
    for name in ('corridor', 'peninsula', 'shipyard'):              # the finest there is along the way
        w, lat1, lon0, per, _ = read_layer(name, 'w'); y, x = np.floor((lat1 - pts[:, 1]) * per).astype(int), np.floor((pts[:, 0] - lon0) * per).astype(int); k = (y >= 0) & (y < w.shape[0]) & (x >= 0) & (x < w.shape[1])
        if not k.any(): continue
        cell = (111000 / per, 111000 / per * np.cos(np.radians(lat1 - w.shape[0] / per / 2))); on = np.ones(w.shape, bool); on[y[k], x[k]] = False
        near = ndimage.distance_transform_edt(on, sampling=cell) < 60 + cell[0] / 2; ry, rx = (int(np.ceil(100 / c)) for c in cell); j, i = np.mgrid[-ry:ry + 1, -rx:rx + 1]
        v = np.where(near, np.maximum(w, ndimage.grey_closing(w, footprint=(j / ry) ** 2 + (i / rx) ** 2 <= 1.01)), w); new = (v > 127) & (w <= 127)
        if not (v != w).any(): continue
        e, _, _, _, scale = read_layer(name, 'h'); c = read_layer(name, 'c')[0]; at = ndimage.distance_transform_edt(w <= 127, return_distances=False, return_indices=True); e[new] = e[tuple(at[:, new])]; c[new] = 8
        print('  %s: %d places under bridges are water' % (name, new.sum())); write_layer(name, 'w', lat1, lon0, per, v); write_layer(name, 'h', lat1, lon0, per, e, scale); write_layer(name, 'c', lat1, lon0, per, c)

def raised(got, tags):
    """data/decks.pwd: the bridges near the interstate and the banks up to them. Returns the roads there, where each is off the ground, which cross another, and how near is near."""
    import shapely.wkb, decks
    rows, by = network(got); open_ = lambda r: r['class'] != 'motorway' or numbers(r, 'US:I') or not any('is_under_construction' in f['values'] for f in r['road_flags'] or [])
    rows = [r for r in rows if open_(r)]
    def cuts(r):
        q = np.asarray(shapely.wkb.loads(r['geometry']).coords)[:, :2]; s = np.r_[0, np.cumsum(np.hypot(np.diff(q[:, 0]) * np.cos(np.radians(q[0, 1])), np.diff(q[:, 1])))]; total = s[-1] * 111000; s /= s[-1]
        ways, fl, lv, m0 = way_ids(r), (r['road_flags'] or []) + (r['rail_flags'] or []), r['level_rules'] or [], r['class'] == 'motorway'; out = []
        cut = sorted({0., 1.} | {k for b in [x['between'] for x in fl + lv] + ([b for _, b in ways] if m0 else []) for k in b or []})
        for a, b in zip(cut, cut[1:]):
            m = (a + b) / 2; on = lambda x: not x or x[0] <= m <= x[1]; f = {v for x in fl if on(x['between']) for v in x['values']}
            out.append((b, *(lanes_of(r, f, tags.get(next((i for i, x in ways if on(x)), 0), {})) if m0 else (plain(r), 2) if plain(r) else (0, int(r['subclass'] == 'link'))), f, next((x['value'] for x in lv if on(x['between'])), 0)))
        return q, s, total, out
    roads = decks.build(rows, cuts, RANK); on = []
    for o in roads:
        for a, b, t in zip(o.cut, o.cut[1:], o.attr):
            if t[2]: k = np.linspace(a, b, int((b - a) * o.total / 8) + 2); on.append(np.c_[np.interp(k, o.s, o.q[:, 0]), np.interp(k, o.s, o.q[:, 1])])
    river_under(np.concatenate(on)); ground = decks.Ground(OUT); S = decks.solve(rows, roads, ground, lambda *a: print(*a, flush=True)); out, piers, parts = decks.runs(roads, S, ground)
    decks.write(os.path.join(OUT, 'decks.pwd'), out, piers); return rows, parts, {rows[k]['id'] for i, _, j, _ in S['cross'] for k in (i, j)}, by

def old_lines(classes):                                            # what lines.pwv has already, as it is
    fn = os.path.join(OUT, 'lines.pwv')
    if not os.path.exists(fn): return []
    r = zlib.decompress(open(fn, 'rb').read()[20:]); nn, nl, _, nb = struct.unpack('<4I', r[:16])
    names = [x.decode() for x in r[16:16 + nb].split(b'\0')]; o, out = 16 + nb, []
    for _ in range(nl):
        c, i, n = struct.unpack('<HHI', r[o:o + 8])
        if c & 255 in classes: out.append((c, names[i], np.frombuffer(r, '<i4', 2 * n, o + 8).reshape(n, 2).astype(np.int64).cumsum(0)))
        o += 8 + 8 * n
    return out

def lines():
    """A line's class is in the low byte. Above it: 4 bits of how many lanes and 1 for a ramp, for motorways, 1 for what is
    on a bridge or a bank, and so is in decks.pwd too, and 1 for what is in a tunnel. On other roads that ramp bit says nothing is
    painted there, and the 4 bits are half its width in half metres.
    Such a line runs the way the traffic does and is one carriageway; the others are the whole road."""
    import shapely, shapely.wkb, pyarrow.compute as pc
    from shapely.geometry import shape, box
    want = [(STATES, ['motorway', 'trunk']), (CORR, ['primary', 'secondary']), (LAYERS['outer_banks'][:4], ['trunk', 'primary', 'secondary'])] + [(b, ['tertiary', 'residential', 'unclassified', 'living_street']) for b in LOCAL] + [(OLD_TOWN, ['pedestrian'])]
    got, seen, groups = [], set(), {}
    for w in want:
        rs = cached(('roads', w), lambda: overture('transportation', 'segment', w[0], ['id', 'class', 'subclass', 'names', 'routes', 'road_flags', 'sources', 'geometry'], (pc.field('subtype') == 'road') & pc.field('class').isin(w[1])))
        print('  %d segments %s' % (len(rs), w[1]), flush=True)
        got += [r for r in rs if not (r['id'] in seen or seen.add(r['id']))]
    tags = tags_of(got); near, up, cross, by = raised(got, tags); deep = tunnels(got)
    got += [r for r in near if r['id'] not in seen and (RANK[r['class']] != 5 or up.get(r['id']) or r['id'] in cross)]
    for r in got:
        u = up.get(r['id'], []); high = lambda m: any(a <= m <= b for a, b in u) << 13
        if r['class'] != 'motorway':
            hide = {'is_tunnel', 'is_abandoned', 'is_disused', 'is_under_construction'} & {v for x in r.get('rail_flags') or [] for v in x['values']}
            if not hide:
                dug = deep.get(r['id'], []); old = plain(r)
                for q, _, _, _, m in pieces(r, [k for b in u + dug for k in b]) if u or dug else [(np.asarray(shapely.wkb.loads(r['geometry']).coords)[:, :2], 0, 0, 0, 0)]:
                    groups.setdefault((RANK[r['class']] | (old << 8 | 1 << 12 if old else 0) | high(m) | any(a <= m <= b for a, b in dug) << 14, title(r['routes'] or [], r['names'])), []).append(shapely.LineString(q))
            continue
        for q, rt, flags, way, m in pieces(r, [k for b in u for k in b]):
            t = tags.get(way, {})
            if ('is_under_construction' in flags or t.get('highway') == 'construction') and not numbers({'routes': rt}, 'US:I'): continue     # not open yet
            n, ramp = lanes_of(r, flags, t)
            q = np.round(q * 1e6); q = q[np.concatenate([[True], (np.diff(q, axis=0) != 0).any(1)])]
            if len(q) > 1: groups.setdefault((0 | n << 8 | ramp << 12 | high(m) | any(a <= m <= b for a, b in deep.get(r['id'], [])) << 14, title(rt, r['names'], '' if ramp else t.get('ref', ''))), []).append(shapely.LineString(q * 1e-6))
    keep = []
    if os.path.isdir(NE):
        st = box(STATES[2], STATES[0], STATES[3], STATES[1])
        for f in geoj('ne_10m_rivers_lake_centerlines') + geoj('ne_10m_rivers_north_america'):
            if not f['geometry']: continue
            g, p = shape(f['geometry']), {k.lower(): v for k, v in f['properties'].items()}
            if (p.get('scalerank') or 0) <= 6 or g.intersects(st): groups.setdefault((6, p.get('name') or ''), []).append(g)
        for f in geoj('ne_10m_admin_1_states_provinces_lines'):
            if (f['properties'].get('ADM0_A3') or f['properties'].get('adm0_a3')) == 'USA': groups.setdefault((7, ''), []).append(shape(f['geometry']))
        for f in geoj('ne_10m_admin_2_counties'):
            p = {k.lower(): v for k, v in f['properties'].items()}
            if p.get('region') == 'VA': groups.setdefault((8, ''), []).append(shape(f['geometry']).boundary)
        if (8, '') in groups: groups[(8, '')] = [shapely.unary_union(groups[(8, '')])]
    else: keep = old_lines({6, 7, 8}); print('  no Natural Earth in %s: keeping the %d rivers and borders there are' % (NE, len(keep)))
    names, blob, npt, nl = {'': 0}, [], 0, 0
    tol = {0: 1e-5, 1: 1e-5, 2: 1.5e-5, 3: 2e-5, 4: 2e-5, 5: 2e-5, 6: 1e-4, 7: 1e-4, 8: 1e-4, 9: 2e-5}
    def put(c, nm, q):
        nonlocal npt, nl
        i = names.setdefault(nm[:47], len(names))
        blob.append(struct.pack('<HHI', c, i, len(q)))
        blob.append(np.diff(q, axis=0, prepend=np.zeros((1, 2), np.int64)).astype('<i4').tobytes()); npt += len(q); nl += 1
    for (c, nm), gs in sorted(groups.items()):
        g = [x for y in gs for x in (y.geoms if hasattr(y, 'geoms') else [y])]
        g = shapely.line_merge(shapely.MultiLineString(g), directed=True) if c & 255 == 0 else shapely.line_merge(shapely.union_all(g))
        for l in (g.geoms if hasattr(g, 'geoms') else [g]):
            q = np.round(np.asarray(l.simplify(3e-6 if c & 255 != 6 and by.intersects(l) else tol[c & 255]).coords)[:, :2] * 1e6).astype(np.int64)
            if len(q) > 1: put(c, nm, q)
    for c, nm, q in keep: put(c, nm, q)
    nb = b''.join(n.encode('ascii', 'replace') + b'\0' for n in names)
    raw = struct.pack('<III', len(names), nl, npt) + struct.pack('<I', len(nb)) + nb + b''.join(blob)
    z = zlib.compress(raw, 9)
    open(os.path.join(OUT, 'lines.pwv'), 'wb').write(b'PWV1' + struct.pack('<QQ', len(raw), len(z)) + z)
    print('lines.pwv  %d lines, %d points, %.2f MB' % (nl, npt, len(z) / 1e6), flush=True)

# ---------------------------------------------------------------- buildings: data/blocks.pwb
BLOCKS = [(36.970, 37.010, -76.465, -76.415), (37.255, 37.290, -76.725, -76.680), (37.200, 37.235, -76.795, -76.755),
          (37.225, 37.245, -76.520, -76.495), (38.868, 38.910, -77.065, -77.000), (37.530, 37.553, -77.450, -77.420), LAYERS['duck'][:4], LAYERS['kill_devil'][:4]]

def buildings():
    import shapely.wkb
    from shapely.geometry.polygon import orient
    got = [r for b in BLOCKS for r in cached(('b', b), lambda: overture('buildings', 'building', b, ['id', 'height', 'num_floors', 'names', 'geometry']))]
    out, seen, npt = [], set(), 0
    for r in got:
        if r['id'] in seen: continue
        seen.add(r['id'])
        g = shapely.wkb.loads(r['geometry'])
        nm = ((r['names'] or {}).get('primary') or '')[:63]
        for q in (g.geoms if hasattr(g, 'geoms') else [g]):
            q = orient(q.simplify(3e-6))
            h = r['height'] or (r['num_floors'] or 0) * 3.4 or (4.5 if q.area * 1e10 < 150 else 6.5 if q.area * 1e10 < 600 else 9)
            for ring, hole in [(q.exterior, 0)] + [(i, 1) for i in q.interiors]:
                c = np.round(np.asarray(ring.coords)[:-1, :2] * 1e7).astype(np.int64)
                if len(c) < 3 or len(c) > 400: continue
                b = nm.encode('ascii', 'replace') if not hole else b''
                d = np.diff(c, axis=0, prepend=np.zeros((1, 2), np.int64)).astype('<i4')
                out.append(struct.pack('<HBBf', len(c), hole, len(b), h) + b + d.tobytes()); npt += len(c)
    raw = struct.pack('<I', len(out)) + b''.join(out); z = zlib.compress(raw, 9)
    open(os.path.join(OUT, 'blocks.pwb'), 'wb').write(b'PWB1' + struct.pack('<QQ', len(raw), len(z)) + z)
    print('blocks.pwb  %d rings, %d points, %.2f MB' % (len(out), npt, len(z) / 1e6), flush=True)

if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True); os.makedirs(CACHE, exist_ok=True)
    a = sys.argv[1:] or ['help']
    if a[0] == 'all':
        world()
        for n, v in LAYERS.items(): layer(n, *v)
        for n, v in MOUNTAINS.items(): mountain(n, *v)
        surf(); lines(); buildings()
    elif a[0] == 'world': world()
    elif a[0] == 'surf': surf()
    elif a[0] == 'roads': lines()
    elif a[0] == 'buildings': buildings()
    elif a[0] == 'mountains':
        for n, v in MOUNTAINS.items(): mountain(n, *v)
    elif a[0] == 'mountain' and len(a) == 2: mountain(a[1], *MOUNTAINS[a[1]])
    elif a[0] == 'mountain' and len(a) == 7: mountain(a[1], *map(float, a[2:7]))
    elif a[0] == 'layer' and len(a) == 2: layer(a[1], *LAYERS[a[1]])
    elif a[0] == 'layer' and len(a) == 7: layer(a[1], *map(float, a[2:7]))
    else: print(__doc__)
