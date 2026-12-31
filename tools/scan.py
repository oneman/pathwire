#!/usr/bin/env python3
"""scan.py - places measured from laser scans: the Newport News shipyard, Duck with the Army's pier, and Kill Devil Hills.

    v/bin/pip install laspy lazrs           besides what bake.py needs
    v/bin/python tools/scan.py ground         data/waterfront.*.pwl: the shipyard's ground, seawalls and dock floors, 2 m
    v/bin/python tools/scan.py beach duck     data/duck_beach.*.pwl: dunes and beach round the pier at Duck, 2 m
    v/bin/python tools/scan.py beach kdh      data/first_flight.*.pwl: the hill and the field where the Wrights flew, 2 m
    v/bin/python tools/scan.py roofs shipyard | roofs duck | roofs kdh
                                              how high the buildings in data/blocks.pwb are, once each after bake.py buildings

The shipyard was flown in March 2013 (USGS, VA_Norfolk_2013, about 4 points a square metre), Duck and Kill Devil Hills from November 2019 to
June 2020 (NOAA, NC_HurFlo, after Hurricane Florence; about 25, of which every eighth is used). Amazon keeps each as one tree of
tiles (Entwine). Heights are over NAVD 88, which is sea level here to a hand's breadth.
"""
import io, json, math, os, struct, sys, urllib.request, zlib
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from bake import CACHE, OUT, grid, read_layer, write_layer

SCANS = 'https://s3-us-west-2.amazonaws.com/usgs-lidar-public/'
BOX = 36.9774, 37.0050, -76.4545, -76.4320                         # lat0 lat1 lon0 lon1

# the yard's own axes: metres across (to the south-south-east) and along (inland), from a place in its middle
LAT, LON, HEAD = 36.9930, -76.4450, 63.65
S, C = math.sin(math.radians(HEAD)), math.cos(math.radians(HEAD))
_s = math.sin(math.radians(LAT)); _q = 1 - .00669437999014 * _s * _s
ME, MN = math.radians(6378137 / _q ** .5) * math.cos(math.radians(LAT)), math.radians(6378137 * (1 - .00669437999014) / _q ** 1.5)
def yard(la, lo): e, n = (lo - LON) * ME, (la - LAT) * MN; return e * C - n * S, e * S + n * C
def earth(x, y): return LAT + (y * C - x * S) / MN, LON + (x * C + y * S) / ME

# straight pieces fitted to the scan. Land stops at the seawall; piers on piles are things in world/shipyard.cfg.
SHORE = [(-1400, 240), (-1103, 232.5), (-1010, 231.5), (-1001, 220), (-994.1, 203), (-994.1, -286.6), (-923.6, -284.6), (-923.6, -217.7), (-785.4, -217.7), (-785.4, -277.4), (-479.2, -264.6), (-479.2, -217.2),
  (-280, -217.2), (-280, -237.8), (-151, -237.8), (-151, -215.9), (440.5, -215.9), (440.5, -168.8), (555.5, -168.8), (555.5, -128), (563.7, -82), (563.7, -43.5), (597, -43.5), (597, -83), (609, -83), (609, -43.5), (640, -43.5),
  (640, -82.3), (701, -82.3), (706, -42), (749, -42), (752, -47.6), (828, -46), (828, -57.5), (911, -55), (933.2, -70), (951, -70), (977.6, -5), (977.6, 50.6), (1037.6, 50.6), (1037.6, 33), (1069, 33), (1076, 50.6),
  (1251.8, 50.6), (1253.5, 20.8), (1296.8, 20.8), (1296.8, 50.8), (1515, 50.6), (1526, 57.6), (1628, 58), (1630, 74), (1900, 78), (1900, 2500), (-1400, 2500)]
# floor height, then the outline of the hole
DOCKS = {'12': (-11.04, [(-922.7, -209.4), (-845.6, -209.4), (-845.6, 455.1), (-922.7, 455.1)]),
  '10': (-10.64, [(114.7, -209.5), (153.5, -209.5), (153.5, 83.8), (114.7, 83.8)]),
  '11': (-13.05, [(59.4, -209.5), (101.8, -209.5), (101.8, 86.5), (91, 98), (87, 124), (75, 124), (71, 98), (59.4, 98)]),
  '4': (-10.49, [(710.8, -37), (744.9, -37), (744.9, 114.2), (710.8, 114.2)]),
  '2': (-10.15, [(786.4, -39), (826, -39), (826, 170), (819, 208), (812, 221), (806, 224), (800, 221), (793, 208), (786.4, 170)]),
  '1': (-9.98, [(879.7, -48), (912.8, -48), (912.8, 105), (905, 138), (899, 148.5), (893.5, 148.5), (887.5, 138), (879.7, 105)])}
