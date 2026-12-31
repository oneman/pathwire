/* con.c - the words on the screen: the console that drops down, and the names and numbers over the picture.
 *
 * Text is the 8x12 pixel font from twentysix; names of places are written in
 * its 5x5 lowercase letters.
 */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "font.h"
#include "keys.h"
#include "letters.h"
#include "pw.h"

int con_open, con_mute; static int echo_out = 1;
#define NLINE 2000
#define NCOL 200
static char text_[NLINE][NCOL]; static int nline, page; static char in[NCOL * 2]; static int cur;
static char *hist[200]; static int nhist, ihist;

void con_print(const char *fmt, ...)
{
  char b[4096], *s = b; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
  if (con_mute) return;
  if (echo_out) { fputs(b, stdout); fputc('\n', stdout); fflush(stdout); }
  do { char *e = strchr(s, '\n'); size_t n = e ? (size_t)(e - s) : strlen(s); if (n >= NCOL) n = NCOL - 1; memcpy(text_[nline % NLINE], s, n); text_[nline++ % NLINE][n] = 0; s = e ? e + 1 : NULL; } while (s);
  dirty |= 2;
}
int shooting;                                                                 /* a picture being saved: leave out what was last said */
void con_page(int d) { page = clampd(page + d, 0, fmin(nline, NLINE) - 1); dirty |= 2; }

void con_key(int k, int shift, int ctrl)                                     /* evdev code; the same as set 1 for the letters */
{
  int n = strlen(in), c = 0;
  dirty |= 2;
  switch (k) {
  case 28: case 96:
    if (!n) return;
    con_print("] %s", in);
    if (!nhist || strcmp(hist[nhist - 1], in)) { if (nhist == 200) { free(hist[0]); memmove(hist, hist + 1, 199 * sizeof *hist); nhist--; } hist[nhist++] = strdup(in); }
    ihist = nhist; { char l[sizeof in]; strcpy(l, in); *in = 0; cur = page = 0; cmd(l); } return;
  case 14: if (cur) { memmove(in + cur - 1, in + cur, n - cur + 1); cur--; } return;
  case 111: if (cur < n) memmove(in + cur, in + cur + 1, n - cur); return;
  case 15: in[cur] = 0; con_print("] %s", in); cmd_complete(in, in, sizeof in); cur = strlen(in); return;
  case 103: if (ihist > 0) { strcpy(in, hist[--ihist]); cur = strlen(in); } return;
  case 108: if (ihist < nhist - 1) strcpy(in, hist[++ihist]); else { ihist = nhist; *in = 0; } cur = strlen(in); return;
  case 105: if (cur) cur--; return; case 106: if (cur < n) cur++; return; case 102: cur = 0; return; case 107: cur = n; return;
  case 104: con_page(8); return; case 109: con_page(-8); return;
  }
  if (ctrl) { if (k == 22) { *in = 0; cur = 0; } return; }
  if (k < 64) c = KEY_ASCII[shift != 0][k];
  if (!c && k < 64) c = KEY_ASCII[0][k];                                      /* shift and space is a space */
  if (c && n < (int)sizeof in - 2) { memmove(in + cur + 1, in + cur, n - cur + 1); in[cur++] = c; }
}

