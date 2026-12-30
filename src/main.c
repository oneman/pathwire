/* main.c - the window (libxcb, shared memory), the keyboard and mouse, and the loop.
 *
 * The keys and the mouse only ever send commands; see cmd.c.
 */
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>
#include <unistd.h>
#include <xcb/shm.h>
#include <xcb/xcb.h>
#include "keys.h"
#include "pw.h"

static xcb_connection_t *xc; static xcb_screen_t *scr; static xcb_window_t win; static xcb_gcontext_t gc; static xcb_atom_t wm_delete;
static uint32_t *fb, *scene; static xcb_shm_seg_t seg; static int shm_ok, shm_busy, shm_ev; static size_t maxreq;

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static xcb_atom_t atom(const char *n) { xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(xc, xcb_intern_atom(xc, 0, strlen(n), n), NULL); xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE; free(r); return a; }

static void buffers(int w, int h)
{
  int id; size_t n = (size_t)w * h * 4; xcb_generic_error_t *e;
  if (shm_ok) { xcb_shm_detach(xc, seg); shmdt(fb); shm_ok = 0; } else free(fb);
  fb = NULL; free(scene); scene = malloc(n); win_w = w; win_h = h; shm_busy = 0; dirty = 1;
  if (shm_ev && (id = shmget(IPC_PRIVATE, n, IPC_CREAT | 0600)) >= 0) {
    fb = shmat(id, NULL, 0);
    if (fb != (void *)-1) { seg = xcb_generate_id(xc); if ((e = xcb_request_check(xc, xcb_shm_attach_checked(xc, seg, id, 0)))) { free(e); shmdt(fb); fb = NULL; } else shm_ok = 1; } else fb = NULL;
    shmctl(id, IPC_RMID, NULL);
  }
  if (!fb) fb = malloc(n);
}

static int open_window(void)
{
  int sn = 0, i; xcb_screen_iterator_t it; uint32_t v[2]; const char *t = "pathwire"; const xcb_query_extension_reply_t *x; xcb_atom_t pr;
  xc = xcb_connect(NULL, &sn); if (xcb_connection_has_error(xc)) { fprintf(stderr, "pathwire: cannot open the X display (is DISPLAY set?)\n"); return 0; }
  for (it = xcb_setup_roots_iterator(xcb_get_setup(xc)), i = 0; i < sn; i++) xcb_screen_next(&it);
  scr = it.data; if (scr->root_depth != 24 && scr->root_depth != 32) { fprintf(stderr, "pathwire: needs a 24-bit display\n"); return 0; }
  win = xcb_generate_id(xc); v[0] = 0; v[1] = XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_FOCUS_CHANGE;
  xcb_create_window(xc, XCB_COPY_FROM_PARENT, win, scr->root, 0, 0, win_w, win_h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, scr->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, v);
  xcb_change_property(xc, XCB_PROP_MODE_REPLACE, win, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, strlen(t), t);
  xcb_change_property(xc, XCB_PROP_MODE_REPLACE, win, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, 18, "pathwire\0Pathwire\0");
  pr = atom("WM_PROTOCOLS"); wm_delete = atom("WM_DELETE_WINDOW"); xcb_change_property(xc, XCB_PROP_MODE_REPLACE, win, pr, XCB_ATOM_ATOM, 32, 1, &wm_delete);
  gc = xcb_generate_id(xc); xcb_create_gc(xc, gc, win, 0, NULL); maxreq = (size_t)xcb_get_maximum_request_length(xc) * 4;
  x = xcb_get_extension_data(xc, &xcb_shm_id); if (x && x->present && !getenv("PW_NOSHM")) shm_ev = x->first_event;
  xcb_map_window(xc, win); xcb_flush(xc); buffers(win_w, win_h);
  return 1;
}

static void present(void)
{
  if (shm_ok) { xcb_shm_put_image(xc, win, gc, win_w, win_h, 0, 0, win_w, win_h, 0, 0, scr->root_depth, XCB_IMAGE_FORMAT_Z_PIXMAP, 1, seg, 0); shm_busy = 1; }
  else { int y, rows = (maxreq - 64) / (win_w * 4); if (rows < 1) rows = 1; for (y = 0; y < win_h; y += rows) { int n = y + rows > win_h ? win_h - y : rows; xcb_put_image(xc, XCB_IMAGE_FORMAT_Z_PIXMAP, win, gc, win_w, n, 0, y, 0, scr->root_depth, (uint32_t)n * win_w * 4, (uint8_t *)(fb + (size_t)y * win_w)); } }
  xcb_flush(xc);
}

