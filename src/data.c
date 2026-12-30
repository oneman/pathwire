/* data.c - load what tools/bake.py made: height, water and cover grids, roads and rivers, buildings. */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "pw.h"

Layer layers[MAXLAYER]; int nlayers;
Line *lines; int nlines; const char **line_names;
Block *blocks; int nblocks; Node *nodes; int *block_order;

/* a file is a header, then the raw and packed sizes, then zlib data */
static unsigned char *unpack(const char *path, void *head, size_t nhead, size_t *nraw)
{
  FILE *f = fopen(path, "rb"); uint64_t sz[2]; unsigned char *z = NULL, *r = NULL; uLongf n;
  if (!f) return NULL;
  if (fread(head, 1, nhead, f) == nhead && fread(sz, 8, 2, f) == 2 && sz[0] < 1u << 31 && sz[1] < 1u << 31 && (z = malloc(sz[1] + 1)) && (r = malloc(sz[0] + 1)) && fread(z, 1, sz[1], f) == sz[1]) {
    n = sz[0];
    if (uncompress(r, &n, z, sz[1]) != Z_OK || n != sz[0]) { free(r); r = NULL; }
    *nraw = sz[0];
  } else { free(r); r = NULL; }
  free(z); fclose(f);
  return r;
}

/* ---- grids, each with a pyramid of halvings above it ---- */
static void mips(Layer *l)
{
  int m, x, y;
  for (m = 1; m < 16 && (l->mw[m - 1] > 8 && l->mh[m - 1] > 8); m++) {
    int pw = l->mw[m - 1], w = l->mw[m] = pw / 2, h = l->mh[m] = l->mh[m - 1] / 2;
    size_t n = (size_t)w * h;
    if (l->kind == 'h') {
      short *s = l->mip[m - 1], *d = l->mip[m] = malloc(n * 2);
      for (y = 0; y < h; y++) for (x = 0; x < w; x++) { short *p = s + (size_t)2 * y * pw + 2 * x; d[(size_t)y * w + x] = (p[0] + p[1] + p[pw] + p[pw + 1] + 2) >> 2; }
    } else {
      unsigned char *s = l->mip[m - 1], *d = l->mip[m] = malloc(n);
      for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
        unsigned char *p = s + (size_t)2 * y * pw + 2 * x, a = p[0], b = p[1], c = p[pw], e = p[pw + 1];
        d[(size_t)y * w + x] = l->kind == 'w' ? (a + b + c + e + 2) >> 2 : a == b || a == c || a == e ? a : b == c || b == e ? b : c == e ? c : (x ^ y) & 1 ? a : e;
      }
    }
  }
  l->nmip = m;
}

static int load_layer(const char *path, const char *name)
{
#pragma pack(push, 1)
  struct { char m[4]; uint32_t kind; int32_t w, h; double lat1, lon0, per, scale; } hd;
#pragma pack(pop)
  size_t n, i, c; unsigned char *r = unpack(path, &hd, sizeof hd, &n); Layer *l = &layers[nlayers];
  if (!r || memcmp(hd.m, "PWL1", 4) || nlayers == MAXLAYER || hd.w < 2 || hd.h < 2 || !(hd.per > 0)) { free(r); fprintf(stderr, "pathwire: cannot read %s\n", path); return 0; }
  c = (size_t)hd.w * hd.h;
  if (n != c * (hd.kind == 'h' ? 2 : 1)) { free(r); fprintf(stderr, "pathwire: %s is cut short\n", path); return 0; }
  memset(l, 0, sizeof *l);
  snprintf(l->name, sizeof l->name, "%s", name); l->name[strcspn(l->name, ".")] = 0;
  l->kind = hd.kind; l->w = l->mw[0] = hd.w; l->h = l->mh[0] = hd.h; l->lat1 = hd.lat1; l->lon0 = hd.lon0; l->per = hd.per; l->scale = hd.scale;
  if (hd.kind == 'h') {                                     /* deltas from the left, then from above */
    short *d = malloc(c * 2);
    for (i = 0; i < c; i++) { unsigned v = r[i] | r[c + i] << 8; if (i % hd.w) v += (unsigned short)d[i - 1]; d[i] = (short)v; }
    for (i = hd.w; i < c; i++) d[i] = (short)((unsigned short)d[i] + (unsigned short)d[i - hd.w]);
    free(r); l->mip[0] = d;
  } else l->mip[0] = r;
  nlayers++;
  return 1;
}