/* ------------------------------------------------------------------ drawing on the frame */
typedef struct { uint32_t *p; int w, h; } Fb;
static inline void blend(uint32_t *d, uint32_t c, int a)                      /* a 0..256 */
{
  uint32_t rb = *d & 0xff00ff, g = *d & 0xff00; rb += (((c & 0xff00ff) - rb) * a >> 8) & 0xff00ff; (void)rb;
  { int r = *d >> 16 & 255, gg = g >> 8, b = *d & 255; r += (((int)(c >> 16 & 255) - r) * a) >> 8; gg += (((int)(c >> 8 & 255) - gg) * a) >> 8; b += (((int)(c & 255) - b) * a) >> 8; if (over_lo) { int o = *d >> 24; o += ((255 - o) * a) >> 8; *d = (uint32_t)o << 24; } else *d = 0; *d |= r << 16 | gg << 8 | b; }
}
static void rect(Fb *f, int x, int y, int w, int h, uint32_t c, int a)
{
  int i, j, x1 = x + w > f->w ? f->w : x + w, y1 = y + h > f->h ? f->h : y + h; if (x < 0) x = 0; if (y < 0) y = 0;
  if (over_lo && x < x1) for (j = y; j < y1; j++) { if (x < over_lo[j]) over_lo[j] = x; if (x1 > over_hi[j]) over_hi[j] = x1; }
  uint32_t bare = 0; if (over_lo || a == 256) blend(&bare, c, a);                                       /* what comes of it on clear glass, or if nothing shows through */
  for (j = y; j < y1; j++) { uint32_t *d = &f->p[(size_t)j * f->w]; if (a == 256) for (i = x; i < x1; i++) d[i] = bare; else for (i = x; i < x1; i++) if (over_lo && !d[i]) d[i] = bare; else blend(&d[i], c, a); }
}
static void txt(Fb *f, int x, int y, const char *s, int k, uint32_t c, int shadow)
{
  int r, i;
  for (; *s; s++, x += FONT_W * k) { const unsigned char *g = font_glyph((unsigned char)*s); for (r = 0; r < FONT_H; r++) for (i = 0; i < FONT_W; i++) if (g[r] & 0x80 >> i) { if (shadow) rect(f, x + i * k + (k + 1) / 2, y + r * k + (k + 1) / 2, k, k, 0x101418, 170); rect(f, x + i * k, y + r * k, k, k, c, 256); } }
}
static int txw(const char *s, int k) { return (int)strlen(s) * FONT_W * k; }
static void small(Fb *f, int x, int y, const char *s, int k, uint32_t c)      /* 5x5; a halo so it reads on anything */
{
  int pass, r, i, x0 = x;
  for (pass = 0; pass < 2; pass++) for (x = x0, i = 0; s[i]; i++, x += 6 * k) if (isalpha((unsigned char)s[i])) for (r = 0; r < 25; r++) if (LETTERS[tolower((unsigned char)s[i]) - 'a'][r / 5][r % 5] == '#') { int m = pass ? 0 : (k + 1) / 2; rect(f, x + r % 5 * k - m, y + r / 5 * k - m, k + 2 * m, k + 2 * m, pass ? c : 0x101418, pass ? 256 : 150); }
}
static void line2(Fb *f, double x0, double y0, double x1, double y1, uint32_t c, int a, int wide)
{
  double dx = x1 - x0, dy = y1 - y0, l = fmax(fabs(dx), fabs(dy)), t0 = 0, t1 = 1; int i, n;
#define CUT(p, q) do { double p_ = p, q_ = q; if (p_ == 0) { if (q_ < 0) return; } else { double r_ = q_ / p_; if (p_ < 0) t0 = fmax(t0, r_); else t1 = fmin(t1, r_); } } while (0)
  CUT(-dx, x0 + 4); CUT(dx, f->w + 4 - x0); CUT(-dy, y0 + 4); CUT(dy, f->h + 4 - y0); if (t0 > t1) return;
  x0 += t0 * dx; y0 += t0 * dy; l *= t1 - t0; dx *= t1 - t0; dy *= t1 - t0; n = (int)l + 1;
  for (i = 0; i <= n; i++) rect(f, (int)floor(x0 + dx * i / n) - (wide - 1) / 2, (int)floor(y0 + dy * i / n) - (wide - 1) / 2, wide, wide, c, a);
}

/* eye-relative to window pixels; how far away */
static int spot(Fb *f, V3 p, double *x, double *y) { if (!project(p, x, y)) return 0; *x *= (double)f->w / view.w; *y *= (double)f->h / view.h; return 1; }
static int seen(Fb *f, double x, double y, double d, double slack) { Pick p; if (x < 0 || y < 0 || x >= f->w || y >= f->h) return 0; return !pick(x, y, f->w, f->h, &p) || p.dist > d - slack; }

static int behind_earth(V3 p)                                               /* is the round of the earth in the way? Hills are not asked */
{
  double r = WGS_A - 20, q = r - (WGS_A - WGS_B), a, b, c; V3 o = v3(view.eyed.x / r, view.eyed.y / r, view.eyed.z / q), d = v3(p.x / r, p.y / r, p.z / q);
  a = vdot(d, d); b = -vdot(o, d); c = vdot(o, o) - 1; return c > 0 && b > 0 && b < a && b * b > a * c;
}

static struct { int x0, y0, x1, y1; } used[400]; static int nused;
static int room(int x, int y, int w, int h)
{
  int i; for (i = 0; i < nused; i++) if (x < used[i].x1 && x + w > used[i].x0 && y < used[i].y1 && y + h > used[i].y0) return 0;
  if (nused < 400) { used[nused].x0 = x - 4; used[nused].y0 = y - 2; used[nused].x1 = x + w + 4; used[nused++].y1 = y + h + 2; }
  return 1;
}

static V3 on_ground(double la, double lo, double up) { return vsub(ecef(la, lo, ground(la, lo, cam.dist * .002) + up), view.eyed); }
/* the same for a road: up on its bridge, where that is drawn */
static V3 on_road(double la, double lo) { V3 p = on_ground(la, lo, 0), n; double h; return vlen(p) < UP * view.fy && deck_top(la, lo, &h, &n) ? vsub(ecef(la, lo, h), view.eyed) : p; }

static int end_of(const char *s, V3 *rel, double *la, double *lo)
{
  int i = s ? ent_find(s) : -1; char *e;
  if (i >= 0) { *la = mpf_get_d(ents[i].geo.lat); *lo = mpf_get_d(ents[i].geo.lon); *rel = vadd(ents[i].rel, ents[i].mid); return 1; }
  if (!s || !strchr(s, ',')) return 0;
  *la = strtod(s, &e); *lo = strtod(strchr(s, ',') + 1, &e); *rel = on_ground(*la, *lo, 0);
  return 1;
}

