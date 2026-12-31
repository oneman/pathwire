/* touch.c - what lies on what: a sheet of paper on a table, a table on a roof.
 *
 * A thing with on=NAME lies on top of NAME at its own latitude and longitude, or
 * on the ground if NAME is not under it. How high that is is worked out afresh
 * each time, so it holds when the ground is measured better or the table moves.
 * That is NAME's top, unless up= says how far up NAME it is: a deck under a mast.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "pw.h"

/* where the line o + t d goes through a triangle */
static int pierces(V3 a, V3 b, V3 c, V3 o, V3 d, double *t)
{
  V3 u = vsub(b, a), v = vsub(c, a), w = vsub(o, a), p = vcross(d, v), q = vcross(w, u); double k = vdot(u, p), x, y;
  if (fabs(k) < 1e-14 * vlen(u) * vlen(v) * vlen(d)) return 0;
  x = vdot(w, p) / k; y = vdot(d, q) / k; if (x < -1e-9 || y < -1e-9 || x + y > 1 + 1e-9) return 0;
  *t = vdot(v, q) / k;
  return 1;
}

/* where the line o + t d is inside a part, o and d in the part's own axes */
static int through(const Part *p, const Ent *e, V3 o, V3 d, double *in, double *out)
{
  double t0 = -1e30, t1 = 1e30, x = p->s[0] / 2, y = p->s[1] / 2, h = p->s[2], a, b, c, k, q; int i;
#define CUT(o_, d_) do { double p_ = (o_), q_ = (d_); if (fabs(q_) < 1e-300) { if (p_ > 0) return 0; } else if (q_ > 0) t1 = fmin(t1, -p_ / q_); else t0 = fmax(t0, -p_ / q_); } while (0)     /* keep o + t d <= 0 */
  if (p->kind == P_BALL) { o.x /= p->s[0]; d.x /= p->s[0]; o.y /= p->s[1]; d.y /= p->s[1]; o.z /= h; d.z /= h; a = vdot(d, d); b = vdot(o, d); c = vdot(o, o) - 1; if ((q = b * b - a * c) < 0) return 0; q = sqrt(q); *in = (-b - q) / a; *out = (-b + q) / a; return 1; }
  if (p->kind == P_PRISM) {                                                  /* it need not be convex: first and last of everything it goes through */
    t0 = 1e30; t1 = -1e30;
#define MEETS(t) do { double t_ = (t); t0 = fmin(t0, t_); t1 = fmax(t1, t_); } while (0)
    for (i = 0; i < 2 && fabs(d.z) > 1e-300; i++) { double t = ((i ? h : 0) - o.z) / d.z, X = o.x + d.x * t, Y = o.y + d.y * t; int j, n = 0; for (j = 0; j < p->n; j++) { const double *u = p->poly + 2 * j, *v = p->poly + 2 * ((j + 1) % p->n); if ((u[1] > Y) != (v[1] > Y) && X < (v[0] - u[0]) * (Y - u[1]) / (v[1] - u[1]) + u[0]) n ^= 1; } if (n) MEETS(t); }
    for (i = 0; i < p->n; i++) { const double *u = p->poly + 2 * i, *v = p->poly + 2 * ((i + 1) % p->n); double ex = v[0] - u[0], ey = v[1] - u[1], w = d.x * ey - d.y * ex, t, s; if (fabs(w) < 1e-12 * hypot(ex, ey)) continue; t = ((u[0] - o.x) * ey - (u[1] - o.y) * ex) / w; s = ((u[0] - o.x) * d.y - (u[1] - o.y) * d.x) / w; if (s >= 0 && s <= 1 && o.z + d.z * t >= 0 && o.z + d.z * t <= h) MEETS(t); }
    *in = t0; *out = t1; return t1 >= t0;
  }
  if (p->kind == P_LOFT) {                                                   /* the same triangles it is drawn with */
    double t; t0 = 1e30; t1 = -1e30;
    for (i = 0; i < p->n; i++) {
      const double *u = p->poly + 2 * i, *v = p->poly + 2 * ((i + 1) % p->n), *r = p->top + 2 * i, *s = p->top + 2 * ((i + 1) % p->n); V3 A = v3(u[0], u[1], 0), C = v3(v[0], v[1], 0), G = v3(s[0], s[1], h), E = v3(r[0], r[1], h);
      if (pierces(A, C, G, o, d, &t)) MEETS(t);
      if (pierces(A, G, E, o, d, &t)) MEETS(t);
    }
    for (i = 0; i < p->ntri + p->ntop; i++) { int up = i >= p->ntri; const unsigned short *k3 = up ? p->ttri + 3 * (i - p->ntri) : p->tri + 3 * i; const double *r = up ? p->top : p->poly; double z = up ? h : 0; if (pierces(v3(r[2*k3[0]], r[2*k3[0]+1], z), v3(r[2*k3[1]], r[2*k3[1]+1], z), v3(r[2*k3[2]], r[2*k3[2]+1], z), o, d, &t)) MEETS(t); }
    *in = t0; *out = t1; return t1 >= t0;
  }
  CUT(o.z - h, d.z); CUT(-o.z, -d.z);
  if (p->kind == P_CYL) {
    k = (p->t[0] - p->s[0]) / h; q = p->s[0] + k * o.z; a = d.x * d.x + d.y * d.y - k * k * d.z * d.z; b = o.x * d.x + o.y * d.y - q * k * d.z; c = o.x * o.x + o.y * o.y - q * q;
    if (fabs(a) < 1e-300) CUT(c, 2 * b);
    else if ((q = b * b - a * c) < 0) { if (a > 0) return 0; }
    else { double u, v; q = sqrt(q); u = (-b - q) / a; v = (-b + q) / a; if (a > 0) { t0 = fmax(t0, u); t1 = fmin(t1, v); } else if (t0 < v) t1 = fmin(t1, v); else t0 = fmax(t0, u); }      /* a < 0: u > v, and it is inside before v and after u */
  } else {
    double tx = x, ty = y; if (p->kind == P_BOARD) { int n, r; const char *s; board_fit(p, e, &x, &n, &r, &s); tx = x /= 2; }
    if (p->kind == P_TAPER) { tx = p->t[0] / 2; ty = p->t[1] / 2; }
    tx = (tx - x) / h; ty = (ty - y) / h;
    CUT(o.x - x - tx * o.z, d.x - tx * d.z); CUT(-o.x - x - tx * o.z, -d.x - tx * d.z); CUT(o.y - y - ty * o.z, d.y - ty * d.z); CUT(-o.y - y - ty * o.z, -d.y - ty * d.z);
  }
  *in = t0; *out = t1;
  return t1 >= t0;
}

