/* guide.c - a thing that leads you somewhere.
 *
 * Any entity can: leads=NAME, or leads=LAT,LON, says where to. Until you are there it keeps a few steps ahead of you, on
 * the way, always where you can see it: turn toward it and it is in front of you, turn away and it waits at that edge of
 * the picture. At walking height it walks. "follow" has it take you: up, across and down again, no faster than looks good
 * at that height, coming in from the front of what it leads to. Once you are there it stands beside it, with arrived= the
 * day, and from then on is a thing like any other. Where it is on the way is not written down anywhere: lat and lon are
 * where it will stand.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "pw.h"

typedef struct { double la, lo, up, az, tilt; double rla, rlo, ryaw; char name[96]; } End;      /* where you will stand, and look; where it will */
static struct { char name[48]; int leading; double x, y, ahead, v; V3 at; double yaw; int placed, still; double left; Geo geo; int geo_up; } g;
static struct { int on; double alt, grd, t, course, az, tilt, oaz, otilt, idle, waz, wtilt, la, lo, up, faz, ftilt; } ride;      /* height, ground, seconds, which way; looking there, and turned by you; and what was put in cam last */
int guide_asked; double guide_near = 1e30;                                   /* how near the eye something has to be seen */

static double ease(double a, double b, double x) { x = clampd((x - a) / (b - a), 0, 1); return x * x * (3 - 2 * x); }
static double turn(double a) { return remainder(a, 360); }
static double bearing(double la1, double lo1, double la2, double lo2)
{
  double a = la1 * RAD, b = la2 * RAD, l = (lo2 - lo1) * RAD; return atan2(sin(l) * cos(b), cos(a) * sin(b) - sin(a) * cos(b) * cos(l)) / RAD;
}
static double apart(double la1, double lo1, double la2, double lo2) { V3 d = vsub(ecef(la1, lo1, 0), ecef(la2, lo2, 0)); return 2 * WGS_A * asin(fmin(vlen(d) / 2 / WGS_A, 1)); }
static void step(double *la, double *lo, double az, double d)               /* d metres on, along a great circle */
{
  if (d < 2000) { double k = m_per_lat(*la), q = m_per_lon(*la); *la += d * cos(az * RAD) / k; *lo += d * sin(az * RAD) / q; }
  else { double a = d / WGS_A, p = *la * RAD, z = az * RAD, s = asin(clampd(sin(p) * cos(a) + cos(p) * sin(a) * cos(z), -1, 1)); *lo += atan2(sin(z) * sin(a) * cos(p), cos(a) - sin(p) * sin(s)) / RAD; *la = s / RAD; }
  if (*lo > 180) *lo -= 360;
  if (*lo < -180) *lo += 360;
}

static int leader(void)                                                      /* the first that leads and has not arrived */
{
  static int was = -1, i; const char *a; if (runs_bare && !guide_asked) return -1;                /* the world as its file has it: nobody to lead, until asked */
  if (was == ents_version && i < nents) return i;
  for (was = ents_version, i = 0; i < nents; i++) if (ent_get(&ents[i], "leads") && !((a = ent_get(&ents[i], "arrived")) && *a) && defs[ents[i].def].npart && !ents[i].hide) return i;
  return i = -1;
}

static int where_to(const char *s, End *e)
{
  int i = ent_find(s); double yaw = 0, r = 3, mid = 0, D, gr, ge; char *c; const char *v;
  if (i >= 0) { const Ent *t = &ents[i]; e->la = mpf_get_d(t->geo.lat); e->lo = mpf_get_d(t->geo.lon); yaw = t->yaw; snprintf(e->name, sizeof e->name, "%s", t->label ? t->label : t->name); if (defs[t->def].npart) { r = t->r; mid = mpf_get_d(t->geo.alt) + vdot(t->mid, enu_at(e->la, e->lo).u); } }
  else if (strchr(s, ',')) { e->la = strtod(s, &c); e->lo = strtod(strchr(s, ',') + 1, &c); if (!(fabs(e->la) <= 90)) return 0; snprintf(e->name, sizeof e->name, "%s", s); }
  else return 0;
  D = i >= 0 && (v = ent_get(&ents[i], "front")) ? len_d(v, 2.4 * r) : fmax(2.4 * r, 3); gr = ground(e->la, e->lo, .01); if (!mid) mid = gr;
  e->rla = e->la; e->rlo = e->lo; step(&e->rla, &e->rlo, yaw, D * .52); step(&e->rla, &e->rlo, yaw - 90, fmin(.22 * D, 40));       /* it: on the right of someone who looks at the front */
  step(&e->la, &e->lo, yaw, D); ge = ground(e->la, e->lo, .01); e->az = fmod(yaw + 540, 360); e->up = r < 25 ? 1.7 : r * .4; e->tilt = clampd(90 + atan2(mid - ge - e->up, D) / RAD, 20, 110);
  e->ryaw = bearing(e->la, e->lo, e->rla, e->rlo);
  return 1;
}