/* how far inside a grid a place is: 0 outside, 1 well inside, between across the outer dozen samples */
static inline double inside(const Layer *l, double la, double lo, double *fx, double *fy)
{
  double x = (lo - l->lon0) * l->per, y = (l->lat1 - la) * l->per, e;
  *fx = x; *fy = y;
  if (l->per * 360 <= l->w + .5) return 1;                  /* goes all the way round */
  e = fmin(fmin(x, l->w - x), fmin(y, l->h - y));
  return e <= 0 ? 0 : e >= 12 ? 1 : e / 12;
}
static inline int mip_of(const Layer *l, double res)
{
  double t = res * l->per / 111000; int m = 0;
  while (t >= 2 && m < l->nmip - 1) { t *= .5; m++; }
  return m;
}
/* the four samples round (x, y) at mip m, and the weights */
static inline void corners(const Layer *l, int m, double x, double y, size_t i[4], double *tx, double *ty)
{
  int w = l->mw[m], h = l->mh[m], x0, y0, x1, y1; double k = 1. / (1 << m);
  x = x * k - .5; y = y * k - .5;
  x0 = (int)floor(x); y0 = (int)floor(y); *tx = x - x0; *ty = y - y0; x1 = x0 + 1; y1 = y0 + 1;
  if (l->per * 360 <= l->w + .5) { x0 = (x0 % w + w) % w; x1 = (x1 % w + w) % w; }
  else { x0 = x0 < 0 ? 0 : x0 >= w ? w - 1 : x0; x1 = x1 < 0 ? 0 : x1 >= w ? w - 1 : x1; }
  y0 = y0 < 0 ? 0 : y0 >= h ? h - 1 : y0; y1 = y1 < 0 ? 0 : y1 >= h ? h - 1 : y1;
  i[0] = (size_t)y0 * w + x0; i[1] = (size_t)y0 * w + x1; i[2] = (size_t)y1 * w + x0; i[3] = (size_t)y1 * w + x1;
}
static inline double lerp4(double a, double b, double c, double d, double tx, double ty)
{
  double p = a + (b - a) * tx, q = c + (d - c) * tx;
  return p + (q - p) * ty;
}

/* which grids reach into each square degree, finest first, so that a place looks at no others */
static struct { int at, n; } over[3][180][360]; static short *overs;
static inline int kind_no(int kind) { return kind == 'h' ? 0 : kind == 'w' ? 1 : 2; }
static inline int row_of(double la) { int y = (int)floor(la) + 90; return y < 0 ? 0 : y > 179 ? 179 : y; }
static inline int col_of(double lo) { int x = (int)floor(lo) + 180; if (x >= 0 && x < 360) return x; x %= 360; return x < 0 ? x + 360 : x; }

static void index_layers(void)
{
  int t, x, y, k, n = 0, cap = 1 << 18;
  overs = malloc(cap * sizeof *overs);
  for (t = 0; t < 3; t++) for (y = 0; y < 180; y++) for (x = 0; x < 360; x++) {
    over[t][y][x].at = n;
    if (n + nlayers > cap) overs = realloc(overs, (cap *= 2) * sizeof *overs);
    for (k = nlayers - 1; k >= 0; k--) {
      const Layer *l = &layers[k]; double w = l->w / l->per, h = l->h / l->per, dx = x - 180 - l->lon0;
      if (kind_no(l->kind) != t || y - 90 > l->lat1 || y - 89 < l->lat1 - h) continue;
      if (l->per * 360 <= l->w + .5 || (dx <= w && dx + 1 >= 0) || (dx + 360 <= w)) overs[n++] = k;
    }
    over[t][y][x].n = n - over[t][y][x].at;
  }
}

static double sample(int kind, double la, double lo, double res)
{
  double have = 0, sum = 0; int k, t = kind_no(kind), r = row_of(la), c = col_of(lo), n; const short *o;
  if (!overs) return 0;
  o = overs + over[t][r][c].at; n = over[t][r][c].n;
  for (k = 0; k < n && have < 1; k++) {                     /* finest first */
    const Layer *l = &layers[o[k]]; double x, y, w, tx, ty, v; size_t i[4]; int m;
    if ((w = inside(l, la, lo, &x, &y)) <= 0) continue;
    m = mip_of(l, res); corners(l, m, x, y, i, &tx, &ty);
    if (kind == 'h') { const short *d = l->mip[m]; v = l->scale * lerp4(d[i[0]], d[i[1]], d[i[2]], d[i[3]], tx, ty); }
    else { const unsigned char *d = l->mip[m]; v = lerp4(d[i[0]], d[i[1]], d[i[2]], d[i[3]], tx, ty) / 255; }
    w *= 1 - have; sum += v * w; have += w;
  }
  return have > 0 ? sum / have : 0;
}
double ground(double la, double lo, double res) { return sample('h', la, lo, res); }
double water_at(double la, double lo, double res) { return sample('w', la, lo, res); }

