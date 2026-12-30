/* check.c - the numbers, against values worked out somewhere else. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pw.h"

float noise2(double x, double y) { (void)x; (void)y; return .5f; }           /* render.c is not linked in */
static int bad, n;
static void near(const char *what, double got, double want, double tol) { int ok = fabs(got - want) <= tol; n++; bad += !ok; printf("%s %-58s %.9g  (%.9g within %g)\n", ok ? "ok  " : "FAIL", what, got, want, tol); }
static void exact(const char *s, long num, unsigned long den)
{
  mpq_t q, w; const char *e; int ok; mpq_init(q); mpq_init(w); mpq_set_si(w, num, den); mpq_canonicalize(w);
  ok = len_parse(s, &e, q) && !*e && mpq_equal(q, w); n++; bad += !ok; gmp_printf("%s %-58s %Qd m\n", ok ? "ok  " : "FAIL", s, q); mpq_clear(q); mpq_clear(w);
}

/* ---- the interstate: can it be driven, the way the traffic goes, without once leaving the paint? ---- */
static int has(const Line *l, int no)                                       /* I-95 / I-495 is both */
{
  char t[16]; const char *s = line_names[l->name], *q = s; size_t n = snprintf(t, sizeof t, "I-%d", no);
  while ((q = strstr(q, t))) { if (q[n] < '0' || q[n] > '9') return 1; q += n; }
  return 0;
}
static double off(const Line *l, double la, double lo, double *run)         /* metres from a place to a line, and how far along it that is */
{
  double kx = m_per_lon(la), ky = m_per_lat(la), best = 1e30, s = 0; int i;
  if (la < l->la0 - .01 || la > l->la1 + .01 || lo < l->lo0 - .01 || lo > l->lo1 + .01) return best;
  for (i = 0; i + 1 < l->n; i++) {
    const double *p = l->pt + 2 * i; double x = (p[1] - lo) * kx, y = (p[0] - la) * ky, dx = (p[3] - p[1]) * kx, dy = (p[2] - p[0]) * ky, n = hypot(dx, dy), t = n > 0 ? clampd(-(x * dx + y * dy) / (n * n), 0, 1) : 0, d = hypot(x + t * dx, y + t * dy);
    if (d < best) { best = d; *run = s + t * n; }
    s += n;
  }
  return best;
}
/* kilometres from one place to another on the numbered roads, with ramps between them if there is more than one; -1: there is a gap */
static double drive(double la0, double lo0, double la1, double lo1, const int *no, int nno)
{
  typedef struct { double from, km; int done; } At; At *at = calloc(nlines, sizeof *at); int *set = malloc(nlines * sizeof *set), n = 0, i, j, k; double b = 1e30, r, got = -1;
  for (i = 0; i < nlines; i++) {
    const Line *l = &lines[i]; int ok = l->ramp && nno > 1; at[i].km = 1e30;
    for (k = 0; k < nno; k++) ok |= has(l, no[k]);
    if (l->cls || !l->lanes || !ok) continue;
    set[n++] = i;
  }
  for (j = -1, k = 0; k < n; k++) { double q; if (!lines[set[k]].ramp && (q = off(&lines[set[k]], la0, lo0, &r)) < b) { b = q; j = set[k]; at[j].from = r; } }
  if (j >= 0 && b < 30) at[j].km = 0; else goto out;
  for (;;) {                                                                 /* nearest first. Each piece is entered once, where it is first reached */
    const Line *l; const double *e; double len = 0, x;
    for (j = -1, k = 0; k < n; k++) if (!at[set[k]].done && at[set[k]].km < 1e29 && (j < 0 || at[set[k]].km < at[j].km)) j = set[k];
    if (j < 0) break;
    at[j].done = 1; l = &lines[j]; e = l->pt + 2 * (l->n - 1);
    if (off(l, la1, lo1, &r) < 30 && r >= at[j].from) { got = at[j].km + (r - at[j].from) / 1e3; break; }
    off(l, e[0], e[1], &len);
    for (k = 0; k < n; k++) {
      const Line *m = &lines[set[k]]; At *q = &at[set[k]];
      if (q->done) continue;
      if (off(l, m->pt[0], m->pt[1], &r) < 3 && r >= at[j].from - 1 && (x = at[j].km + fmax(r - at[j].from, 0) / 1e3) < q->km) { q->km = x; q->from = 0; }     /* it leaves this one */
      if (off(m, e[0], e[1], &r) < 3 && (x = at[j].km + (len - at[j].from) / 1e3) < q->km) { q->km = x; q->from = r; }                                           /* this one runs into it */
    }
  }
out:
  if (got < 0) for (j = 0; j < n; j++) if (at[set[j]].done) {                /* say where it stops: the ends nothing leads on from */
    const Line *l = &lines[set[j]]; const double *e = l->pt + 2 * (l->n - 1); int on = 0;
    for (k = 0; k < n && !on; k++) on = k != j && off(&lines[set[k]], e[0], e[1], &r) < 3;
    if (!on && !l->ramp) printf("       %s stops at %.6f %.6f\n", line_names[l->name], e[0], e[1]);
  }
  free(at); free(set); return got;
}
static void road(const char *what, double la0, double lo0, double la1, double lo1, double km, double tol, int n, ...)
{
  int no[8], i; va_list v; va_start(v, n); for (i = 0; i < n; i++) no[i] = va_arg(v, int); va_end(v);
  near(what, drive(la0, lo0, la1, lo1, no, n), km, tol);
}
static double top(double la, double lo)
{
  double m = -1e9, kx = m_per_lon(la), ky = m_per_lat(la); int i, j;
  for (i = -30; i <= 30; i++) for (j = -30; j <= 30; j++) m = fmax(m, ground(la + i * 20 / ky, lo + j * 20 / kx, 1));
  return m;
}

