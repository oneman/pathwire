/* house.c - a whole house, or a whole length of fence, from one line in a def.
 *
 *   house X Y Z  LENGTH WIDTH EAVES RIDGE  [gable|hip|gambrel|shed] [a material] [bays=5 floors=2 dormers=3 chimneys=lr ...]
 *   chimney X Y Z  LENGTH WIDTH HEIGHT
 *   fence pickets|palings|rails|logs|gate|hedge|wall HEIGHT  X Y Z  X Y Z ...
 *
 * They leave ordinary boxes and prisms behind, so nothing that draws, measures
 * or stands on things has to know about them. A house has its ridge along x and
 * its front toward -y; its floor is a foot and a half above Z, its foundation
 * goes four feet down so that it can stand on a slope.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pw.h"

static Part *put(Def *d, int kind, int mat, uint32_t c, double x, double y, double z, double l, double w, double h)
{
  Part *p; d->part = realloc(d->part, (d->npart + 1) * sizeof *d->part); p = &d->part[d->npart++]; memset(p, 0, sizeof *p);
  p->kind = kind; p->mat = mat; p->color = c; p->ink = 0x1c1c1e; p->axis = 'z'; p->p[0] = x; p->p[1] = y; p->p[2] = z; p->s[0] = l; p->s[1] = w; p->s[2] = h; part_turn(p); return p;
}
static Part *box(Def *d, int mat, uint32_t c, double x, double y, double z, double l, double w, double h) { return put(d, P_BOX, mat, c, x, y, z, l, w, h); }
static Part *turned(Part *p, double yaw, double pitch, double roll) { p->yaw = yaw; p->pitch = pitch; p->roll = roll; part_turn(p); return p; }
/* an outline of n corners, along the axis from `from` to `to`: along x its pairs are y z, along y they are x z */
static Part *outline(Def *d, int mat, uint32_t c, char axis, double from, double to, const double *q, int n)
{
  Part *p = put(d, P_PRISM, mat, c, axis == 'x' ? from : 0, axis == 'x' ? 0 : from, 0, 0, 0, to - from); int i; double *r = malloc(2 * n * sizeof *r);
  for (i = 0; i < 2 * n; i++) r[axis == 'y' ? i ^ 1 : i] = q[i];
  p->axis = axis; part_outline(p, r, NULL, n); part_turn(p); return p;
}

static uint32_t darker(uint32_t c, double k) { return (uint32_t)((c >> 16) * k) << 16 | (uint32_t)((c >> 8 & 255) * k) << 8 | (uint32_t)((c & 255) * k); }

/* ---- the parts of a house */
typedef struct { Def *d; double L, W, E, R, floor; int mat, roof, bays, back, ends, floors, dormers, rear, plain, open, endways; uint32_t wall, shingle, trim, door, shut; const char *chim; } House;
enum { GABLE, HIP, GAMBREL, SHED };

