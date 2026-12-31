/* ent.c - definitions (what a thing is) and entities (one of them, somewhere).
 *
 * A standard object is just a definition that gets copied a lot. An entity is
 * a list of key=value facts, any you like; the ones listed in ent_work_out
 * place it, turn it, stretch it and colour it, the rest are kept and shown.
 * What lies on what is in touch.c.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "pw.h"

Def *defs; int ndefs; Ent *ents; int nents, sel = -1, ents_version;
const char *const MAT_NAME[NMAT] = { "plain", "steel", "brick", "concrete", "asphalt", "wood", "glass", "windows", "marble", "rubber", "paper", "lattice", "boards", "shingles", "sash", "leaves", "glow" };
static const uint32_t MAT_COLOR[NMAT] = { 0xc8c8c4, 0xb9bec4, 0x9c4f3c, 0xa8a59c, 0x4a4b4e, 0xb98a55, 0x7fa3b5, 0xb8aa98, 0xe9e6de, 0x26262a, 0xf4f2ea, 0x8a8f96, 0xe6e0d0, 0x6f665b, 0xe9e3d3, 0x3f5a2c, 0xff2a1a };
uint32_t material_color(int mat) { return MAT_COLOR[mat]; }
static const struct { const char *n; uint32_t c; } COLOR[] = {
  { "white", 0xf2f2ee }, { "black", 0x1c1c1e }, { "grey", 0x8c8f92 }, { "gray", 0x8c8f92 }, { "silver", 0xc3c7cb }, { "red", 0xb8252c }, { "green", 0x1f7a4a },
  { "blue", 0x1f4fa3 }, { "yellow", 0xf2c230 }, { "orange", 0xe5701f }, { "brown", 0x6e4a2f }, { "tan", 0xcdb48a }, { "navy", 0x1b2a49 }, { "gold", 0xd4a537 },
  { "copper", 0xb06a43 }, { "verdigris", 0x6fa08c }, { "cream", 0xefe6d0 }, { "haze", 0x8b959c }, { "schoolbus", 0xf0a81c }, { "hiviz", 0xc6e02a }, { "sky", 0x7fb4e0 }, { "pink", 0xe59ab0 },
};

int color_of(const char *s, uint32_t *c)
{
  size_t i; char *e;
  if (*s == '#') { *c = strtoul(s + 1, &e, 16); return !*e && e > s + 1; }
  for (i = 0; i < sizeof COLOR / sizeof *COLOR; i++) if (!strcasecmp(s, COLOR[i].n)) { *c = COLOR[i].c; return 1; }
  return 0;
}

int def_find(const char *n) { int i; for (i = 0; i < ndefs; i++) if (!strcasecmp(defs[i].name, n)) return i; return -1; }
int ent_find(const char *n) { int i; for (i = 0; i < nents; i++) if (!strcasecmp(ents[i].name, n)) return i; return -1; }

/* ---- definitions ---- */
static int runs(const Part *p) { return p->kind == P_CYL || p->kind == P_PRISM || p->kind == P_LOFT; }
void part_turn(Part *p)                   /* turned axes: roll about x, pitch about y, then yaw about z */
{
  double cy = cos(p->yaw * RAD), sy = sin(p->yaw * RAD), cp = cos(p->pitch * RAD), sp = sin(p->pitch * RAD), cr = cos(p->roll * RAD), sr = sin(p->roll * RAD);
  p->bx = v3(cy * cp, sy * cp, -sp);
  p->by = v3(cy * sp * sr - sy * cr, sy * sp * sr + cy * cr, cp * sr);
  p->bz = v3(cy * sp * cr + sy * sr, sy * sp * cr - cy * sr, cp * cr);
  if (runs(p) && p->axis == 'x') { V3 t = p->bx; p->bx = p->by; p->by = p->bz; p->bz = t; }
  if (runs(p) && p->axis == 'y') { V3 t = p->by; p->by = p->bx; p->bx = p->bz; p->bz = t; }
}

