/* render.c - the picture, in software, on every core.
 *
 * 1. The ground is a quadtree of latitude/longitude patches, split until each
 *    is a couple of hundred pixels across, so there is as much of it as the
 *    screen can show at any zoom. Objects are meshed only as finely as they show.
 * 2. Triangles are scan converted in bands of rows into two buffers: nearness
 *    (1/z) and which triangle.
 * 3. Each pixel is then worked out once from what it hit: the exact place on
 *    the ground or on the object, its colour there, and a ray to the sun.
 * 4. While nothing moves, frames with the pixel grid and the sun shifted a
 *    little are averaged: that is the antialiasing and the soft edge of shadows
 *    (the sun is half a degree wide).
 */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "font.h"
#include "pw.h"

Cam cam; View view; double render_ms;  int render_tris, render_patches;

/* ------------------------------------------------------------------ threads */
#define MAXT 64
static int nthreads = 1; static pthread_t th[MAXT]; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t go = PTHREAD_COND_INITIALIZER, done = PTHREAD_COND_INITIALIZER;
static void (*job)(int i, int t); static int job_n, job_gen, job_left; static atomic_int job_i;

static void work(int t) { int i; while ((i = atomic_fetch_add(&job_i, 1)) < job_n) job(i, t); }
static void *worker(void *a)
{
  int t = (int)(intptr_t)a, gen = 0;
  for (;;) {
    pthread_mutex_lock(&mu); while (job_gen == gen) pthread_cond_wait(&go, &mu); gen = job_gen; pthread_mutex_unlock(&mu);
    work(t);
    pthread_mutex_lock(&mu); if (!--job_left) pthread_cond_signal(&done); pthread_mutex_unlock(&mu);
  }
  return NULL;
}
static double now(void);
static void parallel(int n, void (*f)(int, int))
{
  if (n <= 0) return;
  pthread_mutex_lock(&mu); job = f; job_n = n; atomic_store(&job_i, 0); job_left = nthreads - 1; job_gen++; pthread_cond_broadcast(&go); pthread_mutex_unlock(&mu);
  work(0);
  pthread_mutex_lock(&mu); while (job_left) pthread_cond_wait(&done, &mu); pthread_mutex_unlock(&mu);
}

