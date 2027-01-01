/* hid.c - the keyboard, mouse and gamepad read straight from the kernel, /dev/hidraw*.
 *
 * Each device says in its report descriptor which bits mean what; that is read here, so any ordinary keyboard, mouse or
 * gamepad works. Whoever can read a keyboard this way reads all that is typed on it, in any window, so:
 *   - devices are open only while our window has the keyboard, and only those that are a keyboard, mouse or gamepad
 *   - of the keys only those that move you are taken from here; what is typed always comes from the window
 *   - when the window does not hear of a key soon after we did, it was meant for someone else, and the keyboard is closed
 * With no permission to read them, or with hidraw 0, everything comes from the window as before.
 *
 * pathwire_drm has no window. It sets `all`, and then everything comes from here: each key, the mouse's buttons and its
 * wheel. Its console stands in for the window: devices are open only while that is the one on the screen.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "hid.h"

#ifndef HID_DEV
#define HID_DEV "/dev"
#define HID_SYS "/sys/class/hidraw"
#endif

enum { KEYB = 1, MOUSE = 2, PAD = 4 };
typedef struct { uint32_t use, last, app, bit; int32_t lo, hi; uint16_t count; uint8_t id, size, var, rel; } Field;   /* use: usage page << 16 | usage */
struct HidDev { int fd, num, kinds, ids, nf, fine; char name[96]; Field f[160]; uint8_t keys[32]; uint32_t btn, click; int hat, has; double ax[8]; struct HidDev *next; };      /* fine: how many of its steps are one notch of the wheel */
static HidDev *devs; static char seen[64][80];                               /* seen: looked at and of no use, by its name in /sys */

/* ---- what a device's reports mean ---- */
static int kind_of(uint32_t app) { return app == 0x10006 || app == 0x10007 ? KEYB : app == 0x10001 || app == 0x10002 ? MOUSE : app == 0x10004 || app == 0x10005 ? PAD : 0; }
static int parse(HidDev *h, const uint8_t *d, int n)
{
  struct { uint32_t page, size, count; int32_t lo, hi, most; uint8_t id; } g = { 0 }, stack[8]; int sp = 0, i, k, nu = 0, depth = 0, at = -1, ranged = 0; uint32_t use[64], u0 = 0, u1 = 0, app = 0, bits[256] = { 0 };
#define USE(x) ((x) >> 31 ? g.page << 16 | ((x) & 0xffff) : (x))             /* short usages belong to the page in force */
  for (i = 0; i < n; ) {
    int b = d[i++], sz = (b & 3) == 3 ? 4 : b & 3, type = b >> 2 & 3, tag = b >> 4; uint32_t u = 0, w; int32_t s;
    if (b == 0xfe) { if (i >= n) break; i += 2 + d[i]; continue; }
    if (i + sz > n) break;
    for (k = 0; k < sz; k++) u |= (uint32_t)d[i + k] << 8 * k;
    i += sz; s = sz == 1 ? (int8_t)u : sz == 2 ? (int16_t)u : (int32_t)u; w = sz == 4 ? u : 0x80000000u | u;
    if (type == 1) switch (tag) {
      case 0: g.page = u & 0x7fff; break; case 1: g.lo = s; break; case 2: g.hi = g.lo >= 0 && sz < 4 ? (int32_t)u : s; break;
      case 4: g.most = s; break; case 7: g.size = u; break; case 8: g.id = u; h->ids = 1; break; case 9: g.count = u; break;
      case 10: if (sp < 8) memcpy(&stack[sp++], &g, sizeof g); break; case 11: if (sp) memcpy(&g, &stack[--sp], sizeof g); break;
    } else if (type == 2) { if (tag == 0 && nu < 64) use[nu++] = w; if (tag == 1) { u0 = w; ranged = 1; } if (tag == 2) { u1 = w; ranged |= 2; } }
    else if (type == 0) {
      if (tag == 8) {
        if (g.size > 32 || g.count > 4096) { bits[g.id] += g.size * g.count; }
        else if (g.size && g.count && !(u & 1)) {                            /* not padding */
          Field f = { .app = app, .bit = bits[g.id], .lo = g.lo, .hi = g.hi, .count = 1, .id = g.id, .size = g.size, .var = u >> 1 & 1, .rel = u >> 2 & 1 };
          for (k = 0; k < (f.var ? (int)g.count : 1) && h->nf < 160; k++) {
            if (f.var) { f.use = f.last = k < nu ? USE(use[k]) : ranged ? USE(u0) + k : nu ? USE(use[nu - 1]) : 0; if (ranged == 3 && k >= nu && f.use > USE(u1)) break; }
            else { f.use = USE(ranged ? u0 : nu ? use[0] : 0); f.last = USE(ranged ? u1 : nu ? use[nu - 1] : 0); f.count = g.count; }
            if (f.use >> 16 == 1 || f.use >> 16 == 2 || f.use >> 16 == 7 || f.use >> 16 == 9) h->f[h->nf++] = f;
            f.bit += g.size;
          }
          bits[g.id] += g.size * g.count;
        } else bits[g.id] += g.size * g.count;
      } else if (tag == 11) {                                                /* a wheel with finer steps: the kernel has turned them on, so that many make a notch */
        for (k = 0; k < nu; k++) if (USE(use[k]) == 0x10048 && g.most > 1 && g.most <= 1000 && !h->fine) h->fine = g.most;
      } else if (tag == 10) { if (u == 1 && at < 0) { app = USE(nu ? use[0] : 0); at = depth; } depth++; }
      else if (tag == 12 && depth) { if (--depth == at) { at = -1; app = 0; } }
      nu = ranged = 0; u0 = u1 = 0;
    }
  }
#undef USE
  for (i = 0; i < h->nf; i++) {
    int kd = kind_of(h->f[i].app), pg = h->f[i].use >> 16, us = h->f[i].use & 0xffff;
    if ((kd == KEYB && pg == 7) || kd == PAD || (kd == MOUSE && pg == 1 && us == 0x30 && h->f[i].rel)) h->kinds |= kd;
  }
  return h->kinds;
}
static int32_t value(const Field *f, const uint8_t *r, int k)
{
  uint32_t v = 0, i, b = f->bit + k * f->size; for (i = 0; i < f->size; i++, b++) v |= (uint32_t)(r[b >> 3] >> (b & 7) & 1) << i;
  return f->lo < 0 && f->size < 32 && v >> (f->size - 1) ? (int32_t)(v | ~0u << f->size) : (int32_t)v;
}