static double outline_area(const double *r, int n) { double a = 0; int i; for (i = 0; i < n; i++) { int j = (i + 1) % n; a += r[2*i] * r[2*j+1] - r[2*j] * r[2*i+1]; } return a / 2; }
static void outline_fill(const double *r, int n, unsigned short **tri, int *ntri)   /* into triangles; one that has shrunk to a line or a point has none */
{
  Block b; int ring[2] = { 0, n }, i; if (!(outline_area(r, n) > 1e-12)) return;
  memset(&b, 0, sizeof b); b.nring = 1; b.n = n; b.ring = ring; b.pt = malloc(2 * n * sizeof *b.pt);
  for (i = 0; i < 2 * n; i++) b.pt[i] = r[i];
  block_triangulate(&b); *tri = b.tri; *ntri = b.ntri; free(b.pt);
}

void part_outline(Part *p, double *r, double *top, int n)                    /* a prism's, or a loft's two: x y pairs in its own axes, either way round; top follows r in memory. The part keeps them */
{
  int i, k, m = top ? 2 : 1; p->n = n; p->poly = r; p->top = top;
  if (outline_area(r, n) + (m > 1 ? outline_area(top, n) : 0) < 0) for (k = 0; k < m; k++) for (i = 0; i < n / 2; i++) { double *u = r + 2 * (k * n + i), *v = r + 2 * (k * n + n - 1 - i), x = u[0], y = u[1]; u[0] = v[0]; u[1] = v[1]; v[0] = x; v[1] = y; }
  outline_fill(p->poly, n, &p->tri, &p->ntri); if (m > 1) outline_fill(p->top, n, &p->ttri, &p->ntop);
}

Part *part_parse(int argc, char **argv, char *err, size_t nerr)
{
  static const struct { const char *n; int kind, min, max; } K[] = { { "box", P_BOX, 6, 6 }, { "taper", P_TAPER, 8, 8 }, { "cyl", P_CYL, 5, 6 }, { "ball", P_BALL, 4, 6 }, { "prism", P_PRISM, 8, 400 }, { "board", P_BOARD, 6, 6 }, { "loft", P_LOFT, 14, 400 } };
  Part *p = calloc(1, sizeof *p); mpq_t *q = NULL; int i, k, nq = 0, colored = 0; const char *e;
  for (i = 0; i < 3; i++) { mpq_init(p->qp[i]); mpq_init(p->qs[i]); }
  mpq_init(p->qt[0]); mpq_init(p->qt[1]);
  for (k = 0; k < 7 && strcmp(argv[0], K[k].n); k++) ;
  if (k == 7) { snprintf(err, nerr, "no such shape: %s", argv[0]); goto bad; }
  p->kind = K[k].kind; p->ink = 0x1c1c1e; p->axis = p->kind == P_BOARD ? 'y' : 'z';
  q = calloc(argc, sizeof *q); for (i = 0; i < argc; i++) mpq_init(q[i]);
  for (i = 1; i < argc; i++) {
    char *a = argv[i], *v = strchr(a, '='); uint32_t c; int m;
    if (v && v > a) {
      size_t n = v++ - a;
#define IS(s) (n == sizeof s - 1 && !strncmp(a, s, n))
      if (IS("color")) { if (!color_of(v, &p->color)) { snprintf(err, nerr, "no such color: %s", v); goto bad; } colored = 1; }
      else if (IS("ink")) { if (!color_of(v, &p->ink)) { snprintf(err, nerr, "no such color: %s", v); goto bad; } }
      else if (IS("yaw")) p->yaw = atof(v); else if (IS("pitch")) p->pitch = atof(v); else if (IS("roll")) p->roll = atof(v);
      else if (IS("axis")) p->axis = *v;
      else if (IS("text")) p->text = strdup(v);
      else if (IS("narrow")) { p->narrow = atof(v); if (!(p->narrow > .05 && p->narrow < 20)) { snprintf(err, nerr, "narrow= takes a number like 0.5"); goto bad; } }
      else if (IS("rule")) p->rule = !strcmp(v, "in") ? 1 : !strcmp(v, "mm") ? 2 : !strcmp(v, "yd") ? 3 : 0;
      else { snprintf(err, nerr, "a shape has no %.*s", (int)n, a); goto bad; }
      continue;
    }
    if (len_parse(a, &e, q[nq]) && !*e) { nq++; continue; }
    for (m = 0; m < NMAT && strcmp(a, MAT_NAME[m]); m++) ;
    if (m < NMAT) p->mat = m;
    else if (color_of(a, &c)) { p->color = c; colored = 1; }
    else { snprintf(err, nerr, "not a length, a material or a color: %s", a); goto bad; }
  }
  if (nq < K[k].min || nq > K[k].max || (p->kind == P_PRISM && nq & 1)) { snprintf(err, nerr, "%s takes %d numbers, not %d", K[k].n, K[k].min, nq); goto bad; }
  if (p->kind == P_LOFT && (nq - 2) % 4) { snprintf(err, nerr, "a loft needs as many corners at the top as at the bottom"); goto bad; }
  if (!colored) p->color = MAT_COLOR[p->mat];
#define QP(d, s) (mpq_set(p->qp[d], q[s]))
#define QS(d, s) (mpq_set(p->qs[d], q[s]))
  if (p->kind == P_PRISM || p->kind == P_LOFT) {
    int m = p->kind == P_LOFT ? 2 : 1, n = (nq - 2) / 2 / m, along = p->axis == 'x' ? 0 : p->axis == 'y' ? 1 : 2; double *r = malloc(2 * n * m * sizeof *r);
    QP(along, 0); QS(2, 1);
    for (i = 0; i < 2 * n * m; i++) r[along == 1 ? i ^ 1 : i] = mpq_get_d(q[i + 2]);                       /* along y the pairs are x z, which is left-handed */
    part_outline(p, r, m > 1 ? r + 2 * n : NULL, n);
  } else {
    QP(0, 0); QP(1, 1); QP(2, 2);
    if (p->kind == P_CYL) { QS(0, 3); QS(1, 3); QS(2, 4); mpq_set(p->qt[0], q[nq > 5 ? 5 : 3]); }
    else if (p->kind == P_BALL) { QS(0, 3); QS(1, nq > 4 ? 4 : 3); QS(2, nq > 5 ? 5 : 3); }
    else { QS(0, 3); QS(1, 4); QS(2, 5); if (p->kind == P_TAPER) { mpq_set(p->qt[0], q[6]); mpq_set(p->qt[1], q[7]); } }
  }
  for (i = 0; i < 3; i++) { p->p[i] = mpq_get_d(p->qp[i]); p->s[i] = mpq_get_d(p->qs[i]); }
  p->t[0] = mpq_get_d(p->qt[0]); p->t[1] = mpq_get_d(p->qt[1]);
  for (i = 0; i < argc; i++) mpq_clear(q[i]);
  free(q); part_turn(p);
  return p;
bad:
  if (q) { for (i = 0; i < argc; i++) mpq_clear(q[i]); free(q); }
  for (i = 0; i < 3; i++) { mpq_clear(p->qp[i]); mpq_clear(p->qs[i]); }
  mpq_clear(p->qt[0]); mpq_clear(p->qt[1]); free(p->text); free(p);
  return NULL;
}

