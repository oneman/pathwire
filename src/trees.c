/* trees.c - where the trees are, and what one looks like.
 *
 * The map only says which 10 m squares are wooded. A tree stands on most of the points of a loose lattice inside them,
 * always the same ones, clear of roads and buildings. Near by each is a tree of its own; from further off they are a
 * bumpy roof over the ground, made from the same trees, so that woods stand up and throw shadows at any distance.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "pw.h"

#define GAP 7.5                                                              /* metres between them, more or less */
static inline float h2(int64_t x, int64_t y, int k) { uint64_t h = (uint64_t)x * 0x9E3779B97F4A7C15ull ^ (uint64_t)y * 0xC2B2AE3D27D4EB4Full ^ (uint64_t)k * 0xD6E8FEB86659FD93ull; h ^= h >> 29; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 32; h *= 0x94D049BB133111EBull; h ^= h >> 29; return (h & 0xffffff) * (1.f / 16777216); }

/* ---- buildings near a place ---- */
#define BCELL .001
static struct { int block, next; } *link_; static int nlink, head[65536], made;
static unsigned bhash(int y, int x) { return (y * 73856093u ^ x * 19349663u) >> 7 & 65535; }
void trees_start(void)
{
  int i, x, y, cap = 0; if (made) return; made = 1; memset(head, 255, sizeof head);
  for (i = 0; i < nblocks; i++) {
    const Block *b = &blocks[i]; double dy = (b->r + 6) / 111000, dx = dy / fmax(cos(b->lat * RAD), .05);
    for (y = floor((b->lat - dy) / BCELL); y <= floor((b->lat + dy) / BCELL); y++) for (x = floor((b->lon - dx) / BCELL); x <= floor((b->lon + dx) / BCELL); x++) {
      unsigned h = bhash(y, x); if (nlink == cap) link_ = realloc(link_, (cap = cap ? 2 * cap : 65536) * sizeof *link_); link_[nlink].block = i; link_[nlink].next = head[h]; head[h] = nlink++;
    }
  }
}
static double seg_d2(double x, double y, double ax, double ay, double bx, double by) { double ex = bx - ax, ey = by - ay, l = ex * ex + ey * ey, t = l > 0 ? clampd(((x - ax) * ex + (y - ay) * ey) / l, 0, 1) : 0; x -= ax + t * ex; y -= ay + t * ey; return x * x + y * y; }
static int near_block(double la, double lo, double m)                        /* inside one, or within m of its walls */
{
  int k; for (k = head[bhash(floor(la / BCELL), floor(lo / BCELL))]; k >= 0; k = link_[k].next) {
    const Block *b = &blocks[link_[k].block]; double x = (lo - b->lon) * 111320 * cos(b->lat * RAD), y = (la - b->lat) * 111000; int j, in = 0; if (b->hide || x * x + y * y > (b->r + m) * (b->r + m)) continue;
    for (j = 0; j < b->ring[1]; j++) { const float *p = b->pt + 2 * j, *q = b->pt + 2 * (j + 1 < b->ring[1] ? j + 1 : 0); if (seg_d2(x, y, p[0], p[1], q[0], q[1]) < m * m) return 1; if ((p[1] > y) != (q[1] > y) && x < (q[0] - p[0]) * (y - p[1]) / (q[1] - p[1]) + p[0]) in ^= 1; }
    if (in) return 1;
  }
  return 0;
}