/* the same for a whole thing: every part it goes through. o is from its place, d is unit, both earth-fixed */
typedef struct { double in, out; } Span;
static Span *span; static int cspan;
static int spans(const Ent *e, V3 o, V3 d)
{
  const Def *q = &defs[e->def]; V3 m = vsub(o, e->mid), X = vmul(e->bx, e->sc[0]), Y = vmul(e->by, e->sc[1]), Z = vmul(e->bz, e->sc[2]); int k, hit = 0; double a, b;
  if (q->npart > cspan) span = realloc(span, (cspan = q->npart) * sizeof *span);
  if (e->hide || !q->npart || vlen(vmad(m, d, -vdot(m, d))) > e->r * 1.01 + 1e-6) return 0;
  for (k = 0; k < q->npart; k++) {
    const Part *p = &q->part[k]; V3 c, x, y, z, po, pd;
#define TURN(v) vmad(vmad(vmul(X, (v).x), Y, (v).y), Z, (v).z)
#define INTO(v) v3(vdot(v, x) / vdot(x, x), vdot(v, y) / vdot(y, y), vdot(v, z) / vdot(z, z))
    c = vsub(o, TURN(v3(p->p[0], p->p[1], p->p[2]))); x = TURN(p->bx); y = TURN(p->by); z = TURN(p->bz); po = INTO(c); pd = INTO(d);
    if (!through(p, e, po, pd, &a, &b)) continue;
    span[hit].in = a; span[hit++].out = b;
  }
  return hit;
}