FILLED = [(492.1, -161), (514.5, -161), (514.5, -2), (492.1, -2)]          # Dry Dock 3: open when scanned, filled in since 2021
PIERS = (951, 991, -329, 52), (1128, 1157, -303, 52), (1296, 1325, -267, 52), (1468, 1512, -248, 52)      # across, along

def fetch(name, scan, box, deep=99):
    """every point of a scan over a box, down to so many halvings of its tree: lat, lon, height, kind (2 ground, 9 water)"""
    f = os.path.join(CACHE, name + '-scan.npy')
    if os.path.exists(f): return np.load(f)
    import laspy
    get = lambda u: urllib.request.urlopen(SCANS + scan + u, timeout=60).read(); R = 6378137
    mx = lambda o: math.radians(o) * R; my = lambda a: R * math.log(math.tan(math.pi / 4 + math.radians(a) / 2))
    x0, x1, y0, y1 = mx(box[2]), mx(box[3]), my(box[0]), my(box[1]); b = json.loads(get('/ept.json'))['bounds']; have = {}
    def hit(k):
        d, x, y, _ = map(int, k.split('-')); s = (b[3] - b[0]) / 2 ** d
        return d <= deep and b[0] + x * s < x1 and b[0] + (x + 1) * s > x0 and b[1] + y * s < y1 and b[1] + (y + 1) * s > y0
    def look(k):
        for q, n in json.loads(get('/ept-hierarchy/%s.json' % k)).items():
            if hit(q) and n > 0: have[q] = n
            elif hit(q) and n < 0 and q != k: look(q)
    def one(k):
        l = laspy.read(io.BytesIO(get('/ept-data/%s.laz' % k))); x, y, z, c = (np.array(v) for v in (l.x, l.y, l.z, l.classification))
        m = (x > x0) & (x < x1) & (y > y0) & (y < y1) & (z > -30) & (z < 95) & (c != 7) & (c != 18)                    # not what the surveyors call noise
        return np.c_[np.degrees(2 * np.arctan(np.exp(y[m] / R)) - math.pi / 2), np.degrees(x[m] / R), z[m], c[m]]
    look('0-0-0-0'); print(len(have), 'tiles', flush=True)
    with ThreadPoolExecutor(16) as p: a = np.vstack(list(p.map(one, have)))
    np.save(f, a); return a

def points():                                                        # the shipyard's: across, along, height, kind
    a = fetch('shipyard', 'USGS_LPC_VA_Norfolk_2013_LAS_2015', BOX); return np.c_[yard(a[:, 0], a[:, 1]) + (a[:, 2], a[:, 3])].astype(np.float32)

NOAA = 'NC_HurFlo_NOAA_12_2020'
# the 10 m layer, the 2 m one inside it, where houses are measured, where the ground is, down to how many halvings the scan is read
SPOTS = {'duck': ('duck', 'duck_beach', (36.1680, 36.2000, -75.7700, -75.7390), (36.1790, 36.1866, -75.7575, -75.7440), 14),
  'kdh': ('kill_devil', 'first_flight', (36.0050, 36.0320, -75.6800, -75.6470), (36.0105, 36.0265, -75.6755, -75.6625), 13)}
# the terrace of the Wright monument, a star: metres right and ahead of its middle, for someone who looks along the way its north point does
STAR_AT = 36.01427, -75.6679, 352.3
STAR = [(1.12, 19.56), (3.9, 13.17), (9.3, 9.53), (17.21, 9.04), (15.92, 7.02), (12.13, 3.21), (10.55, -3.54), (12.85, -9.97), (11.71, -10.6), (7.98, -8.97)]; STAR += [(.84 - x, y) for x, y in STAR[::-1]]
def star(la, lo):
    b = math.radians(STAR_AT[2]); e, n = (lo - STAR_AT[1]) * 90147.4, (la - STAR_AT[0]) * 110959.3; return e * math.cos(b) - n * math.sin(b), e * math.sin(b) + n * math.cos(b)
GONE = [(36.01872, -75.66699)]                                       # on the map but taken down: the pavilion of 2003 at Kill Devil Hills, in 2014
def spot_points(w): return fetch(w, NOAA, SPOTS[w][2], SPOTS[w][4])

def inside(poly, x, y, more=0):                                      # more: out past the edge, or in from it
    import shapely
    return shapely.contains_xy(shapely.Polygon(poly).buffer(more, join_style='mitre'), x, y)