static void draw_links(Fb *f, int k)
{
  int i, j;
  for (i = 0; i < nents; i++) if (ents[i].link && !ents[i].hide) {
    V3 a, b, p; double la, lo, la2, lo2, m, x, y, px = 0, py = 0, bx = 0, by = 0; int n = 96, was = 0, mid = 0; char t[96], s[160]; uint32_t c = i == sel ? 0xffe08a : ents[i].hascolor ? ents[i].color : 0xff9d3c;
    if (!end_of(ents[i].a, &a, &la, &lo) || !end_of(ents[i].b, &b, &la2, &lo2)) continue;
    m = geo_dist(la, lo, la2, lo2, NULL);
    for (j = 0; j <= n; j++) {
      double u = (double)j / n; int ok; p = m > 3000 ? on_ground(la + (la2 - la) * u, lo + (lo2 - lo) * u, m * .0004) : vadd(vmul(a, 1 - u), vmul(b, u));
      ok = spot(f, p, &x, &y); if (ok && m > 3000 && (behind_earth(p) || view.eyealt - view.ground < vlen(p) * .003)) ok = 0;      /* seen so flat along the ground, trees and hills are in the way */
      if (ok && was) line2(f, px, py, x, y, c, 220, k > 1 ? 2 : 1);
      if (ok && j == n / 2) { mid = 1; bx = x; by = y; } if (ok && (j == 0 || j == n)) rect(f, x - 2 * k, y - 2 * k, 4 * k, 4 * k, c, 256);
      was = ok; px = x; py = y;
    }
    if (mid) { len_text(m > 3000 ? m : vlen(vsub(a, b)), t, sizeof t); snprintf(s, sizeof s, "%s%s%s", ents[i].label ? ents[i].label : "", ents[i].label ? "  " : "", t); if (room(bx - txw(s, k) / 2, by - 16 * k, txw(s, k), 12 * k)) { rect(f, bx - txw(s, k) / 2 - 4, by - 16 * k - 2, txw(s, k) + 8, 12 * k + 4, 0x101418, 170); txt(f, bx - txw(s, k) / 2, by - 16 * k, s, k, c, 0); } }
  }
}

static int by_show(const void *a, const void *b) { double x = ents[*(const int *)a].show + ents[*(const int *)a].r, y = ents[*(const int *)b].show + ents[*(const int *)b].r; return x > y ? -1 : x < y; }

static void draw_labels(Fb *f, int k)
{
  int *o = malloc((nents + 1) * sizeof *o), n = 0, i, j;
  for (i = 0; i < nents; i++) if (ents[i].label && !ents[i].link && !ents[i].hide) o[n++] = i;
  qsort(o, n, sizeof *o, by_show);
  for (j = -1; j < n; j++) {
    const Ent *e; double x, y, d, far; V3 p; int pl, w, h; i = j < 0 ? sel : o[j]; if (i < 0 || (j >= 0 && i == sel) || !ents[i].label || ents[i].link) continue;
    if (i == guide_leading()) continue;
    e = &ents[i]; pl = !defs[e->def].npart; p = vadd(e->rel, e->mid); if (!pl) p = vmad(p, e->bz, (defs[e->def].hi[2] - defs[e->def].lo[2]) * e->sc[2] * .5);
    d = vlen(p); far = e->show > 0 ? e->show : e->r * 120; if (d > far || (pl && d < far * .004)) continue;
    if (pl) p = vmad(p, view.enu.u, d * .003);
    if (!spot(f, p, &x, &y) || !seen(f, x, y, d, d * .05 + e->r * 1.2)) continue;
    if (pl) {
      int s = d < far * .25 ? k + 1 : k; w = (int)strlen(e->label) * 6 * s; h = 5 * s;
      if (!room(x - w / 2, y - h - 6 * k, w, h + 6 * k)) continue;
      rect(f, x - k - 1, y - k - 1, 2 * k + 2, 2 * k + 2, 0x101418, 170); rect(f, x - k, y - k, 2 * k, 2 * k, 0xfff6d8, 256); small(f, x - w / 2, y - h - 5 * k, e->label, s, 0xfff6d8);
    } else {
      w = txw(e->label, k); h = 12 * k; if (!room(x - w / 2, y - h - 10 * k, w, h)) continue;
      line2(f, x, y, x, y - 9 * k, 0xe8f0f4, 200, 1); rect(f, x - w / 2 - 3, y - h - 10 * k - 2, w + 6, h + 3, 0x101418, 150); txt(f, x - w / 2, y - h - 10 * k, e->label, k, i == sel ? 0xffe08a : 0xe8f0f4, 0);
    }
  }
  free(o);
}