static V3 eye_now(V3 *f, V3 *r, V3 *u, double *la, double *lo, double *alt)  /* view_set() in doubles, for the frame about to be drawn */
{
  double t = cam.tilt * RAD, a = cam.az * RAD; V3 p, H; Enu e; *la = mpf_get_d(cam.at.lat); *lo = mpf_get_d(cam.at.lon); e = enu_at(*la, *lo); p = ecef(*la, *lo, *alt = cam.ground + cam.up);
  H = vadd(vmul(e.n, cos(a)), vmul(e.e, sin(a))); *f = vadd(vmul(H, sin(t)), vmul(e.u, -cos(t))); *r = vcross(H, e.u); *u = vcross(*r, *f);
  if (!cam.walk) { p = vmad(p, *f, -cam.dist); geodetic(p, la, lo, alt); }
  return p;
}

static void stand_at(Ent *e, V3 p, double yaw)                               /* only until things are next worked out: nothing is written down */
{
  double la, lo, alt, cy = cos(yaw * RAD), sy = sin(yaw * RAD); const Def *d = &defs[e->def]; Enu f; if (!g.geo_up) { geo_init(&g.geo); g.geo_up = 1; }
  geodetic(p, &la, &lo, &alt); f = enu_at(la, lo); geo_setd(&g.geo, la, lo, alt); fix_of_geo(&e->fix, &g.geo);
  e->bx = vadd(vmul(f.e, cy), vmul(f.n, -sy)); e->by = vadd(vmul(f.e, sy), vmul(f.n, cy)); e->bz = f.u;
  e->mid = vmad(vmad(vmul(e->bx, (d->lo[0] + d->hi[0]) / 2 * e->sc[0]), e->by, (d->lo[1] + d->hi[1]) / 2 * e->sc[1]), e->bz, (d->lo[2] + d->hi[2]) / 2 * e->sc[2]);
}

int guide_leading(void) { return g.leading ? leader() : -1; }
int guide_riding(void) { return ride.on; }
int guide_say(char *a, size_t n)                                             /* what to write over it */
{
  char b[64]; End e; const char *to; int i = guide_leading(); if (i < 0 || !(to = ent_get(&ents[i], "leads")) || !where_to(to, &e)) return 0;
  len_short(g.left, b, sizeof b, 0); snprintf(a, n, ride.on ? "%s  %s" : "%s  %s  J: take me there", e.name, b); return 1;
}

static void arrive(Ent *e, const End *to)
{
  char d[24], n[64]; time_t t = time(NULL); struct tm tm; int k, j; localtime_r(&t, &tm); strftime(d, sizeof d, "%Y-%m-%d", &tm);
  for (k = j = 0; e->name[k] && j < (int)sizeof n - 2; k++) { if (e->name[k] == '"') n[j++] = '\\'; n[j++] = e->name[k]; } n[j] = 0;
  g.leading = 0; con_print("%s: here is %s", e->name, to->name);
  cmdf("set \"%s\" lat=%.9f lon=%.9f yaw=%.4g arrived=%s", n, to->rla, to->rlo, fmod(to->ryaw + 360, 360), d);
}

void guide_ride(int on)
{
  V3 f, r, u; double la, lo, alt; int i; End to; guide_asked = 1; i = leader();
  if (!on) { ride.on = 0; return; }
  if (i < 0) { con_print("nothing is leading you anywhere (try: guide NAME)"); return; }
  if (!where_to(ent_get(&ents[i], "leads"), &to)) { con_print("where is %s?", ent_get(&ents[i], "leads")); return; }
  cmd("stop"); eye_now(&f, &r, &u, &la, &lo, &alt);
  memset(&ride, 0, sizeof ride); ride.on = 1; ride.az = cam.az; ride.tilt = cam.tilt; ride.course = bearing(la, lo, to.la, to.lo);
  geo_setd(&cam.at, la, lo, 0); cam.walk = 1; cam.ground = ground(la, lo, .01); cam.up = fmax(alt - cam.ground, .3); ride.alt = cam.up; ride.grd = cam.ground;     /* being there and looking out, with nothing in the picture changed */
  con_print("riding to %s. Drag to look about. Move, or J, and you fly yourself", to.name);
}

