/* sound.c - what you would hear where the eye is, played through PipeWire.
 *
 * sound_hear() looks round the eye a few times a second and works out how loud each kind of thing is there, in decibels
 * as a meter would show them, and from which side: wind in the ears, leaves, water at a shore, traffic, crickets on a
 * warm night, every wave that breaks on a beach by the open sea as it is drawn, and things with sound= on them. Loudness falls with distance, and with height the air to carry it runs out,
 * so space is silent. sound_make() turns that into samples; there are no recordings.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pw.h"

#define RATE 48000
enum { WIND, LEAVES, WATER, ROAD, CRICKETS, HUM, SURF, FOAM, KINDS };
static const char *const KIND[KINDS] = { "wind", "leaves", "water", "road", "crickets", "hum", "surf", "foam" };
static _Atomic float want[KINDS][2], far_off, surf_off, volume;                        /* power on the left and right, 1 = full scale; far_off: how far the traffic is */

/* ---- how loud, and where from ---- */
static double pw_sum[KINDS][2];
static void heard(int k, double power, double az)                            /* power: 1 is 0 dB. az: degrees from straight ahead; 999 all round */
{
  double p = az == 999 ? 0 : .85 * sin(az * RAD); pw_sum[k][0] += power * (1 - p) / 2; pw_sum[k][1] += power * (1 + p) / 2;
}
static double lit(double from, double to, double x) { x = clampd((x - from) / (to - from), 0, 1); return x * x * (3 - 2 * x); }
static double reach(double d, double l) { return exp(-d / l); }              /* what the air swallows on the way */
double sound_db[KINDS];

