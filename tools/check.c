/* check.c - the numbers, against values worked out somewhere else. */
#include <fcntl.h>
#include <unistd.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hid.h"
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
/* ---- bridges: how much room there is over each interstate, and how steep it gets on them ---- */
static double above(double la, double lo, double h, double *z)               /* from height h there straight up to the next road, m; z: its height */
{
  double t; int s = slab_under(ecef(la, lo, h), enu_at(la, lo).u, &t); *z = h + t; return s < 0 ? 1e30 : t;
}
/* the top of the bridge or bank that carries this very road there: its line runs through here, and the same way */
static int carried(const Line *l, double la, double lo, double e, double n, double *h)
{
  double z = ground(la, lo, 1) - 3, t; int k; V3 at, u = enu_at(la, lo).u;
  for (k = 0; k < 60; k++, z += t + 2e-4) {
    int i = slab_under(at = ecef(la, lo, z), u, &t); const Slab *s = &slabs[i]; Enu f; double x, y, ex, ey, m, d; if (i < 0) return 0;
    if (s->kind > S_BANK || s->cls != l->cls || s->lanes != l->lanes) continue;
    f = enu_at(s->lat, s->lon); at = vsub(at, ecef(s->lat, s->lon, s->msl)); x = vdot(at, f.e) - s->a[0]; y = vdot(at, f.n) - s->a[1]; ex = s->b[0] - s->a[0]; ey = s->b[1] - s->a[1]; m = hypot(ex, ey); d = fabs(ex * y - ey * x) / m;
    if (d < .8 && (ex * e + ey * n) / (m * hypot(e, n)) > .96) { *h = z + t; return 1; }
  }
  return 0;
}
static void bridges_over(const int *no, int nno, double *tight, double *steep, double *high, double *raised)
{
  int i, j, k, m; double z, t, worst = 0; *tight = *high = *raised = *steep = 0;
  for (i = 0; i < nlines; i++) {
    const Line *l = &lines[i]; double was = 0, h; int ok = 0, up, wasup = 0; for (k = 0; k < nno; k++) ok |= has(l, no[k]);
    if (l->cls || !l->lanes || !ok || l->under || l->la1 > 38.93 || l->la0 < 36.965 || l->lo0 < -77.75 || l->lo1 > -76.38 + (l->la0 > 37.6) || (l->la1 < 37.5 && l->lo0 < -77.36)) continue;
    for (j = 0; j + 1 < l->n; j++) {
      const double *p = l->pt + 2 * j; double e = (p[3] - p[1]) * m_per_lon(p[0]), n = (p[2] - p[0]) * m_per_lat(p[0]), len = hypot(e, n); int c = (int)(len / 5) + 1;
      for (m = 0; m < c; m++) {
        double la = p[0] + (p[2] - p[0]) * (m + .5) / c, lo = p[1] + (p[3] - p[1]) * (m + .5) / c, g = ground(la, lo, 1);
        up = carried(l, la, lo, e, n, &h); if (!up) h = g; else h = fmax(h, g);
        if (l->up && !up && len > 3 && getenv("PW_SHOW")) printf("       nothing carries %s at %.6f %.6f\n", line_names[l->name], la, lo);
        if (up && wasup && len / c > 2) { double d = fabs(h - was) / (len / c); if (d > .12) *steep += len / c; if (d > worst) { worst = d; if (getenv("PW_SHOW")) printf("       %s climbs %.2f in 1 at %.6f %.6f\n", line_names[l->name], d, la, lo); } }
        if (h > g + 1) *raised += len / c / 1e3;
        *high = fmax(*high, h - g); was = h; wasup = up;
        t = above(la, lo, h + 1, &z) + 1 - 1.45; if (t < 4.267) { *tight += len / c; if (getenv("PW_SHOW")) printf("       only %.2f m over %s at %.6f %.6f%s\n", t, line_names[l->name], la, lo, l->up ? ", itself on a bridge or a bank" : ""); }
      }
    }
  }
}
static double top(double la, double lo)
{
  double m = -1e9, kx = m_per_lon(la), ky = m_per_lat(la); int i, j;
  for (i = -30; i <= 30; i++) for (j = -30; j <= 30; j++) m = fmax(m, ground(la + i * 20 / ky, lo + j * 20 / kx, 1));
  return m;
}