/* ---- what comes in ---- */
static const uint8_t CODE[0x66] = {                                          /* a key's number on the wire -> its PS/2 set 1 scancode, as an X keycode less 8 */
  0,0,0,0,30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44,2,3,4,5,6,7,8,9,10,11,28,1,14,15,57,12,13,26,27,43,43,39,40,41,51,52,53,58,
  59,60,61,62,63,64,65,66,67,68,87,88,99,70,119,110,102,104,111,107,109,106,105,108,103,69,98,55,74,78,96,79,80,81,75,76,77,71,72,73,82,83,86,127 };
static const uint8_t MODS[8] = { 29, 42, 56, 125, 97, 54, 100, 126 };        /* control shift alt super, left then right */
static int code_of(int u) { return u < 0x66 ? CODE[u] : u >= 0xe0 && u < 0xe8 ? MODS[u - 0xe0] : 0; }
static HidTo to; static double when; static struct { double pressed, let; int down, turn; } mine[256]; static int strikes, shut, turn;
#define SOON .4
static double clock_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void key(int c, int down)
{
  if (!c || mine[c].down == down) return;
  if (to.all) { mine[c].down = down; to.key(c, down); return; }
  if (down) { if (!to.wants || !to.wants(c)) return; mine[c].down = 1; mine[c].pressed = when; mine[c].turn = turn; to.key(c, 1); }
  else { mine[c].down = 0; mine[c].let = when; to.key(c, 0); }
}
int hid_took(int c)                                                          /* the window hears of a key: have we done it already? */
{
  double t = clock_s(); if (c <= 0 || c > 255) return 0;
  if (shut && strikes < 3) shut = 0;
  if (mine[c].pressed) { mine[c].pressed = 0; return 1; }
  return mine[c].down || (mine[c].let && t - mine[c].let < .25);
}
static double dead(double v) { double a = fabs(v); return a < .14 ? 0 : copysign((a - .14) / .86 * (a - .14) / .86, v); }     /* the middle is still, and near it is gentle */
static void sticks(void)
{
  static double was[6]; double s[6] = { 0 }; HidDev *h; int i;
  for (h = devs; h; h = h->next) if (h->kinds & PAD) {                       /* x y, then z rz or rx ry; the triggers are what is left */
    int z = (h->has & 0x24) == 0x24, both = z && (h->has & 0x18) == 0x18, a = z ? 2 : 3, b = z ? 5 : 4;
    if (h->has & 1) s[0] += dead(h->ax[0]); if (h->has & 2) s[1] -= dead(h->ax[1]);
    if (h->has >> a & 1) s[2] += dead(h->ax[a]); if (h->has >> b & 1) s[3] -= dead(h->ax[b]);
    s[4] += both ? dead(h->ax[4] / 2 + .5) - dead(h->ax[3] / 2 + .5) : (h->has & 64 ? dead(h->ax[6] / 2 + .5) : 0) - (h->has & 128 ? dead(h->ax[7] / 2 + .5) : 0);
  }
  for (i = 0; i < 5; i++) if (fabs(s[i] - was[i]) > .004 || (!s[i] && was[i])) break;
  if (i < 5) { memcpy(was, s, sizeof was); if (to.stick) to.stick(s); }
}
static const char *const HAT[4] = { "padup", "padright", "paddown", "padleft" };
static void pad(HidDev *h, uint32_t btn, int hat)
{
  int i; char b[16];
  for (i = 0; i < 32; i++) if ((btn ^ h->btn) >> i & 1) { snprintf(b, sizeof b, "pad%d", i + 1); if (to.button) to.button(b, btn >> i & 1); }
  for (i = 0; i < 4; i++) { int a = h->hat >= 0 && ((h->hat - 2 * i + 9) & 7) < 3, c = hat >= 0 && ((hat - 2 * i + 9) & 7) < 3; if (a != c && to.button) to.button(HAT[i], c); }
  h->btn = btn; h->hat = hat;
}
static void report(HidDev *h, const uint8_t *r, int n)
{
  int id = 0, i, k, kb = 0, full = 0, dx = 0, dy = 0, dw = 0, ms = 0, pd = 0, hat = h->hat, w; uint8_t keys[32] = { 0 }; uint32_t btn = 0, click = 0;
  if (h->ids) { if (n < 1) return; id = *r++; n--; }
  for (i = 0; i < h->nf; i++) {
    const Field *f = &h->f[i]; int kd = kind_of(f->app), pg = f->use >> 16, us = f->use & 0xffff, v;
    if (f->id != id || f->bit + (uint32_t)f->size * f->count > (uint32_t)n * 8) continue;
    if (kd == KEYB && pg == 7) {
      kb = 1; if (f->var) { if (value(f, r, 0) && us < 256) keys[us >> 3] |= 1 << (us & 7); continue; }
      for (k = 0; k < f->count; k++) { v = value(f, r, k); if (v < f->lo || v > f->hi) continue; v += us - f->lo; if (v == 1) full = 1; else if (v > 3 && v < 0xe8) keys[v >> 3] |= 1 << (v & 7); }
    } else if (kd == MOUSE && pg == 1 && f->rel) { if (us == 0x30) dx += value(f, r, 0); if (us == 0x31) dy += value(f, r, 0); if (us == 0x38) dw += value(f, r, 0); }
    else if (kd == MOUSE && pg == 9 && f->var) { ms = 1; if (value(f, r, 0) && us > 0 && us < 33) click |= 1u << (us - 1); }
    else if (kd == PAD && pg == 9) {
      pd = 1; if (f->var) { if (value(f, r, 0) && us > 0 && us < 33) btn |= 1u << (us - 1); continue; }
      for (k = 0; k < f->count; k++) { v = value(f, r, k); if (v < f->lo || v > f->hi) continue; v += us - f->lo; if (v > 0 && v < 33) btn |= 1u << (v - 1); }
    } else if (kd == PAD && f->var) {
      int a = pg == 1 && us >= 0x30 && us < 0x36 ? us - 0x30 : pg == 2 && us == 0xc4 ? 6 : pg == 2 && us == 0xc5 ? 7 : -1; v = value(f, r, 0);
      if (a >= 0 && f->hi > f->lo) { h->ax[a] = fmax(-1, fmin(1, 2. * ((double)v - f->lo) / ((double)f->hi - f->lo) - 1)); h->has |= 1 << a; }
      if (pg == 1 && us == 0x39) hat = v >= f->lo && v <= f->hi ? (v - f->lo) * 8 / (f->hi - f->lo + 1) : -1;
    }
  }
  if (kb && !full) {                                                         /* too many keys at once says nothing of which. Let go first, then press, shift and its like before the rest */
    int held = 0; for (i = 0xe0; i < 0xe8; i++) if (i != 0xe1 && i != 0xe5 && keys[i >> 3] >> (i & 7) & 1) held = 1;     /* control, alt, super: a shortcut, not for us */
    for (w = 0; w < 2; w++) for (k = 0; k < 256; k++) { int i = w ? (k + 0xe0) & 255 : k, was = h->keys[i >> 3] >> (i & 7) & 1, is = keys[i >> 3] >> (i & 7) & 1; if (was != is && is == w && !(w && !to.all && (held || shut))) key(code_of(i), is); }
    memcpy(h->keys, keys, sizeof keys);
  }
  if ((dx || dy) && to.move) to.move(dx, dy);
  if (ms) { for (i = 0; i < 32; i++) if ((click ^ h->click) >> i & 1 && to.click) to.click(i + 1, click >> i & 1); h->click = click; }
  if (dw && to.wheel) to.wheel((double)dw / (h->fine ? h->fine : 1));
  if (pd || hat != h->hat) pad(h, pd ? btn : h->btn, hat);
}

