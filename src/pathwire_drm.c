/* pathwire_drm.c - main.c once more, for a bare console: no X, no Wayland, no window.
 *
 * The picture goes to the screen itself through the kernel (DRM), and everything you press or move is read from the kernel
 * (hidraw). There is no library between: both are spoken here and in hid.c. What draws the picture is the same as ever, the
 * graphics card through Vulkan or the processor.
 *
 *   - The screen belongs to one program at a time. On a console of its own (Ctrl Alt F3, say) this is that program; Ctrl Alt
 *     F1 to F12 goes to another and back, and the screen is handed over each time.
 *   - What is typed would also go to the console's shell. So the console's own keyboard is off for as long as we have one
 *     open ourselves. A second process, which does nothing else, sets all of that right again when this one is gone, however
 *     it went.
 *   - tools/permissions.sh says who may read the keyboard and the mouse. --check says what is there and what is missing.
 */
#define _GNU_SOURCE
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "hid.h"
#include "keys.h"
#include "pw.h"

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int ctl(int fd, unsigned long what, void *a) { int r; do r = ioctl(fd, what, a); while (r < 0 && (errno == EINTR || errno == EAGAIN)); return r; }
#define PTR(p) ((uint64_t)(uintptr_t)(p))

/* ------------------------------------------------------------------ the screen: which, and what it can do */
static struct { int fd, nlay, sharing; char card[32], driver[32], name[32]; uint32_t conn, crtc, plane; struct drm_mode_modeinfo mode; uint64_t lay[128]; } scr = { .fd = -1 };
static const char *want_card, *want_screen; static int want_w, want_h, want_hz, copying;      /* what was asked for */