/* a moment of being taken there. Speed goes with height, so it all goes by at one pace, and height with how far it is from
   both ends: a third of the way left, but never far out into space. It steers for a place out in front of where it is going,
   nearer the nearer it gets, and so comes in from there whichever way it came */
static void carry(double dt, const End *to)
{
  double la = mpf_get_d(cam.at.lat), lo = mpf_get_d(cam.at.lon), left, aim, d, h, v, want, dip, w, gr, az, tilt, la2 = to->la, lo2 = to->lo;
  left = apart(la, lo, to->la, to->lo);
  if (left > .01) {
    double q = .62 * fmin(left, 4e5), back = turn(to->az + 180); step(&la2, &lo2, back, q); aim = bearing(la, lo, la2, lo2);
    if (fabs(turn(bearing(to->la, to->lo, la, lo) - back)) > 172 && left > 50) aim += 12;           /* straight behind it: to one side, or it would pass overhead */
    ride.course = left < 4 ? bearing(la, lo, to->la, to->lo) : ride.course + turn(aim - ride.course) * (1 - exp(-dt / (left < 400 ? .15 : .35)));
  }
  ride.t += dt;
  want = to->up + .34 * fmax(left - 5, 0) * ease(20, 160, left); want = fmin(want, 2.6e6 * (1 - exp(-want / 2.6e6)));
  h = ride.alt; v = 1.35 * fmax(h, 2.2 + .07 * fmin(left, 40)) * ease(-.4, 2.2, ride.t); v = fmin(v, 1.1 * left + .25);
  d = fmin(v * dt, left);
  if (h < want) h = fmin(want, h + fmin(.7 * v * dt, want - h)); else h += (want - h) * (1 - exp(-dt / (1.5 - 1.05 * ease(0, 4, ride.t))));       /* up at a slope, down on to the line in */
  ride.alt = h; if (d > 0) { double l2; step(&la, &lo, ride.course, d); l2 = apart(la, lo, to->la, to->lo); if (left < .02 || l2 < .004) { la = to->la; lo = to->lo; } left = l2; }
  gr = ground(la, lo, fmax(h * .2, .01)); ride.grd += (gr - ride.grd) * (h > 3e4 ? 1 : 1 - exp(-dt / clampd(h / 60, .06, .5))); if (left < 1) ride.grd += (gr - ride.grd) * .2;
  dip = acos(WGS_A / (WGS_A + h)) / RAD; w = 1 - ease(7, 70, left);           /* w: you are nearly there, so look at it */
  az = ride.course; tilt = 90 - dip - 9 - 5 * ease(100, 5e4, h);
  if (left < 60) { double b = bearing(la, lo, to->la, to->lo); az = left > 3 ? b : to->az; }
  az = az + turn(to->az - az) * w; tilt += (to->tilt - tilt) * w;
  { double k = 1 - exp(-dt / .35);                                        /* never whip round: 30 degrees a second */
    ride.waz += (clampd(turn(az - ride.az) * 1.5, -30, 30) - ride.waz) * k; ride.wtilt += (clampd((tilt - ride.tilt) * 1.5, -20, 20) - ride.wtilt) * k; ride.az += ride.waz * dt; ride.tilt += ride.wtilt * dt; }
  if (ride.idle > 1.2) { double k = exp(-dt / .5); ride.oaz *= k; ride.otilt *= k; }                                   /* looked about: and back, when you let go */
  geo_setd(&cam.at, la, lo, 0); cam.ground = ground(la, lo, fmax(h * .03, .01)); cam.up = fmax(ride.grd + h - cam.ground, .3); cam.az = fmod(ride.az + ride.oaz + 720, 360); cam.tilt = clampd(ride.tilt + ride.otilt, 5, 170);
  ride.la = la; ride.lo = lo; ride.up = cam.up; ride.faz = cam.az; ride.ftilt = cam.tilt; dirty = 1; g.left = left;
  if (left <= 0 && fabs(turn(ride.az - to->az)) < .05 && fabs(ride.tilt - to->tilt) < .05) ride.on = 0;
}