/* the top of one of its parts, not one buried in another: the nearest to want, or the highest that is no higher; h is from o along up */
enum { NEAREST, NO_HIGHER };
static int top_at(const Ent *e, V3 o, V3 up, double want, int how, double *h)
{
  int n = spans(e, o, up), i, j, hit = 0; double far, best = 0;
  for (i = 0; i < n; i++) {
    double t = span[i].out; if (how == NO_HIGHER && t > want) continue;
    for (j = 0; j < n && !(span[j].in < t - 1e-6 && span[j].out > t + 1e-6); j++) ;
    if (j < n) continue;
    far = isinf(want) ? -t : fabs(t - want); if (!hit || far < best) { best = far; *h = t; hit = 1; }
  }
  return hit;
}

int ent_top(const Ent *e, double la, double lo, double want, double *h, V3 *n)
{
  Enu f = enu_at(la, lo); V3 o = vsub(ecef(la, lo, 0), fix_d(&e->fix)), s; double g, k[2] = { 0, 0 }, w = .002; int i;
  if (!top_at(e, o, f.u, want, NEAREST, h)) return 0;
  for (i = 0; i < 2; i++) {                                                  /* how it slopes: feel 2 mm to one side, or to the other at an edge */
    s = i ? f.n : f.e;
    if (top_at(e, vmad(o, s, w), f.u, *h, NEAREST, &g) && fabs(g - *h) < 2 * w) k[i] = (g - *h) / w;
    else if (top_at(e, vmad(o, s, -w), f.u, *h, NEAREST, &g) && fabs(g - *h) < 2 * w) k[i] = (*h - g) / w;
  }
  *n = vnorm(vmad(vmad(f.u, f.e, -k[0]), f.n, -k[1]));
  return 1;
}

static int on_deck;                                                          /* the last thing under() found was the road on a bridge */
static int in_outline(const Block *b, double x, double y)
{
  int r, j, in = 0;
  for (r = 0; r < b->nring; r++) for (j = b->ring[r]; j < b->ring[r + 1]; j++) { const float *u = b->pt + 2 * j, *v = b->pt + 2 * (j + 1 < b->ring[r + 1] ? j + 1 : b->ring[r]); if ((u[1] > y) != (v[1] > y) && x < (v[0] - u[0]) * (y - u[1]) / (v[1] - u[1]) + u[0]) in ^= 1; }
  return in;
}
static int roof_of(double la, double lo, double *h)
{
  double ky = m_per_lat(la), kx = m_per_lon(la), t; int i, hit = -1; V3 u = enu_at(la, lo).u, o = ecef(la, lo, 0);
  for (i = 0; i < nblocks; i++) {
    const Block *b = &blocks[i]; V3 q; if (b->hide || fabs(la - b->lat) * ky > b->r + 1 || fabs(lo - b->lon) * kx > b->r + 1) continue;
    q = vsub(o, b->at); t = (b->h - vdot(q, b->f.u)) / vdot(u, b->f.u); q = vmad(q, u, t);
    if (in_outline(b, vdot(q, b->f.e), vdot(q, b->f.n)) && (hit < 0 || t > *h)) { *h = t; hit = i; }
  }
  return hit;
}
int roof_top(double la, double lo, double *h) { return roof_of(la, lo, h) >= 0; }

static int bears(double r, const Ent *e) { return e->r < fmax(3 * r, 1); }   /* a sheet lies on a brick; a capitol does not */
static int rests_on(int i, int j)                                            /* i on j, or on something that is */
{
  int k; const char *s; for (k = 0; k < 1000 && i >= 0; k++) { if (i == j) return 1; if (!(s = ent_get(&ents[i], "on"))) return 0; i = ent_find(s); }
  return 0;
}