/* the text on a board, and how wide the board has to be for it when its width is 0 */
void board_fit(const Part *p, const Ent *e, double *w, int *cols, int *rows, const char **text)
{
  const char *t = p->text ? p->text : "", *s; int c = 0; double h = p->axis == 'z' ? p->s[1] : p->s[2];
  if (!strcmp(t, "@text")) t = e && e->text ? e->text : "";
  if (!strcmp(t, "@")) t = e && e->text ? e->text : e && e->label ? e->label : e ? e->name : "sign";
  for (*cols = 0, *rows = 1, s = t; *s; s++) if (*s == '|') { ++*rows; c = 0; } else if (++c > *cols) *cols = c;    /* | starts a new line */
  if (!*cols) *cols = 1;
  *text = t; *w = p->s[0] > 0 ? p->s[0] : h * .84 / *rows * (*cols * 8 + 6) / 12;
}

/* a part's box in its object's axes */
static void part_box(const Part *p, const Ent *e, V3 *lo, V3 *hi)
{
  double ax = p->s[0] / 2, ay = p->s[1] / 2, z0 = 0, z1 = p->s[2], x0, x1, y0, y1; int i;
  if (p->kind == P_BOARD) { int c, r; const char *t; double w; board_fit(p, e, &w, &c, &r, &t); ax = w / 2; }
  if (p->kind == P_TAPER) { ax = fmax(ax, p->t[0] / 2); ay = fmax(ay, p->t[1] / 2); }
  if (p->kind == P_CYL) ax = ay = fmax(p->s[0], p->t[0]);
  if (p->kind == P_BALL) { ax = p->s[0]; ay = p->s[1]; z0 = -p->s[2]; }
  x0 = -ax; x1 = ax; y0 = -ay; y1 = ay;
  if (p->kind == P_PRISM || p->kind == P_LOFT) { x0 = y0 = 1e30; x1 = y1 = -1e30; for (i = 0; i < (p->top ? 2 : 1) * p->n; i++) { x0 = fmin(x0, p->poly[2*i]); x1 = fmax(x1, p->poly[2*i]); y0 = fmin(y0, p->poly[2*i+1]); y1 = fmax(y1, p->poly[2*i+1]); } }
  *lo = v3(1e30, 1e30, 1e30); *hi = v3(-1e30, -1e30, -1e30);
  for (i = 0; i < 8; i++) {
    double x = i & 1 ? x1 : x0, y = i & 2 ? y1 : y0, z = i & 4 ? z1 : z0; V3 c = v3(p->p[0], p->p[1], p->p[2]);
    c = vmad(vmad(vmad(c, p->bx, x), p->by, y), p->bz, z);
    lo->x = fmin(lo->x, c.x); lo->y = fmin(lo->y, c.y); lo->z = fmin(lo->z, c.z); hi->x = fmax(hi->x, c.x); hi->y = fmax(hi->y, c.y); hi->z = fmax(hi->z, c.z);
  }
}