/* ---- the lattice ---- */
static double band(double la) { return 111320 * fmax(cos((floor(la * 2) + .5) / 2 * RAD), .05); }     /* metres to a degree east, the same for half a degree at a time */
/* the tree of lattice point i, j, if there is one. seg: n stretches of road about clat, clon, as ground_lines gives them */
static int tree_at(int64_t i, int64_t j, double kx, Tree *t, const float *seg, int n, double clat, double clon)
{
  static const float CHANCE[NCOVER] = { [C_TREE] = .94f, [C_SHRUB] = .80f, [C_GRASS] = .02f, [C_CROP] = .004f, [C_BUILT] = .10f, [C_WET] = .02f, [C_MANGROVE] = .9f }; int k, c; double x, y; float q = h2(i, j, 1), big;
  if (q > .94f) return 0;
  t->lon = (i + .5 + (h2(i, j, 2) - .5) * .8) * GAP / kx; t->lat = (j + .5 + (h2(i, j, 3) - .5) * .8) * GAP / 111000; c = cover_at(t->lat, t->lon, 1); if (c < 0 || c >= NCOVER || q > CHANCE[c]) return 0;
  if (fabs(t->lat) > 66 || near_block(t->lat, t->lon, 3.5) || (c != C_MANGROVE && water_at(t->lat, t->lon, 1) > .45)) return 0;
  if (c != C_TREE && c != C_MANGROVE && c != C_SHRUB && surveyed(t->lat, t->lon)) return 0;     /* no trees made up on open ground where the map is that good */
  if (c == C_TREE && surveyed(t->lat, t->lon)) {                             /* there the edge of the leaves is known: a trunk stands in from it, and under the middle of a tree on its own */
    double e = 0, u = 0, la, lo; for (k = 0; k < 8; k++) { double a = k * PI / 4; if (cover_at(t->lat + 4.2 * sin(a) / 111000, t->lon + 4.2 * cos(a) / kx, 1) == C_TREE) e += cos(a), u += sin(a); }
    la = t->lat + 1.25 * u / 111000; lo = t->lon + 1.25 * e / kx; if (cover_at(la, lo, 1) == C_TREE) t->lat = la, t->lon = lo;
  }
  x = (t->lon - clon) * m_per_lon(clat); y = (t->lat - clat) * m_per_lat(clat);
  for (k = 0; k < n; k++) { const float *s = seg + 12 * k; double w = fmax(s[6], s[7]) + (s[8] == 6 ? -4 : s[8] == 7 || s[8] == 8 ? -100 : 3.2); if (w > 0 && seg_d2(x, y, s[0], s[1], s[2], s[3]) < w * w) return 0; }
  if (c == C_SHRUB && h2(i, j, 9) > .03f) { t->kind = 6; t->h = 1.1f + 2.6f * h2(i >> 2, j >> 2, 10) * h2(i, j, 7) + .7f * h2(i, j, 11); t->r = 1.4f * t->h; t->turn = 2 * PI * h2(i, j, 8); return 1; }      /* a thicket, with a tree here and there */
  big = c == C_TREE || c == C_MANGROVE ? 1 : .72f; t->kind = (c == C_TREE ? h2(i >> 3, j >> 3, 5) * .6f + h2(i, j, 5) * .4f : h2(i, j, 5) * .9f) > .55f ? 3 + (int)(h2(i, j, 6) * 2.999f) : (int)(h2(i, j, 6) * 2.999f);      /* pines keep together */
  t->h = big * (t->kind > 2 ? 15 + 9 * h2(i, j, 7) : 11 + 9 * h2(i, j, 7)); t->r = t->h * (t->kind > 2 ? .17f : .30f); t->turn = 2 * PI * h2(i, j, 8); return 1;
}
int trees_in(double lat0, double lon0, double dla, double dlo, Tree **out)
{
  double kx = band(lat0 + dla / 2); int64_t i, j, i0 = floor(lon0 * kx / GAP), i1 = floor((lon0 + dlo) * kx / GAP), j0 = floor(lat0 * 111000 / GAP), j1 = floor((lat0 + dla) * 111000 / GAP); int n = 0, cap = 0, ns; float *seg; int *cell; Tree t; *out = NULL;
  ns = ground_lines(lat0, lon0, dla, dlo, &seg, &cell);
  for (j = j0 - 1; j <= j1 + 1; j++) for (i = i0 - 1; i <= i1 + 1; i++) if (tree_at(i, j, kx, &t, seg, ns, lat0 + dla / 2, lon0 + dlo / 2) && t.lat >= lat0 && t.lat < lat0 + dla && t.lon >= lon0 && t.lon < lon0 + dlo) { if (n == cap) *out = realloc(*out, (cap = cap ? 2 * cap : 64) * sizeof **out); (*out)[n++] = t; }
  free(seg); free(cell); return n;
}
/* how high the tops of the trees are over a place, for ground whose points are res apart (9 m or more) */
double canopy(double la, double lo, double res)
{
  double fade = clampd((160 - res) / 80, 0, 1); int c; if (fade <= 0) return 0;
  c = cover_at(la, lo, res); if ((c != C_TREE && c != C_MANGROVE) || (c == C_TREE && water_at(la, lo, res) > .45) || (res < 60 && near_block(la, lo, 5))) return 0;
  return fade * (13 + 5 * (noise2(lo * 88000 / 23, la * 111000 / 23) - .5) + 6 * (h2((int64_t)floor(la * 1e6), (int64_t)floor(lo * 1e6), 9) - .5));
}
/* which points of a grid of (m + 1) x (m + 1) over mx x my metres have to be clear of trees for a road to lie on the ground */
void clearings(const float *seg, int n, double mx, double my, int m, unsigned char *clear)
{
  double gx = mx / m, gy = my / m; int k, i, j; memset(clear, 0, (m + 1) * (m + 1));
  for (k = 0; k < n; k++) {
    const float *s = seg + 12 * k; double w = fmax(s[6], s[7]) + 1.42 * fmax(gx, gy); if (s[8] > 3 && !(s[8] < 6 && gy < 12)) continue;
    { int i0 = floor((fmin(s[0], s[2]) - w + mx / 2) / gx), i1 = ceil((fmax(s[0], s[2]) + w + mx / 2) / gx), j0 = floor((fmin(s[1], s[3]) - w + my / 2) / gy), j1 = ceil((fmax(s[1], s[3]) + w + my / 2) / gy);
      for (j = j0 < 0 ? 0 : j0; j <= j1 && j <= m; j++) for (i = i0 < 0 ? 0 : i0; i <= i1 && i <= m; i++) if (seg_d2(i * gx - mx / 2, j * gy - my / 2, s[0], s[1], s[2], s[3]) < w * w) clear[j * (m + 1) + i] = 1; }
  }
}

