/* data.c - load what tools/bake.py made: height, water and cover grids, roads and rivers, buildings, bridges. */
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
Slab *slabs; int nslabs; Bridge *bridges; int nbridges; Node *slab_nodes; int *slab_order;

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
    if (l->kind == 'h' || l->kind == 's') {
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
  if (n != c * (hd.kind == 'h' || hd.kind == 's' ? 2 : 1)) { free(r); fprintf(stderr, "pathwire: %s is cut short\n", path); return 0; }
  memset(l, 0, sizeof *l);
  snprintf(l->name, sizeof l->name, "%s", name); l->name[strcspn(l->name, ".")] = 0;
  l->kind = hd.kind; l->w = l->mw[0] = hd.w; l->h = l->mh[0] = hd.h; l->lat1 = hd.lat1; l->lon0 = hd.lon0; l->per = hd.per; l->scale = hd.scale;
  if (hd.kind == 'h' || hd.kind == 's') {                                     /* deltas from the left, then from above */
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
static struct { int at, n; } over[4][180][360]; static short *overs;
static inline int kind_no(int kind) { return kind == 'h' ? 0 : kind == 'w' ? 1 : kind == 'c' ? 2 : 3; }
static inline int row_of(double la) { int y = (int)floor(la) + 90; return y < 0 ? 0 : y > 179 ? 179 : y; }
static inline int col_of(double lo) { int x = (int)floor(lo) + 180; if (x >= 0 && x < 360) return x; x %= 360; return x < 0 ? x + 360 : x; }

static void index_layers(void)
{
  int t, x, y, k, n = 0, cap = 1 << 18;
  overs = malloc(cap * sizeof *overs);
  for (t = 0; t < 4; t++) for (y = 0; y < 180; y++) for (x = 0; x < 360; x++) {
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
/* metres out from the beach of an open sea, less than 0 up the sand; -40 where there is none near. As surf_d() in world.comp */
double shore_at(double la, double lo)
{
  double d = -40; int k, r = row_of(la), c = col_of(lo); if (!overs) return d;
  for (k = 0; k < over[3][r][c].n; k++) { const Layer *l = &layers[overs[over[3][r][c].at + k]]; const short *s = l->mip[0]; double x, y, tx, ty, w = inside(l, la, lo, &x, &y); size_t i[4]; if (w <= 0) continue; corners(l, 0, x, y, i, &tx, &ty); d = l->scale * lerp4(s[i[0]], s[i[1]], s[i[2]], s[i[3]], tx, ty); if (w > .99) break; }
  return d;
}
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

/* is what covers a place known to 3 m or finer? Then the woods there are where they really are */
int surveyed(double la, double lo)
{
  int k, r = row_of(la), c = col_of(lo); double x, y;
  if (overs) for (k = 0; k < over[2][r][c].n; k++) { const Layer *l = &layers[overs[over[2][r][c].at + k]]; if (inside(l, la, lo, &x, &y) >= .5) return l->per > 36000; }
  return 0;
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
    l->cls = a[0] & 255; l->lanes = a[0] >> 8 & 15; l->ramp = a[0] >> 12 & 1; l->up = a[0] >> 13 & 1; l->under = a[0] >> 14 & 1; if (l->cls && l->ramp) l->wide = l->lanes * .5f, l->lanes = 0, l->ramp = 2;      /* 2: nothing painted on it */
    l->name = a[1]; l->n = c; l->pt = pt; l->la0 = l->lo0 = 1e9; l->la1 = l->lo1 = -1e9;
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

/* a tree of boxes over balls, for shadows */
static const V3 *ball_at; static const float *ball_r;
static int node_build(Node *tree, int *ord, int from, int n, int *top)
{
  int id = (*top)++, i, ax, mid; Node *q = &tree[id]; V3 lo = v3(1e30, 1e30, 1e30), hi = v3(-1e30, -1e30, -1e30), d;
  for (i = from; i < from + n; i++) {
    double r = ball_r[ord[i]]; V3 c = ball_at[ord[i]];
    lo = v3(fmin(lo.x, c.x - r), fmin(lo.y, c.y - r), fmin(lo.z, c.z - r)); hi = v3(fmax(hi.x, c.x + r), fmax(hi.y, c.y + r), fmax(hi.z, c.z + r));
  }
  q->lo = lo; q->hi = hi;
  if (n <= 4) { q->kid = from; q->n = n; return id; }
  d = vsub(hi, lo); ax = d.x > d.y ? d.x > d.z ? 0 : 2 : d.y > d.z ? 1 : 2; mid = n / 2;
  { int l = from, h = from + n - 1, k = from + mid;          /* quickselect the median */
    while (l < h) {
      double pv = (&ball_at[ord[(l + h) / 2]].x)[ax]; int a = l, b = h;
      while (a <= b) { while ((&ball_at[ord[a]].x)[ax] < pv) a++; while ((&ball_at[ord[b]].x)[ax] > pv) b--; if (a <= b) { int t = ord[a]; ord[a] = ord[b]; ord[b] = t; a++; b--; } }
      if (k <= b) h = b; else if (k >= a) l = a; else break;
    } }
  node_build(tree, ord, from, mid, top); i = node_build(tree, ord, from + mid, n - mid, top);   /* the left kid follows its parent */
  tree[id].kid = i; tree[id].n = 0;
  return id;
}
static void tree_over(int n, const V3 *at, const float *r, Node **tree, int **ord)
{
  int i, top = 0; *tree = malloc((2 * (size_t)n + 2) * sizeof **tree); *ord = malloc((size_t)n * sizeof **ord); for (i = 0; i < n; i++) (*ord)[i] = i;
  ball_at = at; ball_r = r; node_build(*tree, *ord, 0, n, &top);
}

void blocks_settle(void)
{
  int i, j;
  for (i = 0; i < nblocks; i++) {
    Block *b = &blocks[i]; double lo = 1e9, hi = -1e9, kx = m_per_lon(b->lat), ky = m_per_lat(b->lat);
    for (j = 0; j < b->ring[1]; j++) { double g = ground(b->lat + b->pt[2*j+1] / ky, b->lon + b->pt[2*j] / kx, 1); lo = fmin(lo, g); hi = fmax(hi, g); }
    b->base = lo - .3; if (b->h > 0) b->h += (hi - lo) * .5 + .3;          /* down to its lowest corner. No height: not drawn */
    b->at = ecef(b->lat, b->lon, b->base); b->f = enu_at(b->lat, b->lon);
  }
  if (nblocks <= 0) return;
  { V3 *at = malloc(nblocks * sizeof *at); float *r = malloc(nblocks * sizeof *r);
    for (i = 0; i < nblocks; i++) { Block *b = &blocks[i]; at[i] = vmad(b->at, b->f.u, b->h / 2); r[i] = hypot(b->r, b->h / 2) + 1; }
    tree_over(nblocks, at, r, &nodes, &block_order); free(at); free(r); }
}

/* ---- bridges, and the banks up to them ---- */
#define DEEP 1.45                                             /* a deck with its girders, as in tools/decks.py */
static int capslab;
static Slab *slab_new(int kind, int skip)
{
  Slab *s; Bridge *p = &bridges[nbridges - 1]; if (nslabs == capslab) slabs = realloc(slabs, (capslab = capslab ? 2 * capslab : 65536) * sizeof *slabs);
  s = &slabs[nslabs++]; memset(s, 0, sizeof *s); s->kind = kind; s->skip = skip; s->lat = p->lat; s->lon = p->lon; s->msl = p->msl; s->of = nbridges - 1; p->n++; return s;
}
static void bridge_new(double la, double lo, double h)
{
  static int cap; Bridge *p; if (nbridges == cap) bridges = realloc(bridges, (cap = cap ? 2 * cap : 4096) * sizeof *bridges);
  p = &bridges[nbridges++]; p->first = nslabs; p->n = 0; p->lat = la; p->lon = lo; p->msl = h; p->at = ecef(la, lo, h); p->f = enu_at(la, lo);
}
/* from a place with an offset in metres east and north, and a height, to metres from the span's own place */
static void corner(float *c, double la, double lo, double x, double y, double h)
{
  const Bridge *p = &bridges[nbridges - 1]; V3 q = vsub(ecef(la + y / m_per_lat(la), lo + x / m_per_lon(la), h), p->at); c[0] = vdot(q, p->f.e); c[1] = vdot(q, p->f.n); c[2] = vdot(q, p->f.u);
}
static void slabs_done(void)
{
  int i, j, k; V3 *at = malloc(nslabs * sizeof *at); float *r = malloc(nslabs * sizeof *r);
  for (i = 0; i < nbridges; i++) {
    Bridge *p = &bridges[i]; V3 lo = v3(1e30, 1e30, 1e30), hi = v3(-1e30, -1e30, -1e30), m;
    for (j = p->first; j < p->first + p->n; j++) {
      Slab *s = &slabs[j]; double q = 0; m = v3(0, 0, 0); for (k = 0; k < 8; k++) m = vadd(m, v3(s->c[k][0] / 8, s->c[k][1] / 8, s->c[k][2] / 8));
      for (k = 0; k < 8; k++) q = fmax(q, vlen(vsub(v3(s->c[k][0], s->c[k][1], s->c[k][2]), m)));
      s->r = q; s->mid = vadd(p->at, vmad(vmad(vmul(p->f.e, m.x), p->f.n, m.y), p->f.u, m.z)); at[j] = s->mid; r[j] = q;
      lo = v3(fmin(lo.x, m.x - q), fmin(lo.y, m.y - q), fmin(lo.z, m.z - q)); hi = v3(fmax(hi.x, m.x + q), fmax(hi.y, m.y + q), fmax(hi.z, m.z + q));
    }
    m = vmul(vadd(lo, hi), .5); p->r = vlen(vsub(hi, m)); p->mid = vadd(p->at, vmad(vmad(vmul(p->f.e, m.x), p->f.n, m.y), p->f.u, m.z));
  }
  if (nslabs) tree_over(nslabs, at, r, &slab_nodes, &slab_order);
  free(at); free(r);
}

int slab_under(V3 at, V3 way, double *t)
{
  static const unsigned char T[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } }; int stack[64], sp = 0, k, i, hit = -1; V3 inv = v3(1 / way.x, 1 / way.y, 1 / way.z);
  if (nslabs) stack[sp++] = 0;
  while (sp) {
    const Node *q = &slab_nodes[stack[--sp]]; double t0 = 0, t1 = hit < 0 ? 1e30 : *t;
    for (k = 0; k < 3; k++) { double o = (&at.x)[k], v = (&inv.x)[k], a = ((&q->lo.x)[k] - o) * v, b = ((&q->hi.x)[k] - o) * v; t0 = fmax(t0, fmin(a, b)); t1 = fmin(t1, fmax(a, b)); }
    if (!(t0 <= t1)) continue;
    if (!q->n) { stack[sp++] = q->kid; stack[sp++] = (int)(q - slab_nodes) + 1; continue; }
    for (k = 0; k < q->n; k++) {
      int id = slab_order[q->kid + k]; const Slab *s = &slabs[id]; const Enu f = bridges[s->of].f; V3 o, d, c[4]; if (s->skip & 32) continue;
      o = vsub(at, bridges[s->of].at); o = v3(vdot(o, f.e), vdot(o, f.n), vdot(o, f.u)); d = v3(vdot(way, f.e), vdot(way, f.n), vdot(way, f.u));
      for (i = 0; i < 4; i++) c[i] = vsub(v3(s->c[i][0], s->c[i][1], s->c[i][2]), o);
      for (i = 0; i < 2; i++) {                                /* inside all three edges, seen along the ray */
        V3 a = c[T[i][0]], b = c[T[i][1]], e = c[T[i][2]], n = vcross(vsub(b, a), vsub(e, a)); double u = vdot(d, vcross(a, b)), v = vdot(d, vcross(b, e)), w = vdot(d, vcross(e, a)), g = vdot(d, n), z;
        if (((u < 0 || v < 0 || w < 0) && (u > 0 || v > 0 || w > 0)) || fabs(g) < 1e-12) continue;
        z = vdot(a, n) / g; if (z > 0 && (hit < 0 || z < *t)) { *t = z; hit = id; }
      }
    }
  }
  return hit;
}
int deck_top(double la, double lo, double *h, V3 *n)
{
  double t, g[3], k = .02, ky = m_per_lat(la), kx = m_per_lon(la); int i, s = -1; Enu f = enu_at(la, lo); V3 dn = vmul(f.u, -1);
  for (i = 0; i < 3; i++) {                                    /* there, and 2 cm east and north of there */
    int q = slab_under(ecef(la + (i == 2) * k / ky, lo + (i == 1) * k / kx, 9000), dn, &t); if (!i) { if (q < 0 || slabs[q].kind > S_BANK) return 0; s = q; } g[i] = q == s ? 9000 - t : g[0];
  }
  *h = g[0]; *n = vnorm(vmad(vmad(f.u, f.e, -(g[1] - g[0]) / k), f.n, -(g[2] - g[0]) / k)); return 1;
}

typedef struct { double la, lo, zl, zr, L[2], R[2], sl, sr, gl, gr; int fl; } Post;   /* a cross section: the two edges of the paving, how far the banks spread, and the ground there */
static void stretch(const Post *p, int n, int cls, int lanes, int ramp, double wl, double wr)
{
  int i, k, e; double run = 0, since = 1e9;
  for (i = 0; i + 1 < n; i++) {
    const Post *a = p + i, *b = a + 1; int bridge = a->fl & 1, was = i && since < 1e9 && (p[i - 1].fl & 1) == bridge, next = i + 2 < n && (b->fl & 1) == bridge; Slab *s; double kx = m_per_lon(a->la), ky = m_per_lat(a->la), len = hypot((b->lo - a->lo) * kx, (b->la - a->la) * ky), high[2];
    if (since > 1200) { bridge_new(a->la, a->lo, (a->zl + a->zr) / 2); since = 0; }
    s = slab_new(bridge ? S_DECK : S_BANK, (was ? 8 : 0) | (next ? 2 : 0) | (bridge ? 0 : 16)); s->cls = cls; s->lanes = lanes; s->ramp = ramp; s->left = wl; s->right = wr; s->s0 = fmod(run, 48.768);
    for (e = 0; e < 2; e++) {
      const Post *q = e ? b : a; float c[3]; double lx = q->L[0], ly = q->L[1], rx = q->R[0], ry = q->R[1], in = 1.1, zl = q->zl - DEEP, zr = q->zr - DEEP, kl = 1 - in / wl, kr = 1 - in / wr;      /* a deck is a trough: narrower under */
      if (!bridge) { zl = fmin(q->gl - .5, q->zl - .05); zr = fmin(q->gr - .5, q->zr - .05); kl = 1 + q->sl / wl; kr = 1 + q->sr / wr; }
      corner(s->c[e], q->la, q->lo, rx, ry, q->zr); corner(s->c[3 - e], q->la, q->lo, lx, ly, q->zl); corner(s->c[4 + e], q->la, q->lo, rx * kr, ry * kr, zr); corner(s->c[7 - e], q->la, q->lo, lx * kl, ly * kl, zl);
      corner(c, q->la, q->lo, 0, 0, (q->zl + q->zr) / 2); (e ? s->b : s->a)[0] = c[0]; (e ? s->b : s->a)[1] = c[1];
    }
    high[0] = fmin(a->zl - a->gl, b->zl - b->gl); high[1] = fmin(a->zr - a->gr, b->zr - b->gr);
    for (k = 0; k < 2; k++) {                                /* a railing down each side of a bridge, and along the top of a wall */
      double w = k ? wr : wl, f0 = 1, f1 = 1 + .38 / w, sp = k ? fmin(a->sr, b->sr) : fmin(a->sl, b->sl), top = cls == 9 ? .25 : .81; int no = a->fl >> (1 + k) & 1, wall = high[k] > 1.5 && sp < .9 * high[k];
      if (no || (!bridge && !wall)) continue;
      s = slab_new(S_RAIL, was && !(p[i - 1].fl >> (1 + k) & 1) && bridge ? 8 : 0); if (next && !(b->fl >> (1 + k) & 1) && bridge) s->skip |= 2;
      for (e = 0; e < 2; e++) {
        const Post *q = e ? b : a; const double *o = k ? q->R : q->L; double z = k ? q->zr : q->zl, in = k ? f0 : f1, out = k ? f1 : f0;      /* corners 0 1 on the right */
        corner(s->c[e], q->la, q->lo, o[0] * out, o[1] * out, z + top); corner(s->c[3 - e], q->la, q->lo, o[0] * in, o[1] * in, z + top);
        corner(s->c[4 + e], q->la, q->lo, o[0] * out, o[1] * out, z - .5); corner(s->c[7 - e], q->la, q->lo, o[0] * in, o[1] * in, z - .5);
      }
    }
    run += len; since += len;
  }
}

/* an upright box from z0 to z1, its middle at x, y from the place; u: along the road; half as long and wide */
static void post(double la, double lo, double x, double y, const double *u, double hl, double hw, double z0, double z1, int skip)
{
  static const int A[4] = { -1, 1, 1, -1 }, B[4] = { 1, 1, -1, -1 }; int k; Slab *s = slab_new(S_PIER, skip);
  for (k = 0; k < 8; k++) { int j = k & 3; corner(s->c[k], la, lo, x + u[0] * hl * A[j] + u[1] * hw * B[j], y + u[1] * hl * A[j] - u[0] * hw * B[j], k < 4 ? z1 : z0); }
}

static void load_decks(const char *path)
{
  char m[4]; size_t n, pts, need; unsigned char *r = unpack(path, m, 4, &n), *p; uint32_t hd[3], i, k, at = 0; Post *q; int32_t *d; int64_t s[4] = { 0, 0, 0, 0 };
  if (!r) return;
  if (memcmp(m, "PWD1", 4) || n < 12) { free(r); return; }
  memcpy(hd, r, 12); pts = hd[1]; need = 12 + (size_t)hd[0] * 16 + pts * 27 + (size_t)hd[2] * 20;      /* stretches, points, piers */
  if (n != need) { free(r); fprintf(stderr, "pathwire: %s is cut short\n", path); return; }
  q = calloc(pts + 1, sizeof *q); d = malloc((pts * 4 + 1) * sizeof *d); p = r + 12 + (size_t)hd[0] * 16; memcpy(d, p, pts * 16); p += pts * 16;
  for (i = 0; i < pts; i++) {
    int16_t o[4]; int j; for (j = 0; j < 4; j++) { s[j] += d[j * pts + i]; memcpy(&o[j], p + 2 * (j * pts + i), 2); }
    q[i].lo = s[0] * 1e-7; q[i].la = s[1] * 1e-7; q[i].zl = s[2] * .001; q[i].zr = s[3] * .001; q[i].L[0] = o[0] * .01; q[i].L[1] = o[1] * .01; q[i].R[0] = o[2] * .01; q[i].R[1] = o[3] * .01;
    q[i].fl = p[8 * pts + i]; q[i].sl = p[9 * pts + i] * .1; q[i].sr = p[10 * pts + i] * .1;
    { double kx = 1 / m_per_lon(q[i].la), ky = 1 / m_per_lat(q[i].la), a = 1 + q[i].sl / fmax(hypot(q[i].L[0], q[i].L[1]), .1), b = 1 + q[i].sr / fmax(hypot(q[i].R[0], q[i].R[1]), .1);
      q[i].gl = ground(q[i].la + q[i].L[1] * a * ky, q[i].lo + q[i].L[0] * a * kx, 5); q[i].gr = ground(q[i].la + q[i].R[1] * b * ky, q[i].lo + q[i].R[0] * b * kx, 5); }
  }
  p += pts * 11;
  for (i = 0; i < hd[0]; i++) {
    unsigned char *h = r + 12 + (size_t)i * 16; float w[2]; uint32_t c; memcpy(w, h + 4, 8); memcpy(&c, h + 12, 4);
    if (c > pts - at) break;
    stretch(q + at, c, h[0] > 9 ? 5 : h[0], h[2] == 2 ? 0 : h[1], h[2], fmax(w[0], 1), fmax(w[1], 1)); at += c;
  }
  for (i = 0; i < hd[2]; i++, p += 20) {
    int32_t c[2], t; int16_t o[4]; double la, lo, L, R, w, u[2], x, g, z, x0, y0; int cols; memcpy(c, p, 8); memcpy(o, p + 8, 8); memcpy(&t, p + 16, 4);
    lo = c[0] * 1e-7; la = c[1] * 1e-7; z = t * .001 + .1; g = ground(la, lo, 5); L = hypot(o[0], o[1]) * .01 - 1; R = hypot(o[2], o[3]) * .01 - 1; w = L + R; if (w < 1) continue;
    x = hypot(o[0] - o[2], o[1] - o[3]); u[0] = (o[1] - o[3]) / x; u[1] = -(o[0] - o[2]) / x;      /* the way the road runs */
    bridge_new(la, lo, z); x0 = -u[1] * (L - R) / 2; y0 = u[0] * (L - R) / 2; cols = w < 9 ? 1 : (int)(w / 7 + 1.5);
    post(la, lo, x0, y0, u, .75, w / 2, z - 1.3, z, 0);
    for (k = 0; k < (uint32_t)cols; k++) { double f = cols > 1 ? (k + .5) / cols * w - w / 2 : 0, hw = cols > 1 ? .55 : fmin(1.4, w * .2) + .2; if (z - g > 14) hw *= 1.4; post(la, lo, x0 - u[1] * f, y0 + u[0] * f, u, cols > 1 ? hw : .6, hw, g - 1.5, z - 1.2, 48); }
  }
  slabs_done(); free(q); free(d); free(r);
}

static int by_fineness(const void *a, const void *b) { double x = ((const Layer *)a)->per, y = ((const Layer *)b)->per; return x < y ? -1 : x > y; }

int data_load(const char *dir)
{
  DIR *d = opendir(dir); struct dirent *e; char p[1024], decks[1024] = ""; int i;
  if (!d) return 0;
  while ((e = readdir(d))) {
    const char *x = strrchr(e->d_name, '.');
    snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    if (!x) continue;
    if (!strcmp(x, ".pwl")) load_layer(p, e->d_name);
    else if (!strcmp(x, ".pwv") && !lines) load_lines(p);
    else if (!strcmp(x, ".pwb") && !blocks) load_blocks(p);
    else if (!strcmp(x, ".pwd") && !slabs) strcpy(decks, p);
  }
  closedir(d);
  for (i = 0; i < nlayers; i++) mips(&layers[i]);
  qsort(layers, nlayers, sizeof *layers, by_fineness);
  index_layers();
  blocks_settle();
  if (*decks) load_decks(decks);
  return nlayers;
}