static void def_box(const Def *d, const Ent *e, double lo[3], double hi[3])
{
  int i, k; V3 a, b; lo[0] = lo[1] = lo[2] = 1e30; hi[0] = hi[1] = hi[2] = -1e30;
  for (i = 0; i < d->npart; i++) { part_box(&d->part[i], e, &a, &b); for (k = 0; k < 3; k++) { lo[k] = fmin(lo[k], (&a.x)[k]); hi[k] = fmax(hi[k], (&b.x)[k]); } }
  if (!d->npart) for (k = 0; k < 3; k++) lo[k] = hi[k] = 0;
}

Def *def_begin(const char *name, const char *about)
{
  int i = def_find(name); Def *d;
  if (i < 0) { defs = realloc(defs, (ndefs + 1) * sizeof *defs); i = ndefs++; memset(&defs[i], 0, sizeof *defs); }
  d = &defs[i];
  free(d->about); free(d->part); free(d->ord); free(d->src); d->part = NULL; d->ord = NULL; d->npart = 0; d->level = 0; d->src = NULL;
  snprintf(d->name, sizeof d->name, "%s", name); d->about = strdup(about ? about : "");
  return d;
}
void def_add(Def *d, Part *p) { d->part = realloc(d->part, (d->npart + 1) * sizeof *d->part); d->part[d->npart++] = *p; free(p); }
static V3 yawed(V3 a, double c, double s) { return v3(a.x * c - a.y * s, a.x * s + a.y * c, a.z); }
void parts_stand(Def *d, int from, const double at[3], double yaw)           /* moves the shapes from there on: turned about 0 0 0, and that put at `at` */
{
  double c = cos(yaw * RAD), s = sin(yaw * RAD); int k;
  for (k = from; k < d->npart; k++) {
    Part *p = &d->part[k]; V3 m = yawed(v3(p->p[0], p->p[1], p->p[2]), c, s);
    p->p[0] = at[0] + m.x; p->p[1] = at[1] + m.y; p->p[2] = at[2] + m.z; p->yaw += yaw; p->bx = yawed(p->bx, c, s); p->by = yawed(p->by, c, s); p->bz = yawed(p->bz, c, s);
  }
}
int def_use(Def *d, int argc, char **argv, char *err, size_t nerr)          /* the shapes of another definition, stood where this one wants them */
{
  double at[3], yaw = 0; mpq_t q; const char *e; int i, n = 0, j = argc > 1 ? def_find(argv[1]) : -1;
  if (argc < 2) { snprintf(err, nerr, "use NAME X Y Z [yaw=]"); return 0; }
  if (j < 0) { snprintf(err, nerr, "nothing is called %s to use here", argv[1]); return 0; }
  if (j >= d - defs) { snprintf(err, nerr, "%s has to be there before what uses it", argv[1]); return 0; }     /* or a saved world could not be read back */
  mpq_init(q);
  for (i = 2; i < argc; i++) {
    if (!strncmp(argv[i], "yaw=", 4)) yaw = atof(argv[i] + 4);
    else if (n < 3 && len_parse(argv[i], &e, q) && !*e) at[n++] = mpq_get_d(q);
    else break;
  }
  mpq_clear(q); if (i < argc || n != 3) { snprintf(err, nerr, "use NAME X Y Z [yaw=]"); return 0; }
  i = d->npart; d->part = realloc(d->part, (i + defs[j].npart) * sizeof *d->part);
  if (defs[j].npart) memcpy(d->part + i, defs[j].part, defs[j].npart * sizeof *d->part);                /* outlines and words are shared: a part never lets go of its own */
  d->npart += defs[j].npart; parts_stand(d, i, at, yaw);
  return 1;
}
static void near_together(const Part *p, int *o, int n)                      /* in halves, across the longest way, down to 16 */
{
  V3 lo = v3(1e30, 1e30, 1e30), hi = v3(-1e30, -1e30, -1e30), s; int i, j, a, l = 0, r = n - 1, k = n <= 128 ? (n + 16) / 32 * 16 : (n + 64) / 128 * 64;
  if (n <= 16) return;
  if (k < 16) k = 16;
  for (i = 0; i < n; i++) { V3 m = p[o[i]].mid; lo = v3(fmin(lo.x, m.x), fmin(lo.y, m.y), fmin(lo.z, m.z)); hi = v3(fmax(hi.x, m.x), fmax(hi.y, m.y), fmax(hi.z, m.z)); }
  s = vsub(hi, lo); a = s.x >= s.y && s.x >= s.z ? 0 : s.y >= s.z ? 1 : 2;
#define KEY(i) ((&p[o[i]].mid.x)[a])
  while (l < r) {                                                            /* the k lowest to the front */
    double q = KEY((l + r) / 2); i = l; j = r;
    while (i <= j) { while (KEY(i) < q) i++; while (KEY(j) > q) j--; if (i <= j) { int t = o[i]; o[i++] = o[j]; o[j--] = t; } }
    if (k <= j) r = j; else if (k >= i) l = i; else break;
  }
#undef KEY
  near_together(p, o, k); near_together(p, o + k, n - k);
}
void def_end(Def *d)
{
  int i, j, n, best = 0; V3 a, b;
  for (i = 0; i < d->npart; i++) { Part *p = &d->part[i]; part_box(p, NULL, &a, &b); p->mid = vmul(vadd(a, b), .5); p->rad = vlen(vsub(b, a)) / 2; n = p->kind == P_BOARD && !(p->s[0] > 0);
    if (n) { p->rad = 1e15; p->lo = v3(-1e15, -1e15, -1e15); p->hi = v3(1e15, 1e15, 1e15); } else { V3 m = v3(1e-6, 1e-6, 1e-6); p->lo = vsub(a, m); p->hi = vadd(b, m); } }     /* a board that fits its text may be any width */
  for (i = 0; i < d->npart; i++) { if (i && d->part[i].color == d->part[i - 1].color && d->part[i].mat == d->part[i - 1].mat) continue; for (n = j = 0; j < d->npart; j++) n += d->part[j].color == d->part[i].color; if (d->part[i].mat != M_RUBBER && d->part[i].mat != M_GLASS && n > best) { best = n; d->main = d->part[i].color; } }
  d->ord = realloc(d->ord, (d->npart + 1) * sizeof *d->ord); for (i = 0; i < d->npart; i++) d->ord[i] = i;
  near_together(d->part, d->ord, d->npart);
  def_box(d, NULL, d->lo, d->hi); d->r = sqrt(pow(d->hi[0] - d->lo[0], 2) + pow(d->hi[1] - d->lo[1], 2) + pow(d->hi[2] - d->lo[2], 2)) / 2; ents_version++;
}

