#!/usr/bin/env python3
"""scan.py - places measured from laser scans: the Newport News shipyard, Duck with the Army's pier, Kill Devil Hills, the National Mall, and Williamsburg.

    v/bin/pip install laspy lazrs           besides what bake.py needs
    v/bin/python tools/scan.py ground         data/waterfront.*.pwl: the shipyard's ground, seawalls and dock floors, 2 m
    v/bin/python tools/scan.py beach duck     data/duck_beach.*.pwl: dunes and beach round the pier at Duck, 2 m
    v/bin/python tools/scan.py beach kdh      data/first_flight.*.pwl: the hill and the field where the Wrights flew, 2 m
    v/bin/python tools/scan.py mall           data/mall.*.pwl: the National Mall, 2 m, and ww2, vietnam and jefferson, the ground at those memorials, half a metre
    v/bin/python tools/scan.py town           data/williamsburg.*.pwl: the old town from the college to the Capitol, 2 m
    v/bin/python tools/scan.py island         data/jamestown_island.*.pwl: Jamestown Island from the causeway to New Towne, 2 m
    v/bin/python tools/scan.py roofs shipyard | roofs duck | roofs kdh | roofs mall | roofs town
                                              how high the buildings in data/blocks.pwb are, once each after bake.py buildings

The shipyard and Williamsburg were flown in March 2013 (USGS, VA_Norfolk_2013, about 4 points a square metre), Duck and Kill Devil Hills from November 2019 to
June 2020 (NOAA, NC_HurFlo, after Hurricane Florence; about 25, of which every eighth is used), Washington in 2014 (USGS, NCR), Jamestown Island in 2010 (USGS,
eleven counties of Virginia, kept by NOAA; about 2). Amazon keeps each as one tree of tiles (Entwine). Heights are over NAVD 88, which is sea level here to a hand's breadth.
"""
import io, json, math, os, re, struct, sys, urllib.request, zlib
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

def utm(la, lo, zone):
    """Mercator turned on its side, as most surveys have it: metres east and north, right to some millimetres"""
    a, e = 6378137., .00669438002; p, l = np.radians(la), np.radians(np.asarray(lo) - zone * 6 + 183); s = np.sin(p); n = a / np.sqrt(1 - e * s * s); t = np.tan(p) ** 2; c = e / (1 - e) * np.cos(p) ** 2; q = l * np.cos(p)
    m = a * ((1 - e / 4 - 3 * e ** 2 / 64 - 5 * e ** 3 / 256) * p - (3 * e / 8 + 3 * e ** 2 / 32 + 45 * e ** 3 / 1024) * np.sin(2 * p) + (15 * e ** 2 / 256 + 45 * e ** 3 / 1024) * np.sin(4 * p) - 35 * e ** 3 / 3072 * np.sin(6 * p))
    return 500000 + .9996 * n * (q + (1 - t + c) * q ** 3 / 6 + (5 - 18 * t + t * t) * q ** 5 / 120), .9996 * (m + n * np.tan(p) * (q * q / 2 + (5 - t + 9 * c) * q ** 4 / 24 + (61 - 58 * t + t * t) * q ** 6 / 720))
def back(x, y, zone):                                                # and from there to degrees
    la, lo = y / 110900., zone * 6 - 183 + (x - 500000) / 88000.
    for _ in range(6): u, v = utm(la, lo, zone); la, lo = la + (y - v) / 110950., lo + (x - u) / (111320 * np.cos(np.radians(la)))
    return la, lo