static double hertz(const struct drm_mode_modeinfo *m) { double r = m->clock * 1000. / m->htotal / m->vtotal; if (m->flags & DRM_MODE_FLAG_INTERLACE) r *= 2; if (m->flags & DRM_MODE_FLAG_DBLSCAN) r /= 2; return r; }
static const char *plug(const struct drm_mode_get_connector *c, char *b)
{
  static const char *const T[] = { "Unknown", "VGA", "DVI-I", "DVI-D", "DVI-A", "Composite", "SVIDEO", "LVDS", "Component", "DIN", "DP", "HDMI-A", "HDMI-B", "TV", "eDP", "Virtual", "DSI", "DPI", "Writeback", "SPI", "USB" };
  sprintf(b, "%s-%u", c->connector_type < sizeof T / sizeof *T ? T[c->connector_type] : "Unknown", c->connector_type_id); return b;
}
/* the way of laying a picture out that the screen can read, from the plane that shows it */
static void layouts(int pipe)
{
  struct drm_set_client_cap uni = { DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1 }; struct drm_get_cap can = { DRM_CAP_ADDFB2_MODIFIERS, 0 }; struct drm_mode_get_plane_res pr = { 0 }; uint32_t ids[64], i, j, k; scr.nlay = 0;
  scr.lay[0] = DRM_FORMAT_MOD_LINEAR; if (ctl(scr.fd, DRM_IOCTL_GET_CAP, &can) < 0 || !can.value) { scr.nlay = 1; return; }      /* the plain way, row after row, is all it knows, if it does */
  scr.sharing = 1; ctl(scr.fd, DRM_IOCTL_SET_CLIENT_CAP, &uni); pr.plane_id_ptr = PTR(ids); pr.count_planes = 64; if (ctl(scr.fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) < 0) pr.count_planes = 0;
  for (i = 0; i < pr.count_planes && i < 64; i++) {
    struct drm_mode_get_plane pl = { .plane_id = ids[i] }; uint32_t prop[64]; uint64_t val[64]; struct drm_mode_obj_get_properties op = { .props_ptr = PTR(prop), .prop_values_ptr = PTR(val), .count_props = 64, .obj_id = ids[i], .obj_type = DRM_MODE_OBJECT_PLANE }; uint64_t blob = 0; int main_ = 0;
    if (ctl(scr.fd, DRM_IOCTL_MODE_GETPLANE, &pl) < 0 || !(pl.possible_crtcs >> pipe & 1) || ctl(scr.fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) < 0) continue;
    for (j = 0; j < op.count_props && j < 64; j++) { struct drm_mode_get_property p = { .prop_id = prop[j] }; if (ctl(scr.fd, DRM_IOCTL_MODE_GETPROPERTY, &p) < 0) continue; if (!strcmp(p.name, "type")) main_ = val[j] == 1; if (!strcmp(p.name, "IN_FORMATS")) blob = val[j]; }
    if (!main_) continue;
    scr.plane = ids[i];
    if (blob) {
      struct drm_mode_get_blob g = { .blob_id = blob }; char *b; if (ctl(scr.fd, DRM_IOCTL_MODE_GETPROPBLOB, &g) < 0 || !(b = malloc(g.length))) break;
      g.data = PTR(b); if (!ctl(scr.fd, DRM_IOCTL_MODE_GETPROPBLOB, &g)) {
        struct drm_format_modifier_blob *h = (void *)b; uint32_t *f = (void *)(b + h->formats_offset); struct drm_format_modifier *m = (void *)(b + h->modifiers_offset);
        for (k = 0; k < h->count_formats && f[k] != DRM_FORMAT_XRGB8888; k++) ;
        if (k < h->count_formats) for (j = 0; j < h->count_modifiers && scr.nlay < 128; j++) if (k >= m[j].offset && k < m[j].offset + 64 && m[j].formats >> (k - m[j].offset) & 1) scr.lay[scr.nlay++] = m[j].modifier;
      }
      free(b);
    }
    break;
  }
  if (!scr.nlay) scr.nlay = 1;
}
/* say: list every screen there is */
static int find_screen(int say)
{
  int n, got = 0, denied = 0; char p[32];
  for (n = 0; n < 64; n++) {
    struct drm_mode_card_res r = { 0 }; uint32_t crtcs[32], conns[64], i, j; struct drm_version v = { 0 }; char drv[32] = ""; int fd;
    snprintf(p, sizeof p, "/dev/dri/card%d", n); if (want_card && strcmp(want_card, p)) continue;
    if ((fd = open(p, O_RDWR | O_CLOEXEC | O_NONBLOCK)) < 0) { if (errno == EACCES || errno == EPERM) { denied = 1; if (say) printf("screen     no permission to use %s\n", p); } continue; }
    v.name = drv; v.name_len = sizeof drv - 1; ctl(fd, DRM_IOCTL_VERSION, &v);
    r.crtc_id_ptr = PTR(crtcs); r.count_crtcs = 32; r.connector_id_ptr = PTR(conns); r.count_connectors = 64; if (ctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r) < 0) { close(fd); continue; }      /* a card with no screens */
    for (i = 0; i < r.count_connectors && i < 64; i++) {
      struct drm_mode_get_connector c = { .connector_id = conns[i] }; struct drm_mode_modeinfo *m = NULL; uint32_t enc[16]; char nm[32]; int best = -1, pipe = -1; double d, bd = 1e30; struct drm_mode_get_encoder e = { 0 };
      if (ctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0) continue;
      plug(&c, nm); if (c.connection != 1 || !c.count_modes) continue;      /* nothing plugged in */
      m = calloc(c.count_modes, sizeof *m); { uint32_t nm_ = c.count_modes, ne = c.count_encoders < 16 ? c.count_encoders : 16; c = (struct drm_mode_get_connector){ .connector_id = conns[i], .modes_ptr = PTR(m), .count_modes = nm_, .encoders_ptr = PTR(enc), .count_encoders = ne }; }
      if (ctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0) { free(m); continue; }
      /* the size it likes best, or the one asked for; then as many times a second as were asked for, or as it likes, or as it can */
      for (j = 0; j < c.count_modes; j++) {
        int like = !!(m[j].type & DRM_MODE_TYPE_PREFERRED); if (want_w && (m[j].hdisplay != want_w || m[j].vdisplay != want_h)) continue;
        d = want_hz ? fabs(hertz(&m[j]) - want_hz) : want_w ? -hertz(&m[j]) : like ? -1. : j; if (!want_w && want_hz && m[j].hdisplay * m[j].vdisplay < m[0].hdisplay * m[0].vdisplay) d += 1e6;
        if (d < bd) { bd = d; best = j; }
      }
      if (say) printf("screen     %-10s %dx%d at %.0f Hz, on %s (%s)%s\n", nm, m[best < 0 ? 0 : best].hdisplay, m[best < 0 ? 0 : best].vdisplay, hertz(&m[best < 0 ? 0 : best]), p, drv, best < 0 ? "; it has no such size as you ask for" : "");
      if (got || best < 0 || (want_screen && strcasecmp(want_screen, nm))) { free(m); continue; }
      e.encoder_id = c.encoder_id; if (c.encoder_id && !ctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) && e.crtc_id) for (j = 0; j < r.count_crtcs; j++) if (crtcs[j] == e.crtc_id) pipe = j;      /* what feeds it now */
      for (j = 0; j < c.count_encoders && j < 16 && pipe < 0; j++) { uint32_t k; e = (struct drm_mode_get_encoder){ .encoder_id = enc[j] }; if (ctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) < 0) continue; for (k = 0; k < r.count_crtcs && pipe < 0; k++) if (e.possible_crtcs >> k & 1) { struct drm_mode_crtc q = { .crtc_id = crtcs[k] }; if (!ctl(fd, DRM_IOCTL_MODE_GETCRTC, &q) && !q.mode_valid) pipe = k; } }
      if (pipe >= 0) { got = 1; scr.fd = fd; scr.conn = conns[i]; scr.crtc = crtcs[pipe]; scr.mode = m[best]; strcpy(scr.card, p); strcpy(scr.driver, drv); strcpy(scr.name, nm); layouts(pipe); }
      free(m);
    }
    if (scr.fd != fd) close(fd);
    if (got && !say) break;
  }
  if (!got) { fprintf(stderr, denied ? "pathwire_drm: no permission to use the screen. Run tools/permissions.sh, or log in on this console first\n" : want_w || want_screen || want_card ? "pathwire_drm: there is no such screen, or it has no such size; --check lists what there is\n" : "pathwire_drm: no screen here that the kernel knows of (/dev/dri/card*)\n"); return 0; }
  return 1;
}

/* ------------------------------------------------------------------ sheets: pictures that the screen can show. The first SHEETS are ours, the rest the graphics card's */
enum { FREE, TAKEN, NEXT, SHOWN };
static struct { uint32_t fb, handle, pitch; uint64_t size; uint8_t *map; int w, h, state, card; } sheet[2 * SHEETS];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv = PTHREAD_COND_INITIALIZER; static pthread_t shower; static int showing, over_, next[2 * SHEETS], nnext, up = -1, working, away, lit, checking, shown, refused;