/* a key's name for bind: the character it types, or a word */
static const char *key_name(int k, char *b)
{
  static const struct { int k; const char *n; } W[] = { { 1, "escape" }, { 14, "backspace" }, { 15, "tab" }, { 28, "enter" }, { 57, "space" }, { 103, "up" }, { 108, "down" }, { 105, "left" }, { 106, "right" }, { 104, "pageup" }, { 109, "pagedown" }, { 102, "home" }, { 107, "end" }, { 111, "delete" }, { 110, "insert" }, { 87, "f11" }, { 88, "f12" } };
  size_t i; for (i = 0; i < sizeof W / sizeof *W; i++) if (W[i].k == k) return W[i].n;
  if (k >= 59 && k <= 68) { sprintf(b, "f%d", k - 58); return b; }
  if (k < 64 && KEY_ASCII[0][k]) { b[0] = KEY_ASCII[0][k]; b[1] = 0; return b; }
  return "";
}

static int drag, dragged; static double dx0, dy0; static unsigned char down[256];
static void let_go(void) { int k; char b[8]; for (k = 0; k < 256; k++) if (down[k]) { down[k] = 0; cmd_key(key_name(k, b), 0); } }

static void event(xcb_generic_event_t *ev)
{
  int t = ev->response_type & 0x7f; char b[8];
  if (shm_ev && t == shm_ev + XCB_SHM_COMPLETION) { shm_busy = 0; return; }
  switch (t) {
  case XCB_EXPOSE: dirty |= 2; break;
  case XCB_CONFIGURE_NOTIFY: { xcb_configure_notify_event_t *c = (void *)ev; if ((c->width != win_w || c->height != win_h) && c->width > 15 && c->height > 15) buffers(c->width, c->height > 8000 ? 8000 : c->height); break; }
  case XCB_CLIENT_MESSAGE: if (((xcb_client_message_event_t *)ev)->data.data32[0] == wm_delete) quit = 1; break;
  case XCB_FOCUS_OUT: let_go(); break;
  case XCB_KEY_PRESS: { xcb_key_press_event_t *k = (void *)ev; int c = k->detail - 8, sh = !!(k->state & XCB_MOD_MASK_SHIFT), ct = !!(k->state & XCB_MOD_MASK_CONTROL); if (c < 0) break;
    if (c == 41) { con_open = !con_open; let_go(); dirty |= 2; break; }        /* the key under escape */
    if (con_open) { if (c == 1) { con_open = 0; dirty |= 2; } else con_key(c, sh, ct); break; }
    if (ct && c == 16) { quit = 1; break; }
    if (ct && c == 31) { cmd("save"); break; }
    down[c] = 1; cmd_key(key_name(c, b), 1); break; }
  case XCB_KEY_RELEASE: { int c = ((xcb_key_release_event_t *)ev)->detail - 8; if (c >= 0 && down[c]) { down[c] = 0; cmd_key(key_name(c, b), 0); } break; }
  case XCB_BUTTON_PRESS: { xcb_button_press_event_t *p = (void *)ev; mouse_x = p->event_x; mouse_y = p->event_y;
    if (p->detail == 4 || p->detail == 5) { if (con_open) con_page(p->detail == 4 ? 3 : -3); else cmdf("zoom %g %g %g", p->detail == 4 ? 1.25 : 1 / 1.25, mouse_x, mouse_y); break; }
    if (p->detail <= 3) { drag = p->detail == 1 && (p->state & XCB_MOD_MASK_SHIFT) && sel >= 0 ? 4 : p->detail; dragged = 0; dx0 = mouse_x; dy0 = mouse_y; } break; }
  case XCB_BUTTON_RELEASE: { xcb_button_release_event_t *p = (void *)ev; if (p->detail > 3) break; if (drag && !dragged) { sprintf(b, "mouse%d", p->detail); cmd_key(b, 1); } drag = 0; break; }
  case XCB_MOTION_NOTIFY: { xcb_motion_notify_event_t *m = (void *)ev; double dx = m->event_x - mouse_x, dy = m->event_y - mouse_y; mouse_x = m->event_x; mouse_y = m->event_y;
    if (!drag || (!dragged && hypot(mouse_x - dx0, mouse_y - dy0) < 4)) break;
    { int more = dragged; if (!dragged) { dragged = 1; dx = mouse_x - dx0; dy = mouse_y - dy0; }
    if (drag == 4) { if (sel >= 0) cmdf("slide . %g %g %g %g%s", mouse_x - dx, mouse_y - dy, mouse_x, mouse_y, more ? " more" : ""); break; } }
    if (drag == 1 && !cam.walk) cmdf("pan %g %g", -dx, dy); else cmdf("orbit %g %g", dx * .25, (cam.walk ? -dy : dy) * -.25);
    break; }
  case 0: { xcb_generic_error_t *e = (void *)ev; fprintf(stderr, "pathwire: X error %d (request %d)\n", e->error_code, e->major_code); break; }
  }
}

