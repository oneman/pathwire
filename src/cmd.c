/* cmd.c - every single thing pathwire can do is a command.
 *
 * The console, the keys, the mouse and the files in world/ all go through
 * cmd(): a key is bound to a line of text, a drag sends "pan" or "orbit", and
 * a saved world is a list of the commands that make it again.
 */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "pw.h"

extern double grid_lat, grid_lon;
double world_time, time_scale = 0, sun_az = 180, sun_el = 45; int sun_fixed;
int quit, dirty = 1; double mouse_x, mouse_y; int win_w = 1280, win_h = 720;
static char world_file[512] = "world/mine.cfg", root[512] = ".";
static Def *making; static char *making_src; static int reading_std, quiet, depth, wiped;

Var vars[] = {
  { "grid", 0, 0, 2, "lines on the ground: 0 none, 1 degrees, 2 metres from where you were when you turned it on" },
  { "roads", 1, 0, 1, "roads, rivers and borders" }, { "buildings", 1, 0, 1, "plain buildings from the map" },
  { "labels", 2, 0, 2, "1 places and things, 2 roads as well" }, { "shadows", 1, 0, 1, "rays to the sun" },
  { "fullbright", 0, 0, 1, "no sun, everything evenly lit" }, { "wire", 0, 0, 1, "show the triangles" },
  { "aa", 32, 1, 1024, "frames to average once nothing moves" }, { "fov", 50, 5, 120, "how much you see from top to bottom, degrees" },
  { "hud", 1, 0, 1, "words and numbers over the picture" }, { "relief", 1, 0, 20, "how steep slopes look to the light (the ground itself is never stretched)" },
  { "air", 1, 0, 4, "how thick the air is" }, { "fast", 2, 1, 4, "draw every n-th pixel while moving" }, { "speed", 1, .01, 100, "how fast the keys move you" },
  { "conscale", 0, 0, 6, "size of the letters, 0 picks one" },
};

/* ------------------------------------------------------------------ words */
#define MAXARG 420
/* split a line into words; quotes hold a word together, also after = */
static int split(char *s, char **argv)
{
  int n = 0; char *d;
  while (n < MAXARG) {
    int q = 0; while (isspace((unsigned char)*s)) s++;
    if (!*s || (*s == '/' && s[1] == '/')) break;
    argv[n++] = d = s;
    for (; *s && (q || !isspace((unsigned char)*s)); s++) {
      if (*s == '"' && (q || s == argv[n - 1] || s[-1] == '=')) { q = !q; continue; }
      if (*s == '\\' && s[1] == '"') s++;
      *d++ = *s;
    }
    if (*s) s++;
    *d = 0;
  }
  return n;
}
static int number(const char *s, double *v) { char *e; *v = strtod(s, &e); return e > s && !*e; }

/* "38.88" or 38d53m22sN: degrees as people write them. The text is kept, so nothing is lost. */
static int degrees(const char *s, char *out, size_t n)
{
  double d, m = 0, sec = 0; char *e, h; const char *p;
  if (number(s, &d)) { snprintf(out, n, "%s", *s == '+' ? s + 1 : s); return fabs(d) <= 360; }
  d = strtod(s, &e); if (e == s) return 0; p = e;
  if (*p == 'd') { p++; if (isdigit((unsigned char)*p)) { m = strtod(p, &e); p = e; if (*p == 'm' || *p == '\'') p++; } if (isdigit((unsigned char)*p)) { sec = strtod(p, &e); p = e; if (*p == 's' || *p == '"') p++; } }
  h = toupper((unsigned char)*p); if (h && (!strchr("NSEW", h) || p[1])) return 0;
  d = d + m / 60 + sec / 3600; if (h == 'S' || h == 'W') d = -d;
  snprintf(out, n, "%.12f", d);
  return 1;
}

/* give a thing a key; places have to be on the earth */
static int keyed(Ent *e, const char *k, const char *v)
{
  char b[128]; int la = !strcmp(k, "lat");
  if (!strcmp(k, "yaw") && !strcmp(v, "view")) { snprintf(b, sizeof b, "%.10g", cam.az); v = b; }       /* square to whoever is looking */
  if ((la || !strcmp(k, "lon")) && *v) { if (!degrees(v, b, sizeof b) || fabs(atof(b)) > (la ? 90 : 360)) { con_print("%s is no %situde", v, la ? "lat" : "long"); return 0; } v = b; }
  if (e) ent_put(e, k, v);
  return 1;
}

/* a place written "lat,lon" or the name of an entity */
static int place(const char *s, double *la, double *lo, double *alt)
{
  int i = ent_find(s); char b[128], *c, x[64], y[64];
  if (!strcmp(s, ".") && sel >= 0) i = sel;
  if (i >= 0 && depth) ent_work_out(&ents[i]);              /* a file is still being read */
  if (i >= 0) { *la = mpf_get_d(ents[i].geo.lat); *lo = mpf_get_d(ents[i].geo.lon); if (alt) *alt = mpf_get_d(ents[i].geo.alt); return 1; }
  snprintf(b, sizeof b, "%s", s); if (!(c = strchr(b, ','))) return 0;
  *c = 0; if (!degrees(b, x, sizeof x) || !degrees(c + 1, y, sizeof y)) return 0;
  *la = atof(x); *lo = atof(y); if (fabs(*la) > 90) return 0; if (alt) *alt = ground(*la, *lo, .01);
  return 1;
}

void mp_text(const mpf_t v, int places, char *out, size_t n)          /* decimals, no trailing zeros */
{
  size_t l; gmp_snprintf(out, n, "%.*Ff", places, v); l = strlen(out);
  if (strchr(out, '.')) { while (l && out[l - 1] == '0') out[--l] = 0; if (l && out[l - 1] == '.') out[--l] = 0; }
}

/* the ground under the cursor, or what is being looked at */
static void here(char *la, char *lo, size_t n)
{
  Pick p;
  if (mouse_x >= 0 && pick(mouse_x, mouse_y, win_w, win_h, &p) && p.dist < 1e8) { double res = p.dist * 1e-6 / 111000; int k = clampd(ceil(-log10(res)), 6, 16); snprintf(la, n, "%.*f", k, p.lat); snprintf(lo, n, "%.*f", k, p.lon); }
  else { mp_text(cam.at.lat, 16, la, n); mp_text(cam.at.lon, 16, lo, n); }
}