static void sheet_drop(int i)
{
  struct drm_gem_close gc = { .handle = sheet[i].handle }; if (sheet[i].map) munmap(sheet[i].map, sheet[i].size);
  if (sheet[i].fb) ctl(scr.fd, DRM_IOCTL_MODE_RMFB, &sheet[i].fb);
  if (sheet[i].handle) ctl(scr.fd, DRM_IOCTL_GEM_CLOSE, &gc);
  if (up == i) { up = -1; lit = 0; }
  memset(&sheet[i], 0, sizeof sheet[i]);
}
static int frame_of(int i, uint32_t off, uint64_t mod, int say)                  /* tell the kernel what is in it */
{
  struct drm_mode_fb_cmd2 f = { .width = sheet[i].w, .height = sheet[i].h, .pixel_format = DRM_FORMAT_XRGB8888, .flags = say ? DRM_MODE_FB_MODIFIERS : 0, .handles = { sheet[i].handle }, .pitches = { sheet[i].pitch }, .offsets = { off } }; if (say) f.modifier[0] = mod;
  if (ctl(scr.fd, DRM_IOCTL_MODE_ADDFB2, &f) < 0) return 0;
  sheet[i].fb = f.fb_id; return 1;
}
static int sheets_ours(void)                                                 /* plain memory, which the processor writes in */
{
  int i; for (i = 0; i < SHEETS; i++) {
    struct drm_mode_create_dumb c = { .width = scr.mode.hdisplay, .height = scr.mode.vdisplay, .bpp = 32 }; struct drm_mode_map_dumb m = { 0 }; void *p;
    if (ctl(scr.fd, DRM_IOCTL_MODE_CREATE_DUMB, &c) < 0) return 0;
    sheet[i].w = c.width; sheet[i].h = c.height; sheet[i].handle = m.handle = c.handle; sheet[i].pitch = c.pitch; sheet[i].size = c.size;
    if (!frame_of(i, 0, 0, 0) || ctl(scr.fd, DRM_IOCTL_MODE_MAP_DUMB, &m) < 0 || (p = mmap(NULL, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, scr.fd, m.offset)) == MAP_FAILED) return 0;
    sheet[i].map = p; memset(p, 0, c.size);
  }
  return 1;
}
/* What a desktop may have left on, and would spoil our colours: HDR, a night light, a screen that waits for its picture. Off
   while the screen is ours, and back as it was when it goes to somebody else, who may not look again. ask: only count them */
static struct { uint32_t of, kind, prop; uint64_t was; int ours; } left_on[16]; static int nleft;
static int set_prop(uint32_t of, uint32_t kind, uint32_t prop, uint64_t v) { struct drm_mode_obj_set_property q = { .value = v, .prop_id = prop, .obj_id = of, .obj_type = kind }; return !ctl(scr.fd, DRM_IOCTL_MODE_OBJ_SETPROPERTY, &q); }
static int colours_plain(int ask)
{
  static const char *const P[] = { "HDR_OUTPUT_METADATA", "Colorspace", "CTM", "GAMMA_LUT", "DEGAMMA_LUT", "VRR_ENABLED" }; int o, n = 0; uint32_t j; size_t k;
  for (o = 0; o < 2; o++) {
    uint32_t prop[64], of = o ? scr.conn : scr.crtc, kind = o ? DRM_MODE_OBJECT_CONNECTOR : DRM_MODE_OBJECT_CRTC; uint64_t val[64]; struct drm_mode_obj_get_properties op = { .props_ptr = PTR(prop), .prop_values_ptr = PTR(val), .count_props = 64, .obj_id = of, .obj_type = kind };
    if (ctl(scr.fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) < 0) continue;
    for (j = 0; j < op.count_props && j < 64; j++) {
      struct drm_mode_get_property p = { .prop_id = prop[j] }; struct drm_mode_get_blob g = { .blob_id = val[j] }; uint64_t was = val[j]; int ours = 0; if (!val[j] || ctl(scr.fd, DRM_IOCTL_MODE_GETPROPERTY, &p) < 0) continue;
      for (k = 0; k < sizeof P / sizeof *P && strcmp(p.name, P[k]); k++) ;
      if (k == sizeof P / sizeof *P) continue;
      if (!k) { struct hdr_output_metadata m = { 0 }; g.length = sizeof m; g.data = PTR(&m); if (!ctl(scr.fd, DRM_IOCTL_MODE_GETPROPBLOB, &g) && !m.hdmi_metadata_type1.eotf) continue; g = (struct drm_mode_get_blob){ .blob_id = val[j] }; }      /* it is there, and says that there is no HDR */
      n++; if (ask) { printf("           %s is on. It goes off while pathwire_drm has the screen, and on again after\n", p.name); continue; }
      if (p.flags & DRM_MODE_PROP_BLOB && !ctl(scr.fd, DRM_IOCTL_MODE_GETPROPBLOB, &g) && g.length) {      /* a copy of our own, as theirs may be gone by then */
        void *b = malloc(g.length); struct drm_mode_create_blob c = { .data = PTR(b), .length = g.length }; g.data = PTR(b);
        if (!ctl(scr.fd, DRM_IOCTL_MODE_GETPROPBLOB, &g) && !ctl(scr.fd, DRM_IOCTL_MODE_CREATEPROPBLOB, &c)) { was = c.blob_id; ours = 1; }
        free(b);
      }
      if (set_prop(of, kind, prop[j], 0) && nleft < 16) { left_on[nleft].of = of; left_on[nleft].kind = kind; left_on[nleft].prop = prop[j]; left_on[nleft].was = was; left_on[nleft++].ours = ours; }
    }
  }
  return n;
}
static void colours_back(void) { while (nleft) { struct drm_mode_destroy_blob d = { .blob_id = left_on[--nleft].was }; set_prop(left_on[nleft].of, left_on[nleft].kind, left_on[nleft].prop, left_on[nleft].was); if (left_on[nleft].ours) ctl(scr.fd, DRM_IOCTL_MODE_DESTROYPROPBLOB, &d); } }
static int light(int i)                                                      /* set the screen up from nothing, showing this */
{
  struct drm_mode_crtc c = { .crtc_id = scr.crtc, .fb_id = sheet[i].fb, .set_connectors_ptr = PTR(&scr.conn), .count_connectors = 1, .mode = scr.mode, .mode_valid = 1 };
  struct drm_mode_cursor no = { .flags = DRM_MODE_CURSOR_BO, .crtc_id = scr.crtc };
  if (ctl(scr.fd, DRM_IOCTL_MODE_SETCRTC, &c) < 0) return 0;
  ctl(scr.fd, DRM_IOCTL_MODE_CURSOR, &no); if (!lit) colours_plain(0); lit = 1; return 1;                /* and no cursor that somebody left there */
}
static void hear_screen(int ms) { struct pollfd p = { scr.fd, POLLIN, 0 }; char b[1024]; if (poll(&p, 1, ms) > 0 && read(scr.fd, b, sizeof b) < 0) usleep(1000); }      /* it says when the picture has changed; that is all there is to hear */
static int flip(int i)                                                       /* at the screen's next refresh. Comes back once it is there */
{
  struct drm_mode_crtc_page_flip f = { .crtc_id = scr.crtc, .fb_id = sheet[i].fb, .flags = DRM_MODE_PAGE_FLIP_EVENT }; int k;
  for (k = 0; lit && k < 100; k++) {
    if (!ctl(scr.fd, DRM_IOCTL_MODE_PAGE_FLIP, &f)) { hear_screen(1000); return 1; }
    if (errno != EBUSY) break;                                               /* still at the last one? */
    hear_screen(10);
  }
  return light(i);
}
/* Waiting for the card to finish a picture, and for the screen to take it, is done to one side, so that the next one can be begun */
static void *show_all(void *u)
{
  (void)u; pthread_mutex_lock(&mu);
  for (;;) {
    int i, ok = 1, y, gone; const uint32_t *px = NULL;
    while (!nnext && !over_) pthread_cond_wait(&cv, &mu);
    if (!nnext) break;
    i = next[0]; memmove(next, next + 1, --nnext * sizeof *next); working = 1; pthread_mutex_unlock(&mu);
    if (sheet[i].card) ok = rt_done(i % SHEETS, &px);
    if (ok && px) for (y = 0; y < sheet[i].h; y++) memcpy(sheet[i].map + (size_t)y * sheet[i].pitch, px + (size_t)y * sheet[i].w, sheet[i].w * 4);
    pthread_mutex_lock(&mu); gone = away; pthread_mutex_unlock(&mu);
    if (ok && !gone && !checking && !(ok = flip(i))) { if (!refused++) fprintf(stderr, "pathwire_drm: the screen would not show a picture: %s\n", strerror(errno)); usleep(16000); }
    pthread_mutex_lock(&mu); if (ok) shown++;
    if (ok && !gone && !checking) { if (up >= 0 && up != i) sheet[up].state = FREE; up = i; sheet[i].state = SHOWN; } else if (up != i) sheet[i].state = FREE; else sheet[i].state = SHOWN;
    working = 0; pthread_cond_broadcast(&cv);
  }
  pthread_mutex_unlock(&mu); return NULL;
}
int screen_layouts(uint64_t *mod, int room) { int n = copying ? 0 : scr.nlay < room ? scr.nlay : room; memcpy(mod, scr.lay, n * sizeof *mod); return n; }
int screen_sheet(int direct)
{
  int i, a = direct ? SHEETS : 0, got = -1; struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += 130;
  pthread_mutex_lock(&mu);
  while (got < 0) { for (i = a; i < a + SHEETS; i++) if (sheet[i].state == FREE && sheet[i].fb) { got = i; break; } if (got < 0 && (!showing || pthread_cond_timedwait(&cv, &mu, &t))) break; }
  if (got >= 0) sheet[got].state = TAKEN;
  pthread_mutex_unlock(&mu); return got < 0 ? -1 : got - a;
}
void screen_show(int i, int direct, int card) { if (direct) i += SHEETS; pthread_mutex_lock(&mu); sheet[i].state = NEXT; sheet[i].card = card; next[nnext++] = i; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu); }
void screen_quiet(void) { pthread_mutex_lock(&mu); while (showing && (nnext || working)) pthread_cond_wait(&cv, &mu); pthread_mutex_unlock(&mu); }
int screen_offer(int i, int w, int h, int fd, uint32_t off, uint32_t pitch, uint64_t mod)
{
  struct drm_prime_handle p = { .fd = fd }; int k = i + SHEETS, r, e; if (!i) for (r = SHEETS; r < 2 * SHEETS; r++) sheet_drop(r);
  r = ctl(scr.fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &p); e = errno; close(fd);
  if (!r) { sheet[k].w = w; sheet[k].h = h; sheet[k].handle = p.handle; sheet[k].pitch = pitch; r = frame_of(k, off, mod, scr.sharing) ? 0 : -1; e = errno; }
  if (!r && !i && !checking && !away) { if (light(k)) { if (up >= 0) sheet[up].state = FREE; up = k; sheet[k].state = SHOWN; } else { r = -1; e = errno; } }      /* is it really so? Try it */
  if (r) { for (r = SHEETS; r < 2 * SHEETS; r++) sheet_drop(r); con_print("the screen cannot read the graphics card's pictures (%s), so they are copied", strerror(e)); return 0; }
  return 1;
}
static const char *how_shown(char *b) { if (sheet[SHEETS].fb) sprintf(b, "the screen reads it straight from the card's memory"); else sprintf(b, "each picture is copied to the screen"); return b; }