/* a window in a wall that faces `yaw` round from -y: x y the middle of it on the wall, z its foot */
static void window(const House *h, double x, double y, double z, double w, double t, double yaw, int shut)
{
  double s = sin(yaw * RAD), c = cos(yaw * RAD); int i;
  turned(box(h->d, M_SASH, h->trim, x + s * .015, y - c * .015, z - .1, w + .2, .05, t + .2), yaw, 0, 0);
  turned(box(h->d, M_PLAIN, h->trim, x + s * .04, y - c * .04, z - .15, w + .3, .13, .05), yaw, 0, 0);
  if (shut && h->shut) for (i = -1; i < 2; i += 2) turned(box(h->d, M_BOARDS, h->shut, x + s * .02 + i * c * (w * .75 + .1), y - c * .02 + i * s * (w * .75 + .1), z - .02, w * .5, .05, t + .04), yaw, 0, 0);
}
static void door(const House *h, double x, double y, double yaw)
{
  double s = sin(yaw * RAD), c = cos(yaw * RAD), z = h->floor, w = h->plain ? .85 : 1.0, t = fmin(h->plain ? 1.85 : 2.1, h->E - z - .25), over = h->E - z - t > .75 && !h->plain ? .32 : 0; int i, n = (int)ceil((z - .02) / .19);
#define AT(o) x + s * (o), y - c * (o)
  if (t < .8) return;
  if (!h->plain) turned(box(h->d, M_PLAIN, h->trim, AT(.01), z - .02, w + .26, .04, t + over + .15), yaw, 0, 0);
  turned(box(h->d, h->plain ? M_WOOD : M_PLAIN, h->door, AT(.025), z, w, .05, t), yaw, 0, 0);
  if (!h->plain) for (i = 0; i < 6; i++) { double u = w * (i & 1 ? .22 : -.22); turned(box(h->d, M_PLAIN, darker(h->door, .8), x + s * .06 + c * u, y - c * .06 + s * u, z + (i < 2 ? .2 : i < 4 ? .2 + t * .38 : t - .38), w * .3, .03, i < 4 ? t * .3 : .26), yaw, 0, 0); }
  if (over > 0) turned(box(h->d, M_SASH, h->trim, AT(.03), z + t + .02, w, .06, over), yaw, 0, 0);
  if (!h->plain || n > 1) for (i = 0; i < n; i++) { double top = z - .02 - i * (z / n), far = .75 + .3 * i; turned(box(h->d, h->plain ? M_WOOD : M_CONCRETE, h->plain ? 0x8b7a63 : 0xb3aa9b, AT(far / 2), -.4, w + .5, far, top + .4), yaw, 0, 0); }
#undef AT
}
static double roof_z(const House *h, double y)                               /* the underside of the roof, y from the ridge */
{
  double a = h->W / 2, r = h->R - h->E; y = fabs(y);
  if (h->roof == GAMBREL) return y > a * .62 ? h->E + (a - y) / (a * .38) * r * .62 : h->R - y / (a * .62) * r * .38;
  return h->E + (a - y) / a * r;
}
static void slope(const House *h, double y0, double z0, double y1, double z1, double x0, double x1, double over, double t)      /* a slab of roof, its underside from the high edge 0 to the low one 1 and `over` past that */
{
  double dy = y1 - y0, dz = z1 - z0, l = hypot(dy, dz), up = y0 == 0 ? t * fabs(dz / dy) : 0, s = l + over + up, m = (l + over - up) / 2, side = dy < 0 ? -1 : 1, r = atan2(-dz, fabs(dy)) / RAD;
  Part *p = box(h->d, M_SHINGLES, h->shingle, (x0 + x1) / 2, y0 + dy / l * m, z0 + dz / l * m, x1 - x0, s, t); turned(p, 0, 0, -side * r);
}
static void stack(Def *d, uint32_t c, double x, double y, double z, double l, double w, double h)       /* a shaft of brick, two courses standing out near its top */
{
  box(d, M_BRICK, c, x, y, z, l, w, h); box(d, M_BRICK, darker(c, .92), x, y, z + h - .36, l + .12, w + .12, .16); box(d, M_CONCRETE, 0x6d5a50, x, y, z + h, l - .14, w - .14, .06);
}
static void chimney(const House *h, char at)
{
  int out = at == 'L' || at == 'R', side = at == 'l' || at == 'L' ? -1 : at == 'm' ? 0 : 1; double y = 0, w = h->plain ? .62 : .72, b = fmin(h->plain ? .9 : 1.35, h->W * .3), top = h->R + (h->plain ? .8 : 1.25), x = side * (h->L / 2 + (out ? w / 2 + .01 : -w / 2 - .06)), z = out ? h->E * .72 : 0, B = 0x9a5946;
  if (out) { Part *p; box(h->d, M_BRICK, B, side * (h->L / 2 + w / 2 + .01), y, -1.2, w, b * 1.7, z + 1.2); p = put(h->d, P_TAPER, M_BRICK, B, side * (h->L / 2 + w / 2 + .01), y, z, w, b * 1.7, .8); p->t[0] = w; p->t[1] = b; z += .8; }
  else if (h->roof == HIP && side) x = side * fmax(h->L / 2 - h->W / 2, h->L * .22);
  if (!out) z = h->E - .2; stack(h->d, B, x, y, z, w, b, top - z);
}
static void dormer(const House *h, double x, int side)                       /* side: -1 the front */
{
  double k = (h->R - h->E) / (h->W / 2) * (h->roof == GAMBREL ? 1.63 : 1), in = .4, y = side * (h->W / 2 - in), z = roof_z(h, y), t = 1.42, w = 1.12, r = .5, deep = fmin((t + .1) / k, h->W / 2 - in), more = fmin((t + r) / k, h->W / 2 - in), q[6];
  if (z + t + r > h->R + .1) { t = h->R + .1 - z - r; if (t < .7) return; }
  box(h->d, h->mat == M_BOARDS ? M_BOARDS : M_PLAIN, h->mat == M_BOARDS ? h->wall : h->trim, x, y - side * deep / 2, z - .3, w, deep, t + .3);
  q[0] = x - w / 2 - .14; q[1] = q[3] = z + t - .06; q[2] = x + w / 2 + .14; q[4] = x; q[5] = z + t + r;
  outline(h->d, M_SHINGLES, h->shingle, 'y', side < 0 ? y - .12 : y - more, side < 0 ? y + more : y + .12, q, 3);
  window(h, x, y + side * .01, z + .16, .72, t - .34, side < 0 ? 0 : 180, 0);
}