/* ---- surf: the same waves as in world.comp, worked out the same way, so that you hear the ones you see ---- */
static uint32_t mixu(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
static double cell(uint32_t x, uint32_t y) { return (mixu(x * 0x9E3779B1u ^ mixu(y + 0x85EBCA6Bu)) >> 8) / 16777216.; }
static double noise(double x, double y, double k)                            /* k: cells to a metre */
{
  k = floor(k * 65536 + .5) / 65536; x *= k; y *= k; double u = x - floor(x), v = y - floor(y), a, b; uint32_t i = (uint32_t)(int64_t)floor(x), j = (uint32_t)(int64_t)floor(y); u *= u * (3 - 2 * u); v *= v * (3 - 2 * v);
  a = cell(i, j); a += (cell(i + 1, j) - a) * u; b = cell(i, j + 1); b += (cell(i + 1, j + 1) - b) * u; return a + (b - a) * v;
}
#define TW 9.                                                                /* seconds from one wave to the next */
static int to_shore(double *la, double *lo, double kx, double ky, double *ox, double *oy)      /* from near the water to its edge; which way is out */
{
  int i; for (i = 0; i < 4; i++) {
    double d = shore_at(*la, *lo), a = (shore_at(*la, *lo + 12 / kx) - shore_at(*la, *lo - 12 / kx)) / 24, b = (shore_at(*la + 12 / ky, *lo) - shore_at(*la - 12 / ky, *lo)) / 24, g = hypot(a, b); if (g < .2 || d < -39.5) return 0;
    *ox = a / g; *oy = b / g; *la -= *oy * d / ky; *lo -= *ox * d / kx;
  }
  return 1;
}
/* how loud the breakers are from here. h: how high the ear is over the sea */
static void hear_surf(double la, double lo, double h)
{
  static const double R[] = { 0, 60, 140, 300, 600, 1200, 2400 }; double kx = m_per_lon(la), ky = m_per_lat(la), pa = 0, po = 0, ox = 0, oy = 0, best = 1e9, along, near = 1e9; int i, j, k, m;
  if (!(VAR(V_SEA) > 0 && VAR(V_SWELL) > 0) || h > 3000) return;
  for (i = 0; i < 7; i++) for (j = 0; j < (i ? 16 : 1); j++) { double a = (j + (i & 1) * .5) * 22.5 * RAD, y = la + R[i] * cos(a) / ky, x = lo + R[i] * sin(a) / kx, d = shore_at(y, x); if (d > -39 && d < 1400 && R[i] + fabs(d) < best) { best = R[i] + fabs(d); pa = y; po = x; } }
  if (best > 1e8 || !to_shore(&pa, &po, kx, ky, &ox, &oy)) return;
  for (i = 0; i < 2; i++) { along = (lo - po) * kx * -oy + (la - pa) * ky * ox; po += -oy * along / kx; pa += ox * along / ky; if (!to_shore(&pa, &po, kx, ky, &ox, &oy)) return; }       /* the place on the beach right across from here */
  for (k = -13; k <= 13; k++) {                                              /* along the beach both ways, in longer and longer stretches */
    double s = (k < 0 ? -1 : 1) * 14 * (pow(1.45, abs(k)) - 1) / .45, len = 14 * pow(1.45, abs(k)), x0 = (po - lo) * kx - oy * s, y0 = (pa - la) * ky + ox * s, first = ceil(sea_time / TW - .4);
    for (m = 0; m < 9; m++) {                                                /* every wave on its way in */
      double n = first + m, d = 40, bend = 0, X = 0, Y = 0, q, H, dep, b, x = 0, y = 0, r2, p, az, a; for (j = 0; j < 5; j++) {
        x = x0 + ox * d; y = y0 + oy * d; X = (lo + x / kx) * 88000; Y = (la + y / ky) * 111000; bend = noise(X, Y, 1 / 230.) - .5; q = clampd(d / 300, 0, 1); q = (n - bend * .8 * q * q * (3 - 2 * q)) * TW - sea_time; d = q > 0 ? pow(q / 1.515, 1.5) : 0; }
      if (d > 700) break;
      dep = fmax(.1 * pow(d, .6667) - .8 * exp(-(d - 150 - bend * 50) * (d - 150 - bend * 50) / 2000), .03); a = VAR(V_SWELL) * (.25 + 1.5 * noise(X + n * 911, Y - n * 577, 1 / 140.)) * (.85 + .25 * sin(n * .9)); H = a * clampd(pow(5 / dep, .25), .9, 1.7);
      b = lit(.95, 1.35, H / (.62 * dep)); H = fmin(H, .62 * dep); r2 = x * x + y * y + h * h; if (r2 < 9) r2 = 9; az = atan2(x, y) / RAD - cam.az; p = len / fmax(r2, len * len / 12);
      if (b > 0 && d > 0) { double g = b * H * H * (.35 + 14 * b * (1 - b)) + .9 * a * exp(-(d - 6) * (d - 6) / 14); heard(SURF, pow(10, 8.0) * g * p * reach(sqrt(r2), 1500), az); if (b > .3 && r2 < near) near = r2; }       /* loudest as it goes over, and as it falls on the sand */
      heard(FOAM, pow(10, 6.3) * (b * H + (d < 2 ? .5 * sqrt(VAR(V_SWELL)) * exp(-(sea_time / TW - n) * TW / 1.6) : 0)) * p * reach(sqrt(r2), 160), az);
    }
  }
  atomic_store_explicit(&surf_off, sqrt(near), memory_order_relaxed);
}
void sound_hear(double dt)
{
  static double since; static V3 was; static int warm; double la = view.eyelat, lo = view.eyelon, h, air, speed = 0, wind = VAR(V_WIND), night, far = 1e9; int i, j, k;
  if ((since += dt) < .1) return;
  h = fmax(view.eyealt - view.ground, .1); air = exp(-fmax(view.eyealt, 0) / 8400);
  if (warm && since < 1) speed = vlen(vsub(view.eyed, was)) / since;
  was = view.eyed; warm = 1; since = 0; memset(pw_sum, 0, sizeof pw_sum); night = 1 - lit(-9, 0, view.sunel);
  wind *= pow(clampd(h, .5, 500) / 10, .16);                                 /* it blows harder higher up */
  heard(WIND, pow(10, 1.6) * pow(hypot(wind, fmin(speed, 35)), 2.6), 999);
  hear_surf(la, lo, fmax(view.eyealt, .5));
  if (h < 3000) {
    static const double R[6] = { 6, 18, 50, 140, 400, 1100 }; double kx = m_per_lon(la), ky = m_per_lat(la), shore[6][16]; int wood[6][16];
    for (i = 0; i < 6; i++) for (j = 0; j < 16; j++) {
      double a = (j + (i & 1) * .5) * 22.5 * RAD, x = la + R[i] * cos(a) / ky, y = lo + R[i] * sin(a) / kx; int c = cover_at(x, y, R[i] / 3); shore[i][j] = water_at(x, y, R[i] / 3); wood[i][j] = shore[i][j] > .5 ? 0 : c;
    }
    for (i = 0; i < 6; i++) for (j = 0; j < 16; j++) {
      double az = (j + (i & 1) * .5) * 22.5 - cam.az, d = hypot(R[i], h), part = R[i] * R[i] / (d * d) / 16, w = shore[i][j]; int edge = (w > .5) != (shore[i][(j + 1) & 15] > .5) || (i < 5 && (w > .5) != (shore[i + 1][j] > .5)); k = wood[i][j];
      if (k == C_TREE || k == C_MANGROVE || k == C_SHRUB) heard(LEAVES, (k == C_SHRUB ? .2 : 1) * pow(10, 2.6) * pow(wind, 2.2) * part * reach(d, 250), az);
      if (w > .5 || edge) heard(WATER, pow(10, edge ? 4.6 : 2.6) * pow(fmax(wind, .5) / 3, 1.5) * part * reach(d, 500), az);
      if (night > 0 && (k == C_TREE || k == C_GRASS || k == C_SHRUB || k == C_WET || k == C_CROP) && fabs(la) < 52) {          /* where and when it is warm enough for them */
        double year = fmod(world_time / 86400 / 365.2425, 1), summer = -cos(2 * PI * (year - .055)) * clampd(la / 25, -1, 1), t = 27 - .45 * fabs(la) + 11 * summer; heard(CRICKETS, pow(10, 4.3) * lit(10, 20, t) * night * part * reach(d, 160), az);
      }
    }
    for (i = 0; i < nlines; i++) {                                           /* traffic: every stretch of a big road near by, by its length */
      static const double BUSY[3] = { 1, .12, .03 }; const Line *l = &lines[i]; double m = 2500 / ky, busy; if (l->cls < 0 || l->cls > 2 || l->under || la < l->la0 - m || la > l->la1 + m || lo < l->lo0 - m * ky / kx || lo > l->lo1 + m * ky / kx) continue;
      busy = BUSY[l->cls] * (1 - .8 * lit(.3, 1, night));
      for (j = 0; j + 1 < l->n; j++) {
        double ax = (l->pt[2 * j + 1] - lo) * kx, ay = (l->pt[2 * j] - la) * ky, bx = (l->pt[2 * j + 3] - lo) * kx, by = (l->pt[2 * j + 2] - la) * ky, L = hypot(bx - ax, by - ay); int s, n = clampd(ceil(L / fmax(hypot(hypot(ax + bx, ay + by) / 2, h) * .5, 12)), 1, 64);
        if (fmin(hypot(ax, ay), hypot(bx, by)) > 2500 + L) continue;
        for (s = 0; s < n; s++) { double t = (s + .5) / n, x = ax + (bx - ax) * t, y = ay + (by - ay) * t, d = fmax(hypot(hypot(x, y), h), 6); heard(ROAD, pow(10, 9.9) * busy * L / n / (d * d) * .012 * reach(d, 350), atan2(x, y) / RAD - cam.az); if (busy > .1) far = fmin(far, d); }
      }
    }
    for (i = 0; i < nents; i++) {
      const char *s = ent_get(&ents[i], "sound"), *q; double d, db; V3 r; if (!s || ents[i].hide) continue;
      for (k = 0; k < KINDS && strcmp(KIND[k], s); k++) ;
      if (k == KINDS) continue;
      r = vsub(fix_d(&ents[i].fix), view.eyed); d = fmax(vlen(r), fmax(ents[i].r * .3, 1)); if (d > 5000) continue;
      q = ent_get(&ents[i], "loud"); db = q ? atof(q) : 70; heard(k, pow(10, db / 10) / (d * d) * reach(d, 1200), atan2(vdot(r, view.enu.e), vdot(r, view.enu.n)) / RAD - cam.az);
    }
  }
  for (k = 0; k < KINDS; k++) {
    static double slow[KINDS]; double p = (pw_sum[k][0] + pw_sum[k][1]) * air, db; if (k < SURF || p > slow[k] * 6 || p < slow[k] / 12) slow[k] = p; else slow[k] += (p - slow[k]) * .01;      /* what comes in waves keeps its ups and downs */
    db = p > 0 ? 10 * log10(slow[k]) : -99; double q = p > 0 ? pow(10, (-14 + (db - 75) * .55) / 10) * lit(2, 14, db) * air / slow[k] : 0;    /* 75 dB is loud here, and what is quiet is brought up a little, as ears do */
    sound_db[k] = p > 0 ? 10 * log10(p) : -99; for (j = 0; j < 2; j++) atomic_store_explicit(&want[k][j], pw_sum[k][j] * q, memory_order_relaxed);
  }
  atomic_store_explicit(&far_off, far, memory_order_relaxed); atomic_store_explicit(&volume, VAR(V_SOUND), memory_order_relaxed);
}

/* ---- the sound itself, in the player's own thread: no locks, no memory asked for ---- */
static uint32_t seed = 1;
static inline float white(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return (int32_t)seed / 2147483648.f; }
static inline float chance(void) { return white() * .5f + .5f; }
typedef struct { float lo, bd; } Svf;                                        /* a filter with a low and a band output */
static inline float svf(Svf *f, float x, float g, float k) { float hi = x - f->lo - k * f->bd; f->bd += g * hi; f->lo += g * f->bd; return f->lo; }
typedef struct { float at, to, left; } Drift;                                /* wanders slowly between 0 and 1 */
static inline float drift(Drift *d, float dt, float every) { if ((d->left -= dt) <= 0) { d->to = chance(); d->left = every * (.4f + 1.2f * chance()); } return d->at += (d->to - d->at) * fminf(dt * 2.5f / every, 1); }
static struct { float g[KINDS][2], vol, gust, quick, lap[2], t; Svf w[2], w2[2], lv[2], lw[2], ls[2], ll[2], lm[2], su[2], sv[2], sw[2], fo[2], fp[2], r1[2], r2[2], r3[2]; Drift gusts, flutter, lapd[2], churn[2]; float ch[2], pop[2]; double hum;
  struct { float ph, f, a, d, l, r; } bub[24]; struct { float x, v, d, on; Svf f, s; } car[6]; struct { float ph, f, t, rate, pan; int n; } cr[5]; } S;
void sound_make(float *o, int n)
{
  int i, j, c, k; float dt = 1.f / RATE, to[KINDS][2], vol = atomic_load_explicit(&volume, memory_order_relaxed), away = atomic_load_explicit(&far_off, memory_order_relaxed), cut = 2 * sinf(PI * clampd(4500 / (1 + away / 120), 250, 4500) / RATE), roar = 2 * sinf(PI * clampd(1500 / (1 + atomic_load_explicit(&surf_off, memory_order_relaxed) / 260), 180, 1500) / RATE);
  for (k = 0; k < KINDS; k++) for (c = 0; c < 2; c++) to[k][c] = sqrtf(atomic_load_explicit(&want[k][c], memory_order_relaxed));
  for (i = 0; i < n; i++, o += 2) {
    float m[2] = { 0, 0 };
    if (!(i & 31)) {                                                         /* what changes slowly, 1500 times a second */
      float e = 32 * dt; S.gust = drift(&S.gusts, e, 2.8f); S.quick = drift(&S.flutter, e, .25f); for (c = 0; c < 2; c++) { S.lap[c] = drift(&S.lapd[c], e, .8f); S.ch[c] = drift(&S.churn[c], e, .12f); }
      for (k = 0; k < KINDS; k++) for (c = 0; c < 2; c++) S.g[k][c] += (to[k][c] - S.g[k][c]) * .012f;
      S.vol += (vol - S.vol) * .02f;
    }
    if (S.g[WIND][0] + S.g[WIND][1] > 1e-5f) { float a = .35f + 1.1f * S.gust * S.gust, fc = .012f + .035f * S.gust + .006f * S.quick; for (c = 0; c < 2; c++) m[c] += S.g[WIND][c] * a * 21 * svf(&S.w2[c], svf(&S.w[c], white(), fc, 1.2f), fc * 1.6f, 1.3f); }
    if (S.g[LEAVES][0] + S.g[LEAVES][1] > 1e-5f) { float a = .25f + 1.6f * S.gust * S.gust * (.6f + .7f * S.quick); for (c = 0; c < 2; c++) { float x = white(); svf(&S.lv[c], x, .42f, 1.1f); svf(&S.lw[c], x, .16f, 1.4f); m[c] += S.g[LEAVES][c] * a * svf(&S.ls[c], 4 * S.lv[c].bd + 5.4f * S.lw[c].bd, .55f, 1.4f); } }
    if (S.g[WATER][0] + S.g[WATER][1] > 1e-5f) {
      for (c = 0; c < 2; c++) { float s = S.lap[c]; svf(&S.ll[c], white(), .05f + .09f * s, .9f); m[c] += S.g[WATER][c] * (.1f + 1.9f * s * s) * 4.6f * svf(&S.lm[c], S.ll[c].bd + .4f * S.ll[c].lo, .07f + .10f * s, 1.3f); }
      if (chance() < 45 * dt * (.15f + 2.2f * S.lap[0] * S.lap[0])) for (j = 0; j < 24; j++) if (S.bub[j].a < 1e-3f) { float q = chance(), p = chance(); S.bub[j].f = 350 + 2300 * q * q; S.bub[j].a = .9f + 5 * (1 - q) * chance(); S.bub[j].d = 1 - (22 + 90 * q) * dt; S.bub[j].l = 1 - p; S.bub[j].r = p; S.bub[j].ph = 0; break; }     /* air caught under a wave rings as it comes up */
      for (j = 0; j < 24; j++) if (S.bub[j].a >= 1e-3f) { float v = sinf(S.bub[j].ph) * S.bub[j].a; S.bub[j].ph += 2 * PI * S.bub[j].f * dt; S.bub[j].f *= 1 + 5 * dt; S.bub[j].a *= S.bub[j].d; m[0] += v * S.bub[j].l * S.g[WATER][0]; m[1] += v * S.bub[j].r * S.g[WATER][1]; }
    }
    if (S.g[SURF][0] + S.g[SURF][1] > 1e-5f) for (c = 0; c < 2; c++) {       /* a wave going over: a rumble under a roar, and the roar is what the distance takes */
      float x = white(); svf(&S.sw[c], x, .014f, 1.1f); svf(&S.su[c], x, roar, 1.2f); m[c] += S.g[SURF][c] * (.7f + .6f * S.ch[c]) * (7.5f * S.sw[c].lo + 1.35f / sqrtf(roar) * svf(&S.sv[c], S.su[c].bd, roar * 1.4f, 1.2f));
    }
    if (S.g[FOAM][0] + S.g[FOAM][1] > 1e-5f) for (c = 0; c < 2; c++) {       /* and thousands of small bubbles giving out */
      if (chance() < 900 * dt) S.pop[c] += 5 * white(); S.pop[c] *= .8f; svf(&S.fo[c], white() + S.pop[c], .62f, 1.2f); m[c] += S.g[FOAM][c] * 1.5f * S.fo[c].bd;
    }
    if (S.g[ROAD][0] + S.g[ROAD][1] > 1e-5f) {
      float near = away < 200 ? 1 - away / 200 : 0, base = 1 - .7f * near, tyre = fminf(cut, .13f), up = 1.95f / sqrtf(tyre);
      for (c = 0; c < 2; c++) { float x = white(); svf(&S.r1[c], x, tyre, .9f); svf(&S.r2[c], x, .011f, 1); m[c] += S.g[ROAD][c] * base * (1.5f * up * svf(&S.r3[c], S.r1[c].bd, tyre * 1.5f, 1.3f) + 5 * S.r2[c].bd); }
      if (near > 0) {                                                        /* close by, one car after another */
        if (chance() < 1.1f * dt) for (j = 0; j < 6; j++) if (!S.car[j].on) { S.car[j].on = 1; S.car[j].v = (white() > 0 ? 1 : -1) * (26 + 8 * chance()); S.car[j].x = -S.car[j].v * 5; S.car[j].d = fmaxf(away, 5) * (1 + .5f * chance()); break; }
        for (j = 0; j < 6; j++) if (S.car[j].on) {
          float x = S.car[j].x += S.car[j].v * dt, d2 = x * x + S.car[j].d * S.car[j].d, a, p; if (x * S.car[j].v > 0 && fabsf(x) > fabsf(S.car[j].v) * 5) S.car[j].on = 0;
          a = near * 3.f * S.car[j].d / sqrtf(d2); p = x / sqrtf(d2) * .4f; svf(&S.car[j].f, white(), cut * .75f * (1 - x * S.car[j].v / sqrtf(d2) / 343), .8f);          /* and higher coming than going */
          svf(&S.car[j].s, S.car[j].f.bd, cut * .9f, 1.3f); m[0] += S.g[ROAD][0] * a * (1 - 2 * p) * 1.4f * S.car[j].s.lo; m[1] += S.g[ROAD][1] * a * (1 + 2 * p) * 1.4f * S.car[j].s.lo;
        }
      }
    }
    if (S.g[CRICKETS][0] + S.g[CRICKETS][1] > 1e-5f) for (j = 0; j < 5; j++) {
      float e; if (!S.cr[j].f) { S.cr[j].f = 3900 + 260 * j + 100 * chance(); S.cr[j].rate = 1.7f + .35f * chance(); S.cr[j].pan = (j + .5f) / 5; S.cr[j].t = chance(); }
      if ((S.cr[j].t += dt * S.cr[j].rate) > 1) { S.cr[j].t -= 1; S.cr[j].rate = 1.7f + .35f * chance(); }
      e = S.cr[j].t < .42f ? S.cr[j].t / .14f : 0; e -= floorf(e); e = S.cr[j].t < .42f ? sinf(PI * e) : 0; if (e > 0) { float v = e * e * sinf(S.cr[j].ph) * 2.8f; m[0] += v * (1 - S.cr[j].pan) * S.g[CRICKETS][0]; m[1] += v * S.cr[j].pan * S.g[CRICKETS][1]; }         /* three strokes and a rest */
      S.cr[j].ph += 2 * PI * S.cr[j].f * dt; if (S.cr[j].ph > 2 * PI) S.cr[j].ph -= 2 * PI;
    }
    if (S.g[HUM][0] + S.g[HUM][1] > 1e-5f) { double t = S.hum += dt; float v = 1.75f * (.7f * sin(2 * PI * 120 * t) + .35f * sin(2 * PI * 240 * t + 1) + .18f * sin(2 * PI * 360 * t + 2) + .08f * sin(2 * PI * 600 * t)); if (S.hum > 60) S.hum -= 60; m[0] += v * S.g[HUM][0]; m[1] += v * S.g[HUM][1]; }
    for (c = 0; c < 2; c++) { float v = m[c] * S.vol; o[c] = v / (1 + fabsf(v) * .5f); }
  }
}
int sound_wav(const char *path, double secs)                                 /* the same, into a file */
{
  int n = secs * RATE, i; float *b = malloc((size_t)n * 8 + 8); int16_t *s = malloc((size_t)n * 4 + 4); FILE *f; uint32_t h[11] = { 0x46464952, 36 + n * 4u, 0x45564157, 0x20746d66, 16, 2u << 16 | 1, RATE, RATE * 4, 16u << 16 | 4, 0x61746164, n * 4u };
  sound_make(b, n < RATE ? n : RATE); for (i = 0; i < n; i += RATE / 10) { sound_make(b + 2 * i, n - i < RATE / 10 ? n - i : RATE / 10); if (VAR(V_SEA) > 0) { sea_time += .1 * VAR(V_SEA); sound_hear(.1); } }      /* the waves go on */
  for (i = 0; i < 2 * n; i++) s[i] = lrintf(clampd(b[i], -1, 1) * 32767);
  f = fopen(path, "wb"); i = f && fwrite(h, 44, 1, f) == 1 && (!n || fwrite(s, (size_t)n * 4, 1, f) == 1); if (f && fclose(f)) i = 0;
  free(b); free(s); return i;
}
void sound_say(void) { int k; for (k = 0; k < KINDS; k++) if (sound_db[k] > 5) con_print("%-9s %3.0f dB", KIND[k], sound_db[k]); }

/* ---- PipeWire ---- */
#ifdef PW_PIPEWIRE
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#pragma GCC diagnostic pop
static struct pw_thread_loop *loop; static int asked; static struct pw_stream *stream; static _Atomic int state;
static void on_process(void *data)
{
  struct pw_buffer *b = pw_stream_dequeue_buffer(stream); struct spa_data *d; uint32_t n; (void)data; if (!b) return;
  d = &b->buffer->datas[0]; n = d->data ? d->maxsize / 8 : 0; if (b->requested && b->requested < n) n = b->requested;
  if (n) sound_make(d->data, n);
  d->chunk->offset = 0; d->chunk->stride = 8; d->chunk->size = n * 8; pw_stream_queue_buffer(stream, b);
}
static void on_state(void *data, enum pw_stream_state old, enum pw_stream_state now, const char *err) { (void)data; (void)old; (void)err; atomic_store(&state, now); }
static const struct pw_stream_events EV = { PW_VERSION_STREAM_EVENTS, .process = on_process, .state_changed = on_state };
int sound_start(void)
{
  uint8_t pod[1024]; struct spa_pod_builder bl = SPA_POD_BUILDER_INIT(pod, sizeof pod); const struct spa_pod *p[1];
  struct spa_audio_info_raw info = { .format = SPA_AUDIO_FORMAT_F32, .rate = RATE, .channels = 2, .position = { SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR } };
  if (loop) return 1;
  asked = 1;
  pw_init(NULL, NULL); if (!(loop = pw_thread_loop_new("pathwire-sound", NULL))) return 0;
  stream = pw_stream_new_simple(pw_thread_loop_get_loop(loop), "pathwire", pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Game", NULL), &EV, NULL);
  p[0] = spa_format_audio_raw_build(&bl, SPA_PARAM_EnumFormat, &info);
  if (!stream || pw_stream_connect(stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS, p, 1) < 0 || pw_thread_loop_start(loop) < 0) { if (stream) pw_stream_destroy(stream); pw_thread_loop_destroy(loop); stream = NULL; loop = NULL; return 0; }
  return 1;
}
void sound_stop(void) { if (!loop) return; pw_thread_loop_stop(loop); pw_stream_destroy(stream); pw_thread_loop_destroy(loop); loop = NULL; stream = NULL; pw_deinit(); }
const char *sound_state(void) { return !loop ? asked ? "off: PipeWire does not answer" : "off" : pw_stream_state_as_string(atomic_load(&state)); }
#else
int sound_start(void) { return 0; }
void sound_stop(void) { }
const char *sound_state(void) { return "off: built without PipeWire"; }
#endif
