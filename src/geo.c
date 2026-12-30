/* geo.c - the earth as an oblate spheroid (WGS 84), and where the sun is.
 *
 * Equatorial radius 6378137 m, flattening 1/298.257223563, which makes it
 * 40075.017 km round the equator and 40007.863 km round through the poles.
 * Sea level is the surface of that spheroid; the geoid (the real sea is up to
 * a hundred metres off it, 35 m below around Virginia) is left out.
 */
#include <math.h>
#include <string.h>
#include "pw.h"

double vlen(V3 a) { return sqrt(vdot(a, a)); }
V3 vnorm(V3 a) { double l = vlen(a); return l > 0 ? vmul(a, 1 / l) : a; }

static mpf_t mp_rad, mp_a, mp_e2, mp_1me2;

void geo_start(void)
{
  mpf_t f, t;
  mpf_set_default_prec(PREC);
  mpf_init(mp_rad); mpf_init(mp_a); mpf_init(mp_e2); mpf_init(mp_1me2); mpf_init(f); mpf_init(t);
  mpf_set_str(mp_rad, "3.14159265358979323846264338327950288419716939937510582097494459230781640628620899862803482534211706798", 10);
  mpf_div_ui(mp_rad, mp_rad, 180);
  mpf_set_ui(mp_a, 6378137);
  mpf_set_str(f, "298.257223563", 10); mpf_ui_div(f, 1, f);
  mpf_ui_sub(t, 2, f); mpf_mul(mp_e2, f, t); mpf_ui_sub(mp_1me2, 1, mp_e2);
  mpf_clear(f); mpf_clear(t);
}

/* sine and cosine of an angle in degrees: halve it down, sum the series, double it back up */
static void mp_sincos(mpf_t s, mpf_t c, const mpf_t deg)
{
  mpf_t x, x2, t, u; int i, K = 8;
  mpf_init(x); mpf_init(x2); mpf_init(t); mpf_init(u);
  mpf_mul(x, deg, mp_rad); mpf_div_2exp(x, x, K); mpf_mul(x2, x, x);
  /* s = sin x, t = 1 - cos x (kept apart so it loses nothing) */
  mpf_set(s, x); mpf_set(u, x);
  for (i = 1; i < 40; i++) { mpf_mul(u, u, x2); mpf_div_ui(u, u, 2 * i * (2 * i + 1)); if (!mpf_sgn(u)) break; if (i & 1) mpf_sub(s, s, u); else mpf_add(s, s, u); }
  mpf_div_ui(t, x2, 2); mpf_set(u, t);
  for (i = 2; i < 40; i++) { mpf_mul(u, u, x2); mpf_div_ui(u, u, (2 * i - 1) * (2 * i)); if (!mpf_sgn(u)) break; if (i & 1) mpf_add(t, t, u); else mpf_sub(t, t, u); }
  for (i = 0; i < K; i++) {                         /* sin 2x = 2 s (1 - t), 1 - cos 2x = 2 s^2 */
    mpf_ui_sub(u, 1, t); mpf_mul(u, u, s); mpf_mul(t, s, s); mpf_mul_2exp(t, t, 1); mpf_mul_2exp(s, u, 1);
  }
  mpf_ui_sub(c, 1, t);
  mpf_clear(x); mpf_clear(x2); mpf_clear(t); mpf_clear(u);
}

void geo_init(Geo *g) { mpf_init2(g->lat, PREC); mpf_init2(g->lon, PREC); mpf_init2(g->alt, PREC); }
void geo_free(Geo *g) { mpf_clear(g->lat); mpf_clear(g->lon); mpf_clear(g->alt); }
void geo_set(Geo *d, const Geo *s) { mpf_set(d->lat, s->lat); mpf_set(d->lon, s->lon); mpf_set(d->alt, s->alt); }
void geo_setd(Geo *g, double la, double lo, double al) { mpf_set_d(g->lat, la); mpf_set_d(g->lon, lo); mpf_set_d(g->alt, al); }
void fix_init(Fix *f) { mpf_init2(f->x, PREC); mpf_init2(f->y, PREC); mpf_init2(f->z, PREC); }
void fix_free(Fix *f) { mpf_clear(f->x); mpf_clear(f->y); mpf_clear(f->z); }

void fix_of_geo(Fix *f, const Geo *g)
{
  mpf_t sa, ca, so, co, n, t;
  mpf_init(sa); mpf_init(ca); mpf_init(so); mpf_init(co); mpf_init(n); mpf_init(t);
  mp_sincos(sa, ca, g->lat); mp_sincos(so, co, g->lon);
  mpf_mul(t, sa, sa); mpf_mul(t, t, mp_e2); mpf_ui_sub(t, 1, t); mpf_sqrt(t, t); mpf_div(n, mp_a, t);   /* N = a / sqrt(1 - e2 sin2) */
  mpf_add(t, n, g->alt); mpf_mul(t, t, ca); mpf_mul(f->x, t, co); mpf_mul(f->y, t, so);
  mpf_mul(t, n, mp_1me2); mpf_add(t, t, g->alt); mpf_mul(f->z, t, sa);
  mpf_clear(sa); mpf_clear(ca); mpf_clear(so); mpf_clear(co); mpf_clear(n); mpf_clear(t);
}

void fix_madd(Fix *f, const Fix *a, V3 d)
{
  mpf_t t; mpf_init(t);
  mpf_set_d(t, d.x); mpf_add(f->x, a->x, t); mpf_set_d(t, d.y); mpf_add(f->y, a->y, t); mpf_set_d(t, d.z); mpf_add(f->z, a->z, t);
  mpf_clear(t);
}
V3 fix_sub(const Fix *a, const Fix *b)
{
  V3 r; mpf_t t; mpf_init(t);
  mpf_sub(t, a->x, b->x); r.x = mpf_get_d(t); mpf_sub(t, a->y, b->y); r.y = mpf_get_d(t); mpf_sub(t, a->z, b->z); r.z = mpf_get_d(t);
  mpf_clear(t);
  return r;
}
V3 fix_d(const Fix *a) { return v3(mpf_get_d(a->x), mpf_get_d(a->y), mpf_get_d(a->z)); }