def fetch(name, scan, box, deep=99, top=95):
    """every point of a scan over a box, down to so many halvings of its tree: lat, lon, height, kind (2 ground, 9 water)"""
    f = os.path.join(CACHE, name + '-scan.npy')
    if os.path.exists(f): return np.load(f)
    import laspy
    get = lambda u: urllib.request.urlopen((scan if '//' in scan else SCANS + scan) + u, timeout=60).read(); R = 6378137; have = {}
    e = json.loads(get('/ept.json')); b = e['bounds']; zone = int(re.search(r'UTM zone (\d+)N', e['srs']['wkt'] + 'UTM zone 0N')[1]); la, lo = np.array(box)[[0, 0, 1, 1]], np.array(box)[[2, 3, 2, 3]]
    x, y = utm(la, lo, zone) if zone else (np.radians(lo) * R, R * np.log(np.tan(math.pi / 4 + np.radians(la) / 2))); x0, x1, y0, y1 = x.min(), x.max(), y.min(), y.max()
    def hit(k):
        d, x, y, _ = map(int, k.split('-')); s = (b[3] - b[0]) / 2 ** d
        return d <= deep and b[0] + x * s < x1 and b[0] + (x + 1) * s > x0 and b[1] + y * s < y1 and b[1] + (y + 1) * s > y0
    def look(k):
        for q, n in json.loads(get('/ept-hierarchy/%s.json' % k)).items():
            if hit(q) and n > 0: have[q] = n
            elif hit(q) and n < 0 and q != k: look(q)
    def one(k):
        l = laspy.read(io.BytesIO(get('/ept-data/%s.laz' % k))); x, y, z, c = (np.array(v) for v in (l.x, l.y, l.z, l.classification))
        m = (x > x0) & (x < x1) & (y > y0) & (y < y1) & (z > -30) & (z < top) & (c != 7) & (c != 18)                    # not what the surveyors call noise
        return np.c_[(*(back(x[m], y[m], zone) if zone else (np.degrees(2 * np.arctan(np.exp(y[m] / R)) - math.pi / 2), np.degrees(x[m] / R))), z[m], c[m])]
    look('0-0-0-0'); print(len(have), 'tiles', flush=True)
    with ThreadPoolExecutor(16) as p: a = np.vstack(list(p.map(one, have)))
    np.save(f, a); return a

def points():                                                        # the shipyard's: across, along, height, kind
    a = fetch('shipyard', HAMPTON, BOX); return np.c_[yard(a[:, 0], a[:, 1]) + (a[:, 2], a[:, 3])].astype(np.float32)

NOAA = 'NC_HurFlo_NOAA_12_2020'
# the 10 m layer, the 2 m one inside it, where houses are measured, where the ground is, down to how many halvings the scan is read
SPOTS = {'duck': ('duck', 'duck_beach', (36.1680, 36.2000, -75.7700, -75.7390), (36.1790, 36.1866, -75.7575, -75.7440), 14),
  'mall': ('washington', 'mall', (38.8680, 38.9100, -77.0650, -77.0000), (38.8790, 38.8995, -77.0545, -77.0030), 10),
  'town': ('peninsula', 'williamsburg', (37.2625, 37.2800, -76.7145, -76.6860), (37.2664, 37.2774, -76.7110, -76.6890), 99),
  'island': ('peninsula', 'jamestown_island', (37.2010, 37.2160, -76.7860, -76.7630), (37.2022, 37.2148, -76.7846, -76.7640), 99),
  'kdh': ('kill_devil', 'first_flight', (36.0050, 36.0320, -75.6800, -75.6470), (36.0105, 36.0265, -75.6755, -75.6625), 13)}
# the terrace of the Wright monument, a star: metres right and ahead of its middle, for someone who looks along the way its north point does
STAR_AT = 36.01427, -75.6679, 352.3
STAR = [(1.12, 19.56), (3.9, 13.17), (9.3, 9.53), (17.21, 9.04), (15.92, 7.02), (12.13, 3.21), (10.55, -3.54), (12.85, -9.97), (11.71, -10.6), (7.98, -8.97)]; STAR += [(.84 - x, y) for x, y in STAR[::-1]]
def star(la, lo):
    b = math.radians(STAR_AT[2]); e, n = (lo - STAR_AT[1]) * 90147.4, (la - STAR_AT[0]) * 110959.3; return e * math.cos(b) - n * math.sin(b), e * math.sin(b) + n * math.cos(b)
