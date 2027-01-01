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
#include "hid.h"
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
  int sn = 0, i; xcb_screen_iterator_t it; uint32_t v[3]; const char *t = "pathwire"; const xcb_query_extension_reply_t *x; xcb_atom_t pr;
  xc = xcb_connect(NULL, &sn); if (xcb_connection_has_error(xc)) { fprintf(stderr, "pathwire: cannot open the X display (is DISPLAY set?)\n"); return 0; }
  for (it = xcb_setup_roots_iterator(xcb_get_setup(xc)), i = 0; i < sn; i++) xcb_screen_next(&it);
  scr = it.data; if (scr->root_depth != 24 && scr->root_depth != 32) { fprintf(stderr, "pathwire: needs a 24-bit display\n"); return 0; }
  win = xcb_generate_id(xc); v[0] = XCB_BACK_PIXMAP_NONE; v[1] = XCB_GRAVITY_NORTH_WEST; v[2] = XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_FOCUS_CHANGE;
  xcb_create_window(xc, XCB_COPY_FROM_PARENT, win, scr->root, 0, 0, win_w, win_h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, scr->root_visual, XCB_CW_BACK_PIXMAP | XCB_CW_BIT_GRAVITY | XCB_CW_EVENT_MASK, v);
  xcb_change_property(xc, XCB_PROP_MODE_REPLACE, win, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, strlen(t), t);
  xcb_change_property(xc, XCB_PROP_MODE_REPLACE, win, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, 18, "pathwire\0Pathwire\0");
  pr = atom("WM_PROTOCOLS"); wm_delete = atom("WM_DELETE_WINDOW"); xcb_change_property(xc, XCB_PROP_MODE_REPLACE, win, pr, XCB_ATOM_ATOM, 32, 1, &wm_delete);
  gc = xcb_generate_id(xc); xcb_create_gc(xc, gc, win, 0, NULL); maxreq = (size_t)xcb_get_maximum_request_length(xc) * 4;
  x = xcb_get_extension_data(xc, &xcb_shm_id); if (x && x->present && !getenv("PW_NOSHM")) shm_ev = x->first_event;
  { /* the screen's own cursor would lie over the picture: an empty one. pointer_draw() shows where the mouse is */
    xcb_pixmap_t p = xcb_generate_id(xc); xcb_cursor_t cu = xcb_generate_id(xc); xcb_gcontext_t g1 = xcb_generate_id(xc); uint32_t no = 0; xcb_rectangle_t all = { 0, 0, 8, 8 };
    xcb_create_pixmap(xc, 1, p, win, 8, 8); xcb_create_gc(xc, g1, p, XCB_GC_FOREGROUND, &no); xcb_poly_fill_rectangle(xc, p, g1, 1, &all); xcb_create_cursor(xc, cu, p, p, 0, 0, 0, 0, 0, 0, 0, 0);
    xcb_change_window_attributes(xc, win, XCB_CW_CURSOR, &cu); xcb_free_cursor(xc, cu); xcb_free_gc(xc, g1); xcb_free_pixmap(xc, p); }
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

static int focus, drag, dragged, new_w, new_h; static double dx0, dy0, moved_at, raw_at, seen_at = -9; static unsigned char down[256];
static void let_go(void) { int k; char b[8]; boost = 0; for (k = 0; k < 256; k++) if (down[k]) { down[k] = 0; cmd_key(key_name(k, b), 0); } }

/* what comes straight from the devices: the keys that move you, how far the mouse went while a drag turns you (so the edge
   of the screen does not stop it), and a gamepad. See hid.c */
