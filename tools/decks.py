"""decks.py - how high the roads near the interstate stand: bridges, what they cross, and the banks up to them.

The map says where a bridge is and what goes over what, not how high. So: every road starts on the
ground; one that crosses another must clear it; from there it comes down no steeper than its kind
does, along itself and whatever it joins; a bridge runs straight between its ends; and roads side by
side stay level with each other. Only ever raising, round and round, until nothing moves. Used by bake.py.
"""
import glob, heapq, os, re, struct, sys, zlib
import numpy as np

CLEAR, DEPTH = 5.03, 1.45                                          # 16 ft 6 in under it, and how deep a deck is with its girders
HW = {0: 6.5, 1: 5.5, 2: 5., 3: 4.2, 4: 3.6, 5: 3.2, 9: 2.3}       # LINE_HW in render.c, but a railway's bed
GRADE = {0: .035, 1: .045, 2: .05, 3: .055, 4: .06, 5: .07, 9: .018}
STEP = 10.
# bridges whose height over the water is published: middle of the high part, how far it reaches each way, m, and the room under it, m
KNOWN = [(38.7927, -77.0376, 100, 21.336)]                         # the Woodrow Wilson Bridge's draw span: 70 ft
LAT0 = 37.95; KX, KY = 111320 * np.cos(np.radians(LAT0)) * 1.0008, 110990.

def lon_m(la): la = np.radians(la); return np.radians(6378137. * np.cos(la) / np.sqrt(1 - .00669437999 * np.sin(la) ** 2))      # metres in a degree east

def sides(cls, lanes, ramp):                                       # line_sides() in render.c
    if not lanes: return HW[cls], HW[cls]
    if ramp == 2: return lanes / 2, lanes / 2                      # nothing painted on it: how wide it is, see plain() in bake.py
    h = lanes * (4.8768 if ramp and lanes == 1 else 3.6576) / 2
    return h + (3.048 if lanes > 2 else 1.2192), h + (2.4384 if ramp else 3.048)

class Ground:
    """ground() and water_at() in data.c, from the same files"""
    def __init__(self, out):
        self.l = {'h': [], 'w': []}
        for fn in glob.glob(os.path.join(out, '*.[hw].pwl')):
            b = open(fn, 'rb').read(); _, k, w, h, lat1, lon0, per, sc = struct.unpack('<4sIiidddd', b[:48])
            if lon0 > -70 or lon0 + w / per < -80 or lat1 < 36: continue
            r = zlib.decompress(b[64:]); n = w * h
            if chr(k) == 'h':
                u = np.frombuffer(r, np.uint8); a = (u[:n].astype(np.uint16) | u[n:].astype(np.uint16) << 8).reshape(h, w)
                a = np.cumsum(np.cumsum(a, 1, dtype=np.uint16), 0, dtype=np.uint16).astype(np.int16)
            else: a = np.frombuffer(r, np.uint8).reshape(h, w)
            self.l[chr(k)].append((per, lat1, lon0, w, h, sc if chr(k) == 'h' else 1 / 255, a))
        for k in self.l: self.l[k].sort(key=lambda x: -x[0])
    def at(self, la, lo, kind='h'):
        la, lo = np.asarray(la, float), np.asarray(lo, float); have, out = np.zeros(la.shape), np.zeros(la.shape)
        for per, lat1, lon0, w, h, sc, a in self.l[kind]:
            x, y = (lo - lon0) * per, (lat1 - la) * per
            e = 1. if per * 360 <= w + .5 else np.clip(np.minimum(np.minimum(x, w - x), np.minimum(y, h - y)) / 12, 0, 1)
            x, y = x - .5, y - .5; x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int); tx, ty = x - x0, y - y0
            g = lambda j, i: a[np.clip(j, 0, h - 1), np.clip(i, 0, w - 1)].astype(float)
            v = sc * ((g(y0, x0) * (1 - tx) + g(y0, x0 + 1) * tx) * (1 - ty) + (g(y0 + 1, x0) * (1 - tx) + g(y0 + 1, x0 + 1) * tx) * ty)
            k = e * (1 - have); out += v * k; have = have + k
        return out / np.maximum(have, 1e-9)