def ground():
    """The seawalls and dock walls are things, 5 and 11 m thick, so the ground's own slope down to the water is put inside them."""
    from scipy import ndimage
    per = 50000; la, lo = grid(*BOX, per); LO, LA = np.meshgrid(lo, la); X, Y = yard(LA, LO); a = points(); a = a[a[:, 3] == 2]
    lat, lon = earth(a[:, 0].astype(float), a[:, 1].astype(float)); j = np.floor((BOX[1] - lat) * per).astype(int); i = np.floor((lon - BOX[2]) * per).astype(int)
    m = (j >= 0) & (j < len(la)) & (i >= 0) & (i < len(lo)); j, i, z = j[m], i[m], a[m, 2]
    land = inside(SHORE, X, Y, -2.4); hole = np.zeros(X.shape, bool)
    for p in [q for _, q in DOCKS.values()] + [FILLED]: hole |= inside(p, X, Y, 12)
    n = np.zeros(X.shape); t = np.zeros(X.shape); np.add.at(n, (j, i), 1); np.add.at(t, (j, i), z)
    v = t / np.maximum(n, 1); good = (n > 0) & inside(SHORE, X, Y, -6) & ~hole & (v > .8) & (v < 14)
    near = ndimage.distance_transform_edt(~good, return_distances=False, return_indices=True); v = v[tuple(near)]     # under buildings and ships: the nearest ground
    v = np.maximum(ndimage.gaussian_filter(ndimage.median_filter(v, 7), 1.5), 1.2)
    edge = ~inside(SHORE, X, Y, -8)                                  # no higher than the walls beside them
    for f, p in DOCKS.values(): edge |= inside(p, X, Y, 16)
    v = np.where(edge, np.minimum(v, 2.4), v)
    for f, p in DOCKS.values(): v[inside(p, X, Y, 8)] = f - .5     # under the floor, which is a thing too
    v[~land] = 0
    w = np.zeros(X.shape)                                            # how much of each square is water
    for dx in (-.375, -.125, .125, .375):
        for dy in (-.375, -.125, .125, .375): w += ~inside(SHORE, *yard(LA + dy / per, LO + dx / per), -2.4)
    write_layer('waterfront', 'h', BOX[1], BOX[2], per, v, .1); write_layer('waterfront', 'w', BOX[1], BOX[2], per, np.round(w * 255 / 16))
    c, lat1, lon0, q, _ = read_layer('shipyard', 'c'); la, lo = grid(*BOX, 12500); LO, LA = np.meshgrid(lo, la); X, Y = yard(LA, LO)
    k = c[((lat1 - LA) * q).astype(int), ((LO - lon0) * q).astype(int)]; k[(k == 6) | ((k == 8) & inside(SHORE, X, Y))] = 5       # paved: the 10 m map has sand here and there
    write_layer('waterfront', 'c', BOX[1], BOX[2], 12500, k)

def scrub(where, per=12500):
    """The map calls the thickets behind the dune trees. Where what grows there is under 5 m tall it is bushes: puts that into the 10 m layer."""
    from scipy import ndimage
    name, _, B, _, _ = SPOTS[where]; a = spot_points(where); h, w = round((B[1] - B[0]) * per), round((B[3] - B[2]) * per); j, i = ((B[1] - a[:, 0]) * per).astype(int).clip(0, h - 1), ((a[:, 1] - B[2]) * per).astype(int).clip(0, w - 1)
    g = a[:, 3] == 2; n = np.zeros((h, w)); t = n.copy(); np.add.at(n, (j[g], i[g]), 1); np.add.at(t, (j[g], i[g]), a[g, 2])
    v = (t / np.maximum(n, 1))[tuple(ndimage.distance_transform_edt(n == 0, return_distances=False, return_indices=True))]
    u = a[:, 3] == 1; top = np.zeros((h, w)); up = a[u, 2] - v[j[u], i[u]]; np.maximum.at(top, (j[u], i[u]), np.where(up < 30, up, 0)); top = ndimage.median_filter(top, 7)
    c, lat1, lon0, q, _ = read_layer(name, 'c'); la, lo = lat1 - (np.arange(c.shape[0]) + .5) / q, lon0 + (np.arange(c.shape[1]) + .5) / q
    y, x = np.floor((B[1] - la) * per).astype(int), np.floor((lo - B[2]) * per).astype(int); there = ((y >= 0) & (y < h))[:, None] & ((x >= 0) & (x < w))
    low = (c == 1) & there & (top[np.ix_(y.clip(0, h - 1), x.clip(0, w - 1))] < 5); c[low] = 2; write_layer(name, 'c', lat1, lon0, q, c); print('%d of %d squares of trees are bushes' % (low.sum(), ((c == 1) & there).sum() + low.sum()))