/* ------------------------------------------------------------------ the console we are on */
static int tty = -1, tty_keys = -1, muted, guard_pipe = -1; static pid_t guard; static volatile sig_atomic_t told_go, told_back;
static void on_go(int n) { (void)n; told_go = 1; } static void on_back(int n) { (void)n; told_back = 1; }
static int console(void)                                                     /* is this a console of the kernel's own, and not a window or a login from afar? */
{
  int m; if (tty >= 0) return 1;
  tty = open("/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY); if (tty >= 0 && !ioctl(tty, KDGETMODE, &m)) return 1;
  if (tty >= 0) close(tty);
  tty = -1; return 0;
}
static void plain_console(void) { struct vt_mode v = { .mode = VT_AUTO }; ioctl(tty, KDSKBMODE, tty_keys); ioctl(tty, KDSETMODE, KD_TEXT); ioctl(tty, VT_SETMODE, &v); tcflush(tty, TCIFLUSH); }
static void mute(int on) { if (on == muted) return; if (on) tcflush(tty, TCIFLUSH); ioctl(tty, KDSKBMODE, on ? K_OFF : tty_keys); muted = on; }      /* with no keyboard of ours, the console's has to do: Ctrl C and Ctrl Alt F1 work there */
static int take_console(void)
{
  struct vt_mode v = { .mode = VT_PROCESS, .relsig = SIGUSR1, .acqsig = SIGUSR2 }; struct sigaction go = { .sa_handler = on_go }, back = { .sa_handler = on_back }; int p[2], i; char c;
  if (ioctl(tty, KDGKBMODE, &tty_keys) < 0 || tty_keys == K_OFF) tty_keys = K_UNICODE;
  if (pipe2(p, O_CLOEXEC)) return 0;
  if (!(guard = fork())) {                                                   /* the second process: waits for the first to be gone, and puts the console right */
    for (i = 1; i < 65; i++) signal(i, SIG_IGN);
    setpgid(0, 0); close(p[1]); close(scr.fd); for (i = 0; i < 3; i++) close(i);
    while ((i = read(p[0], &c, 1)) < 0 && errno == EINTR) ;
    if (i <= 0) plain_console();
    _exit(0);
  }
  close(p[0]); guard_pipe = p[1]; if (guard < 0) return 0;
  sigaction(SIGUSR1, &go, NULL); sigaction(SIGUSR2, &back, NULL);
  if (ioctl(tty, VT_SETMODE, &v) < 0 || ioctl(tty, KDSETMODE, KD_GRAPHICS) < 0) { fprintf(stderr, "pathwire_drm: this console is not ours to draw on: %s\n", strerror(errno)); return 0; }
  return 1;
}
static void leave(void)                                                      /* everything as it was */
{
  int i; static int once; if (once++) return;
  if (showing) { screen_quiet(); pthread_mutex_lock(&mu); over_ = 1; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu); pthread_join(shower, NULL); showing = 0; }
  hid_focus(0);
  if (scr.fd >= 0) { if (!away) colours_back(); for (i = 0; i < 2 * SHEETS; i++) sheet_drop(i); ctl(scr.fd, DRM_IOCTL_DROP_MASTER, 0); close(scr.fd); scr.fd = -1; }      /* first let go of the screen, or the console cannot have it */
  if (guard > 0) { plain_console(); if (write(guard_pipe, "q", 1) < 0) kill(guard, SIGKILL); close(guard_pipe); waitpid(guard, NULL, 0); guard = 0; }
}
static int have_screen(void) { int k; for (k = 0; k < 100; k++) { if (!ctl(scr.fd, DRM_IOCTL_SET_MASTER, 0)) return 1; if (errno != EBUSY && errno != EINVAL) break; usleep(20000); } return 0; }      /* whoever had it may be a moment letting go */