GONE = [(36.01872, -75.66699), (38.889281, -77.049502), (38.88884, 38.88999, -77.04117, -77.03960), (38.89055, 38.89145, -77.04850, -77.04675), (38.88783, -77.04772), (38.88977, -77.01292), (38.89009, -77.01292), (38.88947, -77.01292), (37.27123, -76.70835), (37.27082, -76.70902), (37.27046, -76.70828), (37.2080, 37.2105, -76.7810, -76.7770), (37.2110, 37.2115, -76.7780, -76.7765)]              # on the map but taken down: the pavilion of 2003 at Kill Devil Hills, in 2014. The steps to the Lincoln Memorial are a building on it, and so are the Korean War and Grant memorials, which are not here. The World War II
# Memorial's pillars and the Vietnam wall are too, and stand in world/mall.cfg instead, and what is on Jamestown Island in world/jamestown_island.cfg: all in those boxes, bottom, top, left and right, goes
# the river's edge on the map, from the east end of New Towne up past the fort. Its first 368 m are stone; then comes the seawall of 1901, a slope of concrete that starts a metre in from it
RIVER, SEAWALL = [(-76.774518, 37.20644), (-76.775511, 37.206933), (-76.775977, 37.207143), (-76.77642, 37.207315), (-76.776879, 37.207464), (-76.777311, 37.207572), (-76.777752, 37.207704), (-76.778201, 37.207882), (-76.778532, 37.208014), (-76.779301, 37.20841), (-76.77958, 37.20857), (-76.780462, 37.20918), (-76.780772, 37.209952), (-76.780847, 37.210204), (-76.78091, 37.210648), (-76.780998, 37.211687)], 368
def in_from_river(X, Y, kx, ky, lo0, la0):                           # how far along it and how far in from it: X, Y metres from a corner
    import shapely; L = shapely.LineString([((o - lo0) * kx, (a - la0) * ky) for o, a in RIVER]); shapely.prepare(L); p = shapely.points(X, Y); s = shapely.line_locate_point(L, p); a, b = (shapely.get_coordinates(shapely.line_interpolate_point(L, np.clip(s + q, 0, L.length))).reshape(*np.shape(X), 2) for q in (-1, 1))
    t = b - a; m = (a + b) / 2; return s, shapely.distance(L, p) * np.sign((X - m[..., 0]) * t[..., 1] - (Y - m[..., 1]) * t[..., 0])
MOWN = [(-76.780256, 37.20966), (-76.780162, 37.209848), (-76.779763, 37.209904), (-76.779247, 37.209585), (-76.779223, 37.209285), (-76.77981, 37.209172), (-76.780045, 37.209229)]      # behind the Archaearium
NCR = 'USGS_LPC_MD_VA_Sandy_NCR_2014_LAS_2015'; HAMPTON = 'USGS_LPC_VA_Norfolk_2013_LAS_2015'
ELEVEN = 'https://noaa-nos-coastal-lidar-pds.s3.us-east-1.amazonaws.com/entwine/geoid18/2621'
TOWN = 37.2712, -76.7000, 88690., 110985.                            # the middle of Williamsburg, and metres to a degree of lon and lat there
OLD = [(-76.7064, 37.2678), (-76.6990, 37.2678), (-76.6990, 37.2684), (-76.6895, 37.2684), (-76.6895, 37.2728), (-76.6962, 37.2728), (-76.6990, 37.2732), (-76.7003, 37.2758), (-76.7064, 37.2758)]      # its old streets: yards and gardens, not town, whatever ten metre squares say
def spot_points(w): return fetch(w, *{'mall': (NCR, SPOTS[w][2], SPOTS[w][4], 300), 'town': (HAMPTON, SPOTS[w][2], SPOTS[w][4], 120), 'island': (ELEVEN, SPOTS[w][2], SPOTS[w][4], 60)}.get(w, (NOAA, SPOTS[w][2], SPOTS[w][4])))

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