static int  raw_wants(int c) { char b[8]; return !con_open && !chat_open && (c == 42 || c == 54 || cmd_holds(key_name(c, b))); }
static void raw_key(int c, int dn) { char b[8]; if (c == 42 || c == 54) { boost = dn; return; } if (down[c] == dn) return; down[c] = dn; cmd_key(key_name(c, b), dn); }
static void look(double dx, double dy) { double k = .14 * VAR(V_MOUSE); cmdf("orbit %g %g", dx * k, VAR(V_INVERT) ? dy * k : -dy * k); }      /* right is right and up is up */
static void raw_move(int dx, int dy) { if (!drag || !dragged || drag == 4 || (drag == 1 && !cam.walk)) return; raw_at = moved_at = now(); look(dx, dy); }
static void raw_stick(const double *s) { cmdf("stick %.3f %.3f %.3f %.3f %.3f", s[0], s[1], s[2], s[3], s[4]); }
static const HidTo RAW = { .wants = raw_wants, .key = raw_key, .move = raw_move, .stick = raw_stick, .button = cmd_key };
static void raw(void) { if (focus && VAR(V_HIDRAW)) { hid_focus(1); hid_poll(); } }
/* what is written over the picture changes by itself: the clock each second, and the mouse's cross, gone soon after it rests */
static int pointing(void) { return VAR(V_POINTER) && !(drag && dragged) && now() - seen_at < 1.5; }
static void tick(void) { static int sec, was; int s = run_secs(), p = pointing(); if ((s != sec && VAR(V_HUD)) || p != was) dirty |= 2; sec = s; was = p; }
static void writing(uint32_t *o, int n) { if (VAR(V_HUD)) hud_draw(o, win_w, win_h, n); if (con_open) con_draw(o, win_w, win_h); if (chat_open) chat_draw(o, win_w, win_h); if (pointing()) pointer_draw(o, win_w, win_h); }
static void rest(int ms) { struct pollfd fd[17] = { { xcb_get_file_descriptor(xc), POLLIN, 0 } }; poll(fd, 1 + hid_fds(fd + 1, 16), ms); }      /* until something happens */

static void event(xcb_generic_event_t *ev)
{
  int t = ev->response_type & 0x7f; char b[8];
  if (shm_ev && t == shm_ev + XCB_SHM_COMPLETION) { shm_busy = 0; return; }
  switch (t) {
  case XCB_EXPOSE: dirty |= 2; break;
  case XCB_CONFIGURE_NOTIFY: { xcb_configure_notify_event_t *c = (void *)ev; if (c->width > 15 && c->height > 15) { new_w = c->width; new_h = c->height > 8000 ? 8000 : c->height; } break; }
  case XCB_CLIENT_MESSAGE: if (((xcb_client_message_event_t *)ev)->data.data32[0] == wm_delete) quit = 1; break;
  case XCB_FOCUS_IN: focus = 1; break;
  case XCB_FOCUS_OUT: focus = 0; hid_focus(0); let_go(); break;
  case XCB_KEY_PRESS: { xcb_key_press_event_t *k = (void *)ev; int c = k->detail - 8, sh = !!(k->state & XCB_MOD_MASK_SHIFT), ct = !!(k->state & XCB_MOD_MASK_CONTROL); if (c < 0 || (focus && hid_took(c) && !con_open && !chat_open)) break;
    if (c == 42 || c == 54) boost = 1;
    if (chat_open && !(ct && (c == 16 || c == 31))) { chat_key(c, sh, ct); break; }
    if (c == 41) { con_open = !con_open; let_go(); dirty |= 2; break; }        /* the key under escape */
    if (con_open) { if (c == 1) { con_open = 0; dirty |= 2; } else con_key(c, sh, ct); break; }
    if (ct && c == 16) { quit = 1; break; }
    if (ct && c == 31) { cmd(runs_recording() ? "savepoint" : "save"); break; }
    down[c] = 1; cmd_key(key_name(c, b), 1); if (chat_open) let_go(); break; }
  case XCB_KEY_RELEASE: { int c = ((xcb_key_release_event_t *)ev)->detail - 8; if (c < 0 || (focus && hid_took(c))) break; if (c == 42 || c == 54) boost = 0; if (c >= 0 && down[c]) { down[c] = 0; cmd_key(key_name(c, b), 0); } break; }
  case XCB_BUTTON_PRESS: { xcb_button_press_event_t *p = (void *)ev; mouse_x = p->event_x; mouse_y = p->event_y;
    if (p->detail == 4 || p->detail == 5) { if (con_open) con_page(p->detail == 4 ? 3 : -3); else cmdf("zoom %g %g %g", p->detail == 4 ? 1.25 : 1 / 1.25, mouse_x, mouse_y); break; }
    if (p->detail <= 3) { drag = p->detail == 1 && (p->state & XCB_MOD_MASK_SHIFT) && sel >= 0 ? 4 : p->detail; dragged = 0; dx0 = mouse_x; dy0 = mouse_y; } break; }
  case XCB_BUTTON_RELEASE: { xcb_button_release_event_t *p = (void *)ev; if (p->detail > 3) break; if (drag && !dragged) { sprintf(b, "mouse%d", p->detail); cmd_key(b, 1); } if (drag == 1 && dragged) cmd_let_go(now() - moved_at); drag = 0; break; }
  case XCB_MOTION_NOTIFY: { xcb_motion_notify_event_t *m = (void *)ev; double dx = m->event_x - mouse_x, dy = m->event_y - mouse_y; mouse_x = m->event_x; mouse_y = m->event_y; seen_at = now(); if (VAR(V_POINTER)) dirty |= 2;
    if (!drag || (!dragged && hypot(mouse_x - dx0, mouse_y - dy0) < 4)) break;
    moved_at = now(); { int more = dragged; if (!dragged) { dragged = 1; dx = mouse_x - dx0; dy = mouse_y - dy0; }
    if (drag == 4) { if (sel >= 0) cmdf("slide . %g %g %g %g%s", mouse_x - dx, mouse_y - dy, mouse_x, mouse_y, more ? " more" : ""); break; } }
    if (drag == 1 && !cam.walk) cmdf("pan %g %g", -dx, dy); else if (now() - raw_at > .1) look(dx, dy);
    break; }
  case 0: { xcb_generic_error_t *e = (void *)ev; fprintf(stderr, "pathwire: X error %d (request %d)\n", e->error_code, e->major_code); break; }
  }
}