static void build(const House *h)
{
  double L = h->L, W = h->W, E = h->E, R = h->R, a = W / 2, r = R - E, o = h->plain ? .16 : .26, t = .09, k = r / a, st, q[14]; int i, j, s, n = 0; const char *c; Def *d = h->d;
  if (h->open) { int m = (int)fmax(1, floor(L / 3 + .5)); for (i = 0; i <= m; i++) for (s = -1; s < 2; s += 2) box(d, M_WOOD, h->wall, (i / (double)m - .5) * (L - .3), s * (a - .15), -.6, .16, .16, (h->roof == SHED && s > 0 ? R : E) + .6); }
  else if (h->mat == M_BRICK) box(d, M_BRICK, darker(h->wall, .93), 0, 0, -1.2, L + .1, W + .1, 1.2 + h->floor * .9);           /* the water table */
  else box(d, M_BRICK, 0x8d5645, 0, 0, -1.2, L - .03, W - .03, 1.2 + h->floor * .75);
  st = h->mat == M_BRICK ? 0 : h->floor * .75;                               /* where the walls begin */
  if (h->roof == HIP) {
    double b[8] = { -L / 2 - o, -a - o, L / 2 + o, -a - o, L / 2 + o, a + o, -L / 2 - o, a + o }, m = fmax(L / 2 - a, .01), g[8] = { -m, -.01, m, -.01, m, .01, -m, .01 }, *u = malloc(16 * sizeof *u); Part *p;
    if (L < W) { m = fmax(a - L / 2, .01); g[0] = g[6] = -.01; g[2] = g[4] = .01; g[1] = g[3] = -m; g[5] = g[7] = m; }
    if (!h->open) box(d, h->mat, h->wall, 0, 0, st, L, W, E - st);
    memcpy(u, b, sizeof b); memcpy(u + 8, g, sizeof g);
    p = put(d, P_LOFT, M_SHINGLES, h->shingle, 0, 0, E - .02, 0, 0, r + .06); part_outline(p, u, u + 8, 4);
    box(d, M_PLAIN, h->trim, 0, 0, E - .24, L + o * 1.3, W + o * 1.3, .22);
  } else if (h->roof == SHED) {
    double z = st, u = r / W; q[0] = -a; q[1] = z; q[2] = a; q[3] = z; q[4] = a; q[5] = R; q[6] = -a; q[7] = E; if (!h->open) outline(d, h->mat, h->wall, 'x', -L / 2, L / 2, q, 4);
    slope(h, a + .001, R, -a, R - u * W, -L / 2 - o * .6, L / 2 + o * .6, o, t);
  } else {
    n = 0;
#define TO(y, z) (q[n++] = (y), q[n++] = (z))
    TO(-a, st); TO(a, st); TO(a, E); if (h->roof == GAMBREL) TO(a * .62, E + r * .62); TO(0, R); if (h->roof == GAMBREL) TO(-a * .62, E + r * .62); TO(-a, E); if (h->open) q[1] = q[3] = E - .02; outline(d, h->mat, h->wall, 'x', -L / 2, L / 2, q, n / 2);
    for (s = -1; s < 2; s += 2) {
      double m = s * a * (h->roof == GAMBREL ? .62 : 1), zm = h->roof == GAMBREL ? E + r * .62 : E, x = L / 2 + o * .45;
      slope(h, 0, R, m, zm, -x, x, h->roof == GAMBREL ? .05 : o, t); if (h->roof == GAMBREL) slope(h, m, zm, s * a, E, -x, x, o * .8, t);
      if (!h->plain) {
        double e = o * .8; box(d, M_PLAIN, h->trim, 0, s * (a + e / 2), E - .3, L + .04, e, fmax(.3 - e * k * (h->roof == GAMBREL ? 1.6 : 1), .1));
        for (i = -1; i < 2; i += 2) for (j = 0; j < (h->roof == GAMBREL ? 2 : 1); j++) {                       /* the boards up the edge of the gable */
          double y0 = j ? m : 0, z0 = j ? zm : R, y1 = j ? s * a : m, z1 = j ? E : zm, dy = y1 - y0, dz = z1 - z0, l = hypot(dy, dz), g = atan2(-dz, fabs(dy)) / RAD, nz = fabs(dy) / l, ny = -dz / l * s;
          turned(box(d, M_PLAIN, h->trim, i * (L / 2 + .02), (y0 + y1) / 2 - ny * .17, (z0 + z1) / 2 - nz * .17, .04, l, .17), 0, 0, -s * g);
        }
      }
    }
  }
  if (h->mat == M_BOARDS && !h->plain) for (i = 0; i < 4; i++) box(d, M_PLAIN, h->trim, (i & 1 ? 1 : -1) * (L / 2 - .05), (i & 2 ? 1 : -1) * (a - .05), st, .14, .14, E - st - .05);
  if (h->open) return;
  /* windows and doors */
  st = (E - h->floor) / h->floors;
  for (s = 0; s < 2; s++) {
    int m = s ? h->back : h->bays; double y = s ? a : -a, wall = s && h->roof == SHED ? R : E, gap = L / fmax(m, 1), w = fmin(.92, gap * .48), half = h->shut ? 1 : 0;
    if (m <= 0) { if (h->plain && !s && !h->endways) door(h, 0, y, 0); goto top; }
    for (i = 0; i < m; i++) for (j = 0; j < h->floors; j++) {
      double x = (i - (m - 1) / 2.) * gap * (m > 2 ? (L - 1.1) / L : 1), z = h->floor + j * st + st * (j ? .27 : .29), t = fmin(st * .6, 1.75), dw = m & 1 ? 0 : -gap / 2;
      if (z + t > wall - .3) t = wall - .3 - z;
      if (!j && !h->endways && fabs(x - dw) < .01) { door(h, x, y, s ? 180 : 0); continue; }
      if (t > .45) window(h, x, y, z, w, t, s ? 180 : 0, half && !h->plain);
    }
top:
    m = s ? h->rear : h->dormers; for (i = 0; i < m && h->roof != SHED; i++) dormer(h, (i - (m - 1) / 2.) * (h->roof == HIP ? fmax(L - W * .55, L * .4) / m : L / (m + .35)), s ? 1 : -1);
  }
  if (h->plain && h->endways) door(h, -L / 2, 0, -90);
  for (s = -1; s < 2; s += 2) if (h->ends > 0) {
    double gap = W / h->ends; int taken = strchr(h->chim, s < 0 ? 'L' : 'R') != NULL;
    for (i = 0; i < h->ends; i++) { double y = (i - (h->ends - 1) / 2.) * gap * (h->ends > 1 ? .92 : 1); if (taken && fabs(y) < 1.4) continue; if (h->endways && s < 0 && fabs(y) < .01) door(h, -L / 2, y, -90); for (j = h->endways && s < 0 && fabs(y) < .01; j < h->floors; j++) window(h, s * L / 2, y, h->floor + j * st + st * (j ? .27 : .29), fmin(.86, gap * .5), fmin(st * .58, 1.7), s < 0 ? -90 : 90, 0); }
    if (h->roof != HIP && h->roof != SHED && r > 2.3) for (i = -1; i < 2; i += 2) window(h, s * L / 2, i * fmin(a * .3, 1.35), E + r * .14, .6, fmin(r * .3, 1.05), s < 0 ? -90 : 90, 0);           /* the garret's */
  }
  for (c = h->chim; *c; c++) if (strchr("lrmLR", *c)) chimney(h, *c);
}