int main(void)
{
  double b, la, lo, al; V3 p, s; Enu f; Geo g, h; Fix a, c; char t[64];
  geo_start();
  exact("1/8in", 127, 40000); exact("12in", 3048, 10000); exact("3-5/8in", 9207500, 100000000); exact("5ft8in", 17272, 10000); exact("5'8\"", 17272, 10000);
  exact("-1.5m", -3, 2); exact("85.60mm", 856, 10000); exact("1mi", 1609344, 1000); exact("554ft7-11/32in", 27047317, 160000);
  near("round the equator, km", 2 * PI * WGS_A / 1e3, 40075.01669, 1e-4); near("round the poles, km", meridian_len() / 1e3, 40007.86292, 1e-4);
  near("polar radius, m", WGS_B, 6356752.314245, 1e-6);
  near("Flinders Peak to Buninyong, m (Geoscience Australia, GRS80)", geo_dist(-(37 + 57 / 60. + 3.72030 / 3600), 144 + 25 / 60. + 29.52440 / 3600, -(37 + 39 / 60. + 10.15610 / 3600), 143 + 55 / 60. + 35.38390 / 3600, &b), 54972.271, 1e-3);
  near("  and its bearing", b, 306 + 52 / 60. + 5.37 / 3600, 1e-5);
  near("a degree of latitude at the equator, m", m_per_lat(0), 110574.276, 1e-3); near("a degree of longitude at 60, m", m_per_lon(60), 55800.0, .5);
  p = ecef(38.8895, -77.0353, 100); geodetic(p, &la, &lo, &al); near("there and back: latitude", la, 38.8895, 1e-12); near("  longitude", lo, -77.0353, 1e-12); near("  height", al, 100, 1e-7);
  /* two things a millionth of a millimetre apart are still that far apart */
  geo_init(&g); geo_init(&h); fix_init(&a); fix_init(&c); mpf_set_str(g.lat, "37.2341", 10); mpf_set_str(g.lon, "-76.78262", 10); geo_set(&h, &g); mpf_set_str(h.alt, "0.000000001", 10);
  fix_of_geo(&a, &g); fix_of_geo(&c, &h); near("a nanometre up, nm", vlen(fix_sub(&c, &a)) * 1e9, 1, 1e-9);
  p = vsub(fix_d(&a), ecef(37.2341, -76.78262, 0)); near("the exact place and the quick one agree, m", vlen(p), 0, 3e-9);
  /* 2026-06-21 08:24 UTC is the solstice: the sun stands over the tropic */
  s = sun_dir(1782030240); near("sun's declination at the June 2026 solstice", asin(s.z) / RAD, 23.436, .01);
  s = sun_dir(1774018000); near("  and at the March equinox, 14:46 UTC on the 20th", asin(s.z) / RAD, 0, .01);
  /* noon at Greenwich on 2026-12-30: the equation of time is about -2 m 20 s, so the sun is a little east of south */
  s = sun_dir(1798632000); f = enu_at(51.4779, 0); near("noon sun at Greenwich, degrees up", asin(vdot(s, f.u)) / RAD, 90 - 51.4779 - 23.17, .05);
  near("  and its bearing", atan2(vdot(s, f.e), vdot(s, f.n)) / RAD, 179.35, .2);
  /* the ground: the highest within 600 m of a published summit. Radar runs low on sharp ones; Fuji is blunt */
  if (!data_load("data")) { bad++; n++; printf("FAIL no data/\n"); }
  near("Everest, m (published 8849, radar is low)", top(27.98806, 86.925), 8849, 150); near("K2, m", top(35.88139, 76.51333), 8611, 80);
  near("Fuji, m", top(35.3606, 138.7274), 3776, 40); near("Aoraki, m", top(-43.595, 170.14194), 3724, 100);
  near("and the sea in between, m", ground(20, 140, 30), 0, 0);
  len_short(.3048, t, sizeof t, 1); n++; if (strcmp(t, "1 ft 0 in")) { bad++; printf("FAIL %s\n", t); }
  len_short(.092075, t, sizeof t, 1); n++; if (strcmp(t, "3-5/8 in")) { bad++; printf("FAIL %s\n", t); }
  /* distances by the exit numbers, which count miles: I-664 meets I-64 at 264, I-64 meets I-95 at 190, which is 75 there, and I-95 meets I-395 at 170 */
  road("shipyard to the Capitol by I-664, 64, 95 and 395, km", 36.985, -76.427076, 38.904, -77.015494, 301, 3, 4, 664, 64, 95, 395);
  road("  and back", 38.904, -77.015696, 36.985, -76.427261, 301, 3, 4, 664, 64, 95, 395);
  road("I-64 west, I-664 to I-95", 37.034655, -76.35, 37.551502, -77.4, 74 * 1.609344, 3, 1, 64);
  road("I-64 east", 37.5511, -77.4, 37.034507, -76.35, 74 * 1.609344, 3, 1, 64);
  road("I-95 north, Richmond to Springfield", 37.6, -77.461306, 38.77, -77.182448, 88 * 1.609344, 3, 1, 95);
  road("I-95 south", 38.77, -77.182963, 37.6, -77.461825, 88 * 1.609344, 3, 1, 95);
  /* and to the state lines, by how long each is in Virginia: 299 and 179 miles */
  road("all of I-64 in Virginia, west", 36.78338, -76.39554, 37.79362, -80.21478, 298.6 * 1.609344, 3, 1, 64);
  road("  and east", 37.79305, -80.21498, 36.78355, -76.39460, 298.6 * 1.609344, 3, 1, 64);
  road("all of I-95 in Virginia, north", 36.54471, -77.57636, 38.79268, -77.0421, 178.7 * 1.609344, 3, 1, 95);
  road("  and south", 38.79288, -77.04189, 36.54471, -77.57658, 178.7 * 1.609344, 3, 1, 95);
  printf("%d of %d right\n", n - bad, n);
  return bad != 0;
}