/* ---- entities ---- */
const char *ent_get(const Ent *e, const char *k) { int i; for (i = 0; i < e->nkv; i++) if (!strcmp(e->kv[i].k, k)) return e->kv[i].v; return NULL; }
void ent_put(Ent *e, const char *k, const char *v)
{
  int i;
  for (i = 0; i < e->nkv; i++) if (!strcmp(e->kv[i].k, k)) break;
  if (!v || !*v) {
    if (i < e->nkv) { free(e->kv[i].k); free(e->kv[i].v); memmove(e->kv + i, e->kv + i + 1, (e->nkv - i - 1) * sizeof *e->kv); e->nkv--; }
    return;
  }
  if (i == e->nkv) { e->kv = realloc(e->kv, (e->nkv + 1) * sizeof *e->kv); e->kv[e->nkv].k = strdup(k); e->kv[e->nkv++].v = strdup(v); }
  else { char *n = strdup(v); free(e->kv[i].v); e->kv[i].v = n; }
}

int ent_new(const char *def, const char *name)
{
  Ent *e; int d = def_find(def), i;
  if (d < 0) return -1;
  ents = realloc(ents, (nents + 1) * sizeof *ents); e = &ents[nents]; memset(e, 0, sizeof *e);
  e->def = d; geo_init(&e->geo); fix_init(&e->fix);
  if (name && *name) snprintf(e->name, sizeof e->name, "%s", name);
  else for (i = 1; ; i++) { snprintf(e->name, sizeof e->name, "%s_%d", defs[d].name, i); if (ent_find(e->name) == -1) break; }
  ents_version++;
  return nents++;
}