def beach(where):
    """Sand has no edge to it, so the sea starts where the ground goes under 0."""
    from scipy import ndimage
    name, fine, _, B, _ = SPOTS[where]; per = 50000; la, lo = grid(*B, per); a = spot_points(where); a = a[a[:, 3] == 2]
    if where == 'kdh': a = a[~inside(STAR, *star(a[:, 0], a[:, 1]), 1.2)]                  # the terrace is a thing
    j, i = np.floor((B[1] - a[:, 0]) * per).astype(int), np.floor((a[:, 1] - B[2]) * per).astype(int); m = (j >= 0) & (i >= 0) & (j < len(la)) & (i < len(lo))
    n = np.zeros((len(la), len(lo))); t = n.copy(); np.add.at(n, (j[m], i[m]), 1); np.add.at(t, (j[m], i[m]), a[m, 2]); v = t / np.maximum(n, 1)
    near, k = ndimage.distance_transform_edt(n == 0, return_indices=True); v = v[tuple(k)]     # under roofs and bushes: the nearest ground
    v[near > 25] = -1                                                # and where there is none for 50 m, the sea
    v = ndimage.gaussian_filter(ndimage.median_filter(v, 3), .8); f = ndimage.zoom(v, 4, order=1, grid_mode=True, mode='nearest')
    w = (f < 0).reshape(len(la), 4, len(lo), 4).mean((1, 3)); v = np.where(w > .5, 0, np.maximum(v, .05))
    scrub(where); c, lat1, lon0, q, _ = read_layer(name, 'c'); k = c[np.ix_(((lat1 - la) * q).astype(int), ((lo - lon0) * q).astype(int))]; k[(k == 8) & (w < 1)] = 6
    write_layer(fine, 'h', B[1], B[2], per, v, .1); write_layer(fine, 'w', B[1], B[2], per, np.round(w * 255))
    if where == 'kdh':                                               # woods stand where the scan has them, and the rest is mown
        t = spot_points(where); t = t[t[:, 3] == 1]; j, i = np.floor((B[1] - t[:, 0]) * per).astype(int), np.floor((t[:, 1] - B[2]) * per).astype(int); m = (j >= 0) & (i >= 0) & (j < len(la)) & (i < len(lo))
        up = t[m, 2] - v[j[m], i[m]]; top = np.zeros(v.shape); np.maximum.at(top, (j[m], i[m]), np.where(up < 25, up, 0)); top = ndimage.median_filter(top, 5)
        k[np.isin(k, (1, 2, 4))] = 3; k[(top > 1 + 2 * np.hypot(*np.gradient(v))) & (k == 3)] = 2; k[(top > 5) & (k == 2)] = 1; per, k = paved(B, per, k)
    write_layer(fine, 'c', B[1], B[2], per, k)