class Road:                                                        # one Overture segment
    __slots__ = 'id cls q s total cut attr par v name'.split()

def build(rows, pieces_of, rank):
    """rows -> roads, each cut into stretches of (class, lanes, ramp, bridge, tunnel, level)"""
    roads = []
    for r in rows:
        o = Road(); o.id = r['id']; o.cls = rank[r['class']]; o.cut, o.attr = [0.], []
        q, s, total, ps = pieces_of(r)
        for b, lanes, ramp, flags, level in ps:
            o.cut.append(b); o.attr.append((lanes, ramp, 'is_bridge' in flags, 'is_tunnel' in flags, level))
        o.q, o.s, o.total = q, s, total; roads.append(o)
    return roads

def solve(rows, roads, ground, log=print):
    import shapely
    from scipy.spatial import cKDTree
    from scipy.sparse import coo_matrix
    from scipy.sparse.linalg import spsolve
    M = lambda q: np.c_[q[:, 0] * KX, q[:, 1] * KY]
    line = np.array([shapely.LineString(M(o.q)) for o in roads]); LEN = shapely.length(line)
    attr = lambda i, p: roads[i].attr[min(max(np.searchsorted(roads[i].cut, p, 'right') - 1, 0), len(roads[i].attr) - 1)]
    con = [dict() for _ in roads]                                  # connector -> where along
    for i, r in enumerate(rows):
        for c in r['connectors'] or []: con[i][c['connector_id']] = c['at']
    # ---- what crosses what
    tree = shapely.STRtree(line); I, J = tree.query(line, 'intersects'); k = I < J; I, J = I[k], J[k]
    X = shapely.intersection(line[I], line[J]); cross = []
    for i, j, x in zip(I.tolist(), J.tolist(), X):
        for g in getattr(x, 'geoms', [x]):
            if g.geom_type != 'Point': continue
            a, b = line[i].project(g) / LEN[i], line[j].project(g) / LEN[j]
            if any(abs(con[i][c] - a) * LEN[i] < 2 for c in con[i].keys() & con[j].keys()): continue   # they meet
            A, B = attr(i, a), attr(j, b)
            if A[3] or B[3]: continue                               # one of them is in a tunnel
            up = (A[4] - B[4]) or (A[2] - B[2])
            if up: cross.append((i, a, j, b) if up > 0 else (j, b, i, a))
    log('  %d roads, %d crossings' % (len(roads), len(cross)))
    # ---- points along each road, shared where roads join
    extra = [[] for _ in roads]
    for i, a, j, b in cross: extra[i].append(a); extra[j].append(b)
    vid, n = {}, 0; P, VR, edges = [], [], []
    for i, o in enumerate(roads):
        p = np.unique(np.round(np.r_[o.s, o.cut, extra[i], list(con[i].values()), 0, 1], 9)); p = p[(p >= 0) & (p <= 1)]
        keep = [0.]                                                # nothing closer than half a metre, bar what must be there
        must = {round(x, 9) for x in list(con[i].values()) + extra[i] + o.cut}
        for x in p[1:]:
            if (x - keep[-1]) * LEN[i] >= .5: keep.append(x)
            elif x in must and keep[-1] not in must and len(keep) > 1: keep[-1] = x
            elif x in must: keep.append(x) if (x - keep[-1]) * LEN[i] > .02 else None
        if keep[-1] != 1.: keep.append(1.)
        p = np.array(keep); gaps = np.ceil(np.diff(p) * LEN[i] / STEP).astype(int).clip(1)
        p = np.r_[np.concatenate([np.linspace(a, b, g, endpoint=False) for a, b, g in zip(p, p[1:], gaps)]), 1.]
        o.par = p; o.v = np.zeros(len(p), int); at = {}
        for c, x in con[i].items(): at.setdefault(int(abs(p - x).argmin()), c)
        xy = np.c_[np.interp(p, o.s, o.q[:, 0]), np.interp(p, o.s, o.q[:, 1])]
        for m in range(len(p)):
            c = at.get(m)
            if c is not None and c in vid: o.v[m] = vid[c]; continue
            if c is not None: vid[c] = n
            o.v[m] = n; n += 1; P.append(xy[m])
    P = np.array(P); XY = M(P); z0 = ground.at(P[:, 1], P[:, 0]); log('  %d points' % n)
    # ---- edges: along the roads
    ea, eb, ec, er, ei = [], [], [], [], []
    bridge_e, lvl_v, dirv, wv, cls_v, vr = [], np.zeros(n, int), np.zeros((n, 2)), np.zeros(n), np.full(n, 99), np.full(n, -1)
    for i, o in enumerate(roads):
        mid = (o.par[1:] + o.par[:-1]) / 2; k = np.clip(np.searchsorted(o.cut, mid, 'right') - 1, 0, len(o.attr) - 1)
        br = np.array([o.attr[t][2] for t in k]); ea.append(o.v[:-1]); eb.append(o.v[1:]); er.append(np.full(len(k), i)); ei.append(np.arange(len(k))); bridge_e.append(br); ec.append(np.full(len(k), GRADE[o.cls]))
        d = np.diff(XY[o.v], axis=0); d /= np.maximum(np.hypot(*d.T), 1e-6)[:, None]; w = np.array([max(sides(o.cls, *o.attr[t][:2])) for t in k])
        for a, b in ((o.v[:-1], 0), (o.v[1:], 0)):
            better = o.cls <= cls_v[a]; dirv[a[better]] = d[better]; vr[a[better]] = i; lvl_v[a] = np.maximum(lvl_v[a], [o.attr[t][4] for t in k]); np.maximum.at(wv, a, w); cls_v[a[better]] = o.cls
    ea, eb, ec, er, ei, bridge_e = map(np.concatenate, (ea, eb, ec, er, ei, bridge_e))
    el = np.hypot(*(XY[ea] - XY[eb]).T)
    first = np.r_[0, np.cumsum([len(o.v) - 1 for o in roads])]     # where each road's edges start
    # a crossing's reach: as far along the upper road as the lower one is wide
    need = []                                                      # upper points, lower point, clearance
    for i, a, j, b in cross:
        A, B = roads[i], roads[j]; m, l = abs(A.par - a).argmin(), abs(B.par - b).argmin()
        u, v = (XY[R.v[min(t + 1, len(R.v) - 1)]] - XY[R.v[max(t - 1, 0)]] for R, t in ((A, m), (B, l))); u, v = u / (np.hypot(*u) + 1e-9), v / (np.hypot(*v) + 1e-9)
        sn = max(abs(u[0] * v[1] - u[1] * v[0]), .05); cs = abs(u @ v)
        ra = min(170, (max(sides(B.cls, *attr(j, b)[:2])) + 2.5) / sn + max(sides(A.cls, *attr(i, a)[:2])) * cs / sn)
        t = np.flatnonzero(abs(A.par - a) * LEN[i] <= ra + STEP / 2)
        t = np.r_[max(t[0] - 1, 0), t, min(t[-1] + 1, len(A.v) - 1)] if len(t) else np.array([m]); t = np.unique(t)
        if B.v[l] in A.v[t]: continue                              # as good as a junction
        need.append((A.v[t], int(B.v[l]), (7.0 if B.cls == 9 else CLEAR) + DEPTH))
        e = np.arange(first[i] + t[0], first[i] + t[-1]); bridge_e[e] = True       # and is a bridge that far, whatever the map says
    # ---- roads side by side at one level hold together
    big = np.flatnonzero(cls_v <= 1); T = cKDTree(XY[big]); pr = big[T.query_pairs(34, output_type='ndarray')]
    d = XY[pr[:, 1]] - XY[pr[:, 0]]; da, db = dirv[pr[:, 0]], dirv[pr[:, 1]]; al = abs((d * da).sum(1)); ac = abs(d[:, 0] * da[:, 1] - d[:, 1] * da[:, 0])
    gap = ac - wv[pr[:, 0]] - wv[pr[:, 1]]; ok = (abs((da * db).sum(1)) > .93) & (gap < 4) & (al < STEP * .75); same = lvl_v[pr[:, 0]] == lvl_v[pr[:, 1]]
    over = {(min(i, j), max(i, j)) for i, _, j, _ in cross}        # the map has them at two levels: then only while they still part, on one piece of paving
    for k in np.flatnonzero(ok & ~same & (gap < .3)).tolist():
        a, b = pr[k].tolist(); i, j = int(vr[a]), int(vr[b]); same[k] = i != j and (min(i, j), max(i, j)) not in over and any(np.hypot(*(XY[vid[c]] - XY[a])) < 130 for c in con[i].keys() & con[j].keys() if c in vid)
    ok &= same
    pr, cost = pr[ok], (.06 * gap.clip(0) + .035 * al)[ok]; log('  %d ties between neighbours' % len(pr))
    G = [[] for _ in range(n)]; fall = np.r_[ec * el, cost].tolist()   # neighbours, and how much lower each may be
    for k, (a, b) in enumerate(zip(np.r_[ea, pr[:, 0]].tolist(), np.r_[eb, pr[:, 1]].tolist())): G[a].append((b, k)); G[b].append((a, k))
    # where the way down from a bridge to what it crosses is too short for its grade, that way is steeper
    steep = 0
    for up, dn, c in need:
        dn = int(dn); c += 1.
        for _ in range(60):
            far, back, h = {int(i): 0. for i in up}, {}, [(0., int(i)) for i in up]; heapq.heapify(h)
            while h:
                y, i = heapq.heappop(h)
                if i == dn: break
                if y > far[i]: continue
                for j, k in G[i]:
                    f = y + fall[k]
                    if f < c and f < far.get(j, 1e9): far[j] = f; back[j] = (i, k); heapq.heappush(h, (f, j))
            if dn not in far or far[dn] >= c - .01 or dn not in back: break
            i, path = dn, []
            while i in back: i, k = back[i]; path.append(k)
            m = c / max(far[dn], .01)
            for k in path: fall[k] = max(fall[k] * m, .002)
            steep += 1
    log('  %d ways down steepened' % steep)
    # ---- bridges run straight between their ends
    deg = np.zeros(n, int); np.add.at(deg, ea, 1); np.add.at(deg, eb, 1); bd = np.zeros(n, int); np.add.at(bd, ea, bridge_e); np.add.at(bd, eb, bridge_e)
    inner = (bd > 0) & (bd == deg) & ~((deg == 1)); ix = np.full(n, -1); ix[inner] = np.arange(inner.sum())
    wa, wb, ww = np.r_[ea, pr[:, 0]], np.r_[eb, pr[:, 1]], np.r_[1 / np.maximum(el, .05), np.full(len(pr), .15)]
    keep = inner[wa] | inner[wb]; keep[len(ea):] = inner[wa[len(ea):]] & inner[wb[len(ea):]]; wa, wb, ww = wa[keep], wb[keep], ww[keep]
    ni = int(inner.sum()); rowi, coli, val, src = [], [], [], []
    for a, b in ((wa, wb), (wb, wa)):
        k = inner[a]; rowi += [ix[a[k]]] * 2; coli += [ix[a[k]], np.where(inner[b[k]], ix[b[k]], -1)]; val += [ww[k], -ww[k]]; src.append((ix[a[k]][~inner[b[k]]], b[k][~inner[b[k]]], ww[k][~inner[b[k]]]))
    rowi, coli, val = map(np.concatenate, (rowi, coli, val)); k = coli >= 0; A = coo_matrix((np.r_[val[k], np.full(ni, 1e-9)], (np.r_[rowi[k], np.arange(ni)], np.r_[coli[k], np.arange(ni)])), (ni, ni)).tocsc()
    sr, sv, sw = map(np.concatenate, zip(*src)); inv = np.flatnonzero(inner)
    from scipy.sparse.linalg import splu
    LU = splu(A)
    wet = np.zeros(n, bool); wet[inv] = ground.at(P[inv, 1], P[inv, 0], 'w') > .5
    low = np.full(n, -1e9); low[wet] = z0[wet] + 3.5 + DEPTH
    for la, lo, r, room in KNOWN: k = inner & (np.hypot(XY[:, 0] - lo * KX, XY[:, 1] - la * KY) < r); low[k] = z0[k] + room + DEPTH
    ceil = np.full(n, 1e9); pins = set()
    def pin(q, top):                                               # stays down, and what leads up from it climbs no more than 1 in 10
        far, h = {q: top}, [(top, q)]
        while h:
            y, i = heapq.heappop(h)
            if y > far[i]: continue
            ceil[i] = min(ceil[i], y)
            for j, k in G[i]:
                f = y + max(.10 * float(np.hypot(*(XY[i] - XY[j]))), fall[k])
                if f < top + 14 and f < far.get(j, 1e9): far[j] = f; heapq.heappush(h, (f, j))
    for q in np.flatnonzero(deg == 1).tolist(): pin(q, z0[q])      # the road goes on from there, on the ground
    for attempt in range(40):
        z = z0.copy(); z[inv] = -1e9
        for turn in range(9):
            was = z.copy(); b = np.zeros(ni); np.add.at(b, sr, sw * z[sv]); b += 1e-9 * z0[inv]; z[inv] = np.maximum(np.maximum(z[inv], LU.solve(b)), low[inv])
            for up, dn, c in need: z[up] = np.maximum(z[up], z[dn] + c + .5)
            h = [(-z[i], i) for i in np.flatnonzero(z > np.where(inner, was, np.maximum(was, z0)) + .01).tolist()]; heapq.heapify(h)
            while h:
                y, i = heapq.heappop(h); y = -y
                if y < z[i] - 1e-9: continue
                for j, k in G[i]:
                    f = min(y - fall[k], ceil[j])
                    if f > z[j] + .01 and (inner[j] or f > z0[j]): z[j] = f; heapq.heappush(h, (-f, j))
            if turn == 1: early = z.copy()
            m = float((z - was)[was > -1e8].max())
            if turn and m < .02: break
        # what goes round in a circle (a bridge lifting, by way of its own ramps, what it crosses) is broken where it crosses: that road stays put
        grow = [int(dn) for up, dn, c in need if z[dn] > was[dn] + .02] if m >= .02 else []
        log('  try %d: %d points off the ground, %d crossings still climbing' % (attempt + 1, int((z > z0 + .06).sum()), len(grow)))
        if not set(grow) - pins: break
        for q in sorted(set(grow) - pins, key=lambda q: early[q] - z0[q])[:max(1, len(grow) // 4)]:
            pins.add(q); pin(q, z0[q] if not inner[q] else early[q])
    # ---- take the corners off
    up = (z > z0 + .02) | inner; num = np.r_[ea, pr[:, 0]], np.r_[eb, pr[:, 1]], np.r_[1 / np.maximum(el, 1.), np.full(len(pr), .3)]; k = up[num[0]] | up[num[1]]; na, nb, nw = (x[k] for x in num)
    lo = np.where(inner, low, z0)
    for _ in range(60):
        s, w = np.zeros(n), np.full(n, 1e-9); np.add.at(s, na, nw * z[nb]); np.add.at(w, na, nw); np.add.at(s, nb, nw * z[na]); np.add.at(w, nb, nw)
        y = np.where(up & (w > 1e-6), z * .4 + .6 * s / w, z); y = np.maximum(y, lo)
        for a, b, c in need: y[a] = np.maximum(y[a], y[b] + c)
        z = np.where(up, y, z)
    return dict(P=P, XY=XY, z=z, z0=z0, inner=inner, bridge=bridge_e, er=er, ei=ei, first=first, need=need, cross=cross, line=line, LEN=LEN, wet=wet, G=G, el=el, ea=ea, eb=eb)

def runs(roads, S, ground, log=print):
    """The raised stretches, ready to write, and for each road which parts of it they are."""
    import shapely
    from scipy.ndimage import minimum_filter1d, uniform_filter1d
    P, XY, z, z0, inner, bridge, first, line = (S[k] for k in 'P XY z z0 inner bridge first line'.split())
    h = z - z0; ea, eb = S['ea'], S['eb']; upe = bridge | (np.maximum(h[ea], h[eb]) > .06)
    fly = np.zeros(len(P), bool); fly[ea[bridge]] = True; fly[eb[bridge]] = True      # touches a bridge
    # which way each point faces, the same for both roads where one runs on into the other
    d = XY[eb] - XY[ea]; d /= np.maximum(np.hypot(*d.T), 1e-6)[:, None]; touch = {}
    for e in np.flatnonzero(upe).tolist():
        for v in (int(ea[e]), int(eb[e])): touch.setdefault(v, None)
    k = np.zeros(len(P), bool); k[list(touch)] = True
    for e in np.flatnonzero(k[ea] | k[eb]).tolist():
        for v in (int(ea[e]), int(eb[e])):
            if k[v]: touch[v] = (touch[v] or []) + [e]
    er = S['er']; cls = np.array([o.cls for o in roads])
    def face(v, e):
        a, best, f = d[e], .5, None
        for q in touch[v]:
            if q == e or (ea[q] == v) == (ea[e] == v) and er[q] == er[e]: continue
            c = d[q] * (1 if (ea[q] == v) != (ea[e] == v) else -1); s = float(a @ c) - .02 * (cls[er[q]] != cls[er[e]])
            if s > best: best, f = s, c
        t = a if f is None else a + f; t = t / np.hypot(*t); return t, 1 / max(float(t @ a), .85)
    wide = np.array([max(max(sides(o.cls, *t[:2])) for t in o.attr) for o in roads]); poly = shapely.buffer(line, wide, cap_style='flat'); tree = shapely.STRtree(poly)
    at = {i: {} for i in range(len(roads))}
    for i, o in enumerate(roads):
        for m, v in enumerate(o.v): at[i][int(v)] = m
    def height(j, p):                                              # of road j beside p
        o = roads[j]; s = line[j].project(shapely.Point(p)) / S['LEN'][j]; m = min(np.searchsorted(o.par, s), len(o.par) - 1); return z[o.v[m]]
    out, piers, parts = [], [], {}
    for i, o in enumerate(roads):
        e0 = first[i]; u = upe[e0:first[i + 1]]
        if not u.any(): continue
        mid = (o.par[1:] + o.par[:-1]) / 2; kind = np.clip(np.searchsorted(o.cut, mid, 'right') - 1, 0, len(o.attr) - 1)
        kind = np.array([o.attr[t][0] | o.attr[t][1] << 4 for t in kind])
        q = h[o.v]; off = np.where(bridge[e0:first[i + 1]], np.maximum(q[1:], q[:-1]) > 1, np.minimum(q[1:], q[:-1]) > .8); g = np.flatnonzero(np.r_[True, off[1:] != off[:-1], True])
        parts[o.id] = [(float(o.par[a]), float(o.par[b])) for a, b in zip(g, g[1:]) if off[a]]      # where its paint is not on the ground
        g = np.flatnonzero(np.r_[True, (u[1:] != u[:-1]) | (kind[1:] != kind[:-1]), True])
        for a, b in zip(g, g[1:]):
            if not u[a]: continue
            lanes, ramp = int(kind[a] & 15), int(kind[a] >> 4); wl, wr = sides(o.cls, lanes, ramp); v = o.v[a:b + 1]; n = len(v)
            f = [face(int(v[m]), e0 + a + min(m, n - 2)) if m in (0, n - 1) else None for m in range(n)]
            for m in range(1, n - 1):
                t = d[e0 + a + m - 1] + d[e0 + a + m]; t = t / max(np.hypot(*t), 1e-6); f[m] = (t, 1 / max(float(t @ d[e0 + a + m]), .85))
            T = np.array([x[0] for x in f]); mi = np.array([x[1] for x in f]); N = np.c_[-T[:, 1], T[:, 0]] * mi[:, None]
            L, R = N * wl, -N * wr; br = bridge[e0 + a:e0 + b]; q = P[v]; low = -.03 * ramp * np.clip(h[v] / .3, 0, 1)
            edge = lambda C: ground.at((XY[v] + C)[:, 1] / KY, (XY[v] + C)[:, 0] / KX)
            gl, gr = edge(L), edge(R); zc = z[v] + low; zl = np.where(inner[v], zc, np.maximum(zc, gl + .04)); zr = np.where(inner[v], zc, np.maximum(zc, gr + .04))
            for m in (0, n - 1):
                if h[v[m]] <= .06 and not inner[v[m]]: zl[m], zr[m] = gl[m] - .06, gr[m] - .06      # into the ground
            # how far a bank can spread, and where a railing would stand in somebody's lane
            joined = {i} | {int(er[x]) for y in (v[0], v[-1]) for x in touch[int(y)]}; sl, sr, nl, nr = np.zeros(n), np.zeros(n), np.zeros(n, bool), np.zeros(n, bool)
            for C, zz, gg, s, no in ((L, zl, gl, sl, nl), (R, zr, gr, sr, nr)):
                u_ = C / np.hypot(*C.T)[:, None]; c = XY[v] + C; want = np.clip(2 * (zz - gg), .2, 40); ray = shapely.linestrings(np.stack([c + u_ * .4, c + u_ * (want + .6)[:, None]], 1)); s[:] = want
                ri, pj = tree.query(ray, 'intersects')
                for x, j in zip(ri.tolist(), pj.tolist()):
                    if j in joined: continue
                    y = shapely.Point(c[x]); s[x] = min(s[x], max(.2, y.distance(poly[j]) - .6))
                ri, pj = tree.query(shapely.points(c + u_ * .5), 'intersects')
                for x, j in zip(ri.tolist(), pj.tolist()):
                    if j != i and abs(height(j, c[x]) - zz[x]) < 1.3: no[x] = True
                if n > 2: s[:] = uniform_filter1d(minimum_filter1d(s, 5, mode='nearest'), 5, mode='nearest')      # no pleats
            # keep the points that matter
            full = np.c_[XY[v], XY[v] + L, XY[v] + R, zl, zr]; keep = [0]; run = np.r_[0, np.cumsum(np.hypot(*np.diff(XY[v], axis=0).T))]
            for m in range(1, n - 1):
                p = keep[-1]; w = ((run[p:m + 2] - run[p]) / max(run[m + 1] - run[p], 1e-6))[:, None]
                if br[m] != br[p] or nl[m] != nl[p] or nr[m] != nr[p] or run[m + 1] - run[p] > 90 or abs(full[p] * (1 - w) + full[m + 1] * w - full[p:m + 2]).max() > .03 or (not br[p] and abs(sl[p] * (1 - w[:, 0]) + sl[m + 1] * w[:, 0] - sl[p:m + 2]).max() + abs(sr[p] * (1 - w[:, 0]) + sr[m + 1] * w[:, 0] - sr[p:m + 2]).max() > 1): keep.append(m)
            keep.append(n - 1); K = np.array(keep); fl = np.array([(br[min(m, n - 2)] | nl[m] << 1 | nr[m] << 2) for m in K])
            t = T[K] * np.c_[lon_m(q[K, 1]) / KX, np.ones(len(K))]; t = np.c_[-t[:, 1], t[:, 0]] / np.hypot(*t.T)[:, None] * mi[K, None]      # metres that are the same length both ways
            out.append((o.cls, lanes, ramp, wl, wr, q[K], t * wl, -t * wr, zl[K], zr[K], fl, sl[K], sr[K]))
            # piers: some 28 m apart, moved along to where they stand in nobody's way
            bg = np.flatnonzero(np.r_[True, br[1:] != br[:-1], True])
            for p, r in zip(bg, bg[1:]):
                l = run[r] - run[p]
                if not br[p] or l < 24: continue
                ns = max(2, round(l / 28)); used = [run[p], run[r]]
                for t in range(1, ns):
                    for off in (0, .12, -.12, .25, -.25, .38, -.38, .5, -.5):
                        s = run[p] + l * (t + off) / ns
                        if min(abs(s - x) for x in used) < 9: continue
                        m = int(np.searchsorted(run, s) - 1); w = (s - run[m]) / max(run[m + 1] - run[m], 1e-6); mixv = lambda A: A[m] * (1 - w) + A[m + 1] * w
                        c, l_, r_, zz = mixv(XY[v]), mixv(L), mixv(R), mixv(np.minimum(zl, zr)); g_ = float(ground.at(c[1] / KY, c[0] / KX))
                        if zz - DEPTH - g_ < 2: break
                        cut = shapely.LineString([c + l_, c + r_]).buffer(1.2, cap_style='flat')
                        if any(j != i and height(j, c) < zz - 3 for j in tree.query(cut, 'intersects').tolist()): continue
                        used.append(s); w = (lon_m(c[1] / KY) / KX, 1); piers.append((c / (KX, KY), l_ * w, r_ * w, zz - DEPTH)); break
    log('  %d raised stretches, %d points kept, %d piers' % (len(out), sum(len(x[5]) for x in out), len(piers)))
    return out, piers, parts

def write(fn, out, piers):
    b = [struct.pack('<III', len(out), sum(len(x[5]) for x in out), len(piers))]
    for cls, lanes, ramp, wl, wr, q, L, R, zl, zr, fl, sl, sr in out: b.append(struct.pack('<BBBBffI', cls, lanes, ramp, 0, wl, wr, len(q)))
    cat = lambda k: np.concatenate([x[k] for x in out]); delta = lambda a: np.diff(np.round(a).astype(np.int64), axis=0, prepend=0).astype('<i4')
    q = cat(5) * 1e7
    for a in (delta(q[:, 0]), delta(q[:, 1]), delta(cat(8) * 1000), delta(cat(9) * 1000)): b.append(a.tobytes())
    for a in (cat(6)[:, 0], cat(6)[:, 1], cat(7)[:, 0], cat(7)[:, 1]): b.append(np.round(a * 100).astype('<i2').tobytes())
    for a in (cat(10), cat(11).clip(0, 25) * 10, cat(12).clip(0, 25) * 10): b.append(np.round(a).astype('u1').tobytes())
    for c, l, r, t in piers: b.append(struct.pack('<iihhhhi', *np.round(c * 1e7).astype(int), *np.round(np.r_[l, r] * 100).astype(int), round(t * 1000)))
    raw = b''.join(b); zz = zlib.compress(raw, 9); open(fn, 'wb').write(b'PWD1' + struct.pack('<QQ', len(raw), len(zz)) + zz)
    print('decks.pwd  %d stretches, %d piers, %.2f MB' % (len(out), len(piers), len(zz) / 1e6), flush=True)