/* ------------------------------------------------------------------ saving, and undo, which is the same thing */
void word_write(FILE *f, const char *s)
{
  int q = !*s || strpbrk(s, " \t\";") || strstr(s, "//");
  if (!q) { fputs(s, f); return; }
  fputc('"', f); for (; *s; s++) { if (*s == '"') fputc('\\', f); fputc(*s, f); } fputc('"', f);
}
void ent_write(FILE *f, const Ent *e)
{
  int k; fprintf(f, "add %s ", defs[e->def].name); word_write(f, e->name);
  for (k = 0; k < e->nkv; k++) { fprintf(f, " %s=", e->kv[k].k); word_write(f, e->kv[k].v); }
  fputc('\n', f);
}
void world_text(char **out, size_t *n)
{
  FILE *f = open_memstream(out, n); int i;
  for (i = 0; i < ndefs; i++) if (!defs[i].std && defs[i].src) fputs(defs[i].src, f);
  for (i = 0; i < nents; i++) ent_write(f, &ents[i]);
  fclose(f);
}
#define NUNDO 64
static struct { char *t; Base *of; } undo_[NUNDO]; static int undo_n;         /* and which world it was */
static void remember(void)
{
  char *t; size_t n; if (depth || quiet) return;
  world_text(&t, &n);
  if (undo_n && !strcmp(undo_[undo_n - 1].t, t)) { free(t); return; }
  if (undo_n == NUNDO) { free(undo_[0].t); memmove(undo_, undo_ + 1, (NUNDO - 1) * sizeof *undo_); undo_n--; }
  undo_[undo_n].t = t; undo_[undo_n++].of = keep_which();
}
static void changed(void) { ents_version++; dirty = 1; if (!depth) { ents_work_out(); keep_later(); } }

static void run_text(const char *t)
{
  char *b = strdup(t), *s = b, *e; depth++;
  while (*s) { e = strchr(s, '\n'); if (e) *e = 0; cmd(s); if (!e) break; s = e + 1; }
  depth--; free(b);
  if (!depth) ents_work_out();
}

int cmd_file(const char *path)
{
  FILE *f; char p[1200], *b; long n;
  snprintf(p, sizeof p, "%s", path); if (!(f = fopen(p, "rb"))) { snprintf(p, sizeof p, "%s/%s", root, path); f = fopen(p, "rb"); }
  if (!f) return 0;
  fseek(f, 0, SEEK_END); n = ftell(f); rewind(f); b = malloc(n + 1); n = fread(b, 1, n, f); b[n] = 0; fclose(f);
  if (depth < 8) run_text(b);
  free(b);
  return 1;
}

/* ------------------------------------------------------------------ commands */
#define CMD(n) static void c_##n(int argc, char **argv)
#define NEED(n, usage) if (argc < (n)) { con_print("%s", usage); return; }
static int which(const char *s) { int i = !strcmp(s, ".") ? sel : ent_find(s); if (i < 0) con_print("there is no %s", !strcmp(s, ".") ? "selection" : s); return i; }