def paved(B, per, k, fine=100000):
    """Runway, car parks, drives and footpaths from the map go into the ground's own colours, 1 m a square: they are too small for lines.pwv."""
    import shapely, pyarrow.compute as pc
    from bake import cached, overture
    from scipy import ndimage
    P = SPOTS['kdh'][2]; way = cached(('paths', P), lambda: overture('transportation', 'segment', P, ['id', 'class', 'subclass', 'names', 'geometry'], pc.field('subtype') == 'road')); use = cached(('infra', P), lambda: overture('base', 'infrastructure', P, ['id', 'subtype', 'class', 'names', 'geometry']))
    wide = {'service': 5.5, 'footway': 2.4, 'cycleway': 2.4, 'unknown': 2.4, 'runway': 18.3, 'taxiway': 15.2}; near = shapely.box(-1000, -1000, 3000, 3000); g = []
    for r in way + use:
        q = shapely.transform(shapely.from_wkb(r['geometry']), lambda p: (p - (B[2], B[0])) * (90147.4, 110959.3))
        if q.geom_type.endswith('Polygon') and r['class'] in ('runway', 'taxiway', 'apron', 'parking'): g.append(q)
        elif q.geom_type.endswith('LineString') and r['class'] in wide and (r in use or not q.disjoint(near)): g.append(q.buffer(wide[r['class']] / 2, cap_style='flat'))
    g = shapely.union_all(g); shapely.prepare(g); la, lo = grid(*B, fine); X, Y = np.meshgrid((lo - B[2]) * 90147.4, (la - B[0]) * 110959.3); m = shapely.contains_xy(g, X, Y)
    k = np.repeat(np.repeat(k, fine // per, 0), fine // per, 1); k[m] = 5; k[~m & (k == 5)] = 3; print('paved: %.1f %% of it' % (100 * m.mean())); return fine, k

def roofs(where):
    """Plain buildings are the map's outlines pulled up to a height, mostly a guess. Where the scan saw a roof inside the outline, its height; what overlaps a dock or
    stands in the water gets 0, which is not drawn. pathwire adds the height to the middle between a building's lowest and highest corner. Once only, on what bake.py buildings made."""
    import shapely
    yd = where == 'shipyard'; box, a = (BOX, points()) if yd else (SPOTS[where][2], spot_points(where)); frame = yard if yd else lambda la, lo: ((lo - box[2]) * ME, (la - box[0]) * MN)
    if not yd: a = np.c_[frame(a[:, 0], a[:, 1]) + (a[:, 2], a[:, 3])]
    a = a[a[:, 3] != 9]; a = a[np.argsort(a[:, 0])]; x, y, z = a[:, 0].astype(float), a[:, 1].astype(float), a[:, 2]; L = [read_layer(n, 'h') for n in (('waterfront',) if yd else SPOTS[where][1::-1])]
    def ground(la, lo):                                              # as pathwire has it: from the finest layer there
        g, lat1, lon0, per, _ = next(q for q in L if (lat := (q[1] - la) * q[3]).min() > 1 and lat.max() < q[0].shape[0] - 2 and (u := (lo - q[2]) * q[3]).min() > 1 and u.max() < q[0].shape[1] - 2); v, u = (lat1 - la) * per - .5, (lo - lon0) * per - .5; j, i = np.floor(v).astype(int), np.floor(u).astype(int); v, u = v - j, u - i
        return (g[j, i] * (1 - u) + g[j, i + 1] * u) * (1 - v) + (g[j + 1, i] * (1 - u) + g[j + 1, i + 1] * u) * v
    b = open(os.path.join(OUT, 'blocks.pwb'), 'rb').read(); r = bytearray(zlib.decompress(b[20:])); o = 4; n = [0, 0, 0]; docks = [shapely.Polygon(q) for _, q in DOCKS.values()] if yd else []
    def put(at, h): r[at:at + 4] = struct.pack('<f', round(float(h), 1))
    for _ in range(struct.unpack('<I', r[:4])[0]):
        c, hole, nm, h = struct.unpack('<HBBf', r[o:o + 8]); at = o + 4; o += 8 + nm; p = np.cumsum(np.frombuffer(bytes(r[o:o + c * 8]), '<i4').reshape(-1, 2), 0) / 1e7; o += c * 8
        lon, lat = p[:, 0], p[:, 1]
        if hole or lat.min() < box[0] + 1e-4 or lat.max() > box[1] - 1e-4 or lon.min() < box[2] + 1e-4 or lon.max() > box[3] - 1e-4: continue
        if any(lat.min() < a < lat.max() and lon.min() < o < lon.max() for a, o in GONE): put(at, 0); n[0] += 1; continue
        X, Y = frame(lat, lon); mx, my = X.mean(), Y.mean(); pier = yd and any(x0 < mx < x1 and y0 < my < y1 for x0, x1, y0, y1 in PIERS); out = shapely.Polygon(np.c_[X, Y]).buffer(0)
        if any(q.intersection(out).area > 1 for q in docks) or yd and not (pier or inside(SHORE, mx, my)): put(at, 0); n[0] += 1; continue
        e = ground(lat, lon); lo, hi = e.min(), max(e.max(), 2.45 if pier else 0); i0, i1 = np.searchsorted(x, (X.min(), X.max())); m = np.arange(i0, i1)[(y[i0:i1] > Y.min()) & (y[i0:i1] < Y.max())]
        m = m[shapely.contains_xy(out.buffer(-.6), x[m], y[m])]; up = z[m] > hi + 1.5; mid = (lo + e.max()) / 2
        if len(m) < 8 or up.mean() < .6: n[1] += 1; hi - mid > .5 and put(at, h + hi - mid); continue                    # not there when it was scanned: the map's height stands
        put(at, np.median(z[m][up]) - mid); n[2] += 1
    raw = bytes(r); d = zlib.compress(raw, 9); open(os.path.join(OUT, 'blocks.pwb'), 'wb').write(b'PWB1' + struct.pack('<QQ', len(raw), len(d)) + d)
    print('%d in docks or water, or gone, taken away, %d not there when scanned, %d measured' % tuple(n))

if __name__ == '__main__':
    {'ground': ground, 'beach': beach, 'roofs': roofs}[sys.argv[1]](*sys.argv[2:])