int cover_at(double la, double lo, double res)
{
  int k, m, x, y, r = row_of(la), c = col_of(lo), n; const short *o;
  if (!overs) return C_NONE;
  o = overs + over[2][r][c].at; n = over[2][r][c].n;
  for (k = 0; k < n; k++) {
    const Layer *l = &layers[o[k]]; double fx, fy;
    if (inside(l, la, lo, &fx, &fy) < .5) continue;
    m = mip_of(l, res);
    if (!m) {                                                /* nearer than the data: fray the squares' edges */
      double a = fx * 2.7, b = fy * 2.7; fx += (noise2(a, b) - .5) * .9 + (noise2(a * 3.1, b * 3.1) - .5) * .45; fy += (noise2(a + 91, b + 7) - .5) * .9 + (noise2(a * 3.1 + 17, b * 3.1) - .5) * .45;
    }
    x = (int)floor(fx) >> m; y = (int)floor(fy) >> m;
    if (l->per * 360 <= l->w + .5) x = (x % l->mw[m] + l->mw[m]) % l->mw[m];
    x = x < 0 ? 0 : x >= l->mw[m] ? l->mw[m] - 1 : x; y = y < 0 ? 0 : y >= l->mh[m] ? l->mh[m] - 1 : y;
    return ((unsigned char *)l->mip[m])[(size_t)y * l->mw[m] + x];
  }
  return C_NONE;
}

/* ---- roads, rivers, borders ---- */
static void load_lines(const char *path)
{
  char m[4]; size_t n, k; unsigned char *r = unpack(path, m, 4, &n), *p, *e; uint32_t hd[4]; int i, j; char *s; double *pt;
  if (!r) return;
  if (memcmp(m, "PWV1", 4) || n < 16) { free(r); return; }
  memcpy(hd, r, 16); p = r + 16; e = r + n;                 /* names, lines, points, bytes of names */
  if (hd[3] > n - 16) { free(r); return; }
  line_names = malloc(hd[0] * sizeof *line_names); s = malloc(hd[3] + 1); memcpy(s, p, hd[3]); s[hd[3]] = 0; p += hd[3];
  for (i = 0, k = 0; i < (int)hd[0]; i++) { line_names[i] = k < hd[3] ? s + k : ""; k += strlen(line_names[i]) + 1; }
  lines = calloc(hd[1], sizeof *lines); pt = malloc((size_t)hd[2] * 2 * sizeof *pt);
  for (i = 0; i < (int)hd[1] && p + 8 <= e; i++) {
    unsigned short a[2]; uint32_t c; int64_t x = 0, y = 0; Line *l = &lines[i]; int32_t d[2];
    memcpy(a, p, 4); memcpy(&c, p + 4, 4); p += 8;
    if (c > (size_t)(e - p) / 8 || a[1] >= hd[0]) break;
    l->cls = a[0] & 255; l->lanes = a[0] >> 8 & 15; l->ramp = a[0] >> 12 & 1; l->name = a[1]; l->n = c; l->pt = pt; l->la0 = l->lo0 = 1e9; l->la1 = l->lo1 = -1e9;
    for (j = 0; j < (int)c; j++, p += 8, pt += 2) {
      memcpy(d, p, 8); x += d[0]; y += d[1]; pt[0] = y * 1e-6; pt[1] = x * 1e-6;
      l->la0 = fmin(l->la0, pt[0]); l->la1 = fmax(l->la1, pt[0]); l->lo0 = fmin(l->lo0, pt[1]); l->lo1 = fmax(l->lo1, pt[1]);
    }
    nlines++;
  }
  free(r);
}

/* ---- buildings ---- */
static double cross2(const float *p, int a, int b, int c) { return (double)(p[2*b] - p[2*a]) * (p[2*c+1] - p[2*a+1]) - (double)(p[2*b+1] - p[2*a+1]) * (p[2*c] - p[2*a]); }