/* lie on that, h above the sea at la lo; and say how far up it, if that is not its top */
static void lie_on(Ent *e, const Ent *q, double la, double lo, double h)
{
  double top; V3 n; char b[64]; ent_put(e, "on", q->name); ent_put(e, "up", NULL);
  if (ent_top(q, la, lo, INFINITY, &top, &n) && top > h + .001) { snprintf(b, sizeof b, "%.6gm", h - mpf_get_d(q->geo.alt)); ent_put(e, "up", b); }
}

/* what is under a pixel with ents[but], and all that lies on it, lifted away */
static int under(double x, double y, int but, Pick *p)
{
  V3 ray = vnorm(vmad(vmad(view.f, view.r, (x * view.w / win_w - view.cx) / view.fx), view.u, -(y * view.h / win_h - view.cy) / view.fy)), n; double best = 1e30, t = 0, g, a, la = 0, lo = 0, h; int i, j, k;
  memset(p, 0, sizeof *p);
  { const Ent *e = &ents[but]; V3 q = vadd(fix_sub(&e->fix, &view.eye), e->mid); n = enu_at(mpf_get_d(e->geo.lat), mpf_get_d(e->geo.lon)).u; g = vdot(ray, n); if (g < -.01) t = vdot(q, n) / g; else t = vlen(q); }
  for (k = 0; k < 40; k++) {                                                 /* the ground: walk along the ray until it is as high as that */
    geodetic(vmad(view.eyed, ray, t), &la, &lo, &h); g = -vdot(ray, enu_at(la, lo).u); a = h - ground(la, lo, .01); if (fabs(a) < 1e-7 * t + 1e-7 || g < .005) break; t += a / fmax(g, .05);
    if (!(t > 0 && t < 1e8)) break;
  }
  if (t > 0 && t < 1e8 && k < 40 && fabs(a) <= 1e-7 * t + 1e-7) { best = t; p->kind = 1; }
  for (i = 0; i < nents; i++) if (defs[ents[i].def].npart && !ents[i].hide && bears(ents[i].r, &ents[but]) && (j = spans(&ents[i], vmul(fix_sub(&ents[i].fix, &view.eye), -1), ray)) && !rests_on(i, but)) while (j--) if (span[j].in > 0 && span[j].in < best) { best = span[j].in; p->kind = 2; p->i = i; }
  if (VAR(V_BLOCKS)) for (i = 0; i < nblocks; i++) {
    const Block *q = &blocks[i]; V3 o = vsub(view.eyed, q->at); double c = vdot(o, ray), R = q->r + q->h; if (q->hide || vdot(o, o) - c * c > R * R || !bears(q->r, &ents[but])) continue;
    g = vdot(ray, q->f.u); if (g > -1e-6) continue;
    a = (q->h - vdot(o, q->f.u)) / g; o = vmad(o, ray, a); if (a > 0 && a < best && in_outline(q, vdot(o, q->f.e), vdot(o, q->f.n))) { best = a; p->kind = 3; p->i = i; }
  }
  if (VAR(V_ROADS) && (k = slab_under(view.eyed, ray, &a)) >= 0 && slabs[k].kind <= S_BANK && a < best) { best = a; p->kind = 4; p->i = k; }
  on_deck = p->kind == 4;
  if (!p->kind) return 0;
  p->dist = best; p->rel = vmul(ray, best); geodetic(vadd(view.eyed, p->rel), &p->lat, &p->lon, &p->alt);
  return p->kind;
}

