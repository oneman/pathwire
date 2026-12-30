/* check.c - the numbers, against values worked out somewhere else. */
#include <fcntl.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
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
  static const HidTo T = { h_wants, h_key, h_move, h_stick, h_button }; int k, m, p;
  hid_start(&T);
  /* the keyboard and mouse of the HID specification's own examples, the mouse made 16 bit with a report number as gaming mice are */
  k = plug("05 01 09 06 a1 01 05 07 19 e0 29 e7 15 00 25 01 75 01 95 08 81 02 95 01 75 08 81 01 95 05 75 01 05 08 19 01 29 05 91 02 95 01 75 03 91 01 95 06 75 08 15 00 25 65 05 07 19 00 29 65 81 00 c0");
  hears(k, "keyboard: w down", "00 00 1a 00 00 00 00 00", "+17"); hears(k, "  shift and d as well", "02 00 1a 07 00 00 00 00", "+32 +42"); hears(k, "  too many keys to tell", "02 00 01 01 01 01 01 01", "");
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
  data_load("data");
  near("Everest, m (published 8849, radar is low)", top(27.98806, 86.925), 8849, 150); near("K2, m", top(35.88139, 76.51333), 8611, 80);
  near("Fuji, m", top(35.3606, 138.7274), 3776, 40); near("Aoraki, m", top(-43.595, 170.14194), 3724, 100);
  near("and the sea in between, m", ground(20, 140, 30), 0, 0);
  len_short(.3048, t, sizeof t, 1); n++; if (strcmp(t, "1 ft 0 in")) { bad++; printf("FAIL %s\n", t); }
  len_short(.092075, t, sizeof t, 1); n++; if (strcmp(t, "3-5/8 in")) { bad++; printf("FAIL %s\n", t); }
  printf("%d of %d right\n", n - bad, n);
  return bad != 0;
}