/* ---- one tree, a metre high: a trunk, and leaves as a few hundred small flat pieces, or near by each piece as the leaves or needles it stands for ---- */
static int near_, clump_; static double size_;                               /* how long one leaf is */
static float (*tv)[3]; static uint32_t *ti; static int tn, tc;
static void out(V3 a, V3 b, V3 c, uint32_t info) { V3 v[3] = { a, b, c }; int i; if (tn == tc) { tc = tc ? 2 * tc : 4096; tv = realloc(tv, tc * 36); ti = realloc(ti, tc * 4); } for (i = 0; i < 3; i++) { tv[3 * tn + i][0] = v[i].x; tv[3 * tn + i][1] = v[i].y; tv[3 * tn + i][2] = v[i].z; } ti[tn++] = info; }
static float rnd(int *s) { ++*s; return h2(*s, 77, 4); }
static void limb(V3 a, V3 b, double ra, double rb, int n)
{
  V3 d = vnorm(vsub(b, a)), u = vnorm(vcross(d, fabs(d.z) < .9 ? v3(0, 0, 1) : v3(1, 0, 0))), w = vcross(d, u); int i;
  for (i = 0; i < n; i++) { double p = 2 * PI * i / n, q = 2 * PI * (i + 1) / n; V3 e = vadd(vmul(u, cos(p)), vmul(w, sin(p))), f = vadd(vmul(u, cos(q)), vmul(w, sin(q))), a0 = vmad(a, e, ra), a1 = vmad(a, f, ra), b0 = vmad(b, e, rb), b1 = vmad(b, f, rb); out(a0, a1, b1, 0); out(a0, b1, b0, 0); }
}
static void sprig(V3 c, V3 outw, double r, int *s, int kind)                 /* one clump of them near by: leaves folded along the middle, or bundles of needles */
{
  int i, k, n = kind == 6 ? 12 : 32; uint32_t info = 1 + 2 * clump_;
  if (kind > 2 && kind < 6) {                                                /* a twig's end is a brush of needles, all from about one spot */
    for (k = 0; k < 8; k++) {
      V3 o = vmad(c, v3(rnd(s) - .5, rnd(s) - .5, rnd(s) - .5), 1.7 * r), ax = vnorm(vadd(vadd(outw, v3(0, 0, .5)), v3(rnd(s) - .5, rnd(s) - .5, rnd(s) - .5)));
      for (i = 0; i < 15; i++) { V3 d = vnorm(vadd(vmul(v3(rnd(s) - .5, rnd(s) - .5, rnd(s) - .5), 2.4), ax)), w = vnorm(vcross(d, v3(rnd(s) - .5, rnd(s) - .5, rnd(s) - .5))); double l = size_ * (.75 + .5 * rnd(s)); V3 p = vmad(o, ax, -.3 * l + .5 * l * rnd(s)); out(vmad(p, w, -l * .045), vmad(p, w, l * .045), vmad(p, d, l), info); }
    }
    return;
  }
  for (i = 0; i < n; i++) {
    V3 o = v3(rnd(s) - .5, rnd(s) - .5, rnd(s) - .5), p = vmad(vmad(c, o, 2 * r), outw, r * .3 * rnd(s)), d, u, w; double l = size_ * (.7 + .6 * rnd(s));
    d = vnorm(vadd(v3(rnd(s) - .5, rnd(s) - .5, -.35 * rnd(s)), vmul(outw, .5))); u = vnorm(vadd(vadd(outw, v3(0, 0, .8)), vmul(v3(rnd(s) - .5, rnd(s) - .5, rnd(s) - .5), 1.6))); w = vnorm(vcross(d, u)); u = vcross(w, d);
    { V3 m = vmad(p, d, l * .42), e = vmad(p, d, l); out(p, vmad(vmad(m, w, l * .31), u, l * .10), e, info); out(p, e, vmad(vmad(m, w, -l * .31), u, l * .10), info); }
  }
}
static void leaf(V3 c, V3 outw, double r, int *s)                            /* a clump: a bent diamond facing roughly outward */
{
  if (near_ >= 0) { static int q; double a = rnd(s) + rnd(s) + rnd(s) + rnd(s) + rnd(s); (void)a; q = *s * 7919; clump_++; sprig(c, outw, r, &q, near_); return; }      /* as many steps through the same row of numbers, so that the tree is the same one */
  V3 n = vnorm(vadd(outw, vmul(v3(rnd(s) - .5, rnd(s) - .5, rnd(s) - .3), 1.5))), u = vnorm(vcross(n, fabs(n.z) < .9 ? v3(0, 0, 1) : v3(1, 0, 0))), w = vcross(n, u); double a = 2 * PI * rnd(s), k = .6 + .5 * rnd(s); V3 e = vadd(vmul(u, cos(a)), vmul(w, sin(a))), f = vcross(n, e), p = vmad(c, e, r), q = vmad(vmad(c, f, r * k), n, r * .25), z = vmad(c, e, -r), y = vmad(vmad(c, f, -r * k), n, r * .25);
  out(p, q, z, 1); out(p, z, y, 1);
}
int tree_mesh(int kind, float (**v)[3], uint32_t **info)                     /* 0 1 2 broad, 3 4 5 pine, 6 a few bushes together; and 8 more for near by. Returns how many triangles */
{
  int s, i, j, k; tn = 0; near_ = kind > 7 ? kind & 7 : -1; kind &= 7; s = 100 + kind * 1000; clump_ = 0; size_ = kind == 6 ? .038 : kind < 3 ? .0140 : .0130;
  if (kind == 6) {
    static const float B[7][4] = { { 0, 0, .52f, 1 }, { .75f, .25f, .46f, .78f }, { -.55f, .62f, .44f, .84f }, { -.72f, -.42f, .48f, .68f }, { .28f, -.78f, .42f, .74f }, { 1.12f, -.42f, .30f, .48f }, { -.15f, 1.18f, .30f, .45f } };
    for (i = 0; i < 7; i++) {
      double r = B[i][2], top = B[i][3]; limb(v3(B[i][0], B[i][1], -.1), v3(B[i][0] + .05, B[i][1], top * .6), .02, .008, 4);
      for (j = 0; j < 60 + 260 * r; j++) { double u = rnd(&s), g = 2 * PI * rnd(&s), m = sqrt(1 - u * u), q = .78 + .3 * rnd(&s); V3 o = v3(m * cos(g), m * sin(g), u); leaf(v3(B[i][0] + o.x * r * q, B[i][1] + o.y * r * q, -.06 + o.z * top * q), o, .036 + .026 * rnd(&s), &s); }
    }
  } else  if (kind < 3) {
    int lobes = 9; double w = .27 + .02 * kind; limb(v3(0, 0, -.02), v3(.01, 0, .42), .022, .012, 7);
    for (i = 0; i < lobes; i++) {
      double a = 2.4 * i + rnd(&s), z = i == 0 ? .78 : .42 + .30 * rnd(&s), q = i == 0 ? 0 : w * (.45 + .25 * rnd(&s)), r = i == 0 ? .20 : .13 + .07 * rnd(&s); V3 c = v3(q * cos(a), q * sin(a), z); if (i) limb(v3(.005, 0, .22 + .15 * rnd(&s)), vmul(c, .98), .010, .004, 5);
      for (j = 0; j < 75; j++) { double u = 2 * rnd(&s) - 1, g = 2 * PI * rnd(&s), m = sqrt(1 - u * u), rr = r * (.72 + .34 * rnd(&s)); V3 o = v3(m * cos(g), m * sin(g), u * .85); leaf(vmad(c, o, rr), o, .030 + .016 * rnd(&s), &s); }
    }
  } else {
    limb(v3(0, 0, -.02), v3(.004, .004, .96), .013, .003, 7);
    for (i = 0; i < 15; i++) {
      double z = .38 + .042 * i, reach = (.17 - .009 * i) * (.8 + .4 * rnd(&s)) + .012; for (k = 0; k < 4; k++) {
        double a = 2 * PI * (k + rnd(&s) * .7) / 4 + i * 1.1; V3 e = v3(reach * cos(a), reach * sin(a), z + .015 + .02 * rnd(&s)); limb(v3(0, 0, z), e, .004, .0015, 4);
        for (j = 0; j < 9; j++) { double t = .35 + .7 * rnd(&s); V3 o = v3(rnd(&s) - .5, rnd(&s) - .5, rnd(&s) * .8 - .2); leaf(vadd(v3(e.x * t, e.y * t, z + (e.z - z) * t), vmul(o, .055)), vnorm(vadd(o, v3(0, 0, .3))), .019 + .012 * rnd(&s), &s); }
      }
    }
    for (j = 0; j < 14; j++) leaf(v3(.02 * (rnd(&s) - .5), .02 * (rnd(&s) - .5), .93 + .06 * rnd(&s)), v3(rnd(&s) - .5, rnd(&s) - .5, .6), .018, &s);
  }
  *v = tv; *info = ti; return tn;
}
