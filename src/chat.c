/* chat.c - talking: what is typed in the box at the bottom of the picture (t opens it), or after say in the console.
 *
 * Whatever is said is written on a sheet of white letter cardstock with the date and time under it, which hangs in the air
 * in front of whoever said it, and goes into the run (runs.c) as a line of its own:
 *
 *   41.203 said command "goto jamestown" "2026-12-31 17:12:05 EST" said_3
 *   58.120 said claude "make the pier longer" "2026-12-31 17:12:22 EST" said_4
 *
 * If it is a command it is done. If not it is for Claude, who reads the runs once they are on GitHub: tools/messages.sh.
 * People begin sentences with words that are commands too, "clear the trees" or "move it over there", so what counts as a
 * command is one whose words are what that command takes. All of the line has to be, or none of it is done.
 */
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "pw.h"

/* What each command takes. ? after a letter: or not; *: any number of them; |: or else
   D a kind of thing   E a thing   P a thing or LAT,LON   N a name   K key=value   V a variable   H something to get help on
   L a length   # a number   G a number, or degrees like 38d53mN   C part of a date or a time   R a run   B on or off   S next or prev
   F a file that is there   O a file to write   T anything
   One word alone is always the command it is called after, and a command that is not in here takes anything */
static const struct { const char *name, *takes; } FORM[] = {
  { "add", "DN?K*" }, { "del", "E" }, { "copy", "EN?K*" }, { "set", "V#?|EKK*|ENT*" }, { "move", "ELLL?" }, { "put", "EP" }, { "slide", "E####" }, { "turn", "E#" }, { "array", "E#LL" }, { "link", "PPT?" }, { "mark", "P" }, { "dist", "PP" },
  { "defs", "N" }, { "list", "N" }, { "info", "E" }, { "exec", "F" }, { "select", "E|S" }, { "click", "##" }, { "goto", "PL?#?#?|GGL?#?#?" }, { "look", "##?L?" }, { "pan", "LL" }, { "orbit", "##" }, { "zoom", "#|###" }, { "walk", "#" }, { "fly", "#" }, { "tryout", "OT*" },
  { "stick", "#*" }, { "devices", "" }, { "listen", "O#?" }, { "sun", "CC?|##" }, { "toggle", "V" }, { "bind", "NT*" }, { "earth", "" }, { "save", "O" }, { "load", "F" }, { "keep", "" }, { "revert", "" }, { "standard", "" }, { "clear", "" }, { "undo", "" }, { "shot", "OT?" },
  { "runs", "" }, { "play", "R#?" }, { "playdemo", "R#?" }, { "stop", "" }, { "rewind", "R" }, { "savepoint", "T*" }, { "origin", "B" }, { "eye", "GGTT##" }, { "wait", "#" }, { "time", "#" }, { "help", "H" }, { "quit", "" }, { "chat", "" },
};

static int nth;                                                              /* how many commands came before this one on the line */
static int number(const char *s) { char *e; strtod(s, &e); return e > s && !*e; }
static int is(char c, const char *w)
{
  char b[128]; int ok; switch (c) {
  case 'D': return nth || def_find(w) >= 0;
  case 'P': if (cmd_place(w)) return 1; /* fall through */
  case 'E': return !strcmp(w, ".") ? sel >= 0 : ent_find(w) >= 0 || (nth && !number(w) && !strchr(w, ','));      /* a command before it may be what makes it */
  case 'N': return !strchr(w, '=');
  case 'K': return strchr(w, '=') > w;
  case 'V': return cmd_known(w) == 2;
  case 'H': return cmd_known(w) == 1;
  case 'L': return !isnan(len_d(w, NAN));
  case '#': return number(w + (*w == 'x'));
  case 'G': snprintf(b, sizeof b, "0,%s", w); return !strchr(w, ',') && cmd_place(b);
  case 'C': return !strcmp(w, "now") || !strcmp(w, "rate") || (strpbrk(w, ":-+") && isdigit((unsigned char)w[strspn(w, "+-")])) || number(w);
  case 'R': if (number(w)) return 1; con_mute++; ok = runs_find(w, 1) >= 0; con_mute--; return ok;
  case 'B': return !strcmp(w, "on") || !strcmp(w, "off") || !strcmp(w, "0") || !strcmp(w, "1");
  case 'S': return !strcmp(w, "next") || !strcmp(w, "prev");
  case 'F': { char p[1200]; return cmd_find(w, p, sizeof p) != NULL; }
  case 'O': return strpbrk(w, "./") != NULL;
  }
  return c == 'T';
}
static int takes(const char *f, int n, char **a)
{
  char q = *f && *f != '|' ? f[1] : 0; if (!*f || *f == '|') return !n;
  if (q == '?' || q == '*') return (n && is(*f, *a) && takes(q == '*' ? f : f + 2, n - 1, a + 1)) || takes(f + 2, n, a);
  return n && is(*f, *a) && takes(f + 1, n - 1, a + 1);
}