CMD(add)
{
  Ent *e; int i, k = 2, n; char la[80], lo[80]; const char *name = NULL;
  NEED(2, "add DEF [NAME] [key=value ...]    (defs lists what there is)")
  if (def_find(argv[1]) < 0) { keep_orphan(argc, argv); con_print("nothing is defined as %s (try: defs)", argv[1]); return; }
  if (argc > 2 && !strchr(argv[2], '=')) { name = argv[2]; k = 3; if (ent_find(name) >= 0) { con_print("there is already a %s", name); if (!keep_reading) return; name = NULL; } }      /* the world got one of that name since: ours stays, under another */
  for (n = k; n < argc; n++) { char *v = strchr(argv[n], '='); int ok = 1; if (v) { *v = 0; ok = keyed(NULL, argv[n], v + 1); *v = '='; } if (!ok) return; }
  remember(); i = ent_new(argv[1], name); e = &ents[i];
  for (n = k; n < argc; n++) { char *v = strchr(argv[n], '='); if (v) { *v = 0; keyed(e, argv[n], v + 1); *v = '='; } else con_print("not key=value: %s", argv[n]); }
  if (strcmp(argv[1], "link")) { int at = ent_get(e, "lat") || ent_get(e, "lon") || ent_get(e, "on"); here(la, lo, sizeof la); if (!ent_get(e, "lat")) ent_put(e, "lat", la); if (!ent_get(e, "lon")) ent_put(e, "lon", lo); if (!at && !depth) lay(e); }
  changed();
  if (!depth) { const char *on = ent_get(&ents[i], "on"); int tiny = view.w && defs[ents[i].def].npart && ents[i].r * view.fy < 4 * vlen(vadd(fix_sub(&ents[i].fix, &view.eye), ents[i].mid)); sel = i; con_print("added %s%s%s%s", ents[i].name, on ? " on " : "", on ? on : "", tiny ? ", too small to see from here (enter goes to it)" : ""); }
}
CMD(del) { int i; if (keep_reading && argc > 1 && ent_find(argv[1]) < 0) return; i = argc > 1 ? which(argv[1]) : which("."); if (i < 0) return; remember(); if (!depth) con_print("deleted %s", ents[i].name); ent_del(i); changed(); }
CMD(copy)
{
  int i, j, k; char la[80], lo[80]; i = which(argc > 1 ? argv[1] : "."); if (i < 0) return;
  if (argc > 2 && !strchr(argv[2], '=') && ent_find(argv[2]) >= 0) { con_print("there is already a %s", argv[2]); return; }
  remember(); j = ent_new(defs[ents[i].def].name, argc > 2 && !strchr(argv[2], '=') ? argv[2] : NULL);
  for (k = 0; k < ents[i].nkv; k++) ent_put(&ents[j], ents[i].kv[k].k, ents[i].kv[k].v);
  here(la, lo, sizeof la); ent_put(&ents[j], "lat", la); ent_put(&ents[j], "lon", lo); if (!depth) lay(&ents[j]);
  for (k = 2; k < argc; k++) { char *v = strchr(argv[k], '='); if (v) { *v = 0; keyed(&ents[j], argv[k], v + 1); *v = '='; } }
  sel = j; con_print("copied %s to %s", ents[i].name, ents[j].name); changed();
}
CMD(set)
{
  int i, k; double v;
  if (argc == 1) { for (i = 0; i < NVAR; i++) con_print("%-11s %-6g %s", vars[i].name, vars[i].v, vars[i].about); return; }
  for (i = 0; i < NVAR; i++) if (!strcmp(vars[i].name, argv[1])) {
    if (argc == 2) { con_print("%s is %g  (%g to %g)  %s", vars[i].name, vars[i].v, vars[i].lo, vars[i].hi, vars[i].about); return; }
    if (!number(argv[2], &v)) { con_print("%s wants a number", argv[1]); return; }
    vars[i].v = clampd(v, vars[i].lo, vars[i].hi); dirty = 1;
    if (i == V_GRID && vars[i].v == 2) { grid_lat = mpf_get_d(cam.at.lat); grid_lon = mpf_get_d(cam.at.lon); }
    return;
  }
  NEED(3, "set VARIABLE number   or   set NAME key [value]   (no value takes the key away)")
  if ((i = which(argv[1])) < 0) return;
  remember();
  for (k = 2; k < argc; k++) { char *e = strchr(argv[k], '='); if (e && k >= 2 && (k > 2 || argc == 3 || strchr(argv[3], '='))) { *e = 0; keyed(&ents[i], argv[k], e + 1); *e = '='; } else { char b[512] = ""; int m; for (m = k + 1; m < argc; m++) snprintf(b + strlen(b), sizeof b - strlen(b), "%s%s", m > k + 1 ? " " : "", argv[m]); keyed(&ents[i], argv[k], b); break; } }
  changed();
}
CMD(toggle)
{
  int i; NEED(2, "toggle VARIABLE")
  for (i = 0; i < NVAR; i++) if (!strcmp(vars[i].name, argv[1])) { double v = vars[i].v + 1; if (v > fmin(vars[i].hi, 3)) v = vars[i].lo; cmdf("set %s %g", vars[i].name, v); return; }
  con_print("no variable %s", argv[1]);
}
/* move NAME east north [up]: exact, because degrees are added to at full precision */
CMD(move)
{
  int i; double e, n, la; mpf_t t; char b[128]; NEED(4, "move NAME EAST NORTH [UP]     lengths: 3ft  -1/8in  20m")
  if ((i = which(argv[1])) < 0) return;
  e = len_d(argv[2], NAN); n = len_d(argv[3], NAN); if (isnan(e) || isnan(n)) { con_print("not a length"); return; }
  remember(); la = mpf_get_d(ents[i].geo.lat); mpf_init2(t, PREC);
  mpf_set_d(t, n / m_per_lat(la)); mpf_add(t, t, ents[i].geo.lat); mp_text(t, 24, b, sizeof b); ent_put(&ents[i], "lat", b);
  mpf_set_d(t, e / m_per_lon(la)); mpf_add(t, t, ents[i].geo.lon); mp_text(t, 24, b, sizeof b); ent_put(&ents[i], "lon", b); mpf_clear(t);
  if (argc > 4) { snprintf(b, sizeof b, "%.12gm", len_d(ent_get(&ents[i], "alt"), 0) + len_d(argv[4], 0)); ent_put(&ents[i], "alt", b); }
  changed();
}
CMD(put) { int i; double la, lo; char b[64]; NEED(3, "put NAME LAT,LON|OTHER      onto the ground there, or on top of OTHER") if ((i = which(argv[1])) < 0) return; if (!place(argv[2], &la, &lo, NULL)) { con_print("where is %s?", argv[2]); return; } remember();
  { char *c = strchr(argv[2], ','); int j = ent_find(argv[2]); if (!strcmp(argv[2], ".")) j = sel; ent_put(&ents[i], "up", NULL); ent_put(&ents[i], "on", j >= 0 && j != i && defs[ents[j].def].npart ? ents[j].name : NULL); if (c && j < 0) { *c = 0; keyed(&ents[i], "lat", argv[2]); keyed(&ents[i], "lon", c + 1); }     /* every digit as given */
    else if (j >= 0) { char m[80]; mp_text(ents[j].geo.lat, 24, m, sizeof m); ent_put(&ents[i], "lat", m); mp_text(ents[j].geo.lon, 24, m, sizeof m); ent_put(&ents[i], "lon", m); }
    else { snprintf(b, sizeof b, "%.16g", la); ent_put(&ents[i], "lat", b); snprintf(b, sizeof b, "%.16g", lo); ent_put(&ents[i], "lon", b); } }
  changed(); }