/* ---- the devices ---- */
HidDev *hid_attach(int fd, int num, const char *name, const uint8_t *desc, int n)
{
  HidDev *h = calloc(1, sizeof *h); h->fd = fd; h->num = num; h->hat = -1; snprintf(h->name, sizeof h->name, "%s", name);
  if (!parse(h, desc, n)) { free(h); return NULL; }
  h->next = devs; devs = h; return h;
}
static void drop(HidDev *h)
{
  HidDev **p; int i; for (p = &devs; *p && *p != h; p = &(*p)->next) ;
  if (*p) *p = h->next;
  for (i = 0; i < 256; i++) if (h->keys[i >> 3] >> (i & 7) & 1) key(code_of(i), 0);
  for (i = 0; i < 32; i++) if (h->click >> i & 1 && to.click) to.click(i + 1, 0);
  pad(h, 0, -1); close(h->fd); free(h); sticks();
}
static int slurp(const char *p, void *b, int n) { int fd = open(p, O_RDONLY | O_CLOEXEC), k; if (fd < 0) return 0; k = read(fd, b, n); close(fd); return k > 0 ? k : 0; }
/* what /sys says of one: its name, the bus and maker and model as udev has them, and its descriptor. Nobody is asked for leave to read those */
static int about(int num, char *name, char *id, uint8_t *desc)
{
  char p[128], b[1024], *s; int n;
  snprintf(p, sizeof p, HID_SYS "/hidraw%d/device/uevent", num); n = slurp(p, b, sizeof b - 1); b[n] = 0; snprintf(name, 96, "hidraw%d", num); *id = 0;
  if ((s = strstr(b, "HID_NAME="))) snprintf(name, 96, "%.*s", (int)strcspn(s + 9, "\n"), s + 9);
  for (s = name; *s; s++) if (!isprint((unsigned char)*s)) *s = '?';
  if ((s = strstr(b, "HID_ID="))) { unsigned bus, ven, mod; if (sscanf(s + 7, "%x:%x:%x", &bus, &ven, &mod) == 3) snprintf(id, 64, "%04X:%04X:%04X", bus, ven & 0xffff, mod & 0xffff); }
  snprintf(p, sizeof p, HID_SYS "/hidraw%d/device/report_descriptor", num); return slurp(p, desc, 4096);
}
static void look(void)
{
  DIR *d = opendir(HID_SYS); struct dirent *e; HidDev *h; int num;
  if (!d) return;
  while ((e = readdir(d))) if (sscanf(e->d_name, "hidraw%d", &num) == 1 && num >= 0 && num < 64) {
    char name[96], id[64], p[64], key[80]; uint8_t desc[4096]; int n, fd; HidDev t = { 0 };
    for (h = devs; h && h->num != num; h = h->next) ;
    if (h) continue;
    n = about(num, name, id, desc); snprintf(key, sizeof key, "%s%d", id, n); if (!strcmp(seen[num], key)) continue;
    if (!n) continue;
    if (!parse(&t, desc, n)) { snprintf(seen[num], sizeof seen[num], "%s", key); continue; }
    if (shut && t.kinds & KEYB) continue;
    snprintf(p, sizeof p, HID_DEV "/hidraw%d", num); if ((fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0) { if (to.all) continue;      /* just plugged in, it is a moment before udev says who may read it */
      snprintf(seen[num], sizeof seen[num], "%s", key); continue; }
    if (!hid_attach(fd, num, name, desc, n)) close(fd);
  }
  closedir(d);
}
void hid_start(const HidTo *t) { to = *t; }
void hid_focus(int on)
{
  static double looked;
  when = clock_s();
  if (!on) { while (devs) drop(devs); looked = 0; memset(mine, 0, sizeof mine); memset(seen, 0, sizeof seen); return; }
  if (when - looked > (to.all && !hid_keyboard() ? .25 : 2)) { looked = when; look(); }                          /* plugged in since? */
}
int hid_keyboard(void) { HidDev *h; for (h = devs; h; h = h->next) if (h->kinds & KEYB) return 1; return 0; }
void hid_again(void) { shut = strikes = 0; }
int hid_fds(struct pollfd *p, int n) { HidDev *h; int k = 0; for (h = devs; h && k < n; h = h->next) p[k++] = (struct pollfd){ h->fd, POLLIN, 0 }; return k; }
void hid_poll(void)
{
  HidDev *h, *next; uint8_t b[4096]; int n, i, lost = 0, pads = 0; if (!devs) return;
  when = clock_s(); turn++;
  for (h = devs; h; h = next) {
    next = h->next; while ((n = read(h->fd, b, sizeof b)) > 0) report(h, b, n);
    if (n < 0 && errno != EAGAIN && errno != EINTR) { drop(h); continue; }   /* unplugged */
    pads |= h->kinds & PAD;
  }
  if (pads) sticks();
  if (to.all) return;
  for (i = 0; i < 256; i++) if (mine[i].pressed && when - mine[i].pressed > SOON && turn - mine[i].turn > 2) { lost = 1; mine[i].pressed = 0; }
  if (lost) {                                                                /* the window never heard of it, so it was not for us */
    strikes++; shut = 1; for (i = 0; i < 256; i++) if (mine[i].down) key(i, 0);
    for (h = devs; h; h = next) { next = h->next; if (h->kinds & KEYB) drop(h); }
  }
}
void hid_list(void (*say)(const char *, ...))
{
  DIR *d = opendir(HID_SYS); struct dirent *e; int num, any = 0, no = 0, kbd = 0; char rules[16][200]; HidDev *h;
  while (d && (e = readdir(d))) if (sscanf(e->d_name, "hidraw%d", &num) == 1) {
    char name[96], id[64], p[64]; uint8_t desc[4096]; int n = about(num, name, id, desc), ok; HidDev t = { 0 };
    if (!n || !parse(&t, desc, n)) continue;
    snprintf(p, sizeof p, HID_DEV "/hidraw%d", num); ok = !access(p, R_OK); for (h = devs; h && h->num != num; h = h->next) ;
    say("hidraw%-3d %-40s%s%s%s  %s", num, name, t.kinds & KEYB ? " keyboard" : "", t.kinds & MOUSE ? " mouse" : "", t.kinds & PAD ? " gamepad" : "", h ? "in use" : ok ? "not in use" : "no permission to read it"); any = 1;
    if (!ok && *id && no < 16) { int i; char r[200]; snprintf(r, sizeof r, "KERNEL==\"hidraw*\", KERNELS==\"%s.*\", TAG+=\"uaccess\"", id); for (i = 0; i < no && strcmp(rules[i], r); i++) ; if (i == no) strcpy(rules[no++], r); if (t.kinds & KEYB) kbd = 1; }
  }
  if (d) closedir(d);
  if (!any) say("no keyboard, mouse or gamepad on hidraw here%s", to.all ? "" : "; the window's own are used");
  if (no && to.all) { say("to let yourself read them, run tools/permissions.sh"); return; }
  if (no) { int i; say("to let yourself read them, put these lines in /etc/udev/rules.d/70-pathwire.rules and plug them in again:"); for (i = 0; i < no; i++) say("  %s", rules[i]); }
  if (kbd) say("mind: with that, any program you run can read what is typed on that keyboard. Leave its line out and its keys come from the window as they do now");
}