int chat_fits(const char *text)
{
  char *b = strdup(text), *s = b, *e, *argv[421]; int ok = 1, any = 0, argc, end, def = 0; size_t i;
  for (nth = 0; ok; s = e + 1) {
    e = cmd_end(s); end = !*e; *e = 0; argc = cmd_split(s, argv);
    if (argc && def) def = strcmp(argv[0], "}") != 0;                         /* the shapes of a new kind of thing: def says what is wrong with them */
    else if (argc) {
      int k = cmd_known(argv[0]); any = 1;
      if (!strcmp(argv[0], "def")) { def = argc > 1; ok = def; }
      else if (k == 1) { for (i = 0; i < sizeof FORM / sizeof *FORM && strcmp(FORM[i].name, argv[0]); i++) ; if (argc > 1 && i < sizeof FORM / sizeof *FORM) { const char *f = FORM[i].takes; for (ok = 0; f && !ok; f = strchr(f, '|') ? strchr(f, '|') + 1 : NULL) ok = takes(f, argc - 1, argv + 1); } }
      else ok = k == 2 ? argc == 1 || (argc == 2 && number(argv[1])) : k == 3 && argc == 1;
      nth++;
    }
    if (end) break;
  }
  free(b);
  return ok && any && !def;
}

/* ------------------------------------------------------------------ the sheet it is written on */
static int fold(const char *s, int cols, char *out)                          /* into lines no longer than that, with | between; how many. A word that is longer is cut */
{
  int rows = 1, l = strlen(s), i = 0;
  while (l - i > cols) { int e = i + cols, w; while (e > i && s[e] != ' ') e--; w = e > i ? e - i : cols; if (out) { memcpy(out, s + i, w); out += w; *out++ = '|'; } i += w + (e > i); rows++; }
  if (out) strcpy(out, s + i);
  return rows;
}
static void write_out(const char *said, const char *when, char *out)          /* in the biggest letters it all fits in */
{
  int c, l = strlen(when), best = l; double size = 0;
  for (c = l; c <= 79; c++) { double z = fmin(11 * .84 / (fold(said, c, NULL) + 2), 8.5 * .94 / (c + 2) * 12 / 8); if (z > size + 1e-9) { size = z; best = c; } }      /* as text_on() in render.c does */
  fold(said, best, out); sprintf(out + strlen(out), "||%*s%s%*s", (best + 2 - l) / 2, "", when, (best + 3 - l) / 2, "");      /* the date is as wide as it all may be, with a space on each side: a margin */
}

/* where the next one hangs: at the right, a quarter of the picture high, or under that if one hangs there. If both places are
   taken it goes in front of the older of the two, like a sheet on a pad, so the last two things said can be read */
#define HIGH (11 * .0254)
#define WIDE (8.5 * .0254)
static int taken(double r, double u, double *z)                               /* the newest of those that one there would cover, or that would cover it, -1 for none; and z in front of them all */
{
  int i, hit = -1; double d = *z; for (i = 0; i < nents; i++) if (ent_get(&ents[i], "said")) {
    V3 q = fix_sub(&ents[i].fix, &view.eye); double f = vdot(q, view.f), k = d / f, x = vdot(q, view.r), y = vdot(q, view.u);
    if (f > .1 && f < 1.4 * d && fabs(x * k - r) < WIDE * (1 + k) * .45 && fabs(y * k - u) < HIGH * (1 + k) * .45) { hit = i; *z = fmin(*z, f - .002); }
  }
  return hit;
}
static V3 hang(void)
{
  double d = HIGH / .25 * view.fy / view.h, r, u[2], z[2]; int k, old[2]; Pick p;
  if (pick(win_w / 2., win_h / 2., win_w, win_h, &p) && p.dist * .8 < d) d = fmax(p.dist * .8, .35);
  r = fmax(d * view.w / 2 / view.fx - .03 - WIDE / 2, 0);
  for (k = 0; k < 2; k++) { u[k] = d * view.h / 2 / view.fy * .12 + HIGH / 2 - k * (HIGH + .02); z[k] = d; old[k] = taken(r, u[k], &z[k]); }
  k = old[1] < old[0]; return vmad(vmad(vmul(view.f, z[k]), view.r, r * z[k] / d), view.u, u[k] * z[k] / d);
}