/* what shift and a drag send. more: this is the same drag going on, so one undo takes all of it back */
CMD(slide)
{
  int i, more = argc > 6 && !strcmp(argv[6], "more"); NEED(6, "slide NAME X0 Y0 X1 Y1      as far as the cursor went from one pixel to the other, onto whatever is under it") if ((i = which(argv[1])) < 0) return;
  if (ents[i].link) return;
  if (!more) remember();
  if (slide(i, atof(argv[2]), atof(argv[3]), atof(argv[4]), atof(argv[5]))) changed();
}
CMD(turn) { int i; char b[32]; NEED(3, "turn NAME DEGREES     clockwise") if ((i = which(argv[1])) < 0) return; remember(); snprintf(b, sizeof b, "%.10g", fmod(ents[i].yaw + atof(argv[2]) + 720, 360)); ent_put(&ents[i], "yaw", b); changed(); }
/* array NAME COUNT EAST NORTH: a row of copies */
CMD(array)
{
  int i, k, j, n; NEED(5, "array NAME COUNT EAST NORTH      a row of copies, each that far from the last, along NAME's own x and y") if ((i = which(argv[1])) < 0) return;
  n = atoi(argv[2]); if (n < 1 || n > 1000) { con_print("1 to 1000 copies"); return; }
  remember();
  { double x = len_d(argv[3], 0), y = len_d(argv[4], 0), la = mpf_get_d(ents[i].geo.lat), lo = mpf_get_d(ents[i].geo.lon), c = cos(ents[i].yaw * RAD), s = sin(ents[i].yaw * RAD); char b[64], nm[48];
    for (k = 1; k <= n; k++) {
      int m = 2; double E = (x * c + y * s) * k, Nn = (-x * s + y * c) * k; do snprintf(nm, sizeof nm, "%.38s_%d", ents[i].name, k + m++ - 1); while (ent_find(nm) >= 0);
      j = ent_new(defs[ents[i].def].name, nm); for (m = 0; m < ents[i].nkv; m++) if (strcmp(ents[i].kv[m].k, "label")) ent_put(&ents[j], ents[i].kv[m].k, ents[i].kv[m].v);
      snprintf(b, sizeof b, "%.16g", la + Nn / m_per_lat(la)); ent_put(&ents[j], "lat", b); snprintf(b, sizeof b, "%.16g", lo + E / m_per_lon(la)); ent_put(&ents[j], "lon", b);
    } }
  if (!depth) con_print("%d more like %s", n, ents[i].name);
  changed();
}
CMD(link)
{
  int i; NEED(3, "link A B [TEXT]      a line between two things or places, with how far it is") { double a, b; if (!place(argv[1], &a, &b, NULL) || !place(argv[2], &a, &b, NULL)) { con_print("link needs two places"); return; } }
  remember(); i = ent_new("link", NULL); ent_put(&ents[i], "a", argv[1]); ent_put(&ents[i], "b", argv[2]); if (argc > 3) ent_put(&ents[i], "label", argv[3]);
  sel = i; changed();
}
/* two of these make a measurement */
static char mark_at[96];
CMD(mark)
{
  char la[80], lo[80], b[200]; double a, o; (void)argc; (void)argv;
  if (argc > 1 && place(argv[1], &a, &o, NULL)) snprintf(b, sizeof b, "%s", argv[1]); else { here(la, lo, sizeof la); snprintf(b, sizeof b, "%s,%s", la, lo); }
  if (!*mark_at) { snprintf(mark_at, sizeof mark_at, "%.95s", b); con_print("marked %s, mark another to measure", b); dirty = 1; }
  else { char c[320]; snprintf(c, sizeof c, "link %s %s", mark_at, b); *mark_at = 0; { int was = sel; cmd(c); sel = was; } snprintf(c, sizeof c, "dist %s %s", ent_get(&ents[nents - 1], "a"), ent_get(&ents[nents - 1], "b")); cmd(c); }
}
CMD(dist)
{
  double a, b, c, d, h1, h2, brg, m; char t[96], u[96]; NEED(3, "dist A B     A and B are names or LAT,LON")
  if (!place(argv[1], &a, &b, &h1) || !place(argv[2], &c, &d, &h2)) { con_print("where?"); return; }
  m = geo_dist(a, b, c, d, &brg); len_text(m, t, sizeof t); len_text(vlen(vsub(ecef(a, b, h1), ecef(c, d, h2))), u, sizeof u);
  con_print("along the ground %s, bearing %.2f; straight through %s", t, brg, u);
}

static void look_at(int i)
{
  const Ent *e = &ents[i]; double r, a, b, c, d;
  if (depth) ent_work_out(&ents[i]);
  r = fmax(e->r, .001);
  if (e->link && e->a && e->b && place(e->a, &a, &b, NULL) && place(e->b, &c, &d, NULL)) { geo_setd(&cam.at, (a + c) / 2, (b + d) / 2, 0); cam.up = 0; cam.dist = fmax(geo_dist(a, b, c, d, NULL) * 1.4, .01); return; }
  geo_set(&cam.at, &e->geo); mpf_set_ui(cam.at.alt, 0);
  cam.up = defs[e->def].npart ? (mpf_get_d(e->geo.alt) - ground(mpf_get_d(e->geo.lat), mpf_get_d(e->geo.lon), .01)) + vdot(e->mid, enu_at(mpf_get_d(e->geo.lat), mpf_get_d(e->geo.lon)).u) : 0;
  cam.dist = defs[e->def].npart ? r * 3.4 : fmax(e->show * .25, 2000);
}
CMD(go)
{
  int i; double la, lo, v; char x[80], y[80]; NEED(2, "goto NAME|LAT,LON|LAT LON [DISTANCE [HEADING [TILT]]]")
  cam.walk = 0; i = !strcmp(argv[1], ".") ? sel : ent_find(argv[1]);
  if (i >= 0) { look_at(i); argc--; argv++; sel = defs[ents[i].def].npart || ents[i].link ? i : -1; }
  else if (argc > 2 && !strchr(argv[1], ',') && degrees(argv[1], x, sizeof x) && degrees(argv[2], y, sizeof y)) { mpf_set_str(cam.at.lat, x, 10); mpf_set_str(cam.at.lon, y, 10); cam.up = 0; argc -= 2; argv += 2; }
  else if (place(argv[1], &la, &lo, NULL)) { geo_setd(&cam.at, la, lo, 0); cam.up = 0; argc--; argv++; }
  else { con_print("where is %s?", argv[1]); return; }
  if (argc > 1 && (v = len_d(argv[1], 0)) > 0) cam.dist = v;
  if (argc > 2) cam.az = atof(argv[2]);
  if (argc > 3) cam.tilt = clampd(atof(argv[3]), 0, 89.9);
  dirty = 1;
}
CMD(look) { NEED(2, "look HEADING [TILT [DISTANCE]]      tilt 0 is straight down, 90 level") cam.az = fmod(atof(argv[1]) + 720, 360); if (argc > 2) cam.tilt = clampd(atof(argv[2]), 0, cam.walk ? 179 : 89.9); if (argc > 3) cam.dist = len_d(argv[3], cam.dist); dirty = 1; }