/* over what leads you: who it is, where to and how far. It is written even with the names of things turned off */
static void draw_guide(Fb *f, int below, int s)                              /* below: what is written along the top */
{
  int i = guide_leading(), w, w1, w2; char t[160]; const Ent *e; V3 p; double x, y; if (i < 0 || !guide_say(t, sizeof t)) return;
  e = &ents[i]; p = vmad(vadd(e->rel, e->mid), e->bz, (defs[e->def].hi[2] - defs[e->def].lo[2]) * e->sc[2] * .5); if (!spot(f, p, &x, &y)) return;
  w1 = txw(e->name, s); w2 = txw(t, s); w = w1 > w2 ? w1 : w2; x = clampd(x, w / 2 + 8, fmax(f->w - w / 2 - 8, w / 2 + 8)); y = fmax(y - 32 * s, below + 8 * s); room(x - w / 2 - 4, y - 3, w + 8, 27 * s + 4);
  rect(f, x - w / 2 - 4 * s, y - 3 * s, w + 8 * s, 30 * s, 0x2a0c0a, 190); rect(f, x - w / 2 - 4 * s, y + 27 * s, w + 8 * s, s, 0xff3a28, 256); txt(f, x - w1 / 2, y, e->name, s, 0xff8a78, 0); txt(f, x - w2 / 2, y + 13 * s, t, s, 0xfff0e8, 0);
}

/* road names. Each stays where it was put for as long as that place is in the picture; now and then roads without one get one */
static void draw_roads(Fb *f, int k)
{
  static struct { int name, cls; double la, lo, x, y; } at[64]; static int n, turn; static double la_, lo_, dist_, az_;
  double la = mpf_get_d(cam.at.lat), lo = mpf_get_d(cam.at.lon), h = cam.walk ? cam.up * 4 : cam.dist, R = fmin(h * 1.2, 1.5e5), dy = R / 111000, dx = dy / fmax(cos(la * RAD), .1); int i, j, m, maxc = h < 1500 ? 5 : h < 6000 ? 3 : h < 25000 ? 2 : h < 6e4 ? 1 : 0, moved; struct { int name, cls; double la, lo, d; } best[64];
  if (h > 3e5 || h < 12 || !VAR(V_ROADS)) { n = 0; return; }
  for (i = j = 0; i < n; i++) if (at[i].cls <= maxc && spot(f, on_road(at[i].la, at[i].lo), &at[i].x, &at[i].y) && at[i].x > 20 && at[i].y > 40 && at[i].x < f->w - 20 && at[i].y < f->h - 40) at[j++] = at[i];
  n = j; moved = la != la_ || lo != lo_ || cam.dist != dist_ || cam.az != az_; la_ = la; lo_ = lo; dist_ = cam.dist; az_ = cam.az;
  if (moved ? turn++ % 12 == 0 : turn) {                                     /* and once more when it comes to rest */
    if (!moved) turn = 0;
    for (i = m = 0; i < nlines; i++) {
      const Line *l = &lines[i]; const char *nm = line_names[l->name]; int b, step;
      if (l->cls > maxc || l->under || !*nm || l->la1 < la - dy || l->la0 > la + dy || l->lo1 < lo - dx || l->lo0 > lo + dx || strlen(nm) > 26) continue;
      for (b = 0; b < n && at[b].name != l->name; b++) ;
      if (b < n) continue;
      for (b = 0; b < m && best[b].name != l->name; b++) ;
      if (b == 64) continue;
      if (b == m) { best[m].name = l->name; best[m].cls = l->cls; best[m++].d = 1e30; }
      for (step = 1 + l->n / 200, j = 0; j < l->n; j += step) {
        double x, y, d; const double *p = l->pt + 2 * j; if (fabs(p[0] - la) > dy || fabs(p[1] - lo) > dx || !spot(f, on_ground(p[0], p[1], 0), &x, &y) || x < 60 || y < 80 || x > f->w - 60 || y > f->h - 80) continue;
        d = hypot(x - f->w / 2., y - f->h / 2.); if (d < f->h * .12) d += f->h * .3; if (d < best[b].d) { best[b].d = d; best[b].la = p[0]; best[b].lo = p[1]; }
      }
    }
    for (i = 0; i <= 5; i++) for (j = 0; j < m && n < 64; j++) if (best[j].cls == i && best[j].d < 1e29) { at[n].name = best[j].name; at[n].cls = i; at[n].la = best[j].la; at[n].lo = best[j].lo; if (spot(f, on_road(at[n].la, at[n].lo), &at[n].x, &at[n].y)) n++; }
  }
  for (i = 0; i <= 5; i++) for (j = 0; j < n; j++) if (at[j].cls == i) {
    const char *s = line_names[at[j].name]; int w = txw(s, 1), x = at[j].x - w / 2, y = at[j].y - 6, inter = s[0] == 'I' && s[1] == '-'; (void)k;
    if (!room(x - 3, y - 2, w + 6, 16)) continue;
    if (i < 3) { rect(f, x - 4, y - 2, w + 8, 16, inter ? 0x1f3f8a : 0xf6f3e8, 235); if (inter) rect(f, x - 4, y - 2, w + 8, 3, 0xb8252c, 256); txt(f, x, y + inter, s, 1, inter ? 0xffffff : 0x22262a, 0); }
    else txt(f, x, y, s, 1, 0xf2efe4, 1);
  }
}