static void put_card(const char *said, const char *when, char *name, size_t n)
{
  double la, lo, h, p, sp, cp; V3 a; Enu f; char *t, text[1200]; size_t z; FILE *g; int k;
  view_set(win_w, win_h); geodetic(vadd(view.eyed, hang()), &la, &lo, &h); f = enu_at(la, lo);
  p = atan2(vdot(view.u, f.u), -vdot(view.f, f.u)); sp = sin(p); cp = cos(p); a = vadd(vmul(view.u, cp), vmul(view.f, sp));      /* its face to the eye, its top up */
  for (k = 1; snprintf(name, n, "said_%d", k), ent_find(name) >= 0; k++) ;
  write_out(said, when, text); g = open_memstream(&t, &z);
  fprintf(g, "add cardstock %s text=", name); word_write(g, text); fprintf(g, " lat=%.12f lon=%.12f msl=%.4fm yaw=%.2f pitch=%.2f said=", la, lo, h, fmod(atan2(vdot(a, f.e), vdot(a, f.n)) / RAD + 360, 360), p / RAD); word_write(g, when);
  fclose(g); cmd_hush(1); cmd(t); cmd_hush(0); free(t); keep_later();
}
char *chat_cards(void) { char *t; size_t n; FILE *f = open_memstream(&t, &n); int i; for (i = 0; i < nents; i++) if (ent_get(&ents[i], "said")) ent_write(f, &ents[i]); fclose(f); return t; }

double chat_near(double near)
{
  static int *at, n, version = -1; int i;
  if (version != ents_version) { version = ents_version; for (n = i = 0; i < nents; i++) if (ent_get(&ents[i], "said")) { if (!(n & (n - 1))) at = realloc(at, (n ? 2 * n : 1) * sizeof *at); at[n++] = i; } }
  for (i = 0; i < n; i++) if (at[i] < nents) { double d = vlen(fix_sub(&ents[at[i]].fix, &view.eye)); if (d < 3) near = fmin(near, d * .5); }
  return near;
}

/* ------------------------------------------------------------------ */
void chat_say(const char *s)
{
  static const char *const CURSOR[] = { "add", "copy", "mark", "click" }; char when[40], card[48], said[512], w[16] = ""; int fits, z, first = 1; size_t i, l; time_t t = time(NULL); struct tm tm;
  while (isspace((unsigned char)*s) || !strncmp(s, "say ", 4)) s += *s == 's' ? 4 : 1;
  snprintf(said, sizeof said, "%s", s); for (l = strlen(said); l && (isspace((unsigned char)said[l - 1]) || said[l - 1] == '\\'); ) said[--l] = 0;
  if (!l) return;
  z = eastern(t); t -= z * 3600; gmtime_r(&t, &tm); strftime(when, sizeof when, z == 4 ? "%Y-%m-%d %H:%M:%S EDT" : "%Y-%m-%d %H:%M:%S EST", &tm);
  if (runs_playing()) runs_stop();
  fits = chat_fits(said); sscanf(said, "%15s", w); for (i = 0; i < 4; i++) if (!strcmp(w, CURSOR[i])) first = 0;      /* these look at what is under the cursor, so no paper there yet */
  if (fits && !first) cmd(said);
  put_card(said, when, card, sizeof card); z = runs_said(fits ? "command" : "claude", said, when, card);
  if (fits && first) cmd(said);
  if (!fits) con_print(z ? "that is no command, so it is for Claude, who gets it with your next savepoint: control and s, or closing the window" : "that is no command, and only what the origin player says in a recorded run gets to Claude (see: origin)");
}