int def_house(Def *d, int argc, char **argv, char *err, size_t nerr)
{
  double v[7], yaw = 0; int i, m, n = 0, from = d->npart; uint32_t c; const char *e; mpq_t q; House h = { 0 };
  h.d = d; h.mat = M_BOARDS; h.wall = 0; h.shingle = 0x6f665b; h.trim = 0xe9e3d3; h.door = 0; h.chim = ""; h.bays = h.back = h.ends = h.floors = h.rear = -1; h.floor = -1; mpq_init(q);
  for (i = 1; i < argc; i++) {
    char *a = argv[i], *k = strchr(a, '='); size_t l = k ? (size_t)(k++ - a) : 0;
#define IS(s) (l == sizeof s - 1 && !strncmp(a, s, l))
#define COLOR(s, to) if (IS(s)) { if (!color_of(k, &to)) { snprintf(err, nerr, "no such color: %s", k); goto bad; } }
    if (l) {
      COLOR("color", h.wall) else COLOR("roof", h.shingle) else COLOR("trim", h.trim) else COLOR("door", h.door) else COLOR("shutters", h.shut)
      else if (IS("yaw")) yaw = atof(k); else if (IS("bays")) h.bays = atoi(k); else if (IS("back")) h.back = atoi(k); else if (IS("ends")) h.ends = atoi(k); else if (IS("floors")) h.floors = atoi(k);
      else if (IS("dormers")) { h.dormers = atoi(k); if ((e = strchr(k, ','))) h.rear = atoi(e + 1); } else if (IS("chimneys")) h.chim = k;
      else if (IS("floor")) { if (!len_parse(k, &e, q) || *e) { snprintf(err, nerr, "floor= takes a height"); goto bad; } h.floor = mpq_get_d(q); }
      else { snprintf(err, nerr, "a house has no %.*s", (int)l, a); goto bad; }
      continue;
    }
    if (n < 7 && len_parse(a, &e, q) && !*e) { v[n++] = mpq_get_d(q); continue; }
    if (!strcmp(a, "gable")) h.roof = GABLE; else if (!strcmp(a, "hip")) h.roof = HIP; else if (!strcmp(a, "gambrel")) h.roof = GAMBREL; else if (!strcmp(a, "shed")) h.roof = SHED; else if (!strcmp(a, "open")) h.open = 1; else if (!strcmp(a, "endways")) h.endways = 1;
    else { for (m = 0; m < NMAT && strcmp(a, MAT_NAME[m]); m++) ; if (m < NMAT) h.mat = m; else if (color_of(a, &c)) h.wall = c; else { snprintf(err, nerr, "not a roof, a material or a color: %s", a); goto bad; } }
  }
  if (n != 7) { snprintf(err, nerr, "house X Y Z LENGTH WIDTH EAVES RIDGE, not %d numbers", n); goto bad; }
  h.L = v[3]; h.W = v[4]; h.E = v[5]; h.R = v[6];
  if (!(h.L > .5 && h.W > .5 && h.E > .3 && h.R > h.E && h.L < 200 && h.W < 200 && h.R < 200)) { snprintf(err, nerr, "a house this size cannot stand"); goto bad; }
  if (!h.wall) h.wall = h.mat == M_BRICK ? 0x9c5a47 : h.mat == M_BOARDS ? 0xe6e0d0 : material_color(h.mat);
  h.plain = h.bays < 0 ? h.L < 5.5 : h.bays == 0; if (h.bays < 0) h.bays = h.plain ? 0 : (int)(h.L / 5.6) * 2 + 1; if (h.back < 0) h.back = h.bays; if (h.floor < 0) h.floor = h.plain ? .15 : .45;
  if (h.floors < 1) h.floors = h.E - h.floor > 4.4 ? 2 : 1; if (h.ends < 0) h.ends = h.plain ? 0 : h.W > 5 ? 2 : 1; if (!h.door) h.door = h.plain ? 0x75614a : 0x3f4a3c;
  if (h.bays > 40) h.bays = 40; if (h.back > 40) h.back = 40; if (h.ends > 20) h.ends = 20; if (h.dormers > 40) h.dormers = 40; if (h.rear < 0 || h.rear > 40) h.rear = h.dormers; if (h.open) h.bays = h.back = h.ends = h.dormers = h.rear = 0, h.plain = 1; if (h.floors > 12) h.floors = 12;
  if (h.endways && h.ends && !(h.ends & 1)) h.ends++;
  build(&h); parts_stand(d, from, v, yaw); mpq_clear(q); return 1;
bad:
  mpq_clear(q); return 0;
}