/* ------------------------------------------------------------------ keys, mouse, gamepad */
/* a key's name for bind: the character it types, or a word */
static const char *key_name(int k, char *b)
{
  static const struct { int k; const char *n; } W[] = { { 1, "escape" }, { 14, "backspace" }, { 15, "tab" }, { 28, "enter" }, { 57, "space" }, { 103, "up" }, { 108, "down" }, { 105, "left" }, { 106, "right" }, { 104, "pageup" }, { 109, "pagedown" }, { 102, "home" }, { 107, "end" }, { 111, "delete" }, { 110, "insert" }, { 87, "f11" }, { 88, "f12" } };
  size_t i; for (i = 0; i < sizeof W / sizeof *W; i++) if (W[i].k == k) return W[i].n;
  if (k >= 59 && k <= 68) { sprintf(b, "f%d", k - 58); return b; }
  if (k < 64 && KEY_ASCII[0][k]) { b[0] = KEY_ASCII[0][k]; b[1] = 0; return b; }
  return "";
}

static int drag, dragged, again, shift, control, alt; static double dx0, dy0, moved_at, seen_at = -9, again_at, mdx, mdy; static unsigned char down[256];
static void let_go(void) { int k; char b[8]; boost = 0; for (k = 0; k < 256; k++) if (down[k]) { down[k] = 0; cmd_key(key_name(k, b), 0); } }
static void look(double dx, double dy) { double k = .14 * VAR(V_MOUSE); cmdf("orbit %g %g", dx * k, VAR(V_INVERT) ? dy * k : -dy * k); }      /* right is right and up is up */
static void stick(const double *s) { cmdf("stick %.3f %.3f %.3f %.3f %.3f", s[0], s[1], s[2], s[3], s[4]); }

static void press(int c)
{
  char b[8]; int sh = !!shift, ct = !!control;
  if (chat_open && !(ct && (c == 16 || c == 31))) { chat_key(c, sh, ct); return; }
  if (c == 41) { con_open = !con_open; let_go(); dirty |= 2; return; }       /* the key under escape */
  if (con_open) { if (c == 1) { con_open = 0; dirty |= 2; } else con_key(c, sh, ct); return; }
  if (ct && c == 16) { quit = 1; return; }
  if (ct && c == 31) { cmd(runs_recording() ? "savepoint" : "save"); return; }
  down[c] = 1; cmd_key(key_name(c, b), 1); if (chat_open) let_go();
}
static void key(int c, int dn)
{
  char b[8]; int *m = c == 42 || c == 54 ? &shift : c == 29 || c == 97 ? &control : c == 56 || c == 100 ? &alt : NULL, bit = c == 42 || c == 29 || c == 56 ? 1 : 2, f = c >= 59 && c <= 68 ? c - 58 : c == 87 ? 11 : c == 88 ? 12 : 0;
  if (m) { *m = dn ? *m | bit : *m & ~bit; if (m == &shift) boost = !!shift; }
  if (!dn) { if (again == c) again = 0; if (down[c]) { down[c] = 0; cmd_key(key_name(c, b), 0); } return; }
  if (control && alt && f) { ioctl(tty, VT_ACTIVATE, f); return; }           /* another console. The kernel's own keyboard would do this, but it is off */
  if (c == 125 || c == 126 || alt) return;
  press(c); again = m || (!con_open && !chat_open && cmd_holds(key_name(c, b))) ? 0 : c; again_at = now() + .5;      /* held, it repeats, as keys do */
}