void lay(Ent *e)
{
  Pick p; double la, lo, h, best = -1e30, slack; V3 n, u, back; int i, on = -1; const Def *d = &defs[e->def]; char b[64];
  ent_put(e, "on", NULL); ent_put(e, "up", NULL); if (mouse_x < 0 || !pick(mouse_x, mouse_y, win_w, win_h, &p) || p.kind < 2 || &ents[p.i] == e) return;
  ent_work_out(e); slack = 2 * p.dist / view.fy + .001; if (!bears(p.kind == 2 ? ents[p.i].r : blocks[p.i].r, e)) return;
  if (p.kind == 2 && ent_top(&ents[p.i], p.lat, p.lon, p.alt, &h, &n) && fabs(h - p.alt) < slack) { lie_on(e, &ents[p.i], p.lat, p.lon, h); return; }
  if (p.kind == 3 && roof_top(p.lat, p.lon, &h) && fabs(h - p.alt) < slack) { ent_put(e, "on", "roof"); return; }
  /* the side of something: come back from it by half of what is being put down, and put it at its foot */
  u = enu_at(p.lat, p.lon).u; back = vnorm(vmad(vmul(p.rel, -1), u, vdot(p.rel, u))); geodetic(vmad(vadd(view.eyed, p.rel), back, hypot((d->hi[0] - d->lo[0]) * e->sc[0], (d->hi[1] - d->lo[1]) * e->sc[1]) / 2), &la, &lo, &h);
  snprintf(b, sizeof b, "%.12f", la); ent_put(e, "lat", b); snprintf(b, sizeof b, "%.12f", lo); ent_put(e, "lon", b);
  for (i = 0; i < nents; i++) if (&ents[i] != e && bears(ents[i].r, e) && top_at(&ents[i], vsub(ecef(la, lo, 0), fix_d(&ents[i].fix)), enu_at(la, lo).u, p.alt + slack, NO_HIGHER, &h) && h > best) { best = h; on = i; }
  if (on >= 0) lie_on(e, &ents[on], la, lo, best);
}

int slide(int i, double x0, double y0, double x1, double y1)
{
  Ent *e = &ents[i]; Pick a, b; mpf_t t; char s[128]; double la, lo, h, dl; V3 n; int j; const char *was = ent_get(e, "on");
  if (!view.w || !under(x0, y0, i, &a) || !under(x1, y1, i, &b)) return 0;
  dl = b.lon - a.lon; if (dl > 180) dl -= 360; if (dl < -180) dl += 360;
  mpf_init2(t, PREC); mpf_set_d(t, b.lat - a.lat); mpf_add(t, t, e->geo.lat); la = mpf_get_d(t); if (fabs(la) > 90) { mpf_clear(t); return 0; }
  mp_text(t, 24, s, sizeof s); ent_put(e, "lat", s); mpf_set_d(t, dl); mpf_add(t, t, e->geo.lon); lo = mpf_get_d(t); mp_text(t, 24, s, sizeof s); ent_put(e, "lon", s); mpf_clear(t);
  if (b.kind == 2 && ent_top(&ents[b.i], la, lo, b.alt, &h, &n)) lie_on(e, &ents[b.i], la, lo, h);
  else if (b.kind == 3 && roof_top(la, lo, &h)) { ent_put(e, "on", "roof"); ent_put(e, "up", NULL); }
  else if (!was || a.kind != b.kind || (j = ent_find(was)) < 0 || !ent_top(&ents[j], la, lo, INFINITY, &h, &n)) { ent_put(e, "on", NULL); ent_put(e, "up", NULL); }
  return 1;
}

/* the same two where it may be a bridge: neither a thing nor a building */
void set_down(Ent *e)
{
  Pick p; double h; V3 n; if (mouse_x < 0 || !pick(mouse_x, mouse_y, win_w, win_h, &p) || p.kind != 4) { lay(e); return; }
  if (slabs[p.i].kind <= S_BANK && deck_top(p.lat, p.lon, &h, &n) && fabs(h - p.alt) < fmax(2 * p.dist / view.fy, .05)) ent_put(e, "on", "bridge");
}
int slide_over(int i, double x0, double y0, double x1, double y1)
{
  double h; V3 n; if (!slide(i, x0, y0, x1, y1)) return 0;
  ent_work_out(&ents[i]); if (on_deck && deck_top(mpf_get_d(ents[i].geo.lat), mpf_get_d(ents[i].geo.lon), &h, &n)) ent_put(&ents[i], "on", "bridge");
  return 1;
}