void ent_del(int i)
{
  Ent *e = &ents[i]; int k;
  for (k = 0; k < e->nkv; k++) { free(e->kv[k].k); free(e->kv[k].v); }
  free(e->kv); geo_free(&e->geo); fix_free(&e->fix);
  memmove(e, e + 1, (nents - i - 1) * sizeof *e); nents--;
  if (sel == i) sel = -1; else if (sel > i) sel--;
  ents_version++;
}
void ents_clear(void) { while (nents) ent_del(nents - 1); sel = -1; }

static unsigned round_;                   /* which working out this is, so that a pile is done once, from the bottom up */
static void work_out(Ent *e)
{
  Def *d = &defs[e->def]; const char *s; double lo[3], hi[3], la, lo_, L, W, c, n, cy, sy; int level, i, j, held = 0; Enu f; V3 up, x, y, top;
  if (e->round == round_) return;
  e->round = round_;
  e->link = !strcmp(d->name, "link"); e->a = (char *)ent_get(e, "a"); e->b = (char *)ent_get(e, "b");
  e->label = ent_get(e, "label"); e->text = ent_get(e, "text");
  if (!(s = ent_get(e, "lat")) || mpf_set_str(e->geo.lat, s, 10)) mpf_set_ui(e->geo.lat, 0);
  if (!(s = ent_get(e, "lon")) || mpf_set_str(e->geo.lon, s, 10)) mpf_set_ui(e->geo.lon, 0);
  e->yaw = (s = ent_get(e, "yaw")) ? atof(s) : 0; e->pitch = (s = ent_get(e, "pitch")) ? atof(s) : 0; e->roll = (s = ent_get(e, "roll")) ? atof(s) : 0;
  e->show = len_d(ent_get(e, "show"), 0); e->clear = len_d(ent_get(e, "clear"), 0); e->close = (s = ent_get(e, "trees")) && !strcmp(s, "close");
  e->hascolor = (s = ent_get(e, "color")) && color_of(s, &e->color); e->hide = (s = ent_get(e, "hide")) && atoi(s);
  level = (s = ent_get(e, "level")) ? atoi(s) : d->level;
  /* size: how big it comes out overall. scale: how many times bigger. */
  def_box(d, e, lo, hi); e->sc[0] = e->sc[1] = e->sc[2] = 1;
  if ((s = ent_get(e, "size"))) { char b[64]; int k = 0, m; for (i = 0; i < 3 && sscanf(s + k, "%63s%n", b, &m) == 1; i++, k += m) { double v = len_d(b, 0); if (v > 0 && hi[i] > lo[i]) e->sc[i] = v / (hi[i] - lo[i]); } }
  else if ((s = ent_get(e, "scale"))) { i = sscanf(s, "%lf %lf %lf", &e->sc[0], &e->sc[1], &e->sc[2]); if (i < 2) e->sc[1] = e->sc[2] = e->sc[0]; }
  for (i = 0; i < 3; i++) { if (!(fabs(e->sc[i]) > 1e-9)) e->sc[i] = 1; lo[i] *= e->sc[i]; hi[i] *= e->sc[i]; }

  la = mpf_get_d(e->geo.lat); lo_ = mpf_get_d(e->geo.lon); f = enu_at(la, lo_); L = hi[0] - lo[0]; W = hi[1] - lo[1];
  cy = cos(e->yaw * RAD); sy = sin(e->yaw * RAD);
  x = vadd(vmul(f.e, cy), vmul(f.n, -sy)); y = vadd(vmul(f.e, sy), vmul(f.n, cy)); up = f.u;      /* yaw: the bearing its y axis points along */
  c = ground(la, lo_, .01);
  s = ent_get(e, "msl"); e->agl = !s;
  if (e->agl && (s = ent_get(e, "on"))) {                   /* on=: it lies on that, wherever that has got to; if that is not under it, on the ground */
    double h; i = ent_find(s);
    if (i >= 0 && &ents[i] != e) { work_out(&ents[i]); held = ent_top(&ents[i], la, lo_, (s = ent_get(e, "up")) ? mpf_get_d(ents[i].geo.alt) + len_d(s, 0) : INFINITY, &h, &top); } else if (i < 0 && !strcmp(s, "roof")) { held = roof_top(la, lo_, &h); top = f.u; }
    if (held) { c = h + 2e-5; if (!level) { x = vnorm(vmad(x, top, -vdot(x, top))); y = vcross(top, x); up = top; } }
  }
  if (e->agl && !held && (s = ent_get(e, "on")) && !strcmp(s, "bridge") && ent_find(s) < 0 && deck_top(la, lo_, &c, &top)) { held = 1; c += 2e-5; if (!level) { x = vnorm(vmad(x, top, -vdot(x, top))); y = vcross(top, x); up = top; } }
  if (e->agl) {
    double ky = m_per_lat(la), kx = m_per_lon(la), lift = 0; s = ent_get(e, "alt");
    if (!level && !held && L > 0) {                                  /* lie along the ground, and clear of every bump under it */
      double g[5][5], sx, sy_;
      for (i = 0; i < 5; i++) for (j = 0; j < 5; j++) {
        double px = lo[0] + L * i / 4, py = lo[1] + W * j / 4, E = px * cy + py * sy, N = -px * sy + py * cy;
        g[i][j] = ground(la + N / ky, lo_ + E / kx, .01);
      }
      sx = (g[4][2] - g[0][2]) / fmax(L, 1e-9); sy_ = (g[2][4] - g[2][0]) / fmax(W, 1e-9);
      for (i = 0; i < 5; i++) for (j = 0; j < 5; j++) lift = fmax(lift, g[i][j] - c - sx * (lo[0] + L * i / 4) - sy_ * (lo[1] + W * j / 4));
      x = vnorm(vmad(x, up, sx)); y = vmad(y, up, sy_); up = vnorm(vcross(x, y)); y = vcross(up, x); c += lift + 2e-5;
    }
    mpf_set_d(e->geo.alt, c + len_d(s, 0)); e->gz = c;
  } else { mpf_set_d(e->geo.alt, len_d(s, 0)); e->gz = c; }
  if (e->pitch) { double k = cos(e->pitch * RAD), t = sin(e->pitch * RAD); V3 a = y; y = vadd(vmul(a, k), vmul(up, t)); up = vadd(vmul(up, k), vmul(a, -t)); }   /* pitch: its y end up */
  if (e->roll) { double k = cos(e->roll * RAD), t = sin(e->roll * RAD); V3 a = x; x = vadd(vmul(a, k), vmul(up, -t)); up = vadd(vmul(up, k), vmul(a, t)); }
  e->bx = x; e->by = y; e->bz = up;
  fix_of_geo(&e->fix, &e->geo);
  e->mid = vmad(vmad(vmul(x, (lo[0] + hi[0]) / 2), y, (lo[1] + hi[1]) / 2), up, (lo[2] + hi[2]) / 2);
  n = 0; for (i = 0; i < 3; i++) n += (hi[i] - lo[i]) * (hi[i] - lo[i]);
  e->r = sqrt(n) / 2;
}

void ent_work_out(Ent *e) { round_++; work_out(e); }

void ents_work_out(void)
{
  int i, j; round_++;
  for (i = 0; i < nents; i++) work_out(&ents[i]);
  for (i = 0; i < nblocks; i++) blocks[i].hide = !(blocks[i].h > 0);
  for (j = 0; j < nents; j++) if (ents[j].clear > 0) {        /* clear=60m: this stands in for the plain buildings round it */
    double la = mpf_get_d(ents[j].geo.lat), lo = mpf_get_d(ents[j].geo.lon), kx = m_per_lon(la), ky = m_per_lat(la);
    for (i = 0; i < nblocks; i++) if (hypot((blocks[i].lon - lo) * kx, (blocks[i].lat - la) * ky) < ents[j].clear) blocks[i].hide = 1;
  }
}