V3 ecef(double la, double lo, double al)
{
  double s = sin(la * RAD), c = cos(la * RAD), n = WGS_A / sqrt(1 - WGS_E2 * s * s);
  return v3((n + al) * c * cos(lo * RAD), (n + al) * c * sin(lo * RAD), (n * (1 - WGS_E2) + al) * s);
}

void geodetic(V3 p, double *la, double *lo, double *al)      /* Bowring, then two polishing steps */
{
  double r = hypot(p.x, p.y), t = atan2(p.z * WGS_A, r * WGS_B), s = sin(t), c = cos(t), e2b = WGS_E2 / (1 - WGS_E2), f, n, h = 0; int i;
  f = atan2(p.z + e2b * WGS_B * s * s * s, r - WGS_E2 * WGS_A * c * c * c);
  for (i = 0; i < 2; i++) {
    s = sin(f); c = cos(f); n = WGS_A / sqrt(1 - WGS_E2 * s * s);
    h = r * c + p.z * s - WGS_A * WGS_A / n;
    f = atan2(p.z, r * (1 - WGS_E2 * n / (n + h)));
  }
  *la = f / RAD; *lo = atan2(p.y, p.x) / RAD; *al = h;
}

Enu enu_at(double la, double lo)
{
  double sa = sin(la * RAD), ca = cos(la * RAD), so = sin(lo * RAD), co = cos(lo * RAD); Enu e;
  e.e = v3(-so, co, 0); e.n = v3(-sa * co, -sa * so, ca); e.u = v3(ca * co, ca * so, sa);
  return e;
}

double m_per_lat(double la) { double s = sin(la * RAD), w = 1 - WGS_E2 * s * s; return RAD * WGS_A * (1 - WGS_E2) / (w * sqrt(w)); }
double m_per_lon(double la) { double s = sin(la * RAD); return RAD * WGS_A * cos(la * RAD) / sqrt(1 - WGS_E2 * s * s); }

double meridian_len(void)                                      /* the ellipse's perimeter by its AGM series */
{
  double h = (WGS_A - WGS_B) / (WGS_A + WGS_B); h *= h;
  return PI * (WGS_A + WGS_B) * (1 + h / 4 + h * h / 64 + h * h * h / 256);
}

double geo_dist(double la1, double lo1, double la2, double lo2, double *brg)     /* Vincenty's inverse */
{
  double U1 = atan((1 - WGS_F) * tan(la1 * RAD)), U2 = atan((1 - WGS_F) * tan(la2 * RAD)), L = (lo2 - lo1) * RAD, l = L, l0;
  double s1 = sin(U1), c1 = cos(U1), s2 = sin(U2), c2 = cos(U2), ss = 0, cs = 1, sg = 0, sa, c2a = 0, cm = 0, C, u2, A, B, ds; int i;
  if (L > PI) L -= 2 * PI; else if (L < -PI) L += 2 * PI;
  l = L;
  for (i = 0; i < 200; i++) {
    double sl = sin(l), cl = cos(l), a = c2 * sl, b = c1 * s2 - s1 * c2 * cl;
    ss = sqrt(a * a + b * b); if (ss == 0) { if (brg) *brg = 0; return 0; }
    cs = s1 * s2 + c1 * c2 * cl; sg = atan2(ss, cs); sa = c1 * c2 * sl / ss; c2a = 1 - sa * sa;
    cm = c2a > 1e-15 ? cs - 2 * s1 * s2 / c2a : 0;
    C = WGS_F / 16 * c2a * (4 + WGS_F * (4 - 3 * c2a)); l0 = l;
    l = L + (1 - C) * WGS_F * sa * (sg + C * ss * (cm + C * cs * (2 * cm * cm - 1)));
    if (fabs(l - l0) < 1e-13) break;
  }
  u2 = c2a * (WGS_A * WGS_A - WGS_B * WGS_B) / (WGS_B * WGS_B);
  A = 1 + u2 / 16384 * (4096 + u2 * (-768 + u2 * (320 - 175 * u2)));
  B = u2 / 1024 * (256 + u2 * (-128 + u2 * (74 - 47 * u2)));
  ds = B * ss * (cm + B / 4 * (cs * (2 * cm * cm - 1) - B / 6 * cm * (4 * ss * ss - 3) * (4 * cm * cm - 3)));
  if (brg) { double b = atan2(c2 * sin(l), c1 * s2 - s1 * c2 * cos(l)) / RAD; *brg = b < 0 ? b + 360 : b; }
  return WGS_B * A * (sg - ds);
}

/* The Astronomical Almanac's low precision sun: within about 0.01 degree from 1950 to 2050. */
V3 sun_dir(double t)
{
  double n = t / 86400 + 2440587.5 - 2451545.0, L = 280.460 + .9856474 * n, g = (357.528 + .9856003 * n) * RAD;
  double lam = (L + 1.915 * sin(g) + .020 * sin(2 * g)) * RAD, eps = (23.439 - 4e-7 * n) * RAD;
  double ra = atan2(cos(eps) * sin(lam), cos(lam)), dec = asin(sin(eps) * sin(lam));
  double gmst = fmod(280.46061837 + 360.98564736629 * n, 360) * RAD, h = ra - gmst;
  return v3(cos(dec) * cos(h), cos(dec) * sin(h), sin(dec));
}