/* cut the footprint into triangles: join each courtyard to the outside, then clip ears */
void block_triangulate(Block *b)
{
  int *v = malloc((b->n + 2 * b->nring + 4) * sizeof *v), n = b->ring[1], i, j, k, r, guard; const float *p = b->pt;
  for (i = 0; i < n; i++) v[i] = i;
  for (r = 1; r < b->nring; r++) {
    int s = b->ring[r], m = b->ring[r + 1] - s, hi = 0, bi = -1; double bd = 1e30;
    for (i = 1; i < m; i++) if (p[2*(s+i)] > p[2*(s+hi)]) hi = i;          /* its easternmost corner */
    for (i = 0; i < n; i++) {                                                /* nearest outside corner it can see */
      double dx = p[2*v[i]] - p[2*(s+hi)], dy = p[2*v[i]+1] - p[2*(s+hi)+1], d = dx * dx + dy * dy; int clear = 1;
      if (d >= bd) continue;
      for (j = 0; j < n && clear; j++) {
        int a = v[j], c = v[(j + 1) % n], h = s + hi;
        if (a == v[i] || c == v[i]) continue;
        if (cross2(p, h, v[i], a) * cross2(p, h, v[i], c) < 0 && cross2(p, a, c, h) * cross2(p, a, c, v[i]) < 0) clear = 0;
      }
      if (clear) { bd = d; bi = i; }
    }
    if (bi < 0) continue;
    memmove(v + bi + 1 + m + 2, v + bi + 1, (n - bi - 1) * sizeof *v);
    for (i = 0; i <= m; i++) v[bi + 1 + i] = s + (hi + i) % m;
    v[bi + 1 + m + 1] = v[bi]; n += m + 2;
  }
  b->tri = malloc(3 * (n > 2 ? n - 2 : 1) * sizeof *b->tri);
  for (i = 0, guard = 2 * n; n > 2 && guard > 0; ) {
    int a = v[(i + n - 1) % n], c = v[i % n], d = v[(i + 1) % n], ear = cross2(p, a, c, d) > 0;
    for (k = 0; k < n && ear; k++) {
      int q = v[k];
      if (q == a || q == c || q == d) continue;
      if (cross2(p, a, c, q) >= 0 && cross2(p, c, d, q) >= 0 && cross2(p, d, a, q) >= 0) ear = 0;
    }
    if (ear || guard == 1) {
      b->tri[3*b->ntri] = a; b->tri[3*b->ntri+1] = c; b->tri[3*b->ntri+2] = d; b->ntri++;
      i %= n; memmove(v + i, v + i + 1, (n - i - 1) * sizeof *v); n--; guard = 2 * n; if (i) i--;
    } else { i++; guard--; }
  }
  free(v);
}

static void load_blocks(const char *path)
{
  char m[4]; size_t n; unsigned char *r = unpack(path, m, 4, &n), *p, *e; uint32_t cnt; int i, j; double *ll = NULL; int cap = 0;
  if (!r) return;
  if (memcmp(m, "PWB1", 4) || n < 4) { free(r); return; }
  memcpy(&cnt, r, 4); p = r + 4; e = r + n; blocks = calloc(cnt + 1, sizeof *blocks);
  for (i = 0; i < (int)cnt && p + 8 <= e; ) {                /* an outline, then any holes in it */
    Block *b = &blocks[nblocks]; int first = 1;
    b->ring = calloc(1, sizeof *b->ring);
    while (i < (int)cnt && p + 8 <= e) {
      unsigned short c; unsigned char hole = p[2], nn = p[3]; float h; int64_t x = 0, y = 0;
      memcpy(&c, p, 2); memcpy(&h, p + 4, 4);
      if (!first && !hole) break;
      p += 8; i++;
      if (nn) { char *s = malloc(nn + 1); memcpy(s, p, nn); s[nn] = 0; b->name = s; p += nn; }
      if ((size_t)c * 8 > (size_t)(e - p)) { p = e; break; }
      if (first) b->h = h;
      if (b->n + c > cap) ll = realloc(ll, (cap = 2 * (b->n + c)) * 2 * sizeof *ll);
      for (j = 0; j < c; j++, p += 8) { int32_t d[2]; memcpy(d, p, 8); x += d[0]; y += d[1]; ll[2*(b->n+j)] = x * 1e-7; ll[2*(b->n+j)+1] = y * 1e-7; }
      b->n += c; b->nring++; b->ring = realloc(b->ring, (b->nring + 1) * sizeof *b->ring); b->ring[b->nring] = b->n; first = 0;
    }
    if (b->n < 3) continue;
    { double lo0 = 1e9, lo1 = -1e9, la0 = 1e9, la1 = -1e9, kx, ky;
      for (j = 0; j < b->ring[1]; j++) { lo0 = fmin(lo0, ll[2*j]); lo1 = fmax(lo1, ll[2*j]); la0 = fmin(la0, ll[2*j+1]); la1 = fmax(la1, ll[2*j+1]); }
      b->lon = (lo0 + lo1) / 2; b->lat = (la0 + la1) / 2; kx = m_per_lon(b->lat); ky = m_per_lat(b->lat);
      b->pt = malloc(b->n * 2 * sizeof *b->pt);
      for (j = 0; j < b->n; j++) { b->pt[2*j] = (ll[2*j] - b->lon) * kx; b->pt[2*j+1] = (ll[2*j+1] - b->lat) * ky; b->r = fmax(b->r, hypot(b->pt[2*j], b->pt[2*j+1])); }
    }
    block_triangulate(b); nblocks++;
  }
  free(ll); free(r);
}