static void draw_sel(Fb *f)
{
  const Ent *e = &ents[sel]; const Def *d = &defs[e->def]; int i, k; double x[8], y[8]; int ok[8];
  if (!d->npart) return;
  for (i = 0; i < 8; i++) { V3 p = e->rel; p = vmad(p, e->bx, (i & 1 ? d->hi[0] : d->lo[0]) * e->sc[0]); p = vmad(p, e->by, (i & 2 ? d->hi[1] : d->lo[1]) * e->sc[1]); p = vmad(p, e->bz, (i & 4 ? d->hi[2] : d->lo[2]) * e->sc[2]); ok[i] = spot(f, p, &x[i], &y[i]); }
  for (i = 0; i < 8; i++) for (k = 1; k < 8; k <<= 1) if (!(i & k) && ok[i] && ok[i | k]) line2(f, x[i], y[i], x[i | k], y[i | k], 0xffe08a, 150, 1);
}

/* a line at the lower right. One too long for the room beside the scale is cut into lines, and goes above the scale if even that is too narrow */
static void foot(Fb *f, const char *t, int k, int y, int L, uint32_t c, int from)
{
  int room_ = (f->w - 10 - from) / (8 * k), n = strlen(t), cut[8], m = 0, at = 0, i; if (n > room_ && room_ < 24) { room_ = (f->w - 20) / (8 * k); y = f->h - 5 * L - 12; } if (room_ < 8) return;
  while (at < n && m < 7) { int e = at + room_; if (e >= n) e = n; else { while (e > at && t[e] != ' ') e--; if (e == at) e = at + room_; } cut[m++] = e; at = e + (t[e] == ' '); }
  for (at = i = 0; i < m; i++) { char b[512]; snprintf(b, sizeof b, "%.*s", cut[i] - at, t + at); txt(f, f->w - 10 - txw(b, k), y - (m - 1 - i) * L, b, k, c, 1); at = cut[i] + (t[cut[i]] == ' '); }
}
/* where the eye is, in words: the thing beside it, and the nearest place with a name. From high up the bigger places count */
static void where_text(char *o, size_t n)
{
  int i, thing = -1, place = -1; double td = 800, pd = 1e30, dd = 0, b = 0, h = fmax(view.eyealt - view.ground, 0); char t[96] = "", p[128] = "";
  for (i = 0; i < nents; i++) {
    const Ent *e = &ents[i]; double d, r; if (!e->label || e->link || e->hide || i == guide_leading()) continue; d = vlen(e->rel);      /* what leads you is always beside you */
    if (defs[e->def].npart) { if (!e->hide && d - e->r < td) { td = d - e->r; thing = i; } }
    else { r = fmax(d, h * .5) / sqrt(clampd(e->show, 1e4, 3e6)); if (r < pd) { pd = r; place = i; } }
  }
  if (thing >= 0) snprintf(t, sizeof t, "%s %.60s", td < 25 ? "at" : "near", ents[thing].label);
  if (place >= 0) {
    static const char *const P[] = { "north", "northeast", "east", "southeast", "south", "southwest", "west", "northwest" }; char nm[48]; int up = 1; const char *q = ents[place].label;
    for (i = 0; q[i] && i < 47; i++) { nm[i] = up && q[i] >= 'a' && q[i] <= 'z' ? q[i] - 32 : q[i]; up = q[i] == ' '; } nm[i] = 0;
    dd = geo_dist(mpf_get_d(ents[place].geo.lat), mpf_get_d(ents[place].geo.lon), view.eyelat, view.eyelon, &b) / 1609.344; b = fmod(b + 720, 360);
    if (dd < .6 || dd < h / 1609 * .3) snprintf(p, sizeof p, "%s%s", h > 5000 ? "over " : "", nm); else snprintf(p, sizeof p, dd < 10 ? "%.1f miles %s of %s" : "%.0f miles %s of %s", dd, P[(int)floor(b / 45 + .5) & 7], nm);
  }
  snprintf(o, n, "%s%s%s", p, *p && *t ? ", " : "", t);
}
void pointer_draw(uint32_t *px, int w, int h)
{
  Fb f = { px, w, h }; int k = h >= 1300 ? 2 : 1, x = mouse_x, y = mouse_y, g = 3 * k, l = 6 * k, i;
  for (i = 1; i >= 0; i--) { uint32_t c = i ? 0x101418 : 0xf4f7f8; int a = i ? 150 : 256; rect(&f, x - g - l - i, y - k / 2 - i, l + 2 * i, k + 2 * i, c, a); rect(&f, x + g + k - i, y - k / 2 - i, l + 2 * i, k + 2 * i, c, a); rect(&f, x - k / 2 - i, y - g - l - i, k + 2 * i, l + 2 * i, c, a); rect(&f, x - k / 2 - i, y + g + k - i, k + 2 * i, l + 2 * i, c, a); }
}
void hud_draw(uint32_t *px, int w, int h, int samples)
{
  Fb f = { px, w, h }; int k = VAR(V_CONSCALE) > 0 ? VAR(V_CONSCALE) : h >= 1300 ? 3 : h >= 640 ? 2 : 1, L = 13, i; char a[256], b[96], c[96], top[3][256], run[96] = ""; int rec, H; double la = mpf_get_d(cam.at.lat), lo = mpf_get_d(cam.at.lon); (void)samples;
  int s1 = k > 1 ? k - 1 : 1, B = 14 * k, wide; double sc, want, len, best = 0; int down, base = 0; L *= s1; nused = 0;      /* down: in a narrow window what is on the right goes under what is on the left */
  { static const char *const D[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" }, *const M[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" }; time_t t = time(NULL); struct tm tm; int r = run_secs(), n; localtime_r(&t, &tm);
    snprintf(top[0], sizeof top[0], "%d:%02d:%02d %s  %s, %s %d", (tm.tm_hour + 11) % 12 + 1, tm.tm_min, tm.tm_sec, tm.tm_hour < 12 ? "AM" : "PM", D[tm.tm_wday], M[tm.tm_mon], tm.tm_mday);
    where_text(top[1], sizeof top[1]); snprintf(top[2], sizeof top[2], "running %d:%02d:%02d", r / 3600, r / 60 % 60, r % 60);
    for (i = 0, wide = 0; i < 3; i++) { n = strlen(top[i]); if (n > (w - 20) / (8 * k)) top[i][(w - 20) / (8 * k)] = 0; wide = fmax(wide, txw(top[i], k)); }
    if ((rec = runs_say(run, sizeof run)) && !shooting) wide = fmax(wide, txw(top[2], k) + 24 * k + txw(run, k)); }
  down = w < wide + 40 + 30 * 8 * s1 ? 3 * L : 0; H = 3 * B + 4 * k; room(0, 0, wide + 20, H + 3 * L + 12 + down); room(w - 30 * 8 * s1, 0, 30 * 8 * s1, 3 * L + 12); room(0, h - 4 * L, w * .5, 4 * L);
  draw_guide(&f, H, s1);
  draw_links(&f, s1); if (VAR(V_LABELS) >= 1) draw_labels(&f, k); if (VAR(V_LABELS) >= 2) draw_roads(&f, k);
  if (sel >= 0) draw_sel(&f);

  snprintf(a, sizeof a, "%.*f %c  %.*f %c", cam.dist < 50 ? 8 : 5, fabs(la), la < 0 ? 'S' : 'N', cam.dist < 50 ? 8 : 5, fabs(lo), lo < 0 ? 'W' : 'E'); txt(&f, 10, 8 + H, a, s1, 0xdfe6e8, 1);
  len_text(ground(la, lo, .01), b, sizeof b); snprintf(a, sizeof a, "ground %s", b); txt(&f, 10, 8 + H + L, a, s1, 0xdfe6e8, 1);
  len_text(view.eyealt - view.ground, b, sizeof b); snprintf(a, sizeof a, "eye    %s up", b); txt(&f, 10, 8 + H + 2 * L, a, s1, 0xdfe6e8, 1);
  { static const char *const P[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" }; int z = eastern(world_time); time_t t = (time_t)world_time - z * 3600; struct tm tm; gmtime_r(&t, &tm);
    if (sun_fixed) snprintf(a, sizeof a, "sun set by hand"); else strftime(a, sizeof a, z == 4 ? "sun as at %Y-%m-%d %H:%M EDT" : "sun as at %Y-%m-%d %H:%M EST", &tm);
    txt(&f, down ? 10 : w - 10 - txw(a, s1), 8 + (down ? H + down : 0), a, s1, 0xf4f7f8, 1);
    snprintf(a, sizeof a, "sun %.1f, %.1f up", view.sunaz, view.sunel); txt(&f, down ? 10 : w - 10 - txw(a, s1), 8 + (down ? H + down : 0) + L, a, s1, 0xf4f7f8, 1);
    snprintf(a, sizeof a, "facing %.0f %s, tilt %.0f", cam.az, P[(int)floor(cam.az / 45 + .5) & 7], cam.tilt); txt(&f, down ? 10 : w - 10 - txw(a, s1), 8 + (down ? H + down : 0) + 2 * L, a, s1, 0xf4f7f8, 1); }

  for (i = 0; i < 3; i++) txt(&f, 10, 8 + i * B, top[i], k, i == 1 ? 0xffe08a : 0xffffff, 1);
  if (rec && !shooting) { int x = 10 + txw(top[2], k) + 14 * k; if (rec == 1) rect(&f, x, 8 + 2 * B + 2 * k, 8 * k, 8 * k, 0xe03030, 256); txt(&f, x + (rec == 1) * 13 * k, 8 + 2 * B, run, k, rec == 1 ? 0xffffff : 0xffe08a, 1); }

  /* the scale: a round length at the middle of the view, in metres and in feet */
  sc = (cam.walk ? 5 : cam.dist) / (view.fy * h / view.h); want = 170 * s1 * sc;
  if (!cam.walk || cam.up < 4) for (i = 0; i < 2; i++) {      /* on foot it is for what is 5 m off; flying, for nothing */
    int y = h - 16 - (1 - i) * (L + 6); 
    if (!i) { double e = pow(10, floor(log10(want))), m = want / e; len = e * (m >= 5 ? 5 : m >= 2 ? 2 : 1); len_short(len, c, sizeof c, 0); { char *z = strchr(c, '.'); if (z) { char *q = z; while (*q && *q != ' ') q++; { char *t = q; while (t > z && (t[-1] == '0' || t[-1] == '.')) { t--; if (*t == '.') break; } memmove(t, q, strlen(q) + 1); } } } best = len; }
    else {
      double in = want / .0254, u, e, m;
      if (in >= 63360) { u = 63360; } else if (in >= 12) u = 12; else u = 1;
      if (in < 1) { e = pow(2, floor(log2(in))); len = e * .0254; if (e >= 1. / 64) snprintf(c, sizeof c, "1/%.0f in", 1 / e); else snprintf(c, sizeof c, "1/%.0f in", 1 / e); }
      else if (u == 1) { e = in >= 6 ? 6 : in >= 3 ? 3 : 1; len = e * .0254; snprintf(c, sizeof c, "%.0f in", e); }
      else { m = in / u; e = pow(10, floor(log10(m))); m /= e; len = e * (m >= 5 ? 5 : m >= 2 ? 2 : 1); snprintf(c, sizeof c, "%.0f %s", len, u == 12 ? "ft" : "mi"); len *= u * .0254; }
    }
    { int n = len / sc; base = fmax(base, 20 + n + txw(c, s1)); rect(&f, 11, y + 2, n, 2 * s1, 0x101418, 150); rect(&f, 10, y, n, 2 * s1, 0xf4f7f8, 256); rect(&f, 10, y - 4 * s1, s1 + 1, 5 * s1, 0xf4f7f8, 256); rect(&f, 9 + n, y - 4 * s1, s1 + 1, 5 * s1, 0xf4f7f8, 256); txt(&f, 20 + n, y - 8 * s1, c, s1, 0xf4f7f8, 1); }
  }
  (void)best;
  if (sel >= 0) { const Ent *e = &ents[sel]; snprintf(a, sizeof a, "%s  %s", e->name, *defs[e->def].about ? defs[e->def].about : defs[e->def].name); foot(&f, a, s1, h - 12 - L, L, 0xffe08a, base + 24); }
  else if (!con_open && !chat_open && nline && !shooting) foot(&f, text_[(nline - 1) % NLINE], k > 2 ? s1 : 1, h - 5 - 13 * (k > 2 ? s1 : 1), 13 * (k > 2 ? s1 : 1), 0xc8d2d6, base + 24);
}

void con_draw(uint32_t *px, int w, int h)
{
  Fb f = { px, w, h }; int k = VAR(V_CONSCALE) > 0 ? VAR(V_CONSCALE) : h >= 1300 ? 3 : h >= 640 ? 2 : 1, H = h * 11 / 20, lh = 13 * k, y, i, cols = (w - 16) / (8 * k), off = 0; char s[NCOL * 2 + 4];
  rect(&f, 0, 0, w, H, 0x0c1a16, 214); rect(&f, 0, H, w, 2, 0xb9770a, 256); txt(&f, w - 8 - txw("pathwire", 1), H - 14, "pathwire", 1, 0x6f8f84, 0);
  y = H - 8 - lh; if (cur > cols - 4) off = cur - cols + 4; snprintf(s, sizeof s, "]%s", in + off); txt(&f, 8, y, s, k, 0xfff6d8, 0); rect(&f, 8 + (cur - off + 1) * 8 * k, y + 10 * k, 8 * k, 2 * k, 0xecca4e, 256);
  if (page) txt(&f, 8, y -= lh, "  ^  ^  ^", k, 0xb9770a, 0);
  for (i = nline - 1 - page; i >= 0 && i > nline - NLINE && (y -= lh) > -lh; i--) { char l[NCOL]; snprintf(l, sizeof l, "%.*s", cols, text_[i % NLINE]); txt(&f, 8, y, l, k, *l == ']' ? 0xecca4e : 0xc9dcd3, 0); }
}

/* ------------------------------------------------------------------ the chatbox: the bottom sixth of the picture, see through and
   brown, and a few lines of big letters. 79 of them across a screen of the usual shape leave room for just four lines */
#define CHAT_COLS 79
#define CHAT_ROWS 4
int chat_open; static char saying[CHAT_COLS * CHAT_ROWS + 1], *sayings[50]; static int nsay, isay, at, since;    /* since: what has been printed from there on is about what was said */

static int fold(const char *s, int cols, int *from)                          /* where each line of it begins; how many, one more than CHAT_ROWS if it does not fit */
{
  int n = 0, i = 0, l = strlen(s);
  while (n < CHAT_ROWS) { int e = i + cols; from[n++] = i; if (l - i <= cols) return n; while (e > i && s[e] != ' ') e--; i = e > i ? e + 1 : i + cols; }
  return n + 1;
}
static int chat_size(int w, int h, int *cols) { int k = clampd(fmin(w / (CHAT_COLS * FONT_W), h / 6 / (CHAT_ROWS * 13)), 1, 40); *cols = clampd(w / (FONT_W * k), 16, CHAT_COLS); return k; }
static int chat_line(const int *from, int n) { int i = n - 1; while (i && at < from[i]) i--; return i; }

void chat_open_(void) { chat_open = 1; con_open = 0; since = nline; isay = nsay; at = strlen(saying); dirty |= 2; }

static void chat_send(void)                                                  /* as the command it is: say */
{
  char t[sizeof saying + 4]; if (!saying[strspn(saying, " ")]) { *saying = at = 0; return; }
  if (!nsay || strcmp(sayings[nsay - 1], saying)) { if (nsay == 50) { free(sayings[0]); memmove(sayings, sayings + 1, 49 * sizeof *sayings); nsay--; } sayings[nsay++] = strdup(saying); }
  isay = nsay; snprintf(t, sizeof t, "say %s", saying); *saying = at = 0; since = nline; cmd(t);
}

void chat_key(int k, int shift, int ctrl)
{
  int n = strlen(saying), c = 0, from[CHAT_ROWS], cols, rows, l; chat_size(win_w, win_h, &cols); rows = fmin(fold(saying, cols, from), CHAT_ROWS); l = chat_line(from, rows); dirty |= 2;
  switch (k) {
  case 1: chat_open = 0; chat_send(); return;
  case 28: case 96: if (n) chat_send(); else chat_open = 0; return;
  case 14: if (at) { memmove(saying + at - 1, saying + at, n - at + 1); at--; } return;
  case 111: if (at < n) memmove(saying + at, saying + at + 1, n - at); return;
  case 105: at -= at > 0; return; case 106: at += at < n; return; case 102: at = from[l]; return; case 107: at = l + 1 < rows ? from[l + 1] - 1 : n; return;
  case 103: case 108:                                                        /* a line up or down, and past the ends to what was said before */
    if (k == 103 ? l > 0 : l + 1 < rows) { int to = k == 103 ? l - 1 : l + 1, x = at - from[l], e = to + 1 < rows ? from[to + 1] - 1 : n; at = from[to] + x < e ? from[to] + x : e; return; }
    if (k == 103 ? isay > 0 : isay < nsay) { isay += k == 103 ? -1 : 1; strcpy(saying, isay < nsay ? sayings[isay] : ""); at = strlen(saying); }
    return;
  }
  if (ctrl) { if (k == 22) *saying = at = 0; return; }
  if (k < 64) c = KEY_ASCII[shift != 0][k];
  if (!c && k < 64) c = KEY_ASCII[0][k];
  if (!c || n + 1 >= (int)sizeof saying) return;
  memmove(saying + at + 1, saying + at, n - at + 1); saying[at++] = c;
  if (fold(saying, cols, from) > CHAT_ROWS) { at--; memmove(saying + at, saying + at + 1, n - at + 1); }      /* the box is full */
}

void chat_draw(uint32_t *px, int w, int h)
{
  Fb f = { px, w, h }; int cols, k = chat_size(w, h, &cols), H = fmax(h / 6, CHAT_ROWS * 13 * k + 2), y0 = h - H, x0 = (w - cols * FONT_W * k) / 2, from[CHAT_ROWS], n = fmin(fold(saying, cols, from), CHAT_ROWS), i, l = chat_line(from, n), top = y0 + (H - CHAT_ROWS * 13 * k) / 2, s = k > 2 ? k / 2 : 1, y = y0 - 13 * s - 4;
  for (i = nline - 1; i >= since && i > nline - 9 && y > h / 3; i--, y -= 13 * s + 2) {                    /* what came of the last thing said */
    char b[NCOL]; snprintf(b, sizeof b, "%.*s", (w - 16) / (8 * s), text_[i % NLINE]); if (!*b) continue; rect(&f, x0, y, txw(b, s) + 8, 13 * s + 2, 0x2a1808, 200); txt(&f, x0 + 4, y + s, b, s, 0xf3e3c3, 0);
  }
  rect(&f, 0, y0, w, H, 0x5a3516, 168); rect(&f, 0, y0, w, k, 0xb9770a, 256);
  if (!*saying) txt(&f, x0 + 2 * FONT_W * k, top, w > 700 ? "a command, or anything for Claude. Enter sends it, Escape too" : "a command, or for Claude", k > 1 ? k - 1 : 1, 0xb99a70, 0);
  rect(&f, x0 + (at - from[l]) * FONT_W * k, top + l * 13 * k, fmin(FONT_W * k, w - x0 - (at - from[l]) * FONT_W * k), 12 * k, 0xecca4e, 120);
  for (i = 0; i < n; i++) { char b[CHAT_COLS + 1]; snprintf(b, sizeof b, "%.*s", i + 1 < n ? from[i + 1] - from[i] : cols, saying + from[i]); txt(&f, x0, top + i * 13 * k, b, k, 0xfff6d8, 1); }
}