int def_chimney(Def *d, int argc, char **argv, char *err, size_t nerr)
{
  double v[6], yaw = 0; int i, n = 0, from = d->npart; uint32_t c = 0x9a5946; const char *e; mpq_t q; mpq_init(q);
  for (i = 1; i < argc; i++) if (!strncmp(argv[i], "yaw=", 4)) yaw = atof(argv[i] + 4); else if (n < 6 && len_parse(argv[i], &e, q) && !*e) v[n++] = mpq_get_d(q); else if (!color_of(!strncmp(argv[i], "color=", 6) ? argv[i] + 6 : argv[i], &c)) break;
  mpq_clear(q); if (i < argc || n != 6 || !(v[3] > .2 && v[4] > .2 && v[5] > .5)) { snprintf(err, nerr, "chimney X Y Z LENGTH WIDTH HEIGHT"); return 0; }
  stack(d, c, 0, 0, 0, v[3], v[4], v[5]); parts_stand(d, from, v, yaw); return 1;
}

/* ---- fences */
enum { PICKETS, PALINGS, RAILS, GATE, HEDGE, WALL, LOGS, NKIND };
static Part *comb(Def *d, uint32_t c, double len, double h, double rise, const Part *same)     /* a bay of pickets, 3 in wide and 3 in apart, cut from one outline with the board along their feet */
{
  int n = (int)fmax(1, floor(len / .1524)), i, m = 0; double g = len / n, w = .0762, *q; Part *p;
  if (same) { p = put(d, P_PRISM, M_WOOD, c, 0, 0, 0, 0, 0, .02); p->axis = 'y'; p->n = same->n; p->poly = same->poly; p->tri = same->tri; p->ntri = same->ntri; return p; }
  q = malloc((5 * n + 4) * 2 * sizeof *q);
#define TO_(x, z) (q[m++] = (x), q[m++] = (z) + rise * (x) / len)
  /* round it: along the foot to the right, and back over the points */
  TO_(0, .03); TO_(len, .03); TO_(len, .15);
  for (i = n - 1; i >= 0; i--) { double x = (i + .5) * g; TO_(x + w / 2, .15); TO_(x + w / 2, h - .05); TO_(x, h); TO_(x - w / 2, h - .05); TO_(x - w / 2, .15); }
  TO_(0, .15);
  p = outline(d, M_WOOD, c, 'y', 0, .02, q, m / 2); free(q); return p;
}