/* ------------------------------------------------------------------ colour */
typedef struct { float r, g, b; } Col;
static float to_lin[256]; static unsigned char to_srgb[4097];
static inline Col col(uint32_t c) { Col o = { to_lin[c >> 16 & 255], to_lin[c >> 8 & 255], to_lin[c & 255] }; return o; }
static inline Col cmul(Col a, float k) { Col o = { a.r * k, a.g * k, a.b * k }; return o; }
static inline Col cmix(Col a, Col b, float t) { Col o = { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; return o; }
static Col cover_col[NCOVER];

void render_start(int threads)
{
  static const uint32_t C[NCOVER] = { 0x8d9a76, 0x44593a, 0x82885a, 0x889360, 0xb1a56f, 0x9a958c, 0xb9a98a, 0xf2f5f8, 0x8a8a66, 0x6f8560, 0x4a6b45, 0x9aa386 };
  int i; intptr_t t;
  for (i = 0; i < 256; i++) to_lin[i] = pow(i / 255., 2.2);
  for (i = 0; i <= 4096; i++) to_srgb[i] = lround(255 * pow(i / 4096., 1 / 2.2));
  for (i = 0; i < NCOVER; i++) cover_col[i] = col(C[i]);
  nthreads = threads < 1 ? 1 : threads > MAXT ? MAXT : threads;
  for (t = 1; t < nthreads; t++) pthread_create(&th[t], NULL, worker, (void *)t);
}

/* ------------------------------------------------------------------ noise, for detail finer than the data */
static inline float hash2(int64_t x, int64_t y)
{
  uint64_t h = (uint64_t)x * 0x9E3779B97F4A7C15ull ^ (uint64_t)y * 0xC2B2AE3D27D4EB4Full; h ^= h >> 29; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 32;
  return (h & 0xffffff) * (1.f / 16777216);
}
static inline float vnoise(double x, double y)
{
  double fx = floor(x), fy = floor(y); int64_t i = (int64_t)fx, j = (int64_t)fy; float u = x - fx, v = y - fy, a, b, c, d;
  u = u * u * (3 - 2 * u); v = v * v * (3 - 2 * v);
  a = hash2(i, j); b = hash2(i + 1, j); c = hash2(i, j + 1); d = hash2(i + 1, j + 1);
  a += (b - a) * u; c += (d - c) * u;
  return a + (c - a) * v;
}
float noise2(double x, double y) { return vnoise(x, y); }
/* three octaves just coarser than a pixel, so there is always something to see */
static float grit(double x, double y, double fp)
{
  int ex; double s, m = frexp(fp * 2.5, &ex); float f = 1 / m - 1, n = 0; s = ldexp(1, ex);    /* f 0..1: the finest fades in as the coarsest goes */
  n += (vnoise(x / s, y / s) - .5f) * f; s *= 2; n += vnoise(x / s, y / s) - .5f; s *= 2; n += vnoise(x / s, y / s) - .5f; s *= 2; n += (vnoise(x / s, y / s) - .5f) * (1 - f);
  return n * 1.15f;
}

/* ------------------------------------------------------------------ the view */
void view_set(int w, int h)
{
  View *v = &view; Geo g; Enu e; V3 H, off; double a, t = cam.tilt * RAD, la, lo; static int up;
  if (!up) { fix_init(&v->eye); fix_init(&v->focus); up = 1; }
  geo_init(&g); geo_set(&g, &cam.at); la = mpf_get_d(g.lat); lo = mpf_get_d(g.lon);
  a = ground(la, lo, .01); mpf_set_d(g.alt, a + cam.up); fix_of_geo(&v->focus, &g); geo_free(&g);
  e = v->enu = enu_at(la, lo);
  H = vadd(vmul(e.n, cos(cam.az * RAD)), vmul(e.e, sin(cam.az * RAD)));
  v->f = vadd(vmul(H, sin(t)), vmul(e.u, -cos(t))); v->r = vcross(H, e.u); v->u = vcross(v->r, v->f);
  off = cam.walk ? v3(0, 0, 0) : vmul(v->f, -cam.dist);
  fix_madd(&v->eye, &v->focus, off); v->eyed = fix_d(&v->eye);
  geodetic(v->eyed, &v->eyelat, &v->eyelon, &v->eyealt); v->ground = ground(v->eyelat, v->eyelon, .01);
  if (!cam.walk && v->eyealt < v->ground + cam.dist * .02) {            /* never under the ground: go up, keep looking at it */
    off = vmad(off, enu_at(v->eyelat, v->eyelon).u, v->ground + cam.dist * .02 - v->eyealt);
    fix_madd(&v->eye, &v->focus, off); v->eyed = fix_d(&v->eye); geodetic(v->eyed, &v->eyelat, &v->eyelon, &v->eyealt);
    v->f = vnorm(vmul(off, -1)); v->r = vnorm(vcross(v->f, e.u)); v->u = vcross(v->r, v->f);
  }
  v->w = w; v->h = h; v->fy = v->fx = h / 2. / tan(VAR(V_FOV) * RAD / 2); v->cx = w / 2.; v->cy = h / 2.;
  v->near = clampd(fmin(cam.walk ? 1 : cam.dist, fmax(v->eyealt - v->ground, 1e-4)) * .05, 1e-6, 1e5);
  if (sun_fixed) { double se = sin(sun_el * RAD), ce = cos(sun_el * RAD); v->sun = vadd(vmul(e.u, se), vadd(vmul(e.n, ce * cos(sun_az * RAD)), vmul(e.e, ce * sin(sun_az * RAD)))); }
  else v->sun = sun_dir(world_time);
  v->sunel = asin(clampd(vdot(v->sun, e.u), -1, 1)) / RAD; v->sunaz = atan2(vdot(v->sun, e.e), vdot(v->sun, e.n)) / RAD; if (v->sunaz < 0) v->sunaz += 360;
}

int project(V3 p, double *x, double *y)
{
  double z = vdot(p, view.f);
  if (z < view.near) return 0;
  *x = view.w / 2. + view.fx * vdot(p, view.r) / z; *y = view.h / 2. - view.fy * vdot(p, view.u) / z;
  return 1;
}

/* ------------------------------------------------------------------ triangles */
enum { T_GROUND, T_ENT, T_BLOCK };
typedef struct {
  float x[3], y[3]; int y0, y1; double wa, wb, wc;     /* 1/z = wa x + wb y + wc */
  double ua, ub, uc, va, vb, vc;                       /* ground: place in the patch over z, the same way */
  float n[3]; int kind, ref; short part, face;
} Tri;
#define BAND 32
#define MAXBAND 256
typedef struct { Tri *t; int n, cap; int *bin[MAXBAND], nbin[MAXBAND], cbin[MAXBAND]; char pad[64]; } Bag;
static Bag bag[MAXT];
static float *zb; static uint32_t *ib; static float *acc; static int bw, bh, bcap; static int samples;
#define BIAS (1 + 1.2 / view.fy)                        /* objects win over ground a pixel's width behind them */

typedef struct { double x, y, z, u, v; } Vtx;           /* right, up, forward of the eye */

static void tri_out(Bag *b, const Vtx *a, const Vtx *c, const Vtx *d, int twosided, double bias, const Tri *like)
{
  const Vtx *v[3] = { a, c, d }; double X[3], Y[3], W[3], A, lo, hi, l, r; Tri *t; int i, k, y0, y1;
  for (i = 0; i < 3; i++) { W[i] = 1 / v[i]->z; X[i] = view.cx + view.fx * v[i]->x * W[i]; Y[i] = view.cy - view.fy * v[i]->y * W[i]; }
  A = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
  if (A >= 0 ? !twosided || A < 1e-9 : A > -1e-9) return;          /* y runs down: facing us is negative */
  lo = fmin(Y[0], fmin(Y[1], Y[2])); hi = fmax(Y[0], fmax(Y[1], Y[2])); l = fmin(X[0], fmin(X[1], X[2])); r = fmax(X[0], fmax(X[1], X[2]));
  if (hi < 0 || lo > view.h || r < 0 || l > view.w) return;
  y0 = lo < 0 ? 0 : (int)ceil(lo - .5); y1 = hi > view.h ? view.h - 1 : (int)ceil(hi - .5) - 1;
  if (y0 > y1 || ceil(l - .5) > r - .5 + 1) return;
  if (b->n == b->cap) b->t = realloc(b->t, (b->cap = b->cap ? 2 * b->cap : 4096) * sizeof *b->t);
  t = &b->t[b->n]; *t = *like; t->y0 = y0; t->y1 = y1;
  for (i = 0; i < 3; i++) { t->x[i] = clampd(X[i], -1e7, 1e7); t->y[i] = clampd(Y[i], -1e7, 1e7); }
#define PLANE(p0, p1, p2, a_, b_, c_) (a_ = (((p1) - (p0)) * (Y[2] - Y[0]) - ((p2) - (p0)) * (Y[1] - Y[0])) / A, b_ = (((p2) - (p0)) * (X[1] - X[0]) - ((p1) - (p0)) * (X[2] - X[0])) / A, c_ = (p0) - a_ * X[0] - b_ * Y[0])
  if (like->kind == T_GROUND) {
    PLANE(v[0]->u * W[0], v[1]->u * W[1], v[2]->u * W[2], t->ua, t->ub, t->uc);
    PLANE(v[0]->v * W[0], v[1]->v * W[1], v[2]->v * W[2], t->va, t->vb, t->vc);
  }
  PLANE(W[0] * bias, W[1] * bias, W[2] * bias, t->wa, t->wb, t->wc);
  for (k = y0 / BAND; k <= y1 / BAND; k++) {
    if (b->nbin[k] == b->cbin[k]) b->bin[k] = realloc(b->bin[k], (b->cbin[k] = b->cbin[k] ? 2 * b->cbin[k] : 512) * sizeof(int));
    b->bin[k][b->nbin[k]++] = b->n;
  }
  b->n++;
}

/* cut at the near plane, then out */
static void tri_in(Bag *b, const Vtx *p, const Vtx *q, const Vtx *r, int twosided, double bias, const Tri *like)
{
  const Vtx *v[3] = { p, q, r }; Vtx o[4]; int i, n = 0; double nr = view.near;
  if (p->z >= nr && q->z >= nr && r->z >= nr) { tri_out(b, p, q, r, twosided, bias, like); return; }
  if (p->z < nr && q->z < nr && r->z < nr) return;
  for (i = 0; i < 3; i++) {
    const Vtx *a = v[i], *c = v[(i + 1) % 3];
    if (a->z >= nr) o[n++] = *a;
    if ((a->z >= nr) != (c->z >= nr)) { double t = (nr - a->z) / (c->z - a->z); o[n].x = a->x + (c->x - a->x) * t; o[n].y = a->y + (c->y - a->y) * t; o[n].z = nr; o[n].u = a->u + (c->u - a->u) * t; o[n++].v = a->v + (c->v - a->v) * t; }
  }
  tri_out(b, &o[0], &o[1], &o[2], twosided, bias, like);
  if (n == 4) tri_out(b, &o[0], &o[2], &o[3], twosided, bias, like);
}

static inline Vtx vtx(V3 p) { Vtx v = { vdot(p, view.r), vdot(p, view.u), vdot(p, view.f), 0, 0 }; return v; }

static void raster_band(int k, int tid)
{
  int b, i, y, e, ya = k * BAND, yb = ya + BAND < bh ? ya + BAND : bh; (void)tid;
  memset(zb + (size_t)ya * bw, 0, (size_t)(yb - ya) * bw * sizeof *zb); memset(ib + (size_t)ya * bw, 255, (size_t)(yb - ya) * bw * sizeof *ib);
  for (b = 0; b < nthreads; b++) for (i = 0; i < bag[b].nbin[k]; i++) {
    int id = bag[b].bin[k][i]; const Tri *t = &bag[b].t[id]; int y0 = t->y0 > ya ? t->y0 : ya, y1 = t->y1 < yb - 1 ? t->y1 : yb - 1;
    uint32_t tag = (uint32_t)b << 26 | id; int cw = (double)(t->x[1] - t->x[0]) * (t->y[2] - t->y[0]) - (double)(t->x[2] - t->x[0]) * (t->y[1] - t->y[0]) > 0;
    for (y = y0; y <= y1; y++) {
      double py = y + .5, l = 0, r = bw - 1; int x0, x1, x; float *z = zb + (size_t)y * bw, w0, dw; uint32_t *d = ib + (size_t)y * bw;
      for (e = 0; e < 3; e++) {
        int a = e, c = (e + 1) % 3, left = (t->y[c] < t->y[a]) == cw; double xb;       /* going up the screen: the inside is to the right */
        if (t->y[a] == t->y[c]) continue;
        if (t->y[a] > t->y[c]) { int s = a; a = c; c = s; }                             /* the same sum for both triangles on an edge */
        xb = ceil(t->x[a] + ((double)t->x[c] - t->x[a]) * (py - t->y[a]) / ((double)t->y[c] - t->y[a]) - .5);
        if (left) { if (xb > l) l = xb; } else if (xb - 1 < r) r = xb - 1;
      }
      if (l > r) continue;
      x0 = (int)l; x1 = (int)r; w0 = t->wa * (x0 + .5) + t->wb * py + t->wc; dw = t->wa;
      for (x = 0; x <= x1 - x0; x++) { float w = w0 + dw * x; int in = w > z[x0 + x]; z[x0 + x] = in ? w : z[x0 + x]; d[x0 + x] = in ? tag : d[x0 + x]; }
    }
  }
}

/* ------------------------------------------------------------------ the ground */
#define N 16
#define CELLS 20
typedef struct { float x0, y0, x1, y1, s0, len, left, right; short cls; signed char lanes, ramp; } Seg;   /* metres from the patch's middle; how far the road goes each side of the line */
typedef struct {
  int lev, ix, iy, built, used; double lat0, lon0, dla, dlo, mx, my;       /* south west corner, size, metres across */
  V3 mid; float p[(N + 1) * (N + 1)][3]; float skirt, rmax;
  Seg *seg; int nseg, *cell, cellat[CELLS * CELLS + 1];                     /* lines crossing each of CELLS x CELLS squares */
  int ns, wet, litgen; V3 up[4]; float *slope; unsigned char *lit;          /* slope: (ns+1)^2 of east, north, height; wet 0 no, 1 all, 2 some; lit: LN+1 squared, sun over the hills */
} Patch;
#define LN 32
static int sungen;                                                           /* goes up when the sun has moved or the hills have */
#define NHASH 8192
#define MAXPATCH 6000
static Patch *hash[NHASH]; static int npatch, frame;
static Patch *show[MAXPATCH], *todo[MAXPATCH]; static int nshow, ntodo;
/*                                   motorway trunk primary secondary tertiary street river state county rail */
static const float LINE_HW[10] =   { 6.5f, 5.5f, 5.f, 4.2f, 3.6f, 3.2f, 12.f, 0, 0, 1.5f };     /* half as wide as it is, m */
static const float LINE_PX[10] =   { 1.1f, .95f, .75f, .6f, .5f, .45f, .55f, .6f, .45f, .4f };   /* never thinner than this, pixels */
static const float LINE_FAR[10] =  { 1500, 300, 70, 40, 14, 9, 900, 6000, 500, 20 };              /* gone once a pixel is this many m */

#define LANE 3.6576f                                                         /* 12 ft; on a ramp 16 ft */
static void line_sides(const Line *l, float *left, float *right)             /* the lanes, then what is paved beside them: 4 ft on the left, or 10 from three lanes up, and 10 on the right */
{
  float h = l->lanes * (l->ramp && l->lanes == 1 ? 4.8768f : LANE) / 2;
  if (!l->lanes) *left = *right = LINE_HW[l->cls]; else { *left = h + (l->lanes > 2 ? 3.048f : 1.2192f); *right = h + (l->ramp ? 2.4384f : 3.048f); }
}

static void patch_lines(Patch *p)
{
  double la1 = p->lat0 + p->dla, lo1 = p->lon0 + p->dlo, px = p->my / 320, mg = p->my / 40, fine = p->my / 400, clat = p->lat0 + p->dla / 2, clon = p->lon0 + p->dlo / 2, kx = m_per_lon(clat), ky = m_per_lat(clat);
  int i, j, c, cap = 0, pass, cnt[CELLS * CELLS + 1], k; if (p->dla > 12) return;
  for (i = 0; i < nlines; i++) {
    const Line *l = &lines[i]; float hl, hr; line_sides(l, &hl, &hr); double s = 0, m = mg + 2 * fmaxf(hl, hr), mla = m / ky, mlo = m / kx;
    if (px > LINE_FAR[l->cls] * 1.5 || l->la1 < p->lat0 - mla || l->la0 > la1 + mla || l->lo1 < p->lon0 - mlo || l->lo0 > lo1 + mlo) continue;
    for (j = 0; j + 1 < l->n; j = k) {                                       /* k: the next point far enough off to show */
      for (k = j + 1; k + 1 < l->n && fabs(l->pt[2 * k] - l->pt[2 * j]) * ky < fine && fabs(l->pt[2 * k + 1] - l->pt[2 * j + 1]) * kx < fine; k++) ;
      const double *a = l->pt + 2 * j, *b = l->pt + 2 * k; double x0 = (a[1] - clon) * kx, y0 = (a[0] - clat) * ky, x1 = (b[1] - clon) * kx, y1 = (b[0] - clat) * ky, len = hypot(x1 - x0, y1 - y0); Seg *g;
      if (fmax(x0, x1) > -p->mx / 2 - m && fmin(x0, x1) < p->mx / 2 + m && fmax(y0, y1) > -p->my / 2 - m && fmin(y0, y1) < p->my / 2 + m && len > 0) {
        if (p->nseg == cap) p->seg = realloc(p->seg, (cap = cap ? 2 * cap : 64) * sizeof *p->seg);
        g = &p->seg[p->nseg++]; g->x0 = x0; g->y0 = y0; g->x1 = x1; g->y1 = y1; g->len = len; g->cls = l->cls; g->lanes = l->lanes; g->ramp = l->ramp; g->left = hl; g->right = hr; g->s0 = fmod(s, 12.192);
      }
      s += len;
    }
  }
  if (!p->nseg) return;
  memset(p->cellat, 0, sizeof p->cellat);
  for (pass = 0; pass < 2; pass++) {                                        /* count, then fill */
    for (i = 0; i < p->nseg; i++) {
      Seg *g = &p->seg[i]; double m = fmax(fmaxf(g->left, g->right) + .5, mg), cw = p->mx / CELLS, ch = p->my / CELLS, hx = cw / 2 + m, hy = ch / 2 + m, dx = g->x1 - g->x0, dy = g->y1 - g->y0; int cx, cy;
      int ax = clampd(floor((fmin(g->x0, g->x1) - m + p->mx / 2) / cw), 0, CELLS - 1), bx = clampd(floor((fmax(g->x0, g->x1) + m + p->mx / 2) / cw), 0, CELLS - 1);
      int ay = clampd(floor((fmin(g->y0, g->y1) - m + p->my / 2) / ch), 0, CELLS - 1), by = clampd(floor((fmax(g->y0, g->y1) + m + p->my / 2) / ch), 0, CELLS - 1);
      for (cy = ay; cy <= by; cy++) for (cx = ax; cx <= bx; cx++) {
        double x = (cx + .5) * cw - p->mx / 2 - g->x0, y = (cy + .5) * ch - p->my / 2 - g->y0;
        if (fabs(x * dy - y * dx) > hx * fabs(dy) + hy * fabs(dx)) continue;
        c = cy * CELLS + cx; if (pass) p->cell[cnt[c]++] = i; else p->cellat[c + 1]++;
      }
    }
    if (!pass) { for (c = 0; c < CELLS * CELLS; c++) p->cellat[c + 1] += p->cellat[c]; memcpy(cnt, p->cellat, sizeof cnt); p->cell = malloc((p->cellat[CELLS * CELLS] + 1) * sizeof *p->cell); }
  }
}

static void patch_build(int k, int t)
{
  Patch *p = todo[k]; int i, j; double res = p->my / N, hlo = 1e9, hhi = -1e9; (void)t;
  for (j = 0; j <= N; j++) for (i = 0; i <= N; i++) {
    double la = p->lat0 + p->dla * j / N, lo = p->lon0 + p->dlo * i / N, h = ground(la, lo, res); V3 q = vsub(ecef(la, lo, h), p->mid); float *f = p->p[j * (N + 1) + i];
    f[0] = q.x; f[1] = q.y; f[2] = q.z; hlo = fmin(hlo, h); hhi = fmax(hhi, h); p->rmax = fmax(p->rmax, vlen(q) * 1.0001);
  }
  p->skirt = fmin((hhi - hlo) * .3 + p->my * .002, p->my * .2);
  patch_lines(p);
  {                                                                          /* which way it leans, finer than the mesh where the data is */
    int n = p->ns = p->my / N > 12 ? 64 : N, m = n + 3; double hs = p->my / n, *h = malloc(m * m * sizeof *h), wx, wn = 1, wm = 0; p->slope = malloc((n + 1) * (n + 1) * 3 * sizeof *p->slope);
    for (j = 0; j < m; j++) for (i = 0; i < m; i++) h[j * m + i] = ground(p->lat0 + p->dla * (j - 1) / n, p->lon0 + p->dlo * (i - 1) / n, hs);
    for (j = 0; j <= n; j++) for (i = 0; i <= n; i++) {
      const double *q = &h[(j + 1) * m + i + 1]; float *f = &p->slope[3 * (j * (n + 1) + i)]; double kx = m_per_lon(p->lat0 + p->dla * j / n) * p->dlo / n;
      f[0] = kx > 1e-9 ? (q[1] - q[-1]) / (2 * kx) : 0; f[1] = (q[m] - q[-m]) / (2 * hs); f[2] = q[0];
      wx = water_at(p->lat0 + p->dla * j / n, p->lon0 + p->dlo * i / n, hs * n / 240); wn = fmin(wn, wx); wm = fmax(wm, wx);
    }
    p->wet = wm <= .01 ? 0 : wn >= .99 ? 1 : 2; free(h);
    for (i = 0; i < 4; i++) p->up[i] = enu_at(p->lat0 + p->dla * (i >> 1), p->lon0 + p->dlo * (i & 1)).u;
  }
  p->built = 1;
}

static float hills(double la, double lo, double h, double fp, double el, double az);
static void patch_light(int k, int t)                                        /* where the hills let the sun through, for one patch */
{
  Patch *p = show[k]; int i, j; double fp = p->my / 240; (void)t;
  if (p->litgen == sungen || p->wet == 1 || fp < 3 || fp > 4000 || view.sunel <= 0) return;
  if (!p->lit) p->lit = malloc((LN + 1) * (LN + 1));
  for (j = 0; j <= LN; j++) for (i = 0; i <= LN; i++) { double la = p->lat0 + p->dla * j / LN, lo = p->lon0 + p->dlo * i / LN; p->lit[j * (LN + 1) + i] = 255 * clampd(hills(la, lo, ground(la, lo, fp), fp, view.sunel * RAD, view.sunaz * RAD), 0, 1); }
  p->litgen = sungen;
}

static Patch *patch_get(int lev, int ix, int iy)
{
  unsigned h = (lev * 73856093u ^ ix * 19349663u ^ iy * 83492791u) % NHASH; Patch *p;
  for (; h < 2 * NHASH; h++) {                                              /* open addressing; the table is kept half empty */
    p = hash[h % NHASH];
    if (!p) break;
    if (p->lev == lev && p->ix == ix && p->iy == iy) { p->used = frame; return p; }
  }
  if (npatch >= NHASH / 2) return NULL;
  p = calloc(1, sizeof *p); hash[h % NHASH] = p; npatch++;
  p->lev = lev; p->ix = ix; p->iy = iy; p->used = frame;
  p->dla = p->dlo = 45. / ldexp(1, lev); p->lat0 = -90 + iy * p->dla; p->lon0 = -180 + ix * p->dlo;
  p->my = m_per_lat(p->lat0 + p->dla / 2) * p->dla; p->mx = m_per_lon(p->lat0 + p->dla / 2) * p->dlo;
  p->mid = ecef(p->lat0 + p->dla / 2, p->lon0 + p->dlo / 2, ground(p->lat0 + p->dla / 2, p->lon0 + p->dlo / 2, p->my / N));
  return p;
}
static void patch_free(Patch *p) { free(p->seg); free(p->cell); free(p->slope); free(p->lit); free(p); }
void ground_changed(void) { int i; for (i = 0; i < NHASH; i++) if (hash[i]) { patch_free(hash[i]); hash[i] = NULL; } npatch = 0; }
static void patch_trim(void)                                                /* drop what has not been seen lately */
{
  static Patch *keep[NHASH]; int i, n = 0;
  if (npatch < NHASH / 3) return;
  for (i = 0; i < NHASH; i++) { if (hash[i]) { if (frame - hash[i]->used < 40) keep[n++] = hash[i]; else patch_free(hash[i]); } hash[i] = NULL; }
  npatch = n;
  for (i = 0; i < n; i++) { unsigned h = (keep[i]->lev * 73856093u ^ keep[i]->ix * 19349663u ^ keep[i]->iy * 83492791u) % NHASH; while (hash[h]) h = (h + 1) % NHASH; hash[h] = keep[i]; }
}

static double fr_l, fr_v;                                                    /* how far a unit sphere sticks out of each side of the view */
static int in_view(V3 c, double r)
{
  double x = vdot(c, view.r), y = vdot(c, view.u), z = vdot(c, view.f), tx = (view.w / 2. + 2) / view.fx, ty = (view.h / 2. + 2) / view.fy;
  return z > -r && fabs(x) - z * tx < r * fr_l && fabs(y) - z * ty < r * fr_v;
}

static void descend(int lev, int ix, int iy)
{
  double d = 45. / ldexp(1, lev), la = -90 + (iy + .5) * d, lo = -180 + (ix + .5) * d, my = 111320 * d, r, dist, T = 240; V3 c, eu; Patch *p; double R, D;
  c = vsub(ecef(la, lo, ground(la, lo, my / N)), view.eyed); r = my * .75 * (d > 20 ? 1.1 : 1);
  if (!in_view(c, r + fmin(9000, my * .5))) return;
  R = WGS_B - 500; D = vlen(view.eyed); eu = vadd(c, view.eyed);             /* over the horizon? */
  if (acos(clampd(vdot(eu, view.eyed) / (vlen(eu) * D), -1, 1)) > acos(clampd(R / D, 0, 1)) + .038 + r / R) return;
  dist = fmax(vlen(c) - r, fmax((view.eyealt - view.ground) * .9, 1e-5));
  if (lev < 1 || (lev < 33 && my * view.fy / dist > T)) { int k; for (k = 0; k < 4; k++) descend(lev + 1, 2 * ix + (k & 1), 2 * iy + (k >> 1)); return; }
  if (nshow >= MAXPATCH || !(p = patch_get(lev, ix, iy))) return;
  if (!p->built) todo[ntodo++] = p;
  show[nshow++] = p;
}

static void draw_patch(int k, int tid)
{
  Patch *p = show[k]; Bag *b = &bag[tid]; Vtx v[(N + 1) * (N + 1)], s[4 * N + 1]; V3 o = vsub(p->mid, view.eyed), up; Vtx vo = vtx(o), vu; int i, j, front = 0; Tri like; int rim[4 * N + 1];
  if (!in_view(o, p->rmax * 1.01 + p->skirt)) return;
  memset(&like, 0, sizeof like); like.kind = T_GROUND; like.ref = k;
  for (j = 0; j <= N; j++) for (i = 0; i <= N; i++) {
    int a = j * (N + 1) + i; float *f = p->p[a]; Vtx q = vtx(v3(f[0], f[1], f[2]));
    q.x += vo.x; q.y += vo.y; q.z += vo.z; q.u = (double)i / N; q.v = (double)j / N; v[a] = q; front |= q.z > view.near;
  }
  if (!front) return;
  for (j = 0; j < N; j++) for (i = 0; i < N; i++) {
    int a = j * (N + 1) + i;
    if ((i ^ j) & 1) { tri_in(b, &v[a], &v[a + 1], &v[a + N + 1], 0, 1, &like); tri_in(b, &v[a + 1], &v[a + N + 2], &v[a + N + 1], 0, 1, &like); }
    else { tri_in(b, &v[a], &v[a + 1], &v[a + N + 2], 0, 1, &like); tri_in(b, &v[a], &v[a + N + 2], &v[a + N + 1], 0, 1, &like); }
  }
  for (i = 0; i < N; i++) { rim[i] = i; rim[N + i] = i * (N + 1) + N; rim[2 * N + i] = N * (N + 1) + N - i; rim[3 * N + i] = (N - i) * (N + 1); } rim[4 * N] = 0;
  up = vmul(enu_at(p->lat0 + p->dla / 2, p->lon0 + p->dlo / 2).u, -p->skirt); vu = vtx(up);
  for (i = 0; i <= 4 * N; i++) { s[i] = v[rim[i]]; s[i].x += vu.x; s[i].y += vu.y; s[i].z += vu.z; }
  for (i = 0; i < 4 * N; i++) { tri_in(b, &v[rim[i]], &s[i], &v[rim[i + 1]], 1, 1, &like); tri_in(b, &v[rim[i + 1]], &s[i], &s[i + 1], 1, 1, &like); }
}

/* ------------------------------------------------------------------ objects into triangles */
typedef struct { V3 o, x, y, z; } Frame;                                     /* a part's axes, eye-relative, with its entity's stretch in them */
static Frame part_frame(const Ent *e, const Part *p)
{
  Frame f; V3 X = vmul(e->bx, e->sc[0]), Y = vmul(e->by, e->sc[1]), Z = vmul(e->bz, e->sc[2]);
#define TURN(v) vmad(vmad(vmul(X, (v).x), Y, (v).y), Z, (v).z)
  f.o = vadd(e->rel, TURN(v3(p->p[0], p->p[1], p->p[2]))); f.x = TURN(p->bx); f.y = TURN(p->by); f.z = TURN(p->bz);
  return f;
}
static inline V3 at(const Frame *f, double x, double y, double z) { return vmad(vmad(vmad(f->o, f->x, x), f->y, y), f->z, z); }

static void quad(Bag *b, V3 p, V3 q, V3 r, V3 s, Tri *like, int two)          /* counter-clockwise from outside */
{
  Vtx a = vtx(p), c = vtx(q), d = vtx(r), e = vtx(s); V3 n = vnorm(vcross(vsub(r, p), vsub(s, q)));
  like->n[0] = n.x; like->n[1] = n.y; like->n[2] = n.z;
  tri_in(b, &a, &c, &d, two, BIAS, like); tri_in(b, &a, &d, &e, two, BIAS, like);
}
static void tri3(Bag *b, V3 p, V3 q, V3 r, Tri *like)
{
  Vtx a = vtx(p), c = vtx(q), d = vtx(r); V3 n = vnorm(vcross(vsub(q, p), vsub(r, p)));
  like->n[0] = n.x; like->n[1] = n.y; like->n[2] = n.z; tri_in(b, &a, &c, &d, 0, BIAS, like);
}

/* faces: 0 -x, 1 +x, 2 -y, 3 +y, 4 bottom, 5 top, 6 round */
static void draw_ent(int i, int tid)
{
  Ent *e = &ents[i]; const Def *d = &defs[e->def]; Bag *b = &bag[tid]; Tri like; int k, j; double dist;
  if (e->hide || !d->npart) return;
  dist = fmax(vlen(vadd(e->rel, e->mid)) - e->r, view.near);
  if (e->r * view.fy / dist < .35 || !in_view(vadd(e->rel, e->mid), e->r)) return;
  memset(&like, 0, sizeof like); like.kind = T_ENT; like.ref = i;
  for (k = 0; k < d->npart; k++) {
    const Part *p = &d->part[k]; Frame f = part_frame(e, p); double x = p->s[0] / 2, y = p->s[1] / 2, h = p->s[2], px = view.fy / dist; int flip = e->sc[0] * e->sc[1] * e->sc[2] < 0; (void)flip;
    like.part = k;
    switch (p->kind) {
    case P_BOARD: { int c, r; const char *t; double w; board_fit(p, e, &w, &c, &r, &t); x = w / 2; } /* fall through */
    case P_BOX: case P_TAPER: {
      double tx = p->kind == P_TAPER ? p->t[0] / 2 : x, ty = p->kind == P_TAPER ? p->t[1] / 2 : y; V3 q[8];
      for (j = 0; j < 4; j++) { double sx = j == 1 || j == 2 ? 1 : -1, sy = j > 1 ? 1 : -1; q[j] = at(&f, sx * x, sy * y, 0); q[j + 4] = at(&f, sx * tx, sy * ty, h); }
      like.face = 2; quad(b, q[0], q[1], q[5], q[4], &like, 0); like.face = 1; quad(b, q[1], q[2], q[6], q[5], &like, 0);
      like.face = 3; quad(b, q[2], q[3], q[7], q[6], &like, 0); like.face = 0; quad(b, q[3], q[0], q[4], q[7], &like, 0);
      like.face = 4; quad(b, q[3], q[2], q[1], q[0], &like, 0); if (tx > 0 && ty > 0) { like.face = 5; quad(b, q[4], q[5], q[6], q[7], &like, 0); }
      break; }
    case P_CYL: {
      double r0 = p->s[0], r1 = p->t[0]; int n = clampd(sqrt(fmax(r0, r1) * e->sc[0] * px) * 4, 8, 128); V3 a0 = at(&f, r0, 0, 0), a1 = at(&f, r1, 0, h), c0 = f.o, c1 = at(&f, 0, 0, h);
      for (j = 1; j <= n; j++) {
        double c = cos(2 * PI * j / n), s = sin(2 * PI * j / n); V3 b0 = at(&f, r0 * c, r0 * s, 0), b1 = at(&f, r1 * c, r1 * s, h);
        like.face = 6; if (r1 <= 0) tri3(b, a0, b0, a1, &like); else quad(b, a0, b0, b1, a1, &like, 0);
        like.face = 4; tri3(b, c0, b0, a0, &like); if (r1 > 0) { like.face = 5; tri3(b, c1, a1, b1, &like); }
        a0 = b0; a1 = b1;
      }
      break; }
    case P_BALL: {
      int n = clampd(sqrt(p->s[0] * e->sc[0] * px) * 3, 6, 64), m = 2 * n, u, v; like.face = 6;
      for (v = 0; v < n; v++) for (u = 0; u < m; u++) {
        V3 q[4]; for (j = 0; j < 4; j++) { double t = PI * (v + (j > 1)) / n - PI / 2, g = 2 * PI * (u + (j == 1 || j == 2)) / m; q[j] = at(&f, p->s[0] * cos(t) * cos(g), p->s[1] * cos(t) * sin(g), p->s[2] * sin(t)); }
        if (v == 0) tri3(b, q[0], q[2], q[3], &like); else if (v == n - 1) tri3(b, q[0], q[1], q[2], &like); else quad(b, q[0], q[1], q[2], q[3], &like, 0);
      }
      break; }
    case P_LOFT:
      for (j = 0; j < p->n; j++) {
        int m = (j + 1) % p->n; const double *a = p->poly + 2 * j, *c = p->poly + 2 * m, *g = p->top + 2 * m, *q = p->top + 2 * j; V3 A = at(&f, a[0], a[1], 0), C = at(&f, c[0], c[1], 0), G = at(&f, g[0], g[1], h), Q = at(&f, q[0], q[1], h); like.face = 2;
        if (vlen(vcross(vsub(G, A), vsub(Q, C))) > 1e-12) quad(b, A, C, G, Q, &like, 0);
      }
      for (j = 0; j < p->ntri; j++) { const double *a = p->poly + 2 * p->tri[3*j], *c = p->poly + 2 * p->tri[3*j+1], *g = p->poly + 2 * p->tri[3*j+2]; like.face = 4; tri3(b, at(&f, g[0], g[1], 0), at(&f, c[0], c[1], 0), at(&f, a[0], a[1], 0), &like); }
      for (j = 0; j < p->ntop; j++) { const double *a = p->top + 2 * p->ttri[3*j], *c = p->top + 2 * p->ttri[3*j+1], *g = p->top + 2 * p->ttri[3*j+2]; like.face = 5; tri3(b, at(&f, a[0], a[1], h), at(&f, c[0], c[1], h), at(&f, g[0], g[1], h), &like); }
      break;
    case P_PRISM:
      for (j = 0; j < p->n; j++) { const double *a = p->poly + 2 * j, *c = p->poly + 2 * ((j + 1) % p->n); like.face = 2; quad(b, at(&f, a[0], a[1], 0), at(&f, c[0], c[1], 0), at(&f, c[0], c[1], h), at(&f, a[0], a[1], h), &like, 0); }
      for (j = 0; j < p->ntri; j++) {
        const double *a = p->poly + 2 * p->tri[3*j], *c = p->poly + 2 * p->tri[3*j+1], *g = p->poly + 2 * p->tri[3*j+2];
        like.face = 5; tri3(b, at(&f, a[0], a[1], h), at(&f, c[0], c[1], h), at(&f, g[0], g[1], h), &like); like.face = 4; tri3(b, at(&f, g[0], g[1], 0), at(&f, c[0], c[1], 0), at(&f, a[0], a[1], 0), &like);
      }
      break;
    }
  }
}

#define BLOCKJOB 256
static void draw_blocks(int job_, int tid)
{
  int i, r, j; Bag *b = &bag[tid]; Tri like; memset(&like, 0, sizeof like); like.kind = T_BLOCK;
  for (i = job_ * BLOCKJOB; i < (job_ + 1) * BLOCKJOB && i < nblocks; i++) {
    const Block *k = &blocks[i]; V3 o = vsub(k->at, view.eyed); double d = vlen(o), R = k->r + k->h; Frame f;
    if (k->hide || R * view.fy < d * .7 || !in_view(o, R)) continue;
    f.o = o; f.x = k->f.e; f.y = k->f.n; f.z = k->f.u; like.ref = i;
    for (r = 0; r < k->nring; r++) for (j = k->ring[r]; j < k->ring[r + 1]; j++) {
      const float *a = k->pt + 2 * j, *c = k->pt + 2 * (j + 1 < k->ring[r + 1] ? j + 1 : k->ring[r]); like.face = 2; like.part = j;
      quad(b, at(&f, a[0], a[1], 0), at(&f, c[0], c[1], 0), at(&f, c[0], c[1], k->h), at(&f, a[0], a[1], k->h), &like, 0);
    }
    like.face = 5;
    for (j = 0; j < k->ntri; j++) { const float *a = k->pt + 2 * k->tri[3*j], *c = k->pt + 2 * k->tri[3*j+1], *g = k->pt + 2 * k->tri[3*j+2]; tri3(b, at(&f, a[0], a[1], k->h), at(&f, c[0], c[1], k->h), at(&f, g[0], g[1], k->h), &like); }
  }
}

/* ------------------------------------------------------------------ shadows: is anything between here and the sun? */
#define MAXCAST 4096
static struct { float su[MAXCAST + 16], sv[MAXCAST + 16], st[MAXCAST + 16], r[MAXCAST + 16]; int part0[MAXCAST + 1]; } cast; static int ncaster; static V3 sun_u, sun_v;
typedef struct { V3 mid; double rad; const Part *p; const Ent *e; V3 o, x, y, z, d; } CastPart;   /* a ball round a part, its axes over their length squared, and the way to the sun in them */
typedef struct { V3 x, y, z, d; } CastEnt; static CastEnt cent[MAXCAST];      /* the same for a whole thing */
static CastPart *cpart; static float *pball[4]; static int ncpart, ccpart; static V3 sunj;           /* sunj: somewhere on the sun's face, this frame */

static int hit_poly2(const void *pt, int fl, const int *ring, int nring, double ax, double ay, double bx, double by)
{
  int r, j, in = 0;
#define PX(k) (fl ? ((const float *)pt)[2*(k)] : ((const double *)pt)[2*(k)])
#define PY(k) (fl ? ((const float *)pt)[2*(k)+1] : ((const double *)pt)[2*(k)+1])
  for (r = 0; r < nring; r++) for (j = ring[r]; j < ring[r + 1]; j++) {
    int k = j + 1 < ring[r + 1] ? j + 1 : ring[r]; double x0 = PX(j), y0 = PY(j), x1 = PX(k), y1 = PY(k), s0, s1, t0, t1;
    if ((y0 > ay) != (y1 > ay) && ax < (x1 - x0) * (ay - y0) / (y1 - y0) + x0) in ^= 1;
    s0 = (bx - ax) * (y0 - ay) - (by - ay) * (x0 - ax); s1 = (bx - ax) * (y1 - ay) - (by - ay) * (x1 - ax); if ((s0 > 0) == (s1 > 0)) continue;
    t0 = (x1 - x0) * (ay - y0) - (y1 - y0) * (ax - x0); t1 = (x1 - x0) * (by - y0) - (y1 - y0) * (bx - x0); if ((t0 > 0) != (t1 > 0)) return 1;
  }
  return in;
}

static inline int hit_tri(V3 a, V3 b, V3 c, V3 o, V3 d)
{
  V3 e = vsub(b, a), f = vsub(c, a), p = vcross(d, f), t = vsub(o, a), q; double k = vdot(e, p), u, v;
  if (k < 0) { k = -k; p = vmul(p, -1); d = vmul(d, -1); u = vdot(t, p); if (u < 0 || u > k) return 0; q = vcross(t, e); v = vdot(d, q); return v >= 0 && u + v <= k && vdot(f, q) < 0; }
  u = vdot(t, p); if (u < 0 || u > k || k == 0) return 0;
  q = vcross(t, e); v = vdot(d, q); return v >= 0 && u + v <= k && vdot(f, q) > 0;
}

static int hit_part(const Part *p, const Ent *e, V3 o, V3 d)                 /* o, d in the part's own axes; d not unit */
{
  double t0 = 0, t1 = 1e30, x = p->s[0] / 2, y = p->s[1] / 2, h = p->s[2]; int i;
#define SLAB(o_, d_, lo, hi) do { double a_, b_; if (fabs(d_) < 1e-300) { if (o_ < (lo) || o_ > (hi)) return 0; } else { a_ = ((lo) - o_) / d_; b_ = ((hi) - o_) / d_; if (a_ > b_) { double c_ = a_; a_ = b_; b_ = c_; } if (a_ > t0) t0 = a_; if (b_ < t1) t1 = b_; if (t0 > t1) return 0; } } while (0)
  switch (p->kind) {
  case P_BOARD: { int c, r; const char *t; double w; board_fit(p, e, &w, &c, &r, &t); x = w / 2; } /* fall through */
  case P_BOX: SLAB(o.z, d.z, 0, h); SLAB(o.x, d.x, -x, x); SLAB(o.y, d.y, -y, y); return t1 > t0;
  case P_TAPER: SLAB(o.z, d.z, 0, h);
    for (i = 0; i < 4; i++) {                                                /* |x| < x + z (tx - x) / h */
      double s = i & 1 ? 1 : -1, k = ((i & 2 ? p->t[1] / 2 - y : p->t[0] / 2 - x)) / h, w = i & 2 ? y : x, a = s * (i & 2 ? o.y : o.x) - w - k * o.z, b = s * (i & 2 ? d.y : d.x) - k * d.z;
      if (fabs(b) < 1e-300) { if (a > 0) return 0; } else if (b > 0) t1 = fmin(t1, -a / b); else t0 = fmax(t0, -a / b);
      if (t0 > t1) return 0;
    }
    return 1;
  case P_CYL: { double k = (p->t[0] - p->s[0]) / h, r = p->s[0] + k * o.z, a, b, c, q; SLAB(o.z, d.z, 0, h);
    a = d.x * d.x + d.y * d.y - k * k * d.z * d.z; b = o.x * d.x + o.y * d.y - r * k * d.z; c = o.x * o.x + o.y * o.y - r * r;
    if (fabs(a) < 1e-300) return c < 0;
    q = b * b - a * c; if (q < 0) return a < 0;
    q = sqrt(q); { double u = (-b - q) / a, v = (-b + q) / a; if (u > v) { double w = u; u = v; v = w; } if (a > 0) return fmax(u, t0) < fmin(v, t1); return t0 < u || t1 > v; } }
  case P_BALL: { double a, b, c; o.x /= p->s[0]; d.x /= p->s[0]; o.y /= p->s[1]; d.y /= p->s[1]; o.z /= h; d.z /= h; a = vdot(d, d); b = vdot(o, d); c = vdot(o, o) - 1; return (b < 0 || c < 0) && b * b > a * c; }
  case P_LOFT: SLAB(o.z, d.z, 0, h);
    for (i = 0; i < p->n; i++) {
      const double *a = p->poly + 2 * i, *c = p->poly + 2 * ((i + 1) % p->n), *e_ = p->top + 2 * i, *g = p->top + 2 * ((i + 1) % p->n); V3 A = v3(a[0], a[1], 0), C = v3(c[0], c[1], 0), G = v3(g[0], g[1], h), E = v3(e_[0], e_[1], h);
      if (hit_tri(A, C, G, o, d) || hit_tri(A, G, E, o, d)) return 1;
    }
    for (i = 0; i < p->ntri + p->ntop; i++) {
      int up = i >= p->ntri; const unsigned short *t = up ? p->ttri + 3 * (i - p->ntri) : p->tri + 3 * i; const double *q = up ? p->top : p->poly; double z = up ? h : 0;
      if (hit_tri(v3(q[2*t[0]], q[2*t[0]+1], z), v3(q[2*t[1]], q[2*t[1]+1], z), v3(q[2*t[2]], q[2*t[2]+1], z), o, d)) return 1;
    }
    return 0;
  case P_PRISM: { int ring[2] = { 0, p->n }; SLAB(o.z, d.z, 0, h); t1 = fmin(t1, 1e7); return hit_poly2(p->poly, 0, ring, 1, o.x + d.x * t0, o.y + d.y * t0, o.x + d.x * t1, o.y + d.y * t1); }
  }
  return 0;
}

static inline V3 into(const V3 *x, const V3 *y, const V3 *z, V3 p) { return v3(vdot(p, *x) / vdot(*x, *x), vdot(p, *y) / vdot(*y, *y), vdot(p, *z) / vdot(*z, *z)); }

static int hit_block(const Block *g, V3 o, V3 s, double fp)
{
  V3 w = vsub(o, g->at); double oz = vdot(w, g->f.u), dz = vdot(s, g->f.u), ta, tb, ox, oy, dx, dy, t;
  if (g->hide || g->r < fp * .4) return 0;
  if (fabs(dz) < 1e-9) dz = 1e-9;
  ta = -oz / dz; tb = (g->h - oz) / dz; if (ta > tb) { t = ta; ta = tb; tb = t; } if (ta < 0) ta = 0; if (tb <= ta) return 0;
  tb = tb < 1e6 ? tb : 1e6; ox = vdot(w, g->f.e); oy = vdot(w, g->f.n); dx = vdot(s, g->f.e); dy = vdot(s, g->f.n);
  if ((t = -(ox * dx + oy * dy) / (dx * dx + dy * dy + 1e-30)) < ta) t = ta; if (t > tb) t = tb;     /* does it come within its circle at all */
  if ((ox + dx * t) * (ox + dx * t) + (oy + dy * t) * (oy + dy * t) > g->r * g->r * 1.01) return 0;
  return hit_poly2(g->pt, 1, g->ring, g->nring, ox + dx * ta, oy + dy * ta, ox + dx * tb, oy + dy * tb);
}

/* could anything in this branch of the tree of buildings shade something of radius r at o */
static int reach(const Node *q, V3 o, V3 inv, double r)
{
  double a, b, t0 = 0, t1 = 1e30;
#define AX(m) a = (q->lo.m - r - o.m) * inv.m; b = (q->hi.m + r - o.m) * inv.m; if (a > b) { double c_ = a; a = b; b = c_; } if (a > t0) t0 = a; if (b < t1) t1 = b;
  AX(x) AX(y) AX(z)
#undef AX
  return t0 <= t1;
}
/* what could shade the next few dozen pixels, all within r of p, sorted out once for them all */
#define MAXNB 512
typedef struct { V3 p; double r; int last, nb, bid[MAXNB]; float bu[MAXNB], bv[MAXNB], du[MAXNB], dv[MAXNB], il[MAXNB], br[MAXNB];
  int ng, gid[MAXCAST], g0[MAXCAST + 1], n, id[MAXCAST]; float box[6][MAXCAST + 16]; } Near;   /* things, and for each the parts that matter with their boxes in its axes */
static Near near_[MAXT];
static void near_set(Near *q, V3 p, double r)
{
  float su = vdot(p, sun_u), sv = vdot(p, sun_v), st = vdot(p, view.sun), R = r; int c, k, n = 0;
  q->p = p; q->r = r; q->nb = 0; q->last = -1; q->ng = 0;
  if (nblocks && VAR(V_BLOCKS)) {                                            /* a building seen from the sun: an upright line with its radius round it */
    int stack[64], sp = 0; V3 o = vadd(view.eyed, p), inv = v3(1 / sunj.x, 1 / sunj.y, 1 / sunj.z); stack[sp++] = 0;
    while (sp) {
      const Node *t = &nodes[stack[--sp]]; if (!reach(t, o, inv, r)) continue;
      if (!t->n) { stack[sp++] = t->kid; stack[sp++] = (int)(t - nodes) + 1; continue; }
      for (k = 0; k < t->n && q->nb < MAXNB; k++) {
        int id = block_order[t->kid + k]; const Block *g = &blocks[id]; V3 w = vsub(g->at, view.eyed), h = vmul(g->f.u, g->h); int i = q->nb; float a, b, m, x, y;
        if (g->hide || vdot(vsub(w, p), view.sun) + g->r + g->h < -r) continue;
        q->bu[i] = vdot(w, sun_u); q->bv[i] = vdot(w, sun_v); q->du[i] = vdot(h, sun_u); q->dv[i] = vdot(h, sun_v); q->il[i] = 1 / (q->du[i] * q->du[i] + q->dv[i] * q->dv[i] + 1e-12f); q->br[i] = g->r * 1.01f + .006f * fmaxf(vdot(vsub(w, p), view.sun), 0);
        a = su - q->bu[i]; b = sv - q->bv[i]; m = (a * q->du[i] + b * q->dv[i]) * q->il[i]; m = m < 0 ? 0 : m > 1 ? 1 : m; x = a - m * q->du[i]; y = b - m * q->dv[i];
        if (x * x + y * y <= (q->br[i] + R) * (q->br[i] + R)) q->bid[q->nb++] = id;
      }
    }
  }
  for (c = 0; c < ncaster; c += 16) {
    unsigned char ok[16]; int m = ncaster - c < 16 ? ncaster - c : 16, any = 0;
    for (k = 0; k < 16; k++) { float a = cast.su[c + k] - su, b = cast.sv[c + k] - sv, h = cast.st[c + k] - st + R, w = cast.r[c + k], e = w * 1.02f + h * .006f + R; ok[k] = (a * a + b * b <= e * e) & (h + w >= 0); any |= ok[k]; }
    if (any) for (k = 0; k < m; k++) if (ok[k]) {
      int j, l, was = n, end = cast.part0[c + k + 1]; for (j = cast.part0[c + k]; j < end; j += 16) {      /* then the balls round its parts, the same way */
        const float *U = pball[0] + j, *V = pball[1] + j, *T = pball[2] + j, *B = pball[3] + j; unsigned char in[16]; int some = 0;
        for (l = 0; l < 16; l++) { float a = U[l] - su, b = V[l] - sv, h = T[l] - st + R, e = B[l] * 1.02f + (h > 0 ? h : 0) * .006f + R; in[l] = (a * a + b * b <= e * e) & (h + B[l] >= 0); some |= in[l]; }
        if (some) for (l = 0; l < 16 && j + l < end && n < MAXCAST; l++) if (in[l]) {
          const Part *g = cpart[j + l].p; int a; for (a = 0; a < 3; a++) { q->box[a][n] = (&g->lo.x)[a]; q->box[a + 3][n] = (&g->hi.x)[a]; }
          q->id[n++] = j + l;
        }
      }
      if (n > was) { q->g0[q->ng] = was; q->gid[q->ng++] = c + k; }
    }
  }
  q->n = q->g0[q->ng] = n;
}

/* which of 16 boxes the ray o + t / inv, t > 0, meets */
static inline int boxes16(float (*b)[MAXCAST + 16], int i, const float *o, const float *inv, unsigned char *ok)
{
  float t0[16], t1[16]; int a, k, any = 0;
  for (k = 0; k < 16; k++) { t0[k] = 0; t1[k] = 1e30f; }
  for (a = 0; a < 3; a++) {
    const float *lo = b[a] + i, *hi = b[a + 3] + i, O = o[a], I = inv[a];
    for (k = 0; k < 16; k++) { float u = (lo[k] - O) * I, v = (hi[k] - O) * I, m = u < v ? u : v, x = u < v ? v : u; t0[k] = m > t0[k] ? m : t0[k]; t1[k] = x < t1[k] ? x : t1[k]; }
  }
  for (k = 0; k < 16; k++) { ok[k] = t0[k] <= t1[k]; any |= ok[k]; }
  return any;
}

static int shaded(V3 p, V3 s, double fp, Near *near)                         /* near->last: the building that did it last time, most likely to again */
{
  int *last = &near->last;
  float su = vdot(p, sun_u), sv = vdot(p, sun_v); int c, i, k;
  for (c = 0; c < near->ng; c++) {
    const CastEnt *t = &cent[near->gid[c]]; const Ent *e = cpart[near->id[near->g0[c]]].e; V3 w = vsub(p, e->rel); int n = near->g0[c + 1]; unsigned char ok[16];
    float o[3] = { vdot(w, t->x), vdot(w, t->y), vdot(w, t->z) }, inv[3] = { 1 / t->d.x, 1 / t->d.y, 1 / t->d.z };
    for (i = near->g0[c]; i < n; i += 16) if (boxes16(near->box, i, o, inv, ok)) for (k = 0; k < 16 && i + k < n; k++) if (ok[k]) {
      const CastPart *g = &cpart[near->id[i + k]]; V3 q = vsub(p, g->o);
      if (g->rad >= fp * .4 && hit_part(g->p, g->e, v3(vdot(q, g->x), vdot(q, g->y), vdot(q, g->z)), g->d)) return 1;
    }
  }
  if (near->nb && fp < 25) {
    V3 o = vadd(view.eyed, p); if (*last >= 0) { if (hit_block(&blocks[*last], o, s, fp)) return 1; *last = -1; }
    for (c = 0; c < near->nb; c++) {
      float a = su - near->bu[c], b = sv - near->bv[c], m = (a * near->du[c] + b * near->dv[c]) * near->il[c], x, y; m = m < 0 ? 0 : m > 1 ? 1 : m; x = a - m * near->du[c]; y = b - m * near->dv[c];
      if (x * x + y * y <= near->br[c] * near->br[c] && hit_block(&blocks[near->bid[c]], o, s, fp)) { *last = near->bid[c]; return 1; }
    }
  }
  return 0;
}

/* hills in front of the sun: walk toward it over the ground in lengthening steps */
static float hills(double la, double lo, double h, double fp, double el, double az)
{
  double t = fmax(fp * 2, 40), k = tan(fmax(el, .001)), ky = cos(az) / m_per_lat(la), kx = sin(az) / m_per_lon(la); float lit = 1; int i;
  if (el > .75) return 1;
  for (i = 0; i < 14; i++, t *= 1.5) {
    double ray = h + t * k + t * t / (2 * WGS_A), g; if (ray > 9000) break;
    g = ground(la + t * ky, lo + t * kx, fmax(fp, t * .15)); lit = fmin(lit, .5f + (float)((ray - g) / (t * .0093 + fp * .3)));
    if (lit <= 0) return 0;
  }
  return lit;
}

/* ------------------------------------------------------------------ air and sky */
static float BETA[3]; static float sun_col[3], sky_amb[3], day, air_in[3]; static double eye_dens;
static inline double airmass(double s) { double el = asin(clampd(s, 0, 1)) / RAD; return 1 / (s + .15 * pow(el + 3.885, -1.253)); }
#define SCALE_H 8400.

static void light_set(void)
{
  static const float B[3] = { .046f, .108f, .265f }; int i; double el = view.sunel, m = airmass(sin(fmax(el, 0) * RAD)), up = clampd((el + .3) / .8, 0, 1);
  double d = clampd((el + 9) / 13, 0, 1); day = d * d * (3 - 2 * d);
  if (el < 0) m = 38;
  for (i = 0; i < 3; i++) { BETA[i] = B[i] * .62f + .012f; sun_col[i] = 1.55 * up * exp(-m * BETA[i] * .8); sky_amb[i] = (const float[]){ .20f, .27f, .40f }[i] * day * .9f + (const float[]){ .010f, .013f, .022f }[i]; }
  m = fmin(airmass(sin(fmax(view.sunel + 2, 0) * RAD)), 14); for (i = 0; i < 3; i++) air_in[i] = day * 1.05 * exp(-BETA[i] * .55 * m);
  eye_dens = exp(-fmax(view.eyealt, 0) / SCALE_H);
}

/* what the air does over optical mass m: dims what is behind it and adds its own blue */
static Col through_air(Col c, double m, V3 dir)
{
  float mu_ = vdot(dir, view.sun), g = mu_ > 0 ? mu_ : 0, k; int i; float *p = &c.r;
  g *= g; g *= g; g *= g; g = g * g * g; k = .55f * .75f * (1 + mu_ * mu_) + .35f + .35f * g; m *= VAR(V_AIR);
  for (i = 0; i < 3; i++) { float T = expf(-(float)m * BETA[i]); p[i] = p[i] * T + (1 - T) * (air_in[i] * k + .004f + .006f * (i == 2)); }
  return c;
}

static double mass_to(double d, double h1)                                   /* to something d away at height h1 */
{
  double h0 = view.eyealt, k = (h1 - h0) / SCALE_H;
  return d / SCALE_H * (fabs(k) < 1e-3 ? eye_dens : (eye_dens - exp(-fmax(h1, 0) / SCALE_H)) / k);
}

static Col sky(V3 dir)
{
  double r = vlen(view.eyed), s = vdot(dir, view.eyed) / r, m, R = r - view.eyealt, c = vdot(dir, view.sun); Col o = { 0, 0, 0 };
  if (s >= 0) m = eye_dens * airmass(s);
  else { double ht = fmax(r * sqrt(1 - s * s) - R, 0); m = 2 * 38 * exp(-ht / SCALE_H) - eye_dens * airmass(-s); if (m < 0) m = 0; }
  if (day * m < .3) {                                                        /* stars: one cell of the sky in a few hundred has one */
    double k = 220, a = fabs(dir.x), b = fabs(dir.y), z = fabs(dir.z), u, v; int f; float q;
    if (a > b && a > z) { u = dir.y / dir.x; v = dir.z / dir.x; f = dir.x > 0; } else if (b > z) { u = dir.x / dir.y; v = dir.z / dir.y; f = 2 + (dir.y > 0); } else { u = dir.x / dir.z; v = dir.y / dir.z; f = 4 + (dir.z > 0); }
    q = hash2((int64_t)floor(u * k) + f * 1000, (int64_t)floor(v * k));
    if (q > .9965f) { double du = u * k - floor(u * k) - .5, dv = v * k - floor(v * k) - .5, w = k / view.fy; if (hypot(du, dv) < fmax(w, .06)) { float g = (q - .9965f) * 200 * (1 - day * m / .3); o.r = g; o.g = g; o.b = g * 1.1f; } }
  }
  if (c > .99998918 && s > -.3) { o.r += 40 * sun_col[0]; o.g += 40 * sun_col[1]; o.b += 40 * sun_col[2]; }   /* 0.533 degrees across */
  return through_air(o, m, dir);
}

/* ------------------------------------------------------------------ what colour a thing is, close up */
static Col text_on(const char *t, int cols, int rows, double u, double v, double w, double h, Col ink, Col bg)   /* u right, v down from the board's corner, m */
{
  double ch = fmin(h * .84 / rows, w * .94 / cols * 12 / 8), cw = ch * 8 / 12, x = (u - (w - cols * cw) / 2) / cw, y = (v - (h - ch * rows) / 2) / ch; int c, r, i, k, n; const char *s = t;
  if (w * .5 - fabs(u - w * .5) < h * .035 || h * .5 - fabs(v - h * .5) < h * .035) return cmix(bg, ink, .75f);
  if (y < 0 || y >= rows) return bg;
  for (r = (int)y, i = 0; i < r; i++) { while (*s && *s != '|') s++; if (*s) s++; }
  for (n = 0; s[n] && s[n] != '|'; n++) ;
  x -= (cols - n) / 2.; if (x < 0 || x >= n) return bg;
  c = (int)x; k = (int)((y - r) * 12); i = (int)((x - c) * 8);
  return font_glyph((unsigned char)s[c])[k] & 0x80 >> i ? ink : bg;
}

/* the marks on a rule: x along it from the zero end, y in from this edge, m */
static int rule_mark(double x, double y, double width, int rule, int back)
{
  double unit = rule == 1 ? .0254 : .01, in = x / unit, div = rule == 1 ? (back ? 32 : 16) : 10, k = floor(in * div + .5), off = fabs(in - k / div) * unit, len; long i = lround(k);
  if (rule == 1) len = i % (long)div == 0 ? .34 : i % (long)(div / 2) == 0 ? .26 : i % (long)(div / 4) == 0 ? .20 : i % (long)(div / 8) == 0 ? .15 : div == 32 && i & 1 ? .08 : .11;
  else len = i % 10 == 0 ? .34 : i % 5 == 0 ? .25 : .16;
  if (i > 0 && off < (rule == 1 ? .0001 : .00009) && y < len * fmin(width, .0254)) return 1;
  { double ch = fmin(width, .0254) * .17, cw = ch * 8 / 12; long n = (long)floor(in + .35); char s[8]; int l, c, r; double u;           /* its number, just left of the mark */
    if (n < 1 || n > 999) return 0;
    l = snprintf(s, sizeof s, "%ld", n); u = (x - n * unit) + l * cw + ch * .12; r = (int)((fmin(width, .0254) * .37 + ch * .9 - y) / ch * 12);
    if (u < 0 || u >= l * cw || r < 0 || r > 11) return 0;
    c = (int)(u / cw); return font_glyph(s[c])[r] >> (7 - (int)((u / cw - c) * 8)) & 1; }
}

static Col wall(int mat, Col c, double a, double b, double fp, double seed)   /* a along, b up, m */
{
  if (mat == M_BRICK && fp < .06) {
    double row = floor(b / .0677), x = a / .2032 + (((long)row & 1) ? .5 : 0), k = fp < .02 ? 1 : (.06 - fp) / .04; int m = b / .0677 - row > .86 || x - floor(x) > .953;
    return m ? cmix(c, col(0xb7aea0), k) : cmul(c, 1 + (hash2((int64_t)floor(x), (int64_t)row) - .5f) * .35f * k);
  }
  if (mat == M_WINDOWS && fp < 1.6) {
    double s = 3.4, y = b / s - floor(b / s), x = a / 3.2 - floor(a / 3.2); float k = fp < .5 ? 1 : (1.6 - fp) / 1.1;
    if (y > .28 && y < .80 && x > .27 && x < .73) { int fr = fabs(x - .5) < .012 || fabs(y - .54) < .01; return cmix(c, fr ? col(0xe8e6de) : cmul(col(0x3c4c5a), .7f + .6f * hash2((int64_t)floor(a / 3.2) + (int64_t)(seed * 977), (int64_t)floor(b / s))), k); }
    if (y > .24 && y < .28 && x > .24 && x < .76) return cmix(c, cmul(c, 1.25f), k);
  }
  return c;
}

static Col part_color(const Ent *e, const Part *p, const Tri *t, V3 q, V3 real, double fp, float *gloss)
{
  /* q: in the part's axes. real: the same times how much it is stretched, so marks stay the size they are. */
  Col c = col(e->hascolor && p->color == defs[e->def].main ? e->color : p->color); double L = p->s[0] * vlen(real) / fmax(vlen(q), 1e-12); (void)L;
  double kx = e->sc[0], ky = e->sc[1], kz = e->sc[2], a, b; int f = t->face;
  if (p->kind == P_BOARD) {
    int cols, rows, z = p->axis == 'z'; const char *s; double w, h = z ? p->s[1] : p->s[2]; board_fit(p, e, &w, &cols, &rows, &s);
    if (p->mat == M_PAPER && fmin(w / 2 - fabs(q.x), h / 2 - fabs(z ? q.y : q.z - h / 2)) < h * .036) return z && f == 5 ? c : cmul(c, .7f);     /* no frame round a sheet of paper */
    if (z ? f == 5 : f == 2 || f == 3) return text_on(s, cols, rows, f == 3 ? w / 2 - q.x : q.x + w / 2, z ? h / 2 - q.y : h - q.z, w, h, col(p->ink), c);
    return cmul(c, .7f);
  }
  if (p->rule == 3 && f == 5) {                                              /* a football field: a line every 5 yards, numbers left out */
    double x = real.x / .9144, W = p->s[1] * ky / .9144, m = fabs(x / 5 - floor(x / 5 + .5)) * 5; int in = fabs(x) <= 50.06;
    if ((in && m < .055) || fabs(fabs(x) - 60) < .1 || fabs(fabs(real.y / .9144) - W / 2) < .1) return col(0xf4f4f0);
    if (in && fabs(x - floor(x + .5)) < .055 && (fabs(fabs(real.y / .9144) - 6.17) < .33 || W / 2 - fabs(real.y / .9144) < .9)) return col(0xf4f4f0);
    return cmul(c, ((long)floor(x / 5 + 100) & 1 ? .92f : 1.06f) * (1 + .12f * grit(real.x, real.y, fmax(fp, .004))));
  }
  if (p->rule && (f == 5 || f == 4) && fp < .003) {
    double x = real.x + p->s[0] * kx / 2, w = p->s[1] * ky, y = real.y + w / 2; int r = p->rule;
    if (f == 4) { x = p->s[0] * kx - x; }                                    /* the back, turned over end for end */
    *gloss = .5f;
    if (y < w / 2 ? rule_mark(x, y, w, r, 0) : 0) return cmul(c, .10f);
    if (y >= w / 2 && w > .012) { double yy = w - y; if (yy < .16 * fmin(w, .0254) && rule_mark(x, yy, w, r, 1)) return cmul(c, .10f); }
  }
  if (f == 6) { a = atan2(q.y, q.x) * p->s[0] * kx; b = real.z; } else if (f == 0 || f == 1) { a = real.y; b = real.z; } else if (f == 2 || f == 3) { a = real.x; b = real.z; } else { a = real.x; b = real.y; }
  if (p->kind == P_PRISM && f == 2) { a = real.x * -t->n[1] + real.y * t->n[0]; a = hypot(real.x, real.y) * (a < 0 ? -1 : 1); }
  if (p->kind == P_LOFT && f == 2) {                                         /* along the side, so that grain runs straight up it */
    Frame g = part_frame(e, p); V3 m = v3(t->n[0], t->n[1], t->n[2]); double u = vdot(m, g.x) / vlen(g.x), v = vdot(m, g.y) / vlen(g.y); a = (real.y * u - real.x * v) / fmax(hypot(u, v), 1e-9);
  }
  switch (p->mat) {
  case M_BRICK: case M_WINDOWS: if (f < 4 || f == 6) c = wall(p->mat, c, a, b, fp, e->yaw); else c = cmul(c, 1 + .1f * grit(a, b, fmax(fp, .001))); break;
  case M_STEEL: *gloss = .55f; c = cmul(c, 1 + .10f * (vnoise(a / fmax(fp * 40, .02), b / fmax(fp * 1.5, .00012)) - .5f)); break;
  case M_GLASS: *gloss = .9f; break;
  case M_WOOD: { double g = kx * p->s[0] > kz * p->s[2] || f > 3 ? 0 : 1, u = g ? b : a, v = g ? a : b; c = cmul(c, 1 + .28f * (vnoise(u * 3, v * 90 + 3 * vnoise(u * 2, v * 9)) - .5f) + .10f * (vnoise(u * 14, v * 420) - .5f)); break; }
  case M_LATTICE: if (fp < .4) { double s = 2.4, u = (a + b) / s, v = (a - b) / s; u -= floor(u); v -= floor(v); if (!(u < .12 || v < .12)) c = cmul(c, .42f); } else c = cmul(c, .55f); break;
  case M_PAPER: case M_PLAIN: break;
  case M_RUBBER: c = cmul(c, 1 + .2f * grit(a, b, fmax(fp, .0004))); break;
  case M_MARBLE: c = cmul(c, 1 + .07f * grit(a, b, fmax(fp, .002))); if (fp < .03 && f != 5 && (b / .61 - floor(b / .61) < .012 || fabs(fmod(fabs(a) + ((long)floor(b / .61) & 1 ? .6 : 0), 1.2) - .6) < .006)) c = cmul(c, .8f); break;
  default: c = cmul(c, 1 + .16f * grit(a, b, fmax(fp, .0006)));
  }
  *gloss = fmax(*gloss, p->mat == M_PLAIN ? .12f : 0);
  return c;
}

/* ------------------------------------------------------------------ the ground's colour */
double grid_lat, grid_lon;                                                   /* where the metre grid is measured from */

static float grid_line(double x, double fp)                                  /* decades of lines, the finer fading in, as in the deep zoom canvas */
{
  double n = ceil(log10(24 * fp)), step = pow(10, n), px = step / fp, t = clampd((px - 24) / 216, 0, 1), k = floor(x / step + .5), d = fabs(x - k * step) / fp; float on = clampd(1.1 - d, 0, 1);
  return on * (fmod(fabs(k), 10) == 0 ? .5f : .28f * (float)t);
}

static inline float cov(double x, double hw, double fp)                      /* how much of a pixel fp across, x from its middle, a stripe 2 hw wide covers */
{
  double a = fmin(hw, x + fp / 2) - fmax(-hw, x - fp / 2); return a > 0 ? fmin(a / fp, 1) : 0;
}
static float dashes(double along, double fp) { double u = fmod(along, 12.192) - 1.524; return cov(u, 1.524, fp) + cov(u - 12.192, 1.524, fp); }   /* 10 ft of line, 30 of gap */

static Col line_color(const Seg *g, double d, double along, double fp, float *a)      /* d: how far left of its line, m; a: how much of the pixel it covers */
{
  static const uint32_t FAR[10] = { 0xe59a3c, 0xe9b95c, 0xf0dfa0, 0xeee9d8, 0xe6e4dc, 0xdcdad4, 0x2f5f86, 0xf4f0e6, 0xcfc9b8, 0x6b6b6b };
  int cls = g->cls, i; double least = LINE_PX[cls] * (g->ramp ? .65 : 1) * fp, l = fmax(g->left, least), r = fmax(g->right, least);
  float k = clampd(fmax((1.4 - fp) / .8, (2500 - view.eyealt + view.ground) / 1500), 0, 1); Col c = col(FAR[cls]);      /* seen from low down it is tarmac to the horizon */
  *a = cov(d - (l - r) / 2, (l + r) / 2, fp) * clampd((LINE_FAR[cls] - fp) / (.3 * LINE_FAR[cls]), 0, 1);
  if (cls == 7 || cls == 8) { *a *= .6f; return c; }
  if (cls == 6) { *a *= .9f; return c; }
  if (k > 0) {                                                               /* near enough to be a road, not a line on a map */
    Col q = cmul(col(cls < 2 ? 0x6a6a69 : 0x5b5b5d), 1 + .16f * grit(d, along, fmax(fp, .002))); float w = 0, y = 0;
    if (g->lanes) {                                                          /* one way: yellow on the left, white on the right, dashes between lanes */
      double lw = g->ramp && g->lanes == 1 ? 4.8768 : LANE, h = g->lanes * lw / 2;
      if (fabs(d) > h) q = cmul(q, 1.12f);
      y = cov(d - h, .076, fp); w = cov(d + h, .076, fp); i = (int)floor(d / lw + g->lanes / 2. + .5);
      if (i > 0 && i < g->lanes) w = fmaxf(w, cov(d - (i - g->lanes / 2.) * lw, .076, fp) * dashes(along, 3 * fp));
    } else {
      double e = g->left - fabs(d);
      if (cls <= 1) { w = fmaxf(cov(e - 1.8, .06, fp), cov(d, .06, fp) * dashes(along, 3 * fp)); if (e < 1.5) q = cmul(q, 1.12f); }
      else if (cls <= 4) { y = cov(fabs(d) - .1, .05, fp); w = cov(e - .3, .05, fp); }
    }
    q = cmix(cmix(q, col(0xe9e9e2), w), col(0xd9a520), y);
    c = cmix(c, q, k);
  }
  return c;
}

static double jit_la, jit_lo;                                                /* this frame's shift, for blending cover classes */

static Col ground_color(const Tri *t, const Patch *p, double u, double v, double la, double lo, double h, double fp, float *wet)
{
  double X = lo * 88000, Y = la * 111000, wt = p->wet < 2 ? p->wet : water_at(la, lo, fp), dx = (u - .5) * p->mx, dy = (v - .5) * p->my; Col c; int cls, i, j; (void)t; (void)h;
  if (wt > .5) { *wet = 1; c = col(0x1b3a4e); if (wt < .75 && fp < 300) c = cmix(c, col(0x4a6b66), (.75f - wt) * 1.6f); }
  else {
    cls = cover_at(la, lo, fp);
    if (cls == C_WATER) cls = C_BARE;
    if (cls == C_NONE && fabs(la) > 62) cls = C_SNOW;
    c = cover_col[cls];
    if (fp < 60) {
      float g = grit(X, Y, fmax(fp, .002)), k = cls == C_TREE ? .55f : cls == C_BUILT ? .16f : .30f;
      if (cls == C_TREE && fp < 6) { float cr = vnoise(X / 5.5, Y / 5.5) * .7f + vnoise(X / 2.2, Y / 2.2) * .3f; c = cmul(c, .55f + .9f * cr); }
      if (cls == C_CROP && fp < 8) c = cmul(c, 1 + .10f * (vnoise(X / 1.5, Y / 90) - .5f));
      c = cmul(c, fmax(.3f, 1 + k * g)); if (cls == C_GRASS || cls == C_CROP) c = cmix(c, cmul(col(0xa39c62), 1 + .3f * g), clampd(vnoise(X / 37, Y / 37) * 1.3 - .5, 0, .6));
    }
  }
  if (p->nseg && VAR(V_ROADS)) {
    const Seg *top[2] = { NULL, NULL }; double key[2] = { -1e30, -1e30 }, off[2] = { 0, 0 }, run[2] = { 0, 0 }; int ce = (int)clampd(v * CELLS, 0, CELLS - 1) * CELLS + (int)clampd(u * CELLS, 0, CELLS - 1);
    for (i = p->cellat[ce]; i < p->cellat[ce + 1]; i++) {                    /* the two that matter most here: by kind, a ramp under its road, then by how far in we are */
      const Seg *g = &p->seg[p->cell[i]]; double ex = g->x1 - g->x0, ey = g->y1 - g->y0, px = dx - g->x0, py = dy - g->y0, s, d, in, q;
      if (fp > LINE_FAR[g->cls]) continue;
      s = clampd((px * ex + py * ey) / ((double)g->len * g->len), 0, 1); px -= s * ex; py -= s * ey; d = copysign(sqrt(px * px + py * py), ex * py - ey * px);
      if ((in = fmax(d > 0 ? g->left : g->right, LINE_PX[g->cls] * fp) + fp / 2 - fabs(d)) <= 0) continue;
      q = in - 1e5 * (2 * g->cls + g->ramp); j = q > key[0] ? 0 : q > key[1] ? 1 : 2; if (j == 2) continue;
      if (!j) { top[1] = top[0]; key[1] = key[0]; off[1] = off[0]; run[1] = run[0]; }
      top[j] = g; key[j] = q; off[j] = d; run[j] = g->s0 + s * g->len;
    }
    for (j = 1; j >= 0; j--) if (top[j] && !(top[j]->cls == 6 && *wet)) {
      float a; Col r = line_color(top[j], off[j], run[j], fp, &a); c = cmix(c, r, a);
      if (top[j]->cls == 6) *wet = .4f; else if (top[j]->cls < 7) *wet *= 1 - a;
    }
  }
  if (VAR(V_GRID)) {
    float g; if (VAR(V_GRID) == 1) g = fmax(grid_line(la, fp / m_per_lat(la)), grid_line(lo, fp / m_per_lon(la)));
    else g = fmax(grid_line((la - grid_lat) * m_per_lat(grid_lat), fp), grid_line((lo - grid_lon) * m_per_lon(grid_lat), fp));
    c = cmix(c, col(0xfff6d8), g);
  }
  return c;
}

/* ------------------------------------------------------------------ one row of pixels */
static void shade_row(int y, int tid)
{
  int x; float *out = acc + (size_t)y * bw * 3; double sel = view.sunel * RAD; int bright = VAR(V_FULLBRIGHT) != 0; Near *nr = &near_[tid]; nr->r = 0;
  for (x = 0; x < bw; x++, out += 3) {
    size_t at_ = (size_t)y * bw + x; uint32_t id = ib[at_]; double px = (x + .5 - view.cx) / view.fx, py = (y + .5 - view.cy) / view.fy, rl = sqrt(1 + px * px + py * py); V3 ray = vmad(vmad(view.f, view.r, px), view.u, -py), dir = vmul(ray, 1 / rl), P, n; Col c, o;
    if (id == 0xffffffffu) c = sky(dir);
    else {
      const Tri *t = &bag[id >> 26].t[id & 0x3ffffff]; double w = zb[at_], z, fp, d, h1; float wet = 0, gloss = 0, lit = 1, nl, nu; V3 up; Col alb;
      if (t->kind == T_GROUND) {
        const Patch *p = show[t->ref]; double u, v, la, lo; float gx, gy;
        z = 1 / w; fp = z / view.fy; d = z * rl; P = vmul(ray, z);
        u = clampd((t->ua * (x + .5) + t->ub * (y + .5) + t->uc) * z, 0, 1); v = clampd((t->va * (x + .5) + t->vb * (y + .5) + t->vc) * z, 0, 1);
        la = p->lat0 + v * p->dla; lo = p->lon0 + u * p->dlo;
        up = vadd(vmad(vmul(p->up[0], (1 - u) * (1 - v)), p->up[1], u * (1 - v)), vmad(vmul(p->up[2], (1 - u) * v), p->up[3], u * v)); up = vnorm(up);
        { int m = p->ns, i = u * m, j = v * m; float a, b_, k0, k1, k2, k3; const float *g, *g2; i -= i == m; j -= j == m; a = u * m - i; b_ = v * m - j; g = &p->slope[3 * (j * (m + 1) + i)]; g2 = g + 3 * (m + 1);
          k0 = (1 - a) * (1 - b_); k1 = a * (1 - b_); k2 = (1 - a) * b_; k3 = a * b_;
          gx = g[0] * k0 + g[3] * k1 + g2[0] * k2 + g2[3] * k3; gy = g[1] * k0 + g[4] * k1 + g2[1] * k2 + g2[4] * k3; h1 = g[2] * k0 + g[5] * k1 + g2[2] * k2 + g2[5] * k3; }
        alb = ground_color(t, p, u, v, la, lo, h1, fp * (.6 + .4 / fmax(-vdot(dir, up), .15)), &wet);
        if (wet >= 1) n = up;
        else { V3 e_ = vnorm(v3(-up.y, up.x, 0)), n_ = vcross(up, e_); n = vnorm(vmad(vmad(up, e_, -gx * VAR(V_RELIEF)), n_, -gy * VAR(V_RELIEF))); }
        if (p->lit && p->litgen == sungen && !bright && VAR(V_SHADOW) && wet < 1) { float a = u * LN, b_ = v * LN; int i = a, j = b_; const unsigned char *g; i -= i == LN; j -= j == LN; a -= i; b_ -= j; g = &p->lit[j * (LN + 1) + i]; lit = ((g[0] + (g[1] - g[0]) * a) * (1 - b_) + (g[LN + 1] + (g[LN + 2] - g[LN + 1]) * a) * b_) * (1.f / 255); }
      } else if (t->kind == T_ENT) {
        const Ent *e = &ents[t->ref]; const Part *p = &defs[e->def].part[t->part]; Frame f = part_frame(e, p); V3 q, real; double lx, ly, lz;
        z = BIAS / w; fp = z / view.fy; d = z * rl; P = vmul(ray, z); up = view.enu.u; n = v3(t->n[0], t->n[1], t->n[2]); h1 = mpf_get_d(e->geo.alt);
        q = into(&f.x, &f.y, &f.z, vsub(P, f.o)); lx = vlen(f.x); ly = vlen(f.y); lz = vlen(f.z); real = v3(q.x * lx, q.y * ly, q.z * lz);
        if (t->face == 6) {                                                  /* round things are round, however few flats they were drawn with */
          V3 g; double k; if (p->kind == P_BALL) { g = v3(q.x / (p->s[0] * p->s[0]), q.y / (p->s[1] * p->s[1]), q.z / (p->s[2] * p->s[2])); k = 1 / sqrt(fmax(vdot(g, q), 1e-12)) - 1; P = vmad(vmad(vmad(P, f.x, q.x * k), f.y, q.y * k), f.z, q.z * k); }
          else { double r = hypot(q.x, q.y); g = v3(q.x / fmax(r, 1e-12), q.y / fmax(r, 1e-12), (p->s[0] - p->t[0]) / p->s[2]); k = (p->s[0] + (p->t[0] - p->s[0]) * q.z / p->s[2]) / fmax(r, 1e-12) - 1; P = vmad(vmad(P, f.x, q.x * k), f.y, q.y * k); }      /* P: out to the round itself, or its own shadow falls on the flats */
          n = vnorm(vmad(vmad(vmul(f.x, g.x / (lx * lx)), f.y, g.y / (ly * ly)), f.z, g.z / (lz * lz)));
        }
        alb = part_color(e, p, t, q, real, fp, &gloss);
      } else {
        static const uint32_t W[8] = { 0x9c5a45, 0xa8654c, 0xc9bda6, 0xdad4c6, 0x8f8a83, 0xb59c7c, 0xa39f98, 0x7d4a3a }; const Block *b = &blocks[t->ref]; float s = hash2(t->ref, 7), s2 = hash2(t->ref, 11); V3 q;
        z = BIAS / w; fp = z / view.fy; d = z * rl; P = vmul(ray, z); up = b->f.u; n = v3(t->n[0], t->n[1], t->n[2]); h1 = b->base; q = vsub(P, vsub(b->at, view.eyed));
        if (t->face == 5) alb = cmul(col(b->r > 25 ? 0xb4b1aa : s2 < .5 ? 0x6b625b : 0x7c7f84), .85f + .3f * s + .1f * grit(vdot(q, b->f.e), vdot(q, b->f.n), fmax(fp, .02)));
        else { const float *a = b->pt + 2 * t->part; V3 tn = vcross(up, n); alb = col(W[(int)(s * 8) & 7]); if (b->r > 45) alb = cmix(alb, col(0xcfccc4), .6f); alb = wall(fp < .06 && s < .3f ? M_BRICK : M_WINDOWS, alb, vdot(q, tn) - (a[0] * vdot(b->f.e, tn) + a[1] * vdot(b->f.n, tn)), vdot(q, up), fp, s); }
      }
      nl = vdot(n, view.sun); nu = vdot(n, up);
      if (bright) o = cmul(alb, .55f + .35f * nu + .15f * vdot(n, view.r));
      else {
        float sp = 0; V3 hv; if (nl <= 0 || sun_col[0] <= 0) lit = 0;
        else if (lit > 0 && VAR(V_SHADOW) && fp < 60) {
          V3 q = vsub(P, nr->p); if (vdot(q, q) > nr->r * nr->r * .81 || nr->r > fp * 60) near_set(nr, vmad(P, view.r, 18 * fp), 24 * fp);
          if (shaded(vmad(P, n, fp * .35 + 1e-6), sunj, fp, nr)) lit = 0;
        }
        nl = fmax(nl, 0) * lit;
        o.r = alb.r * (sun_col[0] * nl + sky_amb[0] * (.55f + .45f * nu)); o.g = alb.g * (sun_col[1] * nl + sky_amb[1] * (.55f + .45f * nu)); o.b = alb.b * (sun_col[2] * nl + sky_amb[2] * (.55f + .45f * nu));
        if (nu < .7f) { float bn = (.7f - nu) * .10f * day * fmax(sin(sel), 0); o.r += alb.r * bn; o.g += alb.g * bn * .95f; o.b += alb.b * bn * .8f; }
        if (wet > 0 || gloss > 0) {                                          /* sky and sun off water, metal, glass */
          float c0 = -vdot(dir, n), f1 = 1 - clampd(c0, 0, 1), fr = f1 * f1 * f1 * f1 * f1, k = wet > 0 ? wet * (.03f + .5f * fr) : gloss * (.18f + .6f * fr), m; V3 rf = vmad(dir, n, 2 * c0); float ru = clampd(vdot(rf, up), 0, 1);
          m = day * (.30f + .35f * (1 - ru)); o.r = o.r * (1 - k) + k * m * .72f; o.g = o.g * (1 - k) + k * m * .88f; o.b = o.b * (1 - k) + k * m * 1.1f;
          hv = vnorm(vsub(view.sun, dir)); sp = vdot(hv, n); sp = sp < .85f ? 0 : powf(sp, wet > 0 ? 220 : 90) * (wet > 0 ? .9f * wet : 1.3f * gloss) * (wet > 0 ? 1 : lit) * (vdot(n, view.sun) > 0);
          o.r += sp * sun_col[0]; o.g += sp * sun_col[1]; o.b += sp * sun_col[2];
        }
      }
      c = bright ? o : through_air(o, mass_to(d, h1), dir);
    }
    if (VAR(V_WIRE) && ((x && ib[at_ - 1] != id) || (y && ib[at_ - bw] != id))) { c.r *= .35f; c.g *= .35f; c.b *= .35f; }
    c.r = 1 - expf(-1.25f * c.r); c.g = 1 - expf(-1.25f * c.g); c.b = 1 - expf(-1.25f * c.b);
    if (samples) { out[0] += c.r; out[1] += c.g; out[2] += c.b; } else { out[0] = c.r; out[1] = c.g; out[2] = c.b; }
  }
}

static uint32_t *dst; static int dst_stride;
static void resolve_row(int y, int t)
{
  const float *a = acc + (size_t)y * bw * 3; uint32_t *o = dst + (size_t)y * dst_stride; float k = 4096.f / samples; int x; (void)t;
  for (x = 0; x < bw; x++, a += 3) { int r = a[0] * k, g = a[1] * k, b = a[2] * k; o[x] = to_srgb[r > 4096 ? 4096 : r] << 16 | to_srgb[g > 4096 ? 4096 : g] << 8 | to_srgb[b > 4096 ? 4096 : b]; }
}

static double halton(int i, int b) { double f = 1, r = 0; for (; i > 0; i /= b) r += (f /= b) * (i % b); return r; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

int render(uint32_t *out, int w, int h, int stride, int reset)
{
  double t = now(), jx, jy, a, r; int i, k;
  if (w != bw || h != bh) {
    if (w * h > bcap) { bcap = w * h; free(zb); free(ib); free(acc); zb = malloc(bcap * sizeof *zb); ib = malloc(bcap * sizeof *ib); acc = malloc((size_t)bcap * 3 * sizeof *acc); }
    bw = w; bh = h; reset = 1;
  }
  if (h > BAND * MAXBAND) return 0;
  if (reset) samples = 0;
  view_set(w, h); frame++; light_set();
  jx = samples ? halton(samples, 2) - .5 : 0; jy = samples ? halton(samples, 3) - .5 : 0; view.cx += jx; view.cy += jy; jit_la = jx; jit_lo = jy;
  fr_l = hypot(1, w / 2. / view.fx); fr_v = hypot(1, h / 2. / view.fy);
  sun_u = vnorm(vcross(view.sun, fabs(view.sun.z) < .9 ? v3(0, 0, 1) : v3(1, 0, 0))); sun_v = vcross(view.sun, sun_u);
  r = sqrt(halton(samples + 1, 5)) * .00465; a = 2 * PI * halton(samples + 1, 7); sunj = samples || VAR(V_AA) > 1 ? vnorm(vmad(vmad(view.sun, sun_u, r * cos(a)), sun_v, r * sin(a))) : view.sun;

  for (i = 0; i < nents; i++) ents[i].rel = fix_sub(&ents[i].fix, &view.eye);
  for (i = ncaster = ncpart = 0; i < nents && ncaster < MAXCAST; i++) {
    const Ent *e = &ents[i]; const Def *q = &defs[e->def]; V3 c = vadd(e->rel, e->mid);
    if (e->hide || !q->npart || e->r * view.fy / fmax(vlen(c) - e->r, 1e-9) < .5) continue;
    cast.su[ncaster] = vdot(c, sun_u); cast.sv[ncaster] = vdot(c, sun_v); cast.st[ncaster] = vdot(c, view.sun); cast.r[ncaster] = e->r; cast.part0[ncaster] = ncpart;
    { CastEnt *t = &cent[ncaster++]; t->x = vmul(e->bx, 1 / e->sc[0]); t->y = vmul(e->by, 1 / e->sc[1]); t->z = vmul(e->bz, 1 / e->sc[2]); t->d = v3(vdot(sunj, t->x), vdot(sunj, t->y), vdot(sunj, t->z)); }
    if (ncpart + q->npart > ccpart) { cpart = realloc(cpart, (ccpart = 2 * (ncpart + q->npart)) * sizeof *cpart); for (k = 0; k < 4; k++) pball[k] = realloc(pball[k], (ccpart + 16) * sizeof(float)); }
    for (k = 0; k < q->npart; k++) { Frame f = part_frame(e, &q->part[k]); CastPart *g = &cpart[ncpart++]; V3 m = q->part[k].mid; g->mid = vadd(e->rel, vmad(vmad(vmul(e->bx, m.x * e->sc[0]), e->by, m.y * e->sc[1]), e->bz, m.z * e->sc[2])); g->rad = q->part[k].rad * fmax(fabs(e->sc[0]), fmax(fabs(e->sc[1]), fabs(e->sc[2]))) * 1.001; pball[0][ncpart - 1] = vdot(g->mid, sun_u); pball[1][ncpart - 1] = vdot(g->mid, sun_v); pball[2][ncpart - 1] = vdot(g->mid, view.sun); pball[3][ncpart - 1] = g->rad; g->p = &q->part[k]; g->e = e; g->o = f.o; g->x = vmul(f.x, 1 / vdot(f.x, f.x)); g->y = vmul(f.y, 1 / vdot(f.y, f.y)); g->z = vmul(f.z, 1 / vdot(f.z, f.z)); g->d = v3(vdot(sunj, g->x), vdot(sunj, g->y), vdot(sunj, g->z)); }
  }
  cast.part0[ncaster] = ncpart;
  { static double az = -1, el = -1, rel = -1; if (fabs(az - view.sunaz) > .02 || fabs(el - view.sunel) > .01 || rel != VAR(V_RELIEF)) { az = view.sunaz; el = view.sunel; rel = VAR(V_RELIEF); sungen++; } }
  patch_trim(); nshow = ntodo = 0;
  for (i = 0; i < 8; i++) for (k = 0; k < 4; k++) descend(0, i, k);
  parallel(ntodo, patch_build);
  if (VAR(V_SHADOW) && !VAR(V_FULLBRIGHT)) parallel(nshow, patch_light);
  for (i = 0; i < nthreads; i++) { bag[i].n = 0; memset(bag[i].nbin, 0, sizeof bag[i].nbin); }
  parallel(nshow, draw_patch); parallel(nents, draw_ent); if (VAR(V_BLOCKS)) parallel((nblocks + BLOCKJOB - 1) / BLOCKJOB, draw_blocks);
  parallel((h + BAND - 1) / BAND, raster_band);
  parallel(h, shade_row); samples++;
  dst = out; dst_stride = stride; parallel(h, resolve_row);
  view.cx = w / 2.; view.cy = h / 2.;
  for (render_tris = 0, i = 0; i < nthreads; i++) render_tris += bag[i].n;
  render_patches = nshow; render_ms = now() - t;
  return samples;
}

/* what is under a pixel, from the last frame; x, y in a w x h window */
int pick(double x, double y, int w, int h, Pick *p)
{
  int ix = clampd(x * bw / w, 0, bw - 1), iy = clampd(y * bh / h, 0, bh - 1); uint32_t id; double px, py, z; V3 ray; const Tri *t;
  memset(p, 0, sizeof *p); if (!bw) return 0;
  id = ib[(size_t)iy * bw + ix]; if (id == 0xffffffffu) return 0;
  t = &bag[id >> 26].t[id & 0x3ffffff]; px = (x * bw / w - view.cx) / view.fx; py = (y * bh / h - view.cy) / view.fy; ray = vmad(vmad(view.f, view.r, px), view.u, -py);
  z = (t->kind == T_GROUND ? 1 : BIAS) / zb[(size_t)iy * bw + ix]; p->rel = vmul(ray, z); p->dist = vlen(p->rel);
  geodetic(vadd(view.eyed, p->rel), &p->lat, &p->lon, &p->alt); p->kind = t->kind == T_GROUND ? 1 : t->kind == T_ENT ? 2 : 3; p->i = t->ref;
  if (p->kind == 2 && p->i >= nents) p->kind = 1;
  return p->kind;
}