/* The mouse says how far it went, in steps of its own. Slowly it goes a pixel a step on a small screen, more on a big one and when it is quick */
static void move(int dx, int dy) { mdx += dx; mdy += dy; }
static void moved(void)
{
  static double was; double t = now(), dt = clampd(t - was, .004, .05), dx = mdx, dy = mdy, k; was = t; mdx = mdy = 0; if (!dx && !dy) return;
  k = win_h / 1440. * clampd(.5 + hypot(dx, dy) / dt / 1600, .6, 2.4); seen_at = t; if (VAR(V_POINTER)) dirty |= 2;
  if (drag && drag != 4 && !(drag == 1 && !cam.walk)) { if (!dragged && hypot(dx0 += dx, dy0 += dy) < 4) return; dragged = 1; moved_at = t; look(dx, dy); return; }      /* turning: the pointer stays where it is */
  { double x = mouse_x, y = mouse_y; mouse_x = clampd(x + dx * k, 0, win_w - 1); mouse_y = clampd(y + dy * k, 0, win_h - 1); dx *= k; dy *= k;
    if (!drag) return;
    if (!dragged) { dx0 += dx; dy0 += dy; if (hypot(dx0, dy0) < 4) return; dx = dx0; dy = dy0; }
    { int more = dragged; dragged = 1; moved_at = t; if (drag == 4) { if (sel >= 0) cmdf("slide . %g %g %g %g%s", more ? x : mouse_x - dx, more ? y : mouse_y - dy, mouse_x, mouse_y, more ? " more" : ""); } else cmdf("pan %g %g", -dx, dy); } }      /* the edge of the screen does not stop the earth */
}
static void click(int b, int dn)
{
  char s[24]; b = b == 2 ? 3 : b == 3 ? 2 : b; if (b > 3) return;             /* the middle one is 2, as it is in a window */
  moved(); seen_at = now(); dirty |= 2;
  if (dn) { drag = b == 1 && shift && sel >= 0 ? 4 : b; dragged = 0; dx0 = dy0 = 0; return; }
  if (drag && !dragged) { sprintf(s, "mouse%d", b); cmd_key(s, 1); }
  if (drag == 1 && dragged) cmd_let_go(now() - moved_at);
  drag = 0;
}
static void wheel(double n)
{
  static double left; moved(); if (!con_open) { cmdf("zoom %g %g %g", pow(1.25, n), mouse_x, mouse_y); return; }
  left += n; while (fabs(left) >= 1) { con_page(left > 0 ? 3 : -3); left -= copysign(1, left); }
}
static const HidTo HID = { .key = key, .move = move, .stick = stick, .button = cmd_key, .click = click, .wheel = wheel, .all = 1 };

/* what is written over the picture changes by itself: the clock each second, and the mouse's cross, gone soon after it rests */
static int pointing(void) { return VAR(V_POINTER) && !(drag && dragged) && now() - seen_at < 1.5; }
static void tick(void) { static int sec, was; int s = run_secs(), p = pointing(); if ((s != sec && VAR(V_HUD)) || p != was) dirty |= 2; sec = s; was = p; }
static void writing(uint32_t *o, int n) { if (VAR(V_HUD)) hud_draw(o, win_w, win_h, n); if (con_open) con_draw(o, win_w, win_h); if (chat_open) chat_draw(o, win_w, win_h); if (pointing()) pointer_draw(o, win_w, win_h); }
static void rest(int ms) { struct pollfd fd[16]; if (again) ms = clampd((again_at - now()) * 1e3, 1, ms); poll(fd, hid_fds(fd, 16), ms); }      /* until something happens */

/* everything that has happened since last time. 0: somebody else has the screen */
static int events(void)
{
  if (told_go && !away) {                                                    /* another console wants the screen: finish, and let it */
    told_go = 0; screen_quiet(); pthread_mutex_lock(&mu); away = 1; pthread_mutex_unlock(&mu); lit = 0; hid_focus(0); let_go(); drag = again = shift = control = alt = 0; mute(0);
    colours_back(); ctl(scr.fd, DRM_IOCTL_DROP_MASTER, 0); ioctl(tty, VT_RELDISP, 1);
  }
  if (told_back) {
    told_back = told_go = 0; ioctl(tty, VT_RELDISP, VT_ACKACQ); if (!have_screen()) { fprintf(stderr, "pathwire_drm: the screen was not given back: %s\n", strerror(errno)); quit = 1; }
    pthread_mutex_lock(&mu); away = 0; pthread_mutex_unlock(&mu); dirty |= 3;
  }
  if (away) { rest(100); return 0; }
  hid_focus(1); mute(hid_keyboard()); hid_poll(); moved();
  if (again && now() >= again_at) { press(again); again_at = now() + .035; }
  return 1;
}

static void stop(int n) { quit = 1; signal(n, SIG_DFL); }                    /* told to go: put things away first. Twice: go. */

/* the loop when the graphics card draws. The screen's refresh sets the pace. If the card cannot keep up, fewer pixels are
   worked out and the last few frames fill in the rest; once nothing moves every pixel is, over and over, and averaged */
static void rt_loop(int trace)
{
  double last = now(), t, dt, sharper = -9; int less = 3, slow = 0, quick = 0, patience = 40, n = 0, pending = 1, most;
  while (!quit && !rt_lost()) {
    double keys, wrote; int moved, sea, here = events();
    t = now(); dt = fmin(t - last, .1); last = t; cmd_frame(dt); if (!here) continue;
    tick(); keys = now(); moved = dirty & 1 || pending; most = fmax(VAR(V_AA) * 8, 1);
    sea = rt_sea(); if (!moved && !(dirty & 2) && n >= most && !sea) { rest(30); continue; }
    if (moved || n < most || sea || dirty & 2) { uint32_t *o = rt_over(win_w, win_h); if (o) { if (moved) view_set(win_w, win_h); writing(o, n); } }
    wrote = now();
    if (moved) {
      dirty = 0; n = 0; if (less > VAR(V_FAST)) less = VAR(V_FAST); pending = rt_frame(win_w, win_h, less, 4, 1);
      slow = rt_ms > 14.5 ? slow + 1 : 0; quick = less && rt_ms * rt_less_cost(less, less - 1) < 14 ? quick + 1 : 0;
      if (slow > (rt_ms > 25 ? 1 : 5) && less < VAR(V_FAST)) { if (t - sharper < 4) patience = fmin(patience * 2, 1200); less++; slow = quick = 0; }
      if (quick > patience) { less--; quick = slow = 0; sharper = t; }
    } else if (n < most || sea) { dirty &= ~2; n = rt_still(win_w, win_h, 1); }
    else { dirty &= ~2; rt_again(win_w, win_h); }
    if (trace) fprintf(stderr, "%.1f ms, %.1f on the card, %.1f here, %.0f%% of the width, %d new, %d patches, %d; moving %.1f, writing %.1f, %s\n", (now() - t) * 1e3, rt_ms, rt_cpu_ms, rt_scale * 100, pending, render_patches, n, (keys - t) * 1e3, (wrote - keys) * 1e3, rt_note);
  }
}