static double part(double x, double y) { double v = sin(x * 12.9898 + y * 78.233) * 43758.5453; return v - floor(v); }      /* 0 to 1, and the same every time */

int def_fence(Def *d, int argc, char **argv, char *err, size_t nerr)
{
  static const char *const KIND[] = { "pickets", "palings", "rails", "gate", "hedge", "wall", "logs" }; static const uint32_t COLOR_[] = { 0xe8e4d8, 0x9a8f7c, 0x8f8473, 0xe8e4d8, 0x3f5a2c, 0x9c5a47, 0x8b7d68 };
  int kind, i, k, n = 0; double *v = malloc((argc + 1) * sizeof *v), h, thick = 0; uint32_t c; const char *e; mpq_t q;
  mpq_init(q); for (kind = 0; kind < NKIND && (argc < 2 || strcmp(argv[1], KIND[kind])); kind++) ;
  if (kind == NKIND) { snprintf(err, nerr, "fence pickets|palings|rails|logs|gate|hedge|wall HEIGHT  X Y Z  X Y Z ..."); goto bad; }
  c = COLOR_[kind];
  for (i = 2; i < argc; i++) {
    if (len_parse(argv[i], &e, q) && !*e) { v[n++] = mpq_get_d(q); continue; }
    if (!strncmp(argv[i], "thick=", 6) && len_parse(argv[i] + 6, &e, q) && !*e) { thick = mpq_get_d(q); continue; }
    if (color_of(!strncmp(argv[i], "color=", 6) ? argv[i] + 6 : argv[i], &c)) continue;
    snprintf(err, nerr, "not a length or a color: %s", argv[i]); goto bad;
  }
  if (n < 7 || (n - 1) % 3) { snprintf(err, nerr, "a fence is a height, then X Y Z for each corner"); goto bad; }
  h = v[0]; if (!(h > .2 && h < 30)) { snprintf(err, nerr, "a fence of that height cannot stand"); goto bad; }
  if (!thick) thick = kind == HEDGE ? fmin(.7, h * .7) : .33;
  for (i = 0; i + 6 < n; i += 3) {
    const double *a = v + 1 + i, *b = a + 3; double dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2], len = hypot(dx, dy), yaw = atan2(dy, dx) / RAD, ux, uy, pitch, l; int bays, last = i + 9 > n, first = -1;
    if (len < .05) continue;
    ux = dx / len; uy = dy / len; pitch = -atan2(dz, len) / RAD; bays = kind == GATE || kind == HEDGE || kind == WALL ? 1 : (int)fmax(1, floor(len / 2.44 + .6)); l = len / bays;
#define ON(s, o) a[0] + ux * (s) - uy * (o), a[1] + uy * (s) + ux * (o)
    if (kind == LOGS) {                                                      /* a palisade: split logs side by side in a trench, no two of a height, pegged to two rails behind them */
      int m = (int)fmax(1, floor(len / .2 + .5));
      for (k = 0; k < m; k++) { double s = (k + .5) * len / m, o = h * (.94 + .1 * part(a[0] + s * 7, a[1])), r = .088 + .022 * part(a[1] - s * 5, a[0]); put(d, P_CYL, M_WOOD, darker(c, .84 + .3 * part(s * 3, a[0] + a[1])), ON(s, 0), a[2] + dz * s / len - .6, r, r, o + .6)->t[0] = r * .94; }
      for (k = 0; k < 2; k++) turned(box(d, M_WOOD, darker(c, .9), ON(len / 2, .13), (a[2] + b[2]) / 2 + h * (k ? .76 : .3), hypot(len, dz), .07, .13), yaw, pitch, 0);
      continue;
    }
    if (kind == HEDGE) { turned(box(d, M_LEAVES, c, ON(len / 2, 0), (a[2] + b[2]) / 2 - .1, hypot(len, dz) + thick * .9, thick, h + .1), yaw, pitch, 0); continue; }
    if (kind == WALL) {
      turned(box(d, M_BRICK, c, ON(len / 2, 0), (a[2] + b[2]) / 2 - .6, hypot(len, dz) + thick * .98, thick, h + .6 - .1), yaw, pitch, 0);
      turned(box(d, M_BRICK, darker(c, .85), ON(len / 2, 0), (a[2] + b[2]) / 2 + h - .1, hypot(len, dz) + thick + .1, thick + .1, .1), yaw, pitch, 0); continue; }
    for (k = 0; k <= bays; k++) {
      double s = k * l, z = a[2] + dz * k / bays, t = kind == GATE ? .13 : .1; Part *p; if (k == bays && !last && kind != GATE) break;                 /* the next stretch begins with that post */
      turned(box(d, M_WOOD, c, ON(s, kind == GATE ? 0 : .07), z - .5, t, t, h + (kind == GATE ? .68 : kind == RAILS ? .54 : .44)), yaw, 0, 0);
      if (kind == GATE) { put(d, P_BALL, M_WOOD, c, ON(s, 0), z + h + .24, .085, .085, .085); }
      if (k == bays) break;
      if (kind == PALINGS) { p = box(d, M_BOARDS, c, ON(s, 0), z + h / 2, h, .025, l); turned(p, yaw, 90 + pitch, 0); for (int j = 0; j < 2; j++) turned(box(d, M_WOOD, c, ON(s + l / 2, .035), z + dz / bays / 2 + h * (j ? .75 : .2), l, .045, .09), yaw, pitch, 0); }
      else if (kind == RAILS) for (int j = 0; j < 3; j++) turned(box(d, M_WOOD, c, ON(s + l / 2, 0), z + dz / bays / 2 + h * (.22 + .33 * j) - .06, l + .1, .045, .13), yaw, pitch, 0);
      else {
        double in = kind == GATE ? .09 : 0, w = l - 2 * in; p = comb(d, c, w, h, dz / bays * w / l, first < 0 ? NULL : &d->part[first]); if (first < 0) first = d->npart - 1;
        p->p[0] = a[0] + ux * (s + in); p->p[1] = a[1] + uy * (s + in); p->p[2] = z; turned(p, yaw, 0, 0);
        for (int j = 0; j < 2; j++) turned(box(d, M_WOOD, c, ON(s + l / 2, .04), z + dz / bays / 2 + h * (j ? .68 : .26), w, .04, .08), yaw, pitch, 0);
        if (kind == GATE) turned(box(d, M_WOOD, c, ON(s + l / 2, .045), z + .2 + (h * .68 - .2) / 2, hypot(w, h * .62), .03, .08), yaw, -atan2(h * .62, w) / RAD, 0);
      }
    }
  }
  free(v); mpq_clear(q); return 1;
bad:
  free(v); mpq_clear(q); return 0;
}