/* ---- keyboards, mice and gamepads: what their reports are taken to mean ---- */
static char heard[400];
static int h_wants(int c) { return c != 45; }                                /* all but x */
static void h_key(int c, int d) { sprintf(heard + strlen(heard), "%c%d ", d ? '+' : '-', c); }
static void h_move(int x, int y) { sprintf(heard + strlen(heard), "m%d,%d ", x, y); }
static void h_stick(const double *v) { sprintf(heard + strlen(heard), "s%.2f,%.2f,%.2f,%.2f,%.2f ", v[0], v[1], v[2], v[3], v[4]); }
static void h_button(const char *b, int d) { sprintf(heard + strlen(heard), "%c%s ", d ? '+' : '-', b); }
static void h_click(int b, int d) { sprintf(heard + strlen(heard), "%cb%d ", d ? '+' : '-', b); }
static void h_wheel(double v) { sprintf(heard + strlen(heard), "w%.3g ", v); }
static void hears(int fd, const char *what, const char *hex, const char *want)
{
  unsigned char b[64]; int k = 0, u, m; const char *h = hex; *heard = 0;
  while (sscanf(h, "%2x%n", (unsigned *)&u, &m) == 1) { b[k++] = u; h += m; while (*h == ' ') h++; }
  if (write(fd, b, k) != k) puts("cannot write"); hid_poll();
  k = strlen(heard); if (k) heard[k - 1] = 0;
  n++; bad += k = strcmp(heard, want) != 0; printf("%s %-58s %s\n", k ? "FAIL" : "ok  ", what, heard); if (k) printf("     wanted %s\n", want);
}
static int plug(const char *hex)
{
  static int num; unsigned char d[512]; int k = 0, u, m, p[2]; while (sscanf(hex, "%2x%n", (unsigned *)&u, &m) == 1) { d[k++] = u; hex += m; while (*hex == ' ') hex++; }
  if (pipe(p)) return -1;
  fcntl(p[0], F_SETFL, O_NONBLOCK); return hid_attach(p[0], num++, "test", d, k) ? p[1] : -1;
}
static void devices(void)
{
  static const HidTo T = { .wants = h_wants, .key = h_key, .move = h_move, .stick = h_stick, .button = h_button }; int k, m, p;
  hid_start(&T);
  /* the keyboard and mouse of the HID specification's own examples, the mouse made 16 bit with a report number as gaming mice are */
  k = plug("05 01 09 06 a1 01 05 07 19 e0 29 e7 15 00 25 01 75 01 95 08 81 02 95 01 75 08 81 01 95 05 75 01 05 08 19 01 29 05 91 02 95 01 75 03 91 01 95 06 75 08 15 00 25 65 05 07 19 00 29 65 81 00 c0");
  hears(k, "keyboard: w down", "00 00 1a 00 00 00 00 00", "+17"); hears(k, "  shift and d as well", "02 00 1a 07 00 00 00 00", "+42 +32"); hears(k, "  too many keys to tell", "02 00 01 01 01 01 01 01", "");
  hears(k, "  w let go", "02 00 07 00 00 00 00 00", "-17"); hears(k, "  all let go", "00 00 00 00 00 00 00 00", "-32 -42");
  hears(k, "  x is not ours", "00 00 1b 00 00 00 00 00", ""); hears(k, "  super and w is a shortcut", "08 00 1a 00 00 00 00 00", ""); hears(k, "  nothing", "00 00 00 00 00 00 00 00", "");
  m = plug("05 01 09 02 a1 01 85 02 09 01 a1 00 05 09 19 01 29 05 15 00 25 01 95 05 75 01 81 02 95 01 75 03 81 01 05 01 09 30 09 31 16 01 80 26 ff 7f 75 10 95 02 81 06 09 38 15 81 25 7f 75 08 95 01 81 06 c0 c0");
  hears(m, "mouse: right and up", "02 00 2c 01 fb ff 00", "m300,-5"); hears(m, "  another report is not a move", "03 00 2c 01 fb ff 00", "");
  /* four stick axes, a hat, 14 buttons and two triggers, in the order of a DualShock 4 */
  p = plug("05 01 09 05 a1 01 85 01 09 30 09 31 09 32 09 35 15 00 26 ff 00 75 08 95 04 81 02 09 39 15 00 25 07 75 04 95 01 81 42 05 09 19 01 29 0e 15 00 25 01 75 01 95 0e 81 02 75 06 95 01 81 01 05 01 09 33 09 34 15 00 26 ff 00 75 08 95 02 81 02 c0");
  hears(p, "gamepad: at rest, a little off the middle", "01 82 7e 80 7d 08 00 00 00 00", ""); hears(p, "  stick forward, right trigger", "01 80 00 80 80 08 00 00 00 ff", "s0.00,1.00,0.00,0.00,1.00");
  hears(p, "  second button, hat up and right", "01 80 80 80 80 21 00 00 00 00", "+pad2 +padup +padright s0.00,0.00,0.00,0.00,0.00"); hears(p, "  let go", "01 80 80 80 80 08 00 00 00 00", "-pad2 -padup -padright");
  hears(k, "w down again", "00 00 1a 00 00 00 00 00", "+17"); hears(p, "  and the stick to the left", "01 00 80 80 80 08 00 00 00 00", "s-1.00,0.00,0.00,0.00,0.00");
  *heard = 0; hid_focus(0); n++; { int ok = strstr(heard, "-17") && strstr(heard, "s0.00,0.00"); bad += !ok; printf("%s %-58s %s\n", ok ? "ok  " : "FAIL", "the window loses the keyboard: all is let go", heard); }
  /* as pathwire_drm has it, with no window: every key, the buttons and the wheel, which here has 8 steps to a notch */
  { static const HidTo A = { .key = h_key, .move = h_move, .click = h_click, .wheel = h_wheel, .all = 1 }; hid_start(&A); }
  k = plug("05 01 09 06 a1 01 05 07 19 e0 29 e7 15 00 25 01 75 01 95 08 81 02 95 01 75 08 81 01 95 06 75 08 15 00 25 65 05 07 19 00 29 65 81 00 c0");
  hears(k, "no window: x is ours too, and control", "01 00 1b 00 00 00 00 00", "+29 +45"); hears(k, "  let go", "00 00 00 00 00 00 00 00", "-45 -29");
  m = plug("05 01 09 02 a1 01 09 01 a1 00 05 09 19 01 29 03 15 00 25 01 95 03 75 01 81 02 95 01 75 05 81 01 05 01 09 30 09 31 15 81 25 7f 75 08 95 02 81 06 a1 02 09 48 15 00 25 01 35 01 45 08 75 02 95 01 a4 b1 02 b4 35 00 45 00 75 06 b1 03 09 38 15 81 25 7f 75 08 95 01 81 06 c0 c0 c0");
  hears(m, "  mouse: left button and a move", "01 05 00 00", "m5,0 +b1"); hears(m, "  held, and the wheel half a notch", "01 00 00 04", "w0.5"); hears(m, "  let go, right one down, wheel back a notch", "02 00 00 f8", "-b1 +b2 w-1");
  *heard = 0; hid_focus(0); n++; { int ok = !strcmp(heard, "-b2 "); bad += !ok; printf("%s %-58s %s\n", ok ? "ok  " : "FAIL", "  another console: the button is let go", heard); }
}

int main(void)
{
  double b, la, lo, al; V3 p, s; Enu f; Geo g, h; Fix a, c; char t[64];
  geo_start(); devices();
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
  /* the bridges. A real interstate has 16 ft over it at the least, 14 where it is old, and climbs 6 in 100; this one fails that where the map leaves no room for a ramp */
  { static const int no[] = { 664, 64, 95, 395 }; double tight, steep, high, up; bridges_over(no, 4, &tight, &steep, &high, &up);
    near("how much of the interstate has under 14 ft over it, m", tight, 0, 60); near("how much of it climbs over 12 in 100, m", steep, 0, 600); near("the highest it stands, m", high, 30, 5); near("how much of it is over a metre up, km", up, 135, 10); }
  printf("%d of %d right\n", n - bad, n);
  return bad != 0;
}