/* the loop when the processor draws. till: only until the graphics card is ready */
static void soft_loop(int trace, int till)
{
  int n = 0, q = 2, pending = 0, fresh = 1, slow = 0, quick = 0, patience = 30, y, i; double last, still = 0, drawn = 0, sharper = -9; size_t size = (size_t)win_w * win_h * 4; uint32_t *fb = malloc(size), *scene = malloc(size);
  for (last = now(); !quit && !(till && rt_ready(0)); ) {
    double t = now(), dt; int show = 0, here = events();
    if (!here) { dt = fmin(t - last, .1); last = t; cmd_frame(dt); continue; }
    if ((dirty & 1 || pending) && t - drawn < .007) { rest(1); continue; }     /* faster than any screen */
    dt = fmin(t - last, .1); last = t; cmd_frame(dt); tick();
    if (dirty & 1 || pending) {
      /* something moves: each frame has about a screen's refresh to be made in, so work out fewer pixels on a slow machine. The
         number is changed only when it has been wrong for a while; a picture that kept changing sharpness would flicker */
      if (dirty & 1) still = t; dirty = 0; if (q > VAR(V_FAST)) q = VAR(V_FAST);
      render_fast(scene, win_w, win_h, win_w, q, 5); pending = render_pending; fresh = 1; n = 0; show = 1;
      slow = render_ms > 22 ? slow + 1 : 0; quick = q && render_ms * render_less_cost(q, q - 1) < 13 ? quick + 1 : 0;
      if (slow > (render_ms > 45 ? 0 : 3) && q < VAR(V_FAST)) { if (t - sharper < 3) patience = fmin(patience * 2, 600); q++; slow = 0; }          /* it was too much: be slower to try again */
      if (quick > patience) { q--; quick = 0; sharper = t; }
    } else if (t - still > .05 && n < VAR(V_AA)) {                           /* nothing does: make it as good as it gets, a slice at a time */
      int m = render_slow(scene, win_w, win_h, win_w, fresh, 9); fresh = 0; if (m) { n = m; show = 1; }
    } else if (!(dirty & 2)) { rest(n < VAR(V_AA) ? 4 : 30); continue; }
    if (dirty & 2) { dirty &= ~2; show = 1; }
    if (!show) continue;
    memcpy(fb, scene, size); drawn = t; writing(fb, n);                      /* put together here: what the screen reads is slow to read back */
    if ((i = screen_sheet(0)) < 0) continue;
    for (y = 0; y < win_h; y++) memcpy(sheet[i].map + (size_t)y * sheet[i].pitch, fb + (size_t)y * win_w, win_w * 4);
    screen_show(i, 0, 0);
    if (trace) fprintf(stderr, "%.1f ms, %.1f drawing, %.1f of it pixels, sharpness -%d, %d new, %d patches, %d\n", (now() - t) * 1e3, render_ms, render_shade_ms, q, pending, render_patches, n);
  }
  free(fb); free(scene);
}

static int start_showing(void) { if (!sheets_ours()) { fprintf(stderr, "pathwire_drm: no room for a picture on the screen: %s\n", strerror(errno)); return 0; } return showing = !pthread_create(&shower, NULL, show_all, NULL); }
static void said(const char *f, ...) { va_list a; printf("  "); va_start(a, f); vprintf(f, a); va_end(a); putchar('\n'); }
/* --check: everything but taking the screen, and what came of it. It can be run anywhere, also beside a desktop */
static int check(int rt)
{
  int bad = 0, i, n; char b[80]; double t; const int there = find_screen(1);
  if (!there) bad = 1; else printf("           %s is the one that is used; --screen NAME for another\n", scr.name), colours_plain(1);
  puts("devices"); hid_start(&HID); hid_focus(1); hid_list(said); if (!hid_keyboard()) { puts("           no keyboard that may be read, so it will not start: run tools/permissions.sh"); bad = 1; } hid_focus(0);
  if (console()) puts("console    this is one, so pathwire_drm can start here"); else puts("console    this is a window or a login from afar. Go to a console to start it: Ctrl Alt F3, and log in");
  if (!there) return 1;
  checking = 1; win_w = scr.mode.hdisplay; win_h = scr.mode.vdisplay; if (!start_showing()) return 1;
  if (rt >= 0 && rt_start(&scr, 0, rt) && rt_ready(1) > 0) {
    for (t = now(), n = 0; n < 60 && (n < 4 || now() - t < 3) && !rt_lost(); n++) { uint32_t *o = rt_over(win_w, win_h); view_set(win_w, win_h); if (o) writing(o, n); rt_frame(win_w, win_h, 2, 4, 1); }
    screen_quiet(); printf("picture    %dx%d, %s, ray traced on %s: %d of %d pictures arrived, %.1f ms each on the card\n", win_w, win_h, how_shown(b), rt_name, shown, n, rt_ms); if (shown < n || rt_lost()) { puts("           which is not all of them"); bad = 1; } rt_stop();
  } else { i = screen_sheet(0); screen_show(i, 0, 0); screen_quiet(); printf("picture    %dx%d, drawn by the processor and copied to the screen\n", win_w, win_h); }
  leave(); puts(bad ? "not ready: see above" : "all is well"); return bad;
}