/* once a frame, after everything else has moved you */
void guide_frame(double dt)
{
  int i = runs_playing() ? -1 : leader(); Ent *e; End to; V3 p, f, r, u, at, rest; double la, lo, alt, half, asp, d, x, y, k, down, home, yaw, top, hgt, ahead, move; static V3 was; const char *s;
  guide_near = 1e30; if (i < 0 || !(s = ent_get(&ents[i], "leads")) || !where_to(s, &to)) { g.leading = 0; ride.on = 0; return; }
  e = &ents[i]; hgt = (defs[e->def].hi[2] - defs[e->def].lo[2]) * e->sc[2]; if (strcmp(g.name, e->name)) { snprintf(g.name, sizeof g.name, "%s", e->name); g.placed = 0; }
  if (ride.on) {
    double a = turn(cam.az - ride.faz), t = cam.tilt - ride.ftilt; int turned = fabs(a) + fabs(t) > 1e-9;
    if (ride.t > 0 && (!cam.walk || mpf_get_d(cam.at.lat) != ride.la || mpf_get_d(cam.at.lon) != ride.lo || cam.up != ride.up)) { ride.on = 0; con_print("you are flying yourself. J: take me there"); }      /* something else moved you */
    else { if (ride.t > 0 && turned) { ride.oaz = turn(ride.oaz + a); ride.otilt += t; ride.idle = 0; } else ride.idle += dt; carry(dt, &to); }
  }
  p = eye_now(&f, &r, &u, &la, &lo, &alt); half = tan(VAR(V_FOV) * RAD / 2); asp = win_h ? (double)win_w / win_h : 1.6;
  if (!ride.on) g.left = geo_dist(la, lo, to.la, to.lo, NULL);
  move = vlen(vsub(p, was)); was = p;
  if (!ride.on && g.left < 5 && alt - ground(la, lo, .01) < 12) { arrive(e, &to); return; }
  /* where it is in the picture: x and y, over how far it is. Looking out it is on the way there, or at that edge; looking down, that way on the map */
  d = turn(bearing(la, lo, to.la, to.lo) - cam.az); down = ease(30, 65, 90 - cam.tilt);
  x = fabs(d) < 85 ? tan(d * RAD) : d < 0 ? -1e9 : 1e9; x = clampd(x, -.70 * asp * half, .70 * asp * half); y = -.13;
  if (ride.on) { x = .13 * asp * half; y = -.20; }
  x += (sin(d * RAD) * .55 * half - x) * down; y += (cos(d * RAD) * .55 * half - y) * down;
  ahead = fmax(8, 4.4 * hgt); ahead *= 1 + .3 * (1 - exp(-move / fmax(dt, 1e-3) / 40));                  /* a little farther on while you move */
  k = g.placed ? 1 - exp(-dt / .22) : 1; g.x += (x - g.x) * k; g.y += (y - g.y) * k; g.ahead += (ahead - g.ahead) * k;
  if (fabs(g.x - x) + fabs(g.y - y) < 2e-4 && fabs(g.ahead - ahead) < 2e-3) { g.x = x; g.y = y; g.ahead = ahead; }
  at = vmad(p, vnorm(vadd(f, vadd(vmul(r, g.x), vmul(u, g.y)))), g.ahead); at = vmad(at, enu_at(la, lo).u, -hgt / 2);
  { double a, b, c; geodetic(at, &a, &b, &c); top = ground(a, b, .01) + .06; if (c < top) at = vmad(at, enu_at(a, b).u, top - c); yaw = bearing(la, lo, a, b); }
  rest = ecef(to.rla, to.rlo, ground(to.rla, to.rlo, .01)); home = 1 - ease(9, 45, g.left + fmax(alt - to.up - ground(la, lo, 1), 0));      /* nearly there it goes on ahead, and waits */
  if (home > 0) { at = vadd(vmul(at, 1 - home), vmul(rest, home)); yaw += turn(to.ryaw - yaw) * home; }
  if (!g.placed || vlen(vsub(at, g.at)) > 1e-4 || fabs(turn(yaw - g.yaw)) > 1e-3) { g.at = at; g.yaw = yaw; dirty = 1; }
  g.placed = g.leading = 1; stand_at(e, g.at, g.yaw); guide_near = g.ahead * .3;
}