static void stop(int n) { quit = 1; signal(n, SIG_DFL); }                    /* told to go: put things away first. Twice: go. */

static void usage(void)
{
  puts("pathwire [WORLD.cfg] [--size WxH] [--threads N] [--exec \"COMMANDS\"]... [--shot FILE.png [WxH]]\n"
       "  --exec   run commands after the world has loaded (; between them)\n"
       "  --shot   write a picture and leave; needs no display\n"
       "  --batch  run the commands and leave");
}

int main(int argc, char **argv)
{
  const char *world = "world/virginia.cfg", *ex[64], *shot = NULL, *shotsize = NULL; int nex = 0, i, th = sysconf(_SC_NPROCESSORS_ONLN), n = 0, batch = 0, moving = 0; double last, still = 0; char p[1100];
  if (!getenv("PATHWIRE")) { ssize_t k = readlink("/proc/self/exe", p, 1000); char *s; if (k > 0) { p[k] = 0; if ((s = strrchr(p, '/'))) { *s = 0; setenv("PATHWIRE", p, 1); } } }
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &win_w, &win_h) != 2) { usage(); return 2; } }
    else if (!strcmp(argv[i], "--threads") && i + 1 < argc) th = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--exec") && i + 1 < argc && nex < 64) ex[nex++] = argv[++i];
    else if (!strcmp(argv[i], "--shot") && i + 1 < argc) { shot = argv[++i]; if (i + 1 < argc && strchr("123456789", argv[i + 1][0]) && strchr(argv[i + 1], 'x')) shotsize = argv[++i]; }
    else if (!strcmp(argv[i], "--batch")) batch = 1;
    else if (argv[i][0] == '-') { usage(); return strcmp(argv[i], "--help") && strcmp(argv[i], "-h") ? 2 : 0; }
    else world = argv[i];
  }
  geo_start(); render_start(th);
  snprintf(p, sizeof p, "%s/data", getenv("PATHWIRE") ? getenv("PATHWIRE") : ".");
  if (!data_load(p)) fprintf(stderr, "pathwire: no map data in %s, so the earth is bare\n", p);
  keeping = !shot && !batch; cmd_start(); mouse_x = mouse_y = -1; cmd("standard"); cmdf("load %s", world);
  for (i = 0; i < nex; i++) cmd(ex[i]);
  if (shot) { cmdf("shot %s %s", shot, shotsize ? shotsize : ""); return 0; }
  if (batch) return 0;
  if (!open_window()) return 1;
  signal(SIGINT, stop); signal(SIGTERM, stop); signal(SIGHUP, stop);
  con_print("pathwire. The key under escape opens the console; f1 or help lists what it knows.");
  for (last = now(); !quit; ) {
    xcb_generic_event_t *ev; struct pollfd fd = { xcb_get_file_descriptor(xc), POLLIN, 0 }; double t = now(), dt = fmin(t - last, .1); last = t;
    while ((ev = xcb_poll_for_event(xc))) { event(ev); free(ev); }
    if (xcb_connection_has_error(xc)) break;
    cmd_frame(dt);
    if (shm_busy) { poll(&fd, 1, 5); continue; }
    if (dirty & 1) { still = t; moving = render_ms > 24 && VAR(V_FAST) > 1; }
    if (moving && !(dirty & 1) && t - still > .12) { moving = 0; dirty |= 1; }                     /* stopped: draw it properly */
    if ((dirty & 1) || (!moving && n < VAR(V_AA))) {
      int q = moving ? (int)VAR(V_FAST) : 1, w = (win_w + q - 1) / q, h = (win_h + q - 1) / q, x, y, r = dirty & 1; dirty = 0;
      if (q == 1) { n = render(scene, w, h, win_w, r); memcpy(fb, scene, (size_t)win_w * win_h * 4); }
      else { n = render(scene, w, h, w, r); for (y = 0; y < win_h; y++) { uint32_t *s = scene + (size_t)(y / q) * w, *d = fb + (size_t)y * win_w; for (x = 0; x < win_w; x++) d[x] = s[x / q]; } }
      if (moving) n = 0;
    } else if (dirty & 2) { dirty = 0; if (moving) continue; memcpy(fb, scene, (size_t)win_w * win_h * 4); }
    else { poll(&fd, 1, moving ? 20 : 30); continue; }
    if (VAR(V_HUD)) hud_draw(fb, win_w, win_h, n);
    if (con_open) con_draw(fb, win_w, win_h);
    present();
  }
  keep_now(0); xcb_disconnect(xc);
  return 0;
}