def filled(n, t):
    """The mean height in each square, t / n, and smoothly across where there is none: from ever coarser squares, then back down."""
    N, T = [n], [t]
    while min(N[-1].shape) > 1:
        a, b = N[-1], T[-1]; pad = [(0, a.shape[0] % 2), (0, a.shape[1] % 2)]; a, b = np.pad(a, pad), np.pad(b, pad)
        m = a.reshape(a.shape[0] // 2, 2, -1, 2).sum((1, 3)); q = b.reshape(b.shape[0] // 2, 2, -1, 2).sum((1, 3)); k = np.minimum(1, 1 / np.maximum(m, 1e-9)); N.append(m * k); T.append(q * k)     # no square counts for more than one
    from scipy import ndimage
    v = T[-1] / np.maximum(N[-1], 1e-9)
    for a, b in zip(N[-2::-1], T[-2::-1]):
        up = ndimage.zoom(v, 2, order=1, grid_mode=True, mode='nearest')[:a.shape[0], :a.shape[1]]; w = np.minimum(a, 1); v = up * (1 - w) + b / np.maximum(a, 1e-9) * w
    return v

def mall():
    """data/mall.*.pwl: the National Mall from the Lincoln Memorial to the Capitol, with the White House and the Tidal Basin, 2 m, and what covers it, 1 m. Heights and trees
    from the scan (kind 17 is where two flights overlap, whatever it is); pools, lawns, walks and buildings from the map. And half a metre where the ground is part of a memorial."""
    a = spot_points('mall'); lay(a, 'mall', SPOTS['mall'][3], 50000)
    for fine, B in CLOSE.items(): lay(a, fine, B, 200000)

def town():
    """data/williamsburg.*.pwl: the old town of Williamsburg from the college to the Capitol, the same way, 2 m and 1 m."""
    lay(spot_points('town'), 'williamsburg', SPOTS['town'][3], 50000, 'town')

def island():
    """data/jamestown_island.*.pwl: Jamestown Island from the causeway to the end of New Towne, the same way, 2 m and 1 m."""
    lay(spot_points('island'), 'jamestown_island', SPOTS['island'][3], 50000, 'island')

CLOSE = {'ww2': (38.88870, 38.89005, -77.04130, -77.03960), 'vietnam': (38.89045, 38.89150, -77.04870, -77.04670), 'jefferson': (38.88080, 38.88250, -77.03840, -77.03470)}
def lay(a, fine, B, per, where='mall'):
    import shapely, pyarrow.compute as pc
    from bake import cached, overture, tunnels
    from scipy import ndimage
    name, _, _, all_, _ = SPOTS[where]; la, lo = grid(*B, per); a = a[(a[:, 0] > B[0]) & (a[:, 0] < B[1]) & (a[:, 1] > B[2]) & (a[:, 1] < B[3])]; shape = len(la), len(lo)
    j, i = np.floor((B[1] - a[:, 0]) * per).astype(int).clip(0, shape[0] - 1), np.floor((a[:, 1] - B[2]) * per).astype(int).clip(0, shape[1] - 1); z, kind = a[:, 2], a[:, 3]
    kx, ky = {'mall': (86761., 111013.), 'town': TOWN[2:], 'island': (88768., 110982.)}[where]; old_paths = where in ('town', 'island'); metres = lambda g: shapely.transform(shapely.from_wkb(g), lambda p: (p - (B[2], B[0])) * (kx, ky))
    def get(theme, type_, *cols, want=None): return cached((where, type_, cols, all_), lambda: overture(theme, type_, all_, ['id', 'class', 'names', 'geometry', *cols], want))
    def squares(g, q):                                               # which squares of a grid of q to a degree a shape covers
        from rasterio import features, transform; h, w = (len(x) for x in grid(*B, q)); return features.rasterize(g, (h, w), transform=transform.Affine(kx / q, 0, 0, 0, -ky / q, h * ky / q), dtype='uint8').astype(bool) if g else np.zeros((h, w), bool)
    g = kind == 2; m = np.ones(len(a), bool)
    cuts = [(shapely.Polygon([((lo0 - B[2]) * kx + e, (la0 - B[0]) * ky + q) for e, q in ring]), most) for la0, lo0, most, ring in CUT if where == 'mall']
    cell = kx / per
    for c, _ in cuts: m &= ~squares([c.buffer(.4 * cell)], per)[j, i]
    g &= m; n = np.zeros(shape); t = n.copy(); np.add.at(n, (j[g], i[g]), 1); np.add.at(t, (j[g], i[g]), z[g]); low = np.full(shape, np.inf)
    for (c, most), (la0, lo0, *_) in zip(cuts, CUT):
        jj, ii = np.nonzero(squares([c.buffer(-.55 * cell)], per))
        if type(most) is tuple: n[jj, ii] = 1; t[jj, ii] = most = np.interp((lo[ii] - lo0) * kx * most[0] + (la[jj] - la0) * ky * most[1], 6 * np.arange(len(most[2])), most[2])
        low[jj, ii] = most
    n1 = np.minimum(n, 1); v = filled(n1, t / np.maximum(n, 1)); v = np.minimum(ndimage.median_filter(v, 3), low)
    if where == 'island':                                            # 2 m squares round off the seawall, its slope and the stone at its foot: they are things in world/jamestown_island.cfg, and the ground stays a hand under it
        s, d = in_from_river(*np.meshgrid((lo - B[2]) * kx, (la - B[0]) * ky), kx, ky, B[2], B[0]); wall = s > SEAWALL; m = (s > 0) & (d > -4) & (d < np.where(wall, 7.5, 3.4)); v[m] = np.minimum(v, np.clip(np.where(wall, d * .396 - .5, d * .48 + .14), .05, 9))[m]
    way = get('transportation', 'segment', 'subclass', 'road_surface', 'road_flags', 'rail_flags', want=pc.field('subtype').isin(['road', 'rail'])); at = []; deep = tunnels(way)
    for r in way:                                                    # the scan has no ground under a bridge, so what was made up there is a bump in the interstate: its bed is even
        if r['class'] != 'motorway': continue
        g = metres(r['geometry']); d = np.arange(0, g.length, 2.); x, y = shapely.get_coordinates(shapely.line_interpolate_point(g, d)).T; off = np.zeros(len(d), bool); roof = off.copy()
        for f in r['road_flags'] or []:
            a0, a1 = f['between'] or (0., 1.); on = (d >= a0 * g.length - 4) & (d <= a1 * g.length + 4); long = (a0, a1) in deep.get(r['id'], [])
            if 'is_bridge' in f['values'] or long: off |= on
            elif 'is_tunnel' in f['values']: roof |= on                  # an underpass: as deep as its two ends
        jj, ii = ((B[1] - B[0]) * per - y / ky * per).astype(int), (x / kx * per).astype(int); ok = (jj > 2) & (ii > 2) & (jj < shape[0] - 3) & (ii < shape[1] - 3) & ~off
        if ok.sum() < 8: continue
        seen = ok & (ndimage.uniform_filter(n1, 5)[jj.clip(0, shape[0] - 1), ii.clip(0, shape[1] - 1)] > .5) & ~roof; seen = seen if seen.sum() > 4 else ok
        h = np.interp(d, d[seen], v[jj[seen], ii[seen]]); h = ndimage.gaussian_filter1d(ndimage.median_filter(h, 21, mode='nearest'), 8, mode='nearest'); at.append(np.c_[x, y, h][ok])
    from scipy.spatial import cKDTree
    at = np.vstack(at or [np.full((6, 3), -1e6)]); Y, X = np.meshgrid((la - B[0]) * ky, (lo - B[2]) * kx, indexing='ij'); d, k = cKDTree(at[:, :2]).query(np.c_[X.ravel(), Y.ravel()], 6, distance_upper_bound=16, workers=-1); h = np.r_[at[:, 2], 0][k]; f = np.where(np.isfinite(d), 1 / (d + 1) ** 2, 0)
    t = np.clip((15 - d[:, 0]) / 6, 0, 1).reshape(shape); v = np.where(t > 0, v * (1 - t) + t * ((h * f).sum(1) / np.maximum(f.sum(1), 1e-12)).reshape(shape), v)
    wet = np.zeros((shape[0] * 2, shape[1] * 2), bool); w = np.zeros(shape); q = kind == 9
    for r in get('base', 'water'):
        p = metres(r['geometry'])
        if not p.geom_type.endswith('Polygon') or p.area < 90 or r['class'] == 'swimming_pool': continue
        s = squares([p], per * 2); f = s.reshape(shape[0], 2, shape[1], 2).mean((1, 3)); in_ = f[j, i] > .6; lv = z[in_ & q]
        if len(lv) < 20: lv = z[in_ & (kind == 2)]
        if len(lv) < 5: continue
        lv = np.median(lv); big = r['class'] in ('river', 'reservoir'); wet |= s; lv = 0 if big else lv; v = np.where(f == 1, lv, v)
        back = 1.2 / cell if fine == 'jefferson' else 0; e = np.argwhere(ndimage.binary_dilation(f > 0, iterations=2 + int(back + 1) * (back > 0)) & ndimage.binary_dilation(f < 1, iterations=2)); pt = shapely.points((e[:, 1] + .5) * cell, (shape[0] - e[:, 0] - .5) * ky / per)                     # near its edge, by how far off that is, or a wall not in line with the squares comes out scalloped. Before Jefferson the wall with the walk on it is a thing in world/mall.cfg, and the ground starts behind its face
        far = shapely.distance(pt, p.boundary) * np.where(shapely.contains(p, pt), -1, 1) / cell; e = tuple(e.T); f[e] = np.clip(.5 - far, 0, 1); v[e] = np.where(v[e] > lv, lv + (v[e] - lv) * np.clip(far - back, 0, 1), np.where(far < back, lv, v[e])); w = np.maximum(w, f)
        if not big: print('  %-28s %6d m2, its water at %.2f m' % ((r['names'] or {}).get('primary') or r['class'], p.area, lv))
    write_layer(fine, 'h', B[1], B[2], per, v, .1 if per < 1e5 else .05); write_layer(fine, 'w', B[1], B[2], per, np.round(w * 255))
    if fine != SPOTS[where][1]: return
    up = z - v[j, i]; top = np.zeros(shape); q = np.isin(kind, (1, 17)) & (up < 45); np.maximum.at(top, (j[q], i[q]), up[q])
    rough = ndimage.maximum_filter(top, 3) - ndimage.minimum_filter(top, 3); house = squares([metres(r['geometry']).buffer(1.5) for r in get('buildings', 'building')], per); mid = ndimage.median_filter(top, 3)
    high = lambda r: r['class'] in ('motorway', 'standard_gauge', 'subway') or 'is_bridge' in {v for x in (r['road_flags'] or []) + (r['rail_flags'] or []) for v in x['values']}
    house |= squares([metres(r['geometry']).buffer(14 if r['class'] == 'motorway' else 9) for r in way if high(r)], per)                             # nor does anything grow on a viaduct
    tree = (mid > 4.5) & (ndimage.median_filter(rough, 5) > 1.2) & ~house & (w < .5); bush = (mid > 1) & ~tree & ~house & (w < .5) & (ndimage.median_filter(rough, 3) > .5)
    if old_paths: tree &= ~ndimage.binary_opening(top < 2, np.ones((2, 2)))      # a gap in the leaves, such as a street's, stays one
    two = lambda m: np.repeat(np.repeat(m, 2, 0), 2, 1); c, lat1, lon0, q, _ = read_layer(name, 'c'); y, x = grid(*B, per * 2); k = c[np.ix_(((lat1 - y) * q).astype(int), ((x - lon0) * q).astype(int))]; k = np.where(np.isin(k, (1, 2, 3, 4, 6, 8, 9)), 3, 5).astype(np.uint8)       # grown or built
    old = shapely.transform(shapely.Polygon(OLD), lambda p: (p - (B[2], B[0])) * (kx, ky)); k[squares([old], per * 2) if where == 'town' else np.zeros(k.shape, bool)] = 3
    if where == 'island': k[:] = 3; k[two(ndimage.gaussian_filter(v, 1.5) < .85) & two(w < .5) & ~squares([shapely.transform(shapely.Polygon(MOWN), lambda p: (p - (B[2], B[0])) * (kx, ky))], per * 2)] = 9        # what the tide comes up to is marsh, but for one low field that is mown
    use = get('base', 'land_use'); there = get('base', 'infrastructure')
    wide = {'service': 5.5, 'footway': 2.4, 'cycleway': 2.4, 'path': 2, 'steps': 3, 'pedestrian': 5}; soft = lambda r: {x['value'] for x in r['road_surface'] or []} & {'gravel', 'unpaved', 'dirt'} or old_paths and r['class'] in ('footway', 'path') and not {x['value'] for x in r['road_surface'] or []} & {'paved', 'asphalt', 'concrete', 'paving_stones'} and (where != 'town' or old.contains(metres(r['geometry'])))
    k[squares([metres(r['geometry']) for r in use if r['class'] in ('grass', 'garden', 'flowerbed', 'pitch')], per * 2)] = 3
    k[squares([p for p in (metres(r['geometry']) for r in use + there if r['class'] in ('pedestrian', 'parking', 'plaza')) if p.geom_type.endswith('Polygon')], per * 2)] = 5
    bare = k.copy()
    for s in (0, 1):
        g = [p.buffer((max(wide[r['class']], 6) if s and not (old_paths and r['class'] in ('footway', 'path')) else wide[r['class']]) / 2, cap_style='flat') for p, r in ((metres(r['geometry']), r) for r in way if r['class'] in wide and bool(soft(r)) == s) if p.geom_type.endswith('LineString')]; k[squares(g, per * 2)] = 6 if s else 5; print('  %d walks and drives, %s' % (len(g), ('paved', 'gravel')[s]))
    if where == 'island': m = squares([metres(r['geometry']).buffer(3, cap_style='flat') for r in there if r['class'] == 'bridge'], per * 2); k[m] = bare[m]      # a footbridge over a marsh is no path through it
    for la0, lo0, b in () if where != 'mall' else ((38.8892753, -77.0501738, (35, -30, 88, 30)), (38.8893919, -77.0404867, (28, -22, 72, 28))): k[squares([shapely.transform(shapely.box(*b), lambda p: p + ((lo0 - B[2]) * kx, (la0 - B[0]) * ky))], per * 2) & ndimage.binary_closing(k == 5, iterations=5)] = 5             # steps the map leaves out before the Lincoln Memorial and into the World War II Memorial
    k[squares([c for c, most in cuts if type(most) is tuple], per * 2)] = 5; k[two(bush) & (k == 3)] = 2; k[two(tree)] = 1
    if where == 'island': s, d = in_from_river(*np.meshgrid((x - B[2]) * kx, (y - B[0]) * ky), kx, ky, B[2], B[0]); k[(s > 0) & (np.abs(d) < 25) & (d < np.where(s > SEAWALL, 7.3, 3.4))] = 6      # stones and concrete, nothing green
    deep = ndimage.binary_erosion(wet, iterations=2); at = tuple(ndimage.distance_transform_edt(wet, return_distances=False, return_indices=True)); k = np.where(deep, 8, k[at])          # what is on land goes on a little way under water, or the edge shows as sand
    write_layer(fine, 'c', B[1], B[2], per * 2, k); print('trees over %.1f %% of it, bushes %.1f %%' % (100 * tree.mean(), 100 * bush.mean()))

def both(p): return p + [(x, -y) for x, y in p[::-1]]
# the foot of the Vietnam wall, as scanned: where its two halves meet; which way each goes (east, north), which way is behind it, and how high the walk is every 6 m along it
VIETNAM = (38.89129484, -77.04769895), ((-.71203, -.70215, -.70215, .71203, (2.87, 2.79, 2.72, 2.74, 2.94, 3.14, 3.38, 3.57, 3.79, 4.08, 4.37, 4.75)), (.98357, -.18052, .18052, .98357, (2.72, 2.77, 2.72, 2.8, 2.94, 3.21, 3.42, 3.71, 3.89, 4.2, 4.43, 4.76)))
# terraces that are things in world/mall.cfg and not ground: lat and lon of the thing's middle, how high the ground may be under it, metres east and north round it. Where that height changes along it: which way, and the heights 6 m apart
CUT = [(38.8898186, -77.0090629, 24, both([(-74.5, -20), (-71.5, -20), (-71.5, -60.5), (-56.6, -60.5), (-56.6, -130), (30, -130), (30, -122.5), (41, -122.5)])),
       (38.8898186, -77.0090629, 12.3, both([(-107, -37), (-70, -37)])),
       (38.8898186, -77.0090629, 26.4, both([(34, -12), (52, -12)])), (38.8898186, -77.0090629, 25.4, [(42, 75), (63, 75), (63, 104), (42, 104)]), (38.8898186, -77.0090629, 25.4, [(42, -104), (63, -104), (63, -75), (42, -75)]),
       (38.8892753, -77.0501738, 10, both([(-28.6, -39.3), (28.6, -39.3)])),
       (38.8892753, -77.0501738, 10.3, both([(28, -11.7), (35.6, -11.7)])),
       (38.8893919, -77.0404867, .76, [(-33.3 - 13.7 * math.cos(t), 1.5 + 13.7 * math.sin(t)) for t in np.linspace(-1.05, 1.05, 25)] + [(-37, 12.5), (-37, -9.5)]),
       *[(*VIETNAM[0], (e, n, L), [(t * e + o * m, t * n + o * q) for t, o in ((-.3, .3), (76, .3), (76, -3.3), (-.3, -3.3))]) for e, n, m, q, L in VIETNAM[1]],
       (38.8813842, -77.0365496, 2.8, [(45 * math.sin(t), 45 * math.cos(t)) for t in np.linspace(.75, 2 * math.pi - .75, 60)] + [(-31, 46), (-26, 52), (26, 52), (31, 46)])]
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
    yd = where == 'shipyard'; box, a = (BOX, points()) if yd else (SPOTS[where][2], spot_points(where)[::3 if where == 'mall' else 1]); frame = yard if yd else lambda la, lo: ((lo - box[2]) * ME, (la - box[0]) * MN)
    if not yd: a = np.c_[frame(a[:, 0], a[:, 1]) + (a[:, 2], a[:, 3])]
    a = a[(a[:, 3] != 9) & (a[:, 3] != 25)]; a = a[np.argsort(a[:, 0])]; x, y, z = a[:, 0].astype(float), a[:, 1].astype(float), a[:, 2]; L = [read_layer(n, 'h') for n in (('waterfront',) if yd else SPOTS[where][1::-1])]
    def ground(la, lo):                                              # as pathwire has it: from the finest layer there
        g, lat1, lon0, per, _ = next(q for q in L if (lat := (q[1] - la) * q[3]).min() > 1 and lat.max() < q[0].shape[0] - 2 and (u := (lo - q[2]) * q[3]).min() > 1 and u.max() < q[0].shape[1] - 2); v, u = (lat1 - la) * per - .5, (lo - lon0) * per - .5; j, i = np.floor(v).astype(int), np.floor(u).astype(int); v, u = v - j, u - i
        return (g[j, i] * (1 - u) + g[j, i + 1] * u) * (1 - v) + (g[j + 1, i] * (1 - u) + g[j + 1, i + 1] * u) * v
    b = open(os.path.join(OUT, 'blocks.pwb'), 'rb').read(); r = bytearray(zlib.decompress(b[20:])); o = 4; n = [0, 0, 0]; docks = [shapely.Polygon(q) for _, q in DOCKS.values()] if yd else []
    def put(at, h): r[at:at + 4] = struct.pack('<f', round(float(h), 1))
    for _ in range(struct.unpack('<I', r[:4])[0]):
        c, hole, nm, h = struct.unpack('<HBBf', r[o:o + 8]); at = o + 4; o += 8 + nm; p = np.cumsum(np.frombuffer(bytes(r[o:o + c * 8]), '<i4').reshape(-1, 2), 0) / 1e7; o += c * 8
        lon, lat = p[:, 0], p[:, 1]
        if hole or lat.min() < box[0] + 1e-4 or lat.max() > box[1] - 1e-4 or lon.min() < box[2] + 1e-4 or lon.max() > box[3] - 1e-4: continue
        if any(lat.min() < g[0] < lat.max() and lon.min() < g[1] < lon.max() if len(g) == 2 else g[0] < lat.mean() < g[1] and g[2] < lon.mean() < g[3] for g in GONE): put(at, 0); n[0] += 1; continue
        if where == 'town' and shapely.contains_xy(shapely.Polygon(OLD), lon.mean(), lat.mean()): put(at, 0); n[0] += 1; continue      # every house there stands in world/williamsburg.cfg
        X, Y = frame(lat, lon); mx, my = X.mean(), Y.mean(); pier = yd and any(x0 < mx < x1 and y0 < my < y1 for x0, x1, y0, y1 in PIERS); out = shapely.Polygon(np.c_[X, Y]).buffer(0)
        if any(q.intersection(out).area > 1 for q in docks) or yd and not (pier or inside(SHORE, mx, my)): put(at, 0); n[0] += 1; continue
        e = ground(lat, lon); lo, hi = e.min(), max(e.max(), 2.45 if pier else 0); i0, i1 = np.searchsorted(x, (X.min(), X.max())); m = np.arange(i0, i1)[(y[i0:i1] > Y.min()) & (y[i0:i1] < Y.max())]
        m = m[shapely.contains_xy(out.buffer(-.6), x[m], y[m])]; up = z[m] > hi + 1.5; mid = (lo + e.max()) / 2
        if len(m) < 8 or up.mean() < .6: n[1] += 1; hi - mid > .5 and put(at, h + hi - mid); continue                    # not there when it was scanned: the map's height stands
        top = np.median(z[m][up]) - mid
        if where == 'mall' and top > 1.6 * out.area ** .5 + 1 and np.subtract(*np.percentile(z[m][up], (80, 20))) > 2: top = 3.5           # a kiosk under a tree: those were its leaves
        put(at, top); n[2] += 1
    raw = bytes(r); d = zlib.compress(raw, 9); open(os.path.join(OUT, 'blocks.pwb'), 'wb').write(b'PWB1' + struct.pack('<QQ', len(raw), len(d)) + d)
    print('%d in docks or water, or gone, taken away, %d not there when scanned, %d measured' % tuple(n))

if __name__ == '__main__':
    {'ground': ground, 'beach': beach, 'roofs': roofs, 'mall': mall, 'town': town, 'island': island}[sys.argv[1]](*sys.argv[2:])