static void shift(double e, double n)                                        /* metres, at full precision */
{
  mpf_t t; double la = mpf_get_d(cam.at.lat), lo; mpf_init2(t, PREC);
  mpf_set_d(t, n / m_per_lat(la)); mpf_add(cam.at.lat, cam.at.lat, t); mpf_set_d(t, e / fmax(m_per_lon(la), 1)); mpf_add(cam.at.lon, cam.at.lon, t); mpf_clear(t);
  la = mpf_get_d(cam.at.lat); if (la > 89.9) mpf_set_d(cam.at.lat, 89.9); if (la < -89.9) mpf_set_d(cam.at.lat, -89.9);
  lo = mpf_get_d(cam.at.lon); if (lo > 180) mpf_sub_ui(cam.at.lon, cam.at.lon, 360); if (lo < -180) mpf_add_ui(cam.at.lon, cam.at.lon, 360);
  dirty = 1;
}
CMD(pan)
{
  double r, f, k, a = cam.az * RAD; NEED(3, "pan RIGHT FORWARD      pixels, or lengths like 20m")
  if (number(argv[1], &r) && number(argv[2], &f)) { k = (cam.walk ? 3 : fmin(cam.dist, 2e7)) / view.fy * (view.h > 0 ? (double)view.h / win_h : 1); r *= k; f *= k / fmax(cos(cam.tilt * RAD), .25); }
  else { r = len_d(argv[1], 0); f = len_d(argv[2], 0); }
  shift(r * cos(a) + f * sin(a), -r * sin(a) + f * cos(a));
}
CMD(orbit) { NEED(3, "orbit HEADING TILT      degrees to turn by") cam.az = fmod(cam.az + atof(argv[1]) + 720, 360); cam.tilt = clampd(cam.tilt + atof(argv[2]), 0, cam.walk ? 179 : 89.9); dirty = 1; }
CMD(zoom)
{
  double f, d; Pick p; NEED(2, "zoom FACTOR [X Y]      above 1 goes nearer, keeping the pixel X Y still") f = atof(argv[1]); if (!(f > 0)) return;
  if (cam.walk) { cmdf("set fov %g", VAR(V_FOV) / f); return; }
  d = clampd(cam.dist / f, 1e-4, 6e7); f = cam.dist / d;
  if (argc > 3 && pick(atof(argv[2]), atof(argv[3]), win_w, win_h, &p) && p.dist < 3e7) {
    double la = mpf_get_d(cam.at.lat), lo = mpf_get_d(cam.at.lon), dl = p.lon - lo, up = p.alt - ground(p.lat, p.lon, .01); if (dl > 180) dl -= 360; if (dl < -180) dl += 360;
    if (fabs(dl) < 60) shift(dl * (1 - 1 / f) * m_per_lon(la), (p.lat - la) * (1 - 1 / f) * m_per_lat(la));
    cam.up += ((p.kind > 1 ? fmax(up, 0) : 0) - cam.up) * (1 - 1 / f);
  }
  cam.dist = d; dirty = 1;
}
CMD(walk)
{
  (void)argv; cam.walk = argc > 1 ? atoi(argv[1]) : !cam.walk; dirty = 1;
  if (cam.walk) { cam.up = 1.7; if (cam.tilt < 60) cam.tilt = 88; con_print("on foot, eyes 1.7 m up: wasd walks, drag looks, f gets back in the air"); }
  else { cam.up = 0; cam.dist = 40; cam.tilt = 60; vars[V_FOV].v = 50; }
}
CMD(select) { int i; if (argc < 2) { sel = -1; dirty = 1; return; } if (!strcmp(argv[1], "next") || !strcmp(argv[1], "prev")) { if (nents) sel = ((sel < 0 ? (*argv[1] == 'n' ? -1 : 0) : sel) + (*argv[1] == 'n' ? 1 : nents - 1)) % nents; } else if ((i = which(argv[1])) >= 0) sel = i; dirty = 1; }
CMD(click)
{
  Pick p; char a[96]; double x = argc > 2 ? atof(argv[1]) : mouse_x, y = argc > 2 ? atof(argv[2]) : mouse_y; dirty = 1;
  if (!pick(x, y, win_w, win_h, &p)) { sel = -1; return; }
  sel = p.kind == 2 ? p.i : -1; if (sel >= 0) { cmdf("info %s", ents[sel].name); return; }
  len_text(p.alt, a, sizeof a);
  if (p.kind == 3) { char h[96]; len_text(blocks[p.i].h, h, sizeof h); con_print("%s, %s tall, at %.7f,%.7f", blocks[p.i].name ? blocks[p.i].name : "a building", h, blocks[p.i].lat, blocks[p.i].lon); }
  else con_print("%.8f,%.8f  %s above the sea", p.lat, p.lon, a);
}
CMD(info)
{
  int i = which(argc > 1 ? argv[1] : "."), k; const Def *d; char a[80], b[80], c[80]; if (i < 0) return;
  d = &defs[ents[i].def]; con_print("%s: %s  %s", ents[i].name, d->name, d->about);
  len_short((d->hi[0] - d->lo[0]) * ents[i].sc[0], a, sizeof a, 1); len_short((d->hi[1] - d->lo[1]) * ents[i].sc[1], b, sizeof b, 1); len_short((d->hi[2] - d->lo[2]) * ents[i].sc[2], c, sizeof c, 1);
  if (d->npart) { int turned = (d->hi[1] - d->lo[1]) * ents[i].sc[1] > (d->hi[0] - d->lo[0]) * ents[i].sc[0]; con_print("  %s long, %s wide, %s high", turned ? b : a, turned ? a : b, c); }
  for (k = 0; k < ents[i].nkv; k++) con_print("  %s = %s", ents[i].kv[k].k, ents[i].kv[k].v);
}
CMD(list) { int i, n = 0; for (i = 0; i < nents; i++) if (argc < 2 || strstr(ents[i].name, argv[1]) || strstr(defs[ents[i].def].name, argv[1])) { con_print("%-24s %-16s %.6f,%.6f", ents[i].name, defs[ents[i].def].name, mpf_get_d(ents[i].geo.lat), mpf_get_d(ents[i].geo.lon)); n++; } con_print("%d", n); }
CMD(defs) { int i; for (i = 0; i < ndefs; i++) if (argc < 2 || strstr(defs[i].name, argv[1]) || strstr(defs[i].about, argv[1])) con_print("%-16s %s", defs[i].name, defs[i].about); }
CMD(def)
{
  char b[2048]; int i; NEED(2, "def NAME \"what it is\" [level]     then shapes, then }")
  if ((i = def_find(argv[1])) >= 0) for (int k = 0; k < nents && !depth; k++) if (ents[k].def == i) { con_print("changing what a %s is changes every copy of it", argv[1]); break; }
  making = def_begin(argv[1], argc > 2 && strcmp(argv[2], "{") ? argv[2] : ""); making->std = reading_std;
  for (i = 2; i < argc; i++) if (!strcmp(argv[i], "level")) making->level = 1;
  snprintf(b, sizeof b, "def %s \"%s\"%s\n", argv[1], making->about, making->level ? " level" : ""); free(making_src); making_src = strdup(b);
}
static void def_line(int argc, char **argv, const char *line)
{
  char err[200]; Part *p; size_t n = strlen(making_src);
  if (!strcmp(argv[0], "{")) return;
  making_src = realloc(making_src, n + strlen(line) + 2); sprintf(making_src + n, "%s\n", line);
  if (!strcmp(argv[0], "}")) { making->src = making_src; making_src = NULL; def_end(making); if (!depth) con_print("%s: %d shapes", making->name, making->npart); making = NULL; changed(); return; }
  if ((p = part_parse(argc, argv, err, sizeof err))) def_add(making, p); else con_print("%s: %s", making->name, err);
}
/* hours eastern time is behind UTC: 4 from the second Sunday of March to the first of November, else 5 */
int eastern(double t)
{
  time_t w = (time_t)t - 5 * 3600; struct tm m; int y, a, b, n; gmtime_r(&w, &m); y = m.tm_yday;
  n = (m.tm_wday - y % 7 + 7) % 7;                                           /* what day the year began on */
  a = 59 + (!(m.tm_year % 4) && (m.tm_year % 100 || m.tm_year % 400 == 100)); b = a + 245; a += (7 - (n + a) % 7) % 7 + 7; b += (7 - (n + b) % 7) % 7;
  return (y > a || (y == a && m.tm_hour >= 2)) && (y < b || (y == b && m.tm_hour < 1)) ? 4 : 5;
}