/* a tree of boxes over the buildings, for shadows */
static int node_build(int *ord, int from, int n, int *top)
{
  int id = (*top)++, i, ax, mid; Node *q = &nodes[id]; V3 lo = v3(1e30, 1e30, 1e30), hi = v3(-1e30, -1e30, -1e30), d;
  for (i = from; i < from + n; i++) {
    Block *b = &blocks[ord[i]]; double r = hypot(b->r, b->h / 2) + 1; V3 c = vmad(b->at, b->f.u, b->h / 2);
    lo = v3(fmin(lo.x, c.x - r), fmin(lo.y, c.y - r), fmin(lo.z, c.z - r)); hi = v3(fmax(hi.x, c.x + r), fmax(hi.y, c.y + r), fmax(hi.z, c.z + r));
  }
  q->lo = lo; q->hi = hi;
  if (n <= 4) { q->kid = from; q->n = n; return id; }
  d = vsub(hi, lo); ax = d.x > d.y ? d.x > d.z ? 0 : 2 : d.y > d.z ? 1 : 2; mid = n / 2;
  { int l = from, h = from + n - 1, k = from + mid;          /* quickselect the median */
    while (l < h) {
      double pv = (&blocks[ord[(l + h) / 2]].at.x)[ax]; int a = l, b = h;
      while (a <= b) { while ((&blocks[ord[a]].at.x)[ax] < pv) a++; while ((&blocks[ord[b]].at.x)[ax] > pv) b--; if (a <= b) { int t = ord[a]; ord[a] = ord[b]; ord[b] = t; a++; b--; } }
      if (k <= b) h = b; else if (k >= a) l = a; else break;
    } }
  node_build(ord, from, mid, top); i = node_build(ord, from + mid, n - mid, top);   /* the left kid follows its parent */
  nodes[id].kid = i; nodes[id].n = 0;
  return id;
}

void blocks_settle(void)
{
  int i, j, top = 0;
  for (i = 0; i < nblocks; i++) {
    Block *b = &blocks[i]; double lo = 1e9, hi = -1e9, kx = m_per_lon(b->lat), ky = m_per_lat(b->lat);
    for (j = 0; j < b->ring[1]; j++) { double g = ground(b->lat + b->pt[2*j+1] / ky, b->lon + b->pt[2*j] / kx, 1); lo = fmin(lo, g); hi = fmax(hi, g); }
    b->base = lo - .3; b->h += (hi - lo) * .5 + .3;          /* down to its lowest corner */
    b->at = ecef(b->lat, b->lon, b->base); b->f = enu_at(b->lat, b->lon);
  }
  if (nblocks <= 0) return;
  nodes = malloc((2 * (size_t)nblocks + 2) * sizeof *nodes); block_order = malloc((size_t)nblocks * sizeof *block_order);
  for (i = 0; i < nblocks; i++) block_order[i] = i;
  node_build(block_order, 0, nblocks, &top);
}

static int by_fineness(const void *a, const void *b) { double x = ((const Layer *)a)->per, y = ((const Layer *)b)->per; return x < y ? -1 : x > y; }

int data_load(const char *dir)
{
  DIR *d = opendir(dir); struct dirent *e; char p[1024]; int i;
  if (!d) return 0;
  while ((e = readdir(d))) {
    const char *x = strrchr(e->d_name, '.');
    snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    if (!x) continue;
    if (!strcmp(x, ".pwl")) load_layer(p, e->d_name);
    else if (!strcmp(x, ".pwv") && !lines) load_lines(p);
    else if (!strcmp(x, ".pwb") && !blocks) load_blocks(p);
  }
  closedir(d);
  for (i = 0; i < nlayers; i++) mips(&layers[i]);
  qsort(layers, nlayers, sizeof *layers, by_fineness);
  index_layers();
  blocks_settle();
  return nlayers;
}