static void usage(void)
{
  puts("pathwire_drm [WORLD.cfg] [--size WxH[@HZ]] [--screen NAME] [--card /dev/dri/cardN] [--threads N] [--exec \"COMMANDS\"]...\n"
       "  the whole screen of a console, no X or Wayland; keyboard, mouse and gamepad from /dev/hidraw*\n"
       "  --check  say what is there and what is missing, and take nothing\n"
       "  --size   another of the screen's own sizes, and how many times a second\n"
       "  --screen DP-1, HDMI-A-1 and so on; --check lists them\n"
       "  --copy   copy each picture to the screen, if what it reads from the card itself comes out scrambled\n"
       "  --exec   run commands after the world has loaded (; between them)\n"
       "  --norecord  this run is not recorded, kept or sent anywhere, whoever you are\n"
       "  --bare   the world's file alone, without its runs; nothing is recorded or kept\n"
       "  --record record this run beside the world, and do not send it\n"
       "  --soft   draw on the processor, not by ray tracing on the graphics card\n"
       "  --rt     ray trace with whatever Vulkan has, even if that is only the processor\n"
       "Ctrl Q leaves. Ctrl Alt F1 to F12 goes to another console. For pictures in files and answers in text there is pathwire.");
}

int main(int argc, char **argv)
{
  const char *world = "world/virginia.cfg", *ex[64]; int nex = 0, i, th = sysconf(_SC_NPROCESSORS_ONLN), rt = 0, card, ask = 0, trace = !!getenv("PW_TRACE"); char p[1100], b[80]; double t;
  if (!getenv("PATHWIRE")) { ssize_t k = readlink("/proc/self/exe", p, 1000); char *s; if (k > 0) { p[k] = 0; if ((s = strrchr(p, '/'))) { *s = 0; setenv("PATHWIRE", p, 1); } } }
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d@%d", &want_w, &want_h, &want_hz) < 2) { usage(); return 2; } }
    else if (!strcmp(argv[i], "--screen") && i + 1 < argc) want_screen = argv[++i];
    else if (!strcmp(argv[i], "--card") && i + 1 < argc) want_card = argv[++i];
    else if (!strcmp(argv[i], "--threads") && i + 1 < argc) th = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--exec") && i + 1 < argc && nex < 64) ex[nex++] = argv[++i];
    else if (!strcmp(argv[i], "--check")) ask = 1;
    else if (!strcmp(argv[i], "--copy")) copying = 1;
    else if (!strcmp(argv[i], "--norecord")) runs_want = -1;
    else if (!strcmp(argv[i], "--record")) runs_want = 1;
    else if (!strcmp(argv[i], "--bare")) runs_bare = 1;
    else if (!strcmp(argv[i], "--soft")) rt = -1;
    else if (!strcmp(argv[i], "--rt")) rt = 1;
    else if (argv[i][0] == '-') { usage(); return strcmp(argv[i], "--help") && strcmp(argv[i], "-h") ? 2 : 0; }
    else world = argv[i];
  }
  setvbuf(stdout, NULL, _IOLBF, 0);
  if (!ask) {                                                                /* see that it can work at all, before anything is taken */
    if (!console()) { fprintf(stderr, "pathwire_drm: this needs a console to itself, not a window. Press Ctrl Alt F3, log in, and start it there. pathwire_drm --check can be run here\n"); return 1; }
    if (!find_screen(0)) return 1;
    if (!have_screen()) { fprintf(stderr, "pathwire_drm: another program has the screen (%s): %s\n", scr.card, strerror(errno)); return 1; }
    hid_start(&HID); hid_focus(1); if (!hid_keyboard()) { fprintf(stderr, "pathwire_drm: there is no keyboard that it may read. Run tools/permissions.sh once; pathwire_drm --check says more\n"); return 1; } hid_focus(0);
    win_w = scr.mode.hdisplay; win_h = scr.mode.vdisplay;
  } else runs_want = -1;                                                     /* a look round is not a run */
  atexit(runs_end); geo_start(); render_start(th);
  snprintf(p, sizeof p, "%s/data", getenv("PATHWIRE") ? getenv("PATHWIRE") : ".");
  if (!data_load(p)) fprintf(stderr, "pathwire: no map data in %s, so the earth is bare\n", p);
  keeping = !ask; cmd_start(); mouse_x = win_w / 2; mouse_y = win_h / 2; cmd("standard"); cmdf("load %s", world);
  for (i = 0; i < nex; i++) cmd(ex[i]);
  if (ask) return check(rt);
  atexit(leave); signal(SIGINT, stop); signal(SIGTERM, stop); signal(SIGHUP, stop);
  if (!take_console() || !start_showing()) return 1;
  card = rt >= 0 && rt_start(&scr, 0, rt);
  if (VAR(V_SOUND) > 0) sound_start();
  con_print("pathwire. The key under escape opens the console; f1 or help lists what it knows. Ctrl q leaves, ctrl alt f1 to f12 goes to another console.");
  cmd_live(); hid_focus(1);
  if (card) {
    t = now(); while (!(i = rt_ready(0)) && now() - t < .25) usleep(2000);          /* it is nearly always ready at once */
    if (!i) { con_print("the graphics card is being got ready, which takes a few seconds the first time; the processor draws until then"); soft_loop(trace, 1); i = quit ? 0 : rt_ready(1); }
    if (i > 0) { dirty |= 1; rt_loop(trace); i = !rt_lost(); }
    if (quit || i > 0) { keep_now(0); sound_stop(); rt_stop(); leave(); return 0; }
    con_print("the graphics card gave up, so the processor draws from here"); rt_stop(); dirty |= 1;
  }
  soft_loop(trace, 0);
  keep_now(0); sound_stop(); leave(); (void)b;
  return 0;
}