CMD(sun)
{
  struct tm tm; char t[32] = "", d[32] = ""; int y, m, dd, H = -1, M = 0; double a, b; const char *p = NULL; int i;
  if (argc < 2) { con_print("sun azimuth %.2f elevation %.2f", view.sunaz, view.sunel); con_print("sun now | HH:MM[Z] | YYYY-MM-DD [HH:MM] | +2h | -15m | AZIMUTH ELEVATION | rate N      times are eastern, Z for UTC"); return; }
  dirty = 1;
  if (!strcmp(argv[1], "now")) { world_time = time(NULL); sun_fixed = 0; time_scale = 1; return; }
  if (!strcmp(argv[1], "rate") && argc > 2) { time_scale = atof(argv[2]); sun_fixed = 0; return; }
  if ((*argv[1] == '+' || *argv[1] == '-') && strchr("hmd", argv[1][strlen(argv[1]) - 1])) { char u = argv[1][strlen(argv[1]) - 1]; world_time += atof(argv[1]) * (u == 'h' ? 3600 : u == 'm' ? 60 : 86400); sun_fixed = 0; return; }
  if (argc == 3 && number(argv[1], &a) && number(argv[2], &b)) { sun_az = a; sun_el = clampd(b, -90, 90); sun_fixed = 1; return; }
  { time_t w = (time_t)world_time - eastern(world_time) * 3600; gmtime_r(&w, &tm); y = tm.tm_year + 1900; m = tm.tm_mon + 1; dd = tm.tm_mday; }
  for (i = 1; i < argc; i++) if (strchr(argv[i], ':')) { snprintf(t, sizeof t, "%s", argv[i]); p = t; } else snprintf(d, sizeof d, "%s", argv[i]);
  if (*d && sscanf(d, "%d-%d-%d", &y, &m, &dd) != 3) { con_print("not a date: %s", d); return; }
  if (p && sscanf(p, "%d:%d", &H, &M) != 2) { con_print("not a time: %s", p); return; }
  memset(&tm, 0, sizeof tm); tm.tm_year = y - 1900; tm.tm_mon = m - 1; tm.tm_mday = dd; tm.tm_hour = H < 0 ? 12 : H; tm.tm_min = M;
  world_time = timegm(&tm); if (!(p && strpbrk(p, "Zz"))) world_time += eastern(world_time + 5 * 3600) * 3600; sun_fixed = 0;
}
CMD(earth)
{
  (void)argc; (void)argv; char a[96];
  len_text(2 * PI * WGS_A, a, sizeof a); con_print("round the equator   %s", a); len_text(meridian_len(), a, sizeof a); con_print("round the poles     %s", a);
  con_print("equatorial radius %.3f m, polar radius %.3f m, flattening 1/298.257223563 (WGS 84)", WGS_A, WGS_B); con_print("one degree here is %.2f m north and %.2f m east", m_per_lat(mpf_get_d(cam.at.lat)), m_per_lon(mpf_get_d(cam.at.lat)));
}
CMD(save)
{
  char *t, *old = NULL, p[1200]; size_t n, k = 0; FILE *f; const char *to = argc > 1 ? argv[1] : world_file;
  snprintf(p, sizeof p, "%s%s%s", *to == '/' ? "" : root, *to == '/' ? "" : "/", to); (void)old; (void)k;
  world_text(&t, &n); if (!(f = fopen(p, "wb"))) { con_print("cannot write %s", p); free(t); return; }
  fprintf(f, "// a pathwire world: the commands that make it. Load it with: ./pathwire %s\nclear\n", to); fwrite(t, 1, n, f);
  { char la[80], lo[80]; mp_text(cam.at.lat, 16, la, sizeof la); mp_text(cam.at.lon, 16, lo, sizeof lo); fprintf(f, "goto %s %s %.6gm %.4g %.4g\n", la, lo, cam.dist, cam.az, cam.tilt); }
  k = ferror(f); if (fclose(f) || k) con_print("could not finish writing %s", p); else { con_print("saved %d things to %s", nents, p); keep_saved(p); }
  free(t);
}
CMD(standard) { (void)argc; (void)argv; reading_std = 1; if (!cmd_file("world/standard.cfg")) con_print("world/standard.cfg is missing"); reading_std = 0; }
CMD(load)
{
  NEED(2, "load FILE") if (!strcmp(argv[1], "world/standard.cfg")) { c_standard(argc, argv); return; }
  if (!depth) { keep_now(0); if (nents) remember(); wiped = 0; }
  if (!cmd_file(argv[1])) { con_print("cannot read %s", argv[1]); return; }
  snprintf(world_file, sizeof world_file, "%s", !strcmp(argv[1], "world/virginia.cfg") ? "world/mine.cfg" : argv[1]); dirty = 1;
  if (!depth) { if (wiped) keep_open(argv[1]); else changed(); }             /* a file that does not begin with clear is more things for this world */
}
CMD(keep) { int n = keep_now(1); (void)argc; (void)argv; if (n >= 0) con_print("kept: %d thing%s placed in %s", n, n == 1 ? "" : "s", keep_name()); }
CMD(revert)
{
  char b[600]; (void)argc; (void)argv; if (!keep_name()) { con_print("this world has no file to go back to"); return; }
  snprintf(b, sizeof b, "load \"%s\"", keep_name()); keep_now(0); keep_aside(); cmd(b);
}
CMD(clear) { (void)argc; (void)argv; wiped = 1; if (!depth) keep_clear(); if (nents) remember(); ents_clear(); changed(); }
CMD(undo) { char *t; (void)argc; (void)argv; if (!undo_n) { con_print("nothing to undo"); return; } t = undo_[--undo_n].t; keep_use(undo_[undo_n].of); quiet++; ents_clear(); run_text(t); quiet--; free(t); ents_work_out(); dirty = 1; con_print("undone"); }
CMD(shot);
CMD(echo) { char b[1000] = ""; int i; for (i = 1; i < argc; i++) snprintf(b + strlen(b), sizeof b - strlen(b), "%s%s", i > 1 ? " " : "", argv[i]); con_print("%s", b); }
CMD(time) { uint32_t *px = malloc((size_t)win_w * win_h * 4); int i, n = argc > 1 ? clampd(atoi(argv[1]), 1, 1000) : 10; double t = 0; for (i = 0; i < n; i++) { render(px, win_w, win_h, win_w, 1); t += render_ms; } free(px); con_print("%.1f ms a frame at %dx%d: %d triangles, %d patches of ground", t / n, win_w, win_h, render_tris, render_patches); dirty = 1; }
CMD(quit) { (void)argc; (void)argv; quit = 1; }

