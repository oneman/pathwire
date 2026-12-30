#!/usr/bin/env python3
"""bake.py - turn public map data into the files pathwire loads from data/.

    python3 -m venv v && v/bin/pip install numpy pillow rasterio scipy shapely pyshp pyarrow s3fs
    v/bin/python tools/bake.py all                    everything the repository ships
    v/bin/python tools/bake.py layer NAME LAT0 LAT1 LON0 LON1 PER_DEGREE
                                                      any other box, as fine as you like
    v/bin/python tools/bake.py mountains              the ranges on the far side
    v/bin/python tools/bake.py mountain NAME LAT0 LAT1 LON0 LON1 PER_DEGREE
                                                      any other box, where the ground is steep
    v/bin/python tools/bake.py roads | buildings      vectors only

pathwire loads every data/*.pwl it finds and the finest one under a point
wins, so baking a new box is all it takes to sharpen a place.

Where it comes from is in data/CREDITS.txt.
"""
import io, os, struct, sys, zlib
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
    """kind: h height (int16 * scale m), w water cover 0..255, c land cover class.
    Row 0 is the north edge; sample i sits at (i + .5) / per degrees."""
    a = np.asarray(a)
    h, w = a.shape
    if kind == 'h':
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
def overture(theme, typ, box, cols, f=None):
    import pyarrow.dataset as ds, pyarrow.fs as pf, pyarrow.compute as pc, s3fs
    fs = s3fs.S3FileSystem(anon=True, client_kwargs={'region_name': 'us-west-2'})
    d = ds.dataset('%s/theme=%s/type=%s/' % (OVERTURE, theme, typ), filesystem=pf.PyFileSystem(pf.FSSpecHandler(fs)), format='parquet')
    b = lambda k: pc.field('bbox', k)
    g = (b('xmin') < box[3]) & (b('xmax') > box[2]) & (b('ymin') < box[1]) & (b('ymax') > box[0])
    r = []                                                        # a few row groups at a time: they are big
    for b in d.scanner(columns=cols, filter=g if f is None else g & f, batch_readahead=2, fragment_readahead=24).to_batches():
        r += b.to_pylist()
    return r

def cached(key, fn):
    import hashlib, pickle
    p = os.path.join(CACHE, 'ov_' + hashlib.md5(repr((OVERTURE, key)).encode()).hexdigest() + '.pkl')
    if not os.path.exists(p):
        r = fn(); pickle.dump(r, open(p + '.tmp', 'wb')); os.rename(p + '.tmp', p)
    return pickle.load(open(p, 'rb'))

STATES = (36.3, 39.6, -83.9, -75.0)
CORR = LAYERS['corridor'][:4]
LOCAL = [(37.10, 37.46, -76.95, -76.55), (36.95, 37.05, -76.50, -76.38), (38.86, 38.92, -77.08, -76.98), (37.51, 37.57, -77.47, -77.40)]

def lines():
    import shapely, shapely.wkb, pyarrow.compute as pc
    from shapely.geometry import shape, box
    rank = {'motorway': 0, 'trunk': 1, 'primary': 2, 'secondary': 3, 'tertiary': 4, 'residential': 5, 'unclassified': 5, 'living_street': 5}
    a, b, c, d = STATES
    want = [((a, b, c + i * (d - c) / 4, c + (i + 1) * (d - c) / 4), ['motorway', 'trunk']) for i in range(4)] + [(CORR, ['primary', 'secondary'])] + [(b, ['tertiary', 'residential', 'unclassified', 'living_street']) for b in LOCAL]
    def get(w):
        r = cached(w, lambda: overture('transportation', 'segment', w[0], ['id', 'class', 'names', 'routes', 'geometry'], (pc.field('subtype') == 'road') & pc.field('class').isin(w[1])))
        print('  %d segments %s' % (len(r), w[1]), flush=True); return r
    with ThreadPoolExecutor(2) as p: got = [r for rs in p.map(get, want) for r in rs]
    seen, groups = set(), {}
    for r in got:
        if r['id'] in seen: continue
        seen.add(r['id'])
        rt = [x for x in (r['routes'] or []) if x.get('ref')]
        rt.sort(key=lambda x: {'US:I': 0, 'US:US': 1}.get(x.get('network') or '', 2))
        nm = ''
        if rt: nm = {'US:I': 'I-', 'US:US': 'US ', 'US:VA': 'VA '}.get(rt[0].get('network') or '', '') + rt[0]['ref']
        elif r['names']: nm = r['names']['primary'] or ''
        groups.setdefault((rank[r['class']], nm), []).append(shapely.wkb.loads(r['geometry']))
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
    names, blob, npt, nl = {'': 0}, [], 0, 0
    tol = {0: 1e-5, 1: 1e-5, 2: 1.5e-5, 3: 2e-5, 4: 2e-5, 5: 2e-5, 6: 1e-4, 7: 1e-4, 8: 1e-4}
    for (c, nm), gs in sorted(groups.items()):
        g = shapely.line_merge(shapely.union_all([x for y in gs for x in (y.geoms if hasattr(y, 'geoms') else [y])]))
        for l in (g.geoms if hasattr(g, 'geoms') else [g]):
            l = l.simplify(tol[c]); q = np.round(np.asarray(l.coords)[:, :2] * 1e6).astype(np.int64)
            if len(q) < 2: continue
            i = names.setdefault(nm[:47], len(names))
            blob.append(struct.pack('<HHI', c, i, len(q)))
            d = np.diff(q, axis=0, prepend=np.zeros((1, 2), np.int64)).astype(np.int32)
            blob.append(d.astype('<i4').tobytes()); npt += len(q); nl += 1
    nb = b''.join(n.encode('ascii', 'replace') + b'\0' for n in names)
    raw = struct.pack('<III', len(names), nl, npt) + struct.pack('<I', len(nb)) + nb + b''.join(blob)
    z = zlib.compress(raw, 9)
    open(os.path.join(OUT, 'lines.pwv'), 'wb').write(b'PWV1' + struct.pack('<QQ', len(raw), len(z)) + z)
    print('lines.pwv  %d lines, %d points, %.2f MB' % (nl, npt, len(z) / 1e6), flush=True)

# ---------------------------------------------------------------- buildings: data/blocks.pwb
BLOCKS = [(36.970, 37.010, -76.465, -76.415), (37.255, 37.290, -76.725, -76.680), (37.200, 37.235, -76.795, -76.755),
          (37.225, 37.245, -76.520, -76.495), (38.868, 38.910, -77.065, -77.000), (37.530, 37.553, -77.450, -77.420)]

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
        lines(); buildings()
    elif a[0] == 'world': world()
    elif a[0] == 'roads': lines()
    elif a[0] == 'buildings': buildings()
    elif a[0] == 'mountains':
        for n, v in MOUNTAINS.items(): mountain(n, *v)
    elif a[0] == 'mountain' and len(a) == 2: mountain(a[1], *MOUNTAINS[a[1]])
    elif a[0] == 'mountain' and len(a) == 7: mountain(a[1], *map(float, a[2:7]))
    elif a[0] == 'layer' and len(a) == 2: layer(a[1], *LAYERS[a[1]])
    elif a[0] == 'layer' and len(a) == 7: layer(a[1], *map(float, a[2:7]))
    else: print(__doc__)