static void stop(int n) { quit = 1; signal(n, SIG_DFL); }                    /* told to go: put things away first. Twice: go. */

/* the loop when the graphics card draws. The screen's refresh sets the pace. If the card cannot keep up, fewer pixels are
   worked out and the last few frames fill in the rest; once nothing moves every pixel is, over and over, and averaged */
static void rt_loop(int trace)
{
  double last = now(), t, dt, sharper = -9; int less = 3, slow = 0, quick = 0, patience = 40, n = 0, pending = 1, most; xcb_generic_event_t *ev;
  while (!quit && !xcb_connection_has_error(xc) && !rt_lost()) {
    double keys, wrote; int moved, sea; raw(); while ((ev = xcb_poll_for_event(xc))) { event(ev); free(ev); }
    if (new_w != win_w || new_h != win_h) { win_w = new_w; win_h = new_h; dirty |= 1; }
    t = now(); dt = fmin(t - last, .1); last = t; cmd_frame(dt); tick(); keys = now(); moved = dirty & 1 || pending; most = fmax(VAR(V_AA) * 8, 1);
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
  int n = 0, q = 2, pending = 0, fresh = 1, slow = 0, quick = 0, patience = 30; double last, still = 0, drawn = 0, sharper = -9;
  for (last = now(); !quit && !(till && rt_ready(0)); ) {
    xcb_generic_event_t *ev; double t = now(), dt; int show = 0;
    raw(); while ((ev = xcb_poll_for_event(xc))) { event(ev); free(ev); }
    if (xcb_connection_has_error(xc)) break;
    if (shm_busy) { rest(5); continue; }                             /* the last picture is still on its way out */
    if (new_w != win_w || new_h != win_h) { buffers(new_w, new_h); fresh = 1; }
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
    memcpy(fb, scene, (size_t)win_w * win_h * 4); drawn = t;
    writing(fb, n);
    present();
    if (trace) fprintf(stderr, "%.1f ms, %.1f drawing, %.1f of it pixels, sharpness -%d, %d new, %d patches, %d\n", (now() - t) * 1e3, render_ms, render_shade_ms, q, pending, render_patches, n);
  }
}

static void usage(void)
{
  puts("pathwire [WORLD.cfg] [--size WxH] [--threads N] [--exec \"COMMANDS\"]... [--shot FILE.png [WxH]]\n"
       "  --exec   run commands after the world has loaded (; between them)\n"
       "  --shot   write a picture and leave; needs no display\n"
       "  --batch  run the commands and leave\n"
       "  --norecord  this run is not recorded, kept or sent anywhere, whoever you are\n"
       "  --bare   the world's file alone, without its runs; nothing is recorded or kept\n"
       "  --record record this run beside the world, window or not, and do not send it\n"
       "  --soft   draw on the processor, not by ray tracing on the graphics card\n"
       "  --rt     ray trace with whatever Vulkan has, even if that is only the processor");
}

int main(int argc, char **argv)
{
  const char *world = "world/virginia.cfg", *ex[64], *shot = NULL, *shotsize = NULL; int nex = 0, i, th = sysconf(_SC_NPROCESSORS_ONLN), batch = 0, rt = 0, card, trace = !!getenv("PW_TRACE"); char p[1100];
  if (!getenv("PATHWIRE")) { ssize_t k = readlink("/proc/self/exe", p, 1000); char *s; if (k > 0) { p[k] = 0; if ((s = strrchr(p, '/'))) { *s = 0; setenv("PATHWIRE", p, 1); } } }
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &win_w, &win_h) != 2) { usage(); return 2; } }
    else if (!strcmp(argv[i], "--threads") && i + 1 < argc) th = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--exec") && i + 1 < argc && nex < 64) ex[nex++] = argv[++i];
    else if (!strcmp(argv[i], "--shot") && i + 1 < argc) { shot = argv[++i]; if (i + 1 < argc && strchr("123456789", argv[i + 1][0]) && strchr(argv[i + 1], 'x')) shotsize = argv[++i]; }
    else if (!strcmp(argv[i], "--batch")) batch = 1;
    else if (!strcmp(argv[i], "--norecord")) runs_want = -1;
    else if (!strcmp(argv[i], "--record")) runs_want = 1;
    else if (!strcmp(argv[i], "--bare")) runs_bare = 1;
    else if (!strcmp(argv[i], "--soft")) rt = -1;
    else if (!strcmp(argv[i], "--rt")) rt = 1;
    else if (argv[i][0] == '-') { usage(); return strcmp(argv[i], "--help") && strcmp(argv[i], "-h") ? 2 : 0; }
    else world = argv[i];
  }
  atexit(runs_end); geo_start(); render_start(th);
  snprintf(p, sizeof p, "%s/data", getenv("PATHWIRE") ? getenv("PATHWIRE") : ".");
  if (!data_load(p)) fprintf(stderr, "pathwire: no map data in %s, so the earth is bare\n", p);
  keeping = !shot && !batch; cmd_start(); mouse_x = mouse_y = -1; cmd("standard"); cmdf("load %s", world);
  if ((shot && rt >= 0) || (batch && rt > 0)) { if (rt_start(NULL, 0, rt)) rt_ready(1); }
  for (i = 0; i < nex; i++) cmd(ex[i]);
  if (shot) { cmdf("shot %s %s", shot, shotsize ? shotsize : ""); rt_stop(); return 0; }
  if (batch) { rt_stop(); return 0; }
  if (!open_window()) return 1;
  card = rt >= 0 && rt_start(xc, win, rt);
  if (VAR(V_SOUND) > 0) sound_start();
  signal(SIGINT, stop); signal(SIGTERM, stop); signal(SIGHUP, stop);
  con_print("pathwire. The key under escape opens the console; f1 or help lists what it knows.");
  hid_start(&RAW); cmd_live(); new_w = win_w; new_h = win_h;
  if (card) {
    double t = now(); while (!(i = rt_ready(0)) && now() - t < .25) usleep(2000);          /* it is nearly always ready at once */
    if (!i) { con_print("the graphics card is being got ready, which takes a few seconds the first time; the processor draws until then"); soft_loop(trace, 1); i = quit ? 0 : rt_ready(1); }
    if (i > 0) { con_print("ray tracing on %s", rt_name); dirty |= 1; rt_loop(trace); i = !rt_lost(); }
    if (quit || i > 0) { keep_now(0); xcb_unmap_window(xc, win); xcb_flush(xc); sound_stop(); rt_stop(); xcb_disconnect(xc); return 0; }      /* gone at once; the driver can take a few seconds to finish */
    con_print("the graphics card gave up, so the processor draws from here"); rt_stop(); dirty |= 1; new_w = win_w; new_h = win_h;
  }
  soft_loop(trace, 0);
  keep_now(0); sound_stop(); xcb_disconnect(xc);
  return 0;
}