/* ---- keys ---- */
typedef struct { char key[16]; char *line; int down; } Bind;
static Bind binds[160]; static int nbind;
static Bind *bind_of(const char *k) { int i; for (i = 0; i < nbind; i++) if (!strcmp(binds[i].key, k)) return &binds[i]; return NULL; }
CMD(bind)
{
  Bind *b; char line[512] = ""; int i;
  if (argc == 1) { for (i = 0; i < nbind; i++) con_print("%-10s %s", binds[i].key, binds[i].line); return; }
  b = bind_of(argv[1]); if (argc == 2) { con_print("%s", b ? b->line : "nothing"); return; }
  for (i = 2; i < argc; i++) snprintf(line + strlen(line), sizeof line - strlen(line), "%s%s", i > 2 ? " " : "", argv[i]);
  if (!b) { if (nbind == 160) return; b = &binds[nbind++]; memset(b, 0, sizeof *b); snprintf(b->key, sizeof b->key, "%s", argv[1]); }
  free(b->line); b->line = strdup(line);
}
CMD(exec) { NEED(2, "exec FILE     do the commands in it, on top of what is here") if (!depth) remember(); if (!cmd_file(argv[1])) con_print("cannot read %s", argv[1]); dirty = 1; }
/* +forward while the key is down, -forward when it is let go, as in quake */
static const char *const HELD[] = { "forward", "back", "left", "right", "turnleft", "turnright", "tiltup", "tiltdown", "in", "out", "rise", "sink" };
static double held[12];
CMD(help);
static const struct { const char *n; void (*f)(int, char **); const char *about; } CMDS[] = {
  { "add", c_add, "DEF [NAME] [key=value ...]   put one where the cursor is, or at lat= lon=" }, { "del", c_del, "[NAME]" }, { "copy", c_copy, "[NAME [NEW] [key=value ...]]   another like it, at the cursor" },
  { "set", c_set, "NAME key value   or   VARIABLE number   or nothing, to list the variables" }, { "move", c_move, "NAME EAST NORTH [UP]" }, { "put", c_put, "NAME LAT,LON | OTHER   there, or on top of OTHER" }, { "slide", c_slide, "NAME X0 Y0 X1 Y1   what shift and a drag do" }, { "turn", c_turn, "NAME DEGREES" },
  { "array", c_array, "NAME COUNT X Y   a row of copies" }, { "link", c_link, "A B [TEXT]   join two things and say how far" }, { "mark", c_mark, "twice: measure between two places" }, { "dist", c_dist, "A B" },
  { "def", c_def, "NAME \"about\" [level] ; shapes (box taper cyl ball prism loft board) ; }   a new kind of thing" }, { "defs", c_defs, "[PART OF NAME]" }, { "list", c_list, "[PART OF NAME]" }, { "info", c_info, "[NAME]" },
  { "exec", c_exec, "FILE   do the commands in it" },
  { "select", c_select, "[NAME | next | prev]" }, { "click", c_click, "[X Y]   select what is there" }, { "goto", c_go, "NAME | LAT LON [DISTANCE [HEADING [TILT]]]" }, { "look", c_look, "HEADING [TILT [DISTANCE]]" },
  { "pan", c_pan, "RIGHT FORWARD" }, { "orbit", c_orbit, "HEADING TILT   turn by" }, { "zoom", c_zoom, "FACTOR [X Y]" }, { "walk", c_walk, "[0|1]   stand on the ground" },
  { "sun", c_sun, "now | HH:MM | DATE | +1h | AZIMUTH ELEVATION | rate N" }, { "toggle", c_toggle, "VARIABLE" }, { "bind", c_bind, "KEY COMMAND" }, { "earth", c_earth, "how big it is" },
  { "save", c_save, "[FILE]   the whole world in one file" }, { "load", c_load, "FILE" }, { "keep", c_keep, "write down what was placed; the window does it by itself" }, { "revert", c_revert, "the world as it came, without what was placed" }, { "standard", c_standard, "read world/standard.cfg again" }, { "clear", c_clear, "take everything away" }, { "undo", c_undo, "" }, { "shot", c_shot, "[FILE.png]" },
  { "time", c_time, "[FRAMES]   how long a frame takes" }, { "echo", c_echo, "" }, { "help", c_help, "[COMMAND]" }, { "quit", c_quit, "" },
};
#define NCMD (int)(sizeof CMDS / sizeof *CMDS)
CMD(help) { int i; for (i = 0; i < NCMD; i++) if (argc < 2 || strstr(CMDS[i].n, argv[1])) con_print("%-9s %s", CMDS[i].n, CMDS[i].about); if (argc < 2) con_print("lengths: 12in 1/8in 3-5/8in 5ft8in 9' 20m 85.6mm    . means what is selected    set lists the variables, bind the keys"); }

#include "font.h"
static int shots;
CMD(shot)
{
  char p[600]; uint32_t *px; int w = win_w, h = win_h, i, was = VAR(V_AA); time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
  if (argc > 1) snprintf(p, sizeof p, "%s", argv[1]); else { char s[64]; strftime(s, sizeof s, "pathwire-%Y%m%d-%H%M%S", &tm); if (shots++) snprintf(p, sizeof p, "%s-%d.png", s, shots); else snprintf(p, sizeof p, "%s.png", s); }
  if (argc > 2 && sscanf(argv[2], "%dx%d", &w, &h) != 2) { w = win_w; h = win_h; }
  w = clampd(w, 64, 8192); h = clampd(h, 64, 8192); px = malloc((size_t)w * h * 4); { int ow = win_w, oh = win_h, n = 0; win_w = w; win_h = h;
    for (i = 0; i < was; i++) n = render(px, w, h, w, !i);
    shooting = 1; if (VAR(V_HUD)) hud_draw(px, w, h, n); shooting = 0;
    if (con_open) con_draw(px, w, h);
    if (png_write(p, px, w, h)) con_print("wrote %s", p); else con_print("cannot write %s", p);
    win_w = ow; win_h = oh; }
  free(px); dirty = 1;
}

void cmdf(const char *fmt, ...) { char b[1024]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a); cmd(b); }

void cmd(const char *line)
{
  char *b = strdup(line), *argv[MAXARG + 1]; int argc, i;
  { char *s = b; int q = 0; for (; *s; s++) { if (*s == '\\' && s[1] == '"') { s++; continue; } if (*s == '"') q = !q; if ((*s == ';' && !q) || *s == '\n') { *s = 0; cmd(b); cmd(line + (s - b) + 1); free(b); return; } } }
  argc = split(b, argv); if (!argc) { free(b); return; }
  if (making && strcmp(argv[0], "def")) { def_line(argc, argv, line); free(b); return; }
  if (*argv[0] == '+' || *argv[0] == '-') { for (i = 0; i < 12; i++) if (!strcmp(argv[0] + 1, HELD[i])) { held[i] = *argv[0] == '+'; free(b); return; } }
  for (i = 0; i < NCMD; i++) if (!strcmp(CMDS[i].n, argv[0])) { CMDS[i].f(argc, argv); free(b); return; }
  for (i = 0; i < NVAR; i++) if (!strcmp(vars[i].name, argv[0])) { if (argc > 1) cmdf("set %s %s", argv[0], argv[1]); else cmdf("set %s", argv[0]); free(b); return; }
  con_print("no command %s (try: help)", argv[0]); free(b);
}

void cmd_key(const char *key, int down)
{
  Bind *b = bind_of(key);
  if (!b) return;
  b->down = down;
  if (*b->line == '+') { if (down) cmd(b->line); else { char t[64]; snprintf(t, sizeof t, "-%s", b->line + 1); cmd(t); } }
  else if (down) cmd(b->line);
}

void cmd_frame(double dt)
{
  double k = dt * VAR(V_SPEED), x = held[3] - held[2], y = held[0] - held[1], s = win_h * .9 * k;
  keep_tick();
  if (cam.walk) { double v = 1.4 * k * 3; if (x || y) { double a = cam.az * RAD; shift((x * cos(a) + y * sin(a)) * v, (-x * sin(a) + y * cos(a)) * v); } if (held[10] || held[11]) { cam.up = clampd(cam.up * exp((held[10] - held[11]) * k * 1.5), .05, 5000); dirty = 1; } }
  else if (x || y) { double c = fmax(cos(cam.tilt * RAD), .25); cmdf("pan %.4f %.4f", x * s, y * s * c); }
  if (held[5] - held[4] || held[6] - held[7]) cmdf("orbit %.4f %.4f", (held[5] - held[4]) * 70 * k, (held[6] - held[7]) * 50 * k);
  if (held[8] - held[9]) cmdf("zoom %.6f", exp((held[8] - held[9]) * 1.8 * k));
  if (time_scale && !sun_fixed) { static double seen; world_time += dt * time_scale; if (fabs(world_time - seen) > 20) { seen = world_time; dirty = 1; } }
}

int cmd_complete(const char *s, char *out, size_t n)
{
  const char *w = strrchr(s, ' '); int i, hits = 0; size_t l, common = 0; char best[64] = ""; w = w ? w + 1 : s; l = strlen(w);
#define TRY(name) do { const char *c_ = (name); if (!strncmp(c_, w, l)) { if (!hits++) { snprintf(best, sizeof best, "%s", c_); common = strlen(best); } else { size_t j = 0; while (j < common && best[j] == c_[j]) j++; common = j; } if (hits < 40) con_print("  %s", c_); } } while (0)
  if (w == s) { for (i = 0; i < NCMD; i++) TRY(CMDS[i].n); for (i = 0; i < NVAR; i++) TRY(vars[i].name); }
  else { for (i = 0; i < nents; i++) TRY(ents[i].name); if (!strncmp(s, "add", 3) || !strncmp(s, "def", 3)) for (i = 0; i < ndefs; i++) TRY(defs[i].name); for (i = 0; i < NVAR; i++) TRY(vars[i].name); }
  if (!hits) return 0;
  best[common] = 0; { char t[600]; snprintf(t, sizeof t, "%.*s%s%s", (int)(w - s), s, best, hits == 1 ? " " : ""); snprintf(out, n, "%s", t); }
  return hits;
}

void cmd_start(void)
{
  static const char *const K[] = { "w +forward", "s +back", "a +left", "d +right", "up +forward", "down +back", "left +left", "right +right", "q +turnleft", "e +turnright", "r +tiltup", "v +tiltdown",
    "= +in", "- +out", "space +rise", "c +sink", "g toggle grid", "l toggle labels", "b toggle buildings", "h toggle hud", "n sun now", ", sun -15m", ". sun +15m", "m mark", "f walk", "z undo", "p shot", "x del", "y copy", "o add letter yaw=view", "k add cardstock yaw=view",
    "[ turn . -5", "] turn . 5", "tab select next", "enter goto .", "home goto shipyard 9km 20 55", "f1 help", "delete del", "mouse1 click", "1 goto yard 24m 12 70", "2 goto shipyard 2km 20 65", "3 goto williamsburg 12km 0 40", "4 goto washington 4km 80 65", "5 goto virginia 700km 0 20", "0 goto 37.5 -77 20000km 0 0", "escape select" };
  size_t i; const char *r = getenv("PATHWIRE");
  if (r) snprintf(root, sizeof root, "%s", r);
  geo_init(&cam.at); geo_setd(&cam.at, 37.27, -76.7, 0); cam.dist = 20000; cam.tilt = 45; cam.fov = 50; view.fy = 700;
  { time_t t = time(NULL); int z = eastern(t) * 3600; world_time = floor((t - z) / 86400.) * 86400 + z + 10.5 * 3600; }        /* today at half past ten, eastern */
  for (i = 0; i < sizeof K / sizeof *K; i++) cmdf("bind %s", K[i]);
  def_begin("place", "a name on the map, nothing to see")->std = 1; def_begin("link", "a line between a= and b=")->std = 1;
}
