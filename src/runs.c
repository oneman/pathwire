/* runs.c - playing is building: a world is its file and every run of its origin player.
 *
 * Beside world/NAME.cfg is world/NAME.runs/, with a file for each run, named by the second it began (UTC). Like a Quake
 * demo it holds what became of things, not which keys were pressed: each line is a time in seconds and a command. "eye" is
 * where the player was, add, set, del and def are what they did, and "said" is what they typed in the chatbox (chat.c), which
 * does nothing by itself. Loading a world does all of that after its file, so
 * it is as they left it and you start where they stopped: that is a savepoint. Playing a run does it at the speed it happened.
 *
 * Only the origin player is recorded, in the one clone where they have said "origin on". A run is NAME.part while it goes
 * on, and once it is NAME.run it never changes again; tools/share.sh commits it and pushes it.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "pw.h"

typedef struct { double t, la, lo, up, dist, az, tilt; int fly; } Eye;       /* where the player is; see Cam */
typedef struct { double t; char *s; } Did;                                   /* a command, or a whole def */
typedef struct { char id[24], *name; Eye *eye; int neye; Did *did; int ndid; double t; } Run;
typedef struct { char name[48], def[32]; KV *kv; int nkv; uint64_t sum; } Was;     /* a thing as the runs on disk have it */
typedef struct Past { Base *of; Was *was; int nwas; struct { char *name; uint64_t sum; } *def; int ndef; struct Past *next; } Past;

int runs_want, runs_bare; static int origin = -1; static char inside[24];
static Past *pasts;
static struct {
  Past *of; FILE *f; char dir[1200], id[24]; double t, looked, wrote; int version, changes, placed, neye, still, refused;
  Eye put, last, buf[300]; int nbuf;                                         /* the last one written, the last one seen, and those between */
  int sun, fixed; double sun_t, sun_w, sun_rate, az, el;
} rec;
static struct { Run r; int on, eye, did, n, of; double t, speed, quiet; char *back; } play;
static struct { pid_t pid; int fd; char said[600]; int n; } share;

/* ------------------------------------------------------------------ words and files */
static char *root(void) { char *r = getenv("PATHWIRE"); return r ? r : "."; }
static void dir_of(const char *world, char *out, size_t n) { size_t l = strlen(world); if (l > 4 && !strcmp(world + l - 4, ".cfg")) l -= 4; snprintf(out, n, "%.*s.runs", (int)l, world); }
static uint64_t sum(uint64_t h, const char *s) { do h = (h ^ (unsigned char)*s) * 0x100000001b3ull; while (*s++); return h; }
static uint64_t sum_of(const Ent *e) { uint64_t h = sum(0xcbf29ce484222325ull, defs[e->def].name); int i; for (i = 0; i < e->nkv; i++) h = sum(sum(h, e->kv[i].k), e->kv[i].v); return h; }

static const char *word(const char *s, char *out, size_t n)                  /* the next word as word_write wrote it, and what follows */
{
  size_t k = 0; int q = 0; while (*s == ' ') s++;
  for (; *s && (q || *s != ' '); s++) { if (*s == '"') { q = !q; continue; } if (*s == '\\' && s[1] == '"') s++; if (k + 1 < n) out[k++] = *s; }
  out[k] = 0; return s;
}

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int list(const char *dir, const char *ext, char ***out)               /* their ids, oldest first */
{
  DIR *d = opendir(dir); struct dirent *e; int n = 0; size_t x = strlen(ext); *out = NULL; if (!d) return 0;
  while ((e = readdir(d))) { size_t l = strlen(e->d_name); if (l > x && l - x < 24 && !strcmp(e->d_name + l - x, ext)) { *out = realloc(*out, (n + 1) * sizeof **out); (*out)[n++] = strndup(e->d_name, l - x); } }
  closedir(d); if (n) qsort(*out, n, sizeof **out, by_name);
  return n;
}
static void unlist(char **a, int n) { while (n) free(a[--n]); free(a); }

static int run_read(const char *dir, const char *id, const char *ext, Run *r)
{
  char p[1300], *b, *s, *e, *z; struct stat st; FILE *f; size_t n; memset(r, 0, sizeof *r); snprintf(r->id, sizeof r->id, "%s", id);
  snprintf(p, sizeof p, "%s/%s%s", dir, id, ext); if (!(f = fopen(p, "rb"))) return 0;
  if (fstat(fileno(f), &st)) { fclose(f); return 0; }
  b = malloc(st.st_size + 1); n = fread(b, 1, st.st_size, f); b[n] = 0; fclose(f);
  for (s = b; (e = strchr(s, '\n')); s = e + 1) {                            /* a last line cut short by a crash has no end, and is left out */
    double t; *e = 0; if (*s < '0' || *s > '9') continue; t = strtod(s, &z); if (*z != ' ') continue;
    s = z + 1; if (t > r->t) r->t = t;
    if (!strncmp(s, "eye ", 4)) {
      Eye k = { .t = t }; char w[32], u[32]; if (sscanf(s + 4, "%lf %lf %31s %31s %lf %lf", &k.la, &k.lo, u, w, &k.az, &k.tilt) != 6) continue;
      k.up = eye_up(u, k.la, k.lo); k.fly = !strcmp(w, "fly"); k.dist = k.fly ? 1 : atof(w); if (!(k.dist > 0) || !(fabs(k.la) <= 90)) continue;
      if (!(r->neye & (r->neye - 1))) r->eye = realloc(r->eye, (r->neye ? 2 * r->neye : 1) * sizeof *r->eye);
      r->eye[r->neye++] = k; continue;
    }
    if (!strncmp(s, "savepoint", 9)) { char w[128]; word(s + 9, w, sizeof w); if (*w) { free(r->name); r->name = strdup(w); } continue; }
    if (!strncmp(s, "def ", 4)) {                                            /* as far as its } */
      char *l = e + 1, *q; for (; (q = strchr(l, '\n')) && l[strspn(l, " \t")] != '}'; l = q + 1) ;
      if (!q) break;
      *e = '\n'; *(e = q) = 0;
    }
    if (!(r->ndid & (r->ndid - 1))) r->did = realloc(r->did, (r->ndid ? 2 * r->ndid : 1) * sizeof *r->did);
    r->did[r->ndid].t = t; r->did[r->ndid++].s = strdup(s);
  }
  free(b);
  return 1;
}
static void run_free(Run *r) { int i; for (i = 0; i < r->ndid; i++) free(r->did[i].s); free(r->did); free(r->eye); free(r->name); memset(r, 0, sizeof *r); }
static int changes(const Run *r) { int i, n = 0; for (i = 0; i < r->ndid; i++) n += strncmp(r->did[i].s, "sun ", 4) && strncmp(r->did[i].s, "said ", 5); return n; }

/* ------------------------------------------------------------------ doing what was done */
static struct { char from[48], to[48]; } *as; static int nas, lost;           /* what has another name now, in this run */

static void redo(const char *s)                                              /* gently: the world may have moved on, and what no longer fits is left out */
{
  char verb[16], kind[48], name[48]; const char *r = word(s, verb, sizeof verb); int i, add = !strcmp(verb, "add"); char *t; size_t n; FILE *f;
  if (!strcmp(verb, "def")) { cmd_text(s); return; }
  if (!strcmp(verb, "said")) { char to[16], t[1000]; word(word(r, to, sizeof to), t, sizeof t); if (play.on) con_print("\"%s\"", t); return; }
  if (!add && strcmp(verb, "set") && strcmp(verb, "del")) { if (!strcmp(verb, "sun") || !strcmp(verb, "clear")) cmd(s); return; }     /* and nothing else is ever in there */
  if (add) { r = word(r, kind, sizeof kind); if (def_find(kind) < 0) { lost++; return; } }
  r = word(r, name, sizeof name);
  for (i = nas - 1; i >= 0; i--) if (!strcasecmp(as[i].from, name)) { snprintf(name, sizeof name, "%s", as[i].to); break; }
  if (!add) { if (ent_find(name) < 0) { lost++; return; } if (i < 0) { cmd(s); return; } }
  else if (ent_find(name) < 0) { if (i < 0) { cmd(s); return; } }
  else {                                                                     /* somebody else has put one of that name there since: keep both */
    int k = 2; as = realloc(as, (nas + 1) * sizeof *as); snprintf(as[nas].from, sizeof as->from, "%s", name);
    do snprintf(as[nas].to, sizeof as->to, "%.40s_%d", name, k++); while (ent_find(as[nas].to) >= 0);
    snprintf(name, sizeof name, "%s", as[nas++].to);
  }
  f = open_memstream(&t, &n); fprintf(f, "%s ", verb); if (add) fprintf(f, "%s ", kind); word_write(f, name); fputs(r, f); fclose(f); cmd(t); free(t);
}

static void be_at(const Eye *k) { char d[32]; if (k->fly) strcpy(d, "fly"); else snprintf(d, sizeof d, "%.9g", k->dist); cmdf("eye %.16g %.16g %.9g %s %.9g %.9g", k->la, k->lo, k->up, d, k->az, k->tilt); }

static int apply(const char *world, int upto)                                /* the runs of a world before that one, or all: -1. How many there were */
{
  char dir[1200], **id; int i, j, n, last = -1; dir_of(world, dir, sizeof dir); n = list(dir, ".run", &id); if (upto < 0 || upto > n) upto = n;
  cmd_hush(1); lost = 0;
  for (i = 0; i < upto; i++) {
    Run r; if (!run_read(dir, id[i], ".run", &r)) continue;
    if (strcmp(id[i], inside) > 0) for (nas = 0, j = 0; j < r.ndid; j++) redo(r.did[j].s);          /* else what was done in it is in the file already */
    if (r.neye) { be_at(&r.eye[r.neye - 1]); last = i; }
    run_free(&r);
  }
  cmd_hush(0); unlist(id, n); if (lost) con_print("%d thing%s done in earlier runs no longer fit%s this world", lost, lost == 1 ? "" : "s", lost == 1 ? "s" : "");
  return last + 1;
}
void runs_inside(const char *id) { snprintf(inside, sizeof inside, "%.23s", id); }

/* "2026-12-31 05:47", eastern, out of 20261231-104712 */
static void when(const char *id, char *out, size_t n)
{
  struct tm tm = { 0 }; time_t t; if (sscanf(id, "%4d%2d%2d-%2d%2d%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6) { snprintf(out, n, "%s", id); return; }
  tm.tm_year -= 1900; tm.tm_mon--; t = timegm(&tm); t -= eastern(t) * 3600; gmtime_r(&t, &tm); strftime(out, n, "%Y-%m-%d %H:%M", &tm);
}
static void long_text(double t, char *out, size_t n) { if (t < 60) snprintf(out, n, "%.0f s", t); else if (t < 3600) snprintf(out, n, "%d:%02d min", (int)t / 60, (int)t % 60); else snprintf(out, n, "%d:%02d h", (int)t / 3600, (int)t / 60 % 60); }

/* ------------------------------------------------------------------ recording */
static void was_free(Past *p) { int i, k; for (i = 0; i < p->nwas; i++) { for (k = 0; k < p->was[i].nkv; k++) { free(p->was[i].kv[k].k); free(p->was[i].kv[k].v); } free(p->was[i].kv); } for (i = 0; i < p->ndef; i++) free(p->def[i].name); free(p->was); free(p->def); p->was = NULL; p->def = NULL; p->nwas = p->ndef = 0; }
static void seen_(Past *p)                                                    /* the world as it is now is what the files say */
{
  int i, k; was_free(p); p->was = calloc(nents + 1, sizeof *p->was); p->def = calloc(ndefs + 1, sizeof *p->def); p->nwas = nents;
  for (i = 0; i < nents; i++) {
    Was *w = &p->was[i]; const Ent *e = &ents[i]; snprintf(w->name, sizeof w->name, "%s", e->name); snprintf(w->def, sizeof w->def, "%s", defs[e->def].name); w->sum = sum_of(e);
    w->kv = malloc((e->nkv + 1) * sizeof *w->kv); w->nkv = e->nkv; for (k = 0; k < e->nkv; k++) { w->kv[k].k = strdup(e->kv[k].k); w->kv[k].v = strdup(e->kv[k].v); }
  }
  for (i = 0; i < ndefs; i++) if (!defs[i].std && defs[i].src) { p->def[p->ndef].name = strdup(defs[i].name); p->def[p->ndef++].sum = sum(1, defs[i].src); }
}

static int is_origin(void);
static int wanted(void) { return runs_want > 0 || (!runs_want && keeping && !runs_bare && is_origin()); }
static void mend(const char *world)                                          /* runs that a crash cut short: they are good as far as they go */
{
  char dir[1200], **id, p[1300], q[1300]; int i, n; dir_of(world, dir, sizeof dir); n = list(dir, ".part", &id);
  for (i = 0; i < n; i++) { Run r; int any = run_read(dir, id[i], ".part", &r) && (r.neye > 1 || changes(&r)); run_free(&r); snprintf(p, sizeof p, "%s/%s.part", dir, id[i]); snprintf(q, sizeof q, "%s/%s.run", dir, id[i]); if (any) rename(p, q); else unlink(p); }
  unlist(id, n);
}
void runs_open(Base *b, const char *world)                                   /* this world has just been read from its file */
{
  int n; char **id, dir[1200], w[40]; Past *p;
  if (wanted() && !rec.f && keep_mine(b)) mend(world);
  n = runs_bare ? 0 : apply(world, -1); *inside = 0;
  if (n && !rec.of) { dir_of(world, dir, sizeof dir); int k = list(dir, ".run", &id); when(id[k - 1], w, sizeof w); unlist(id, k); con_print("you are where the origin player left off, %s (try: runs, play)", w); }
  for (p = pasts; p && p->of != b; p = p->next) ;
  if (!p) { p = calloc(1, sizeof *p); p->of = b; p->next = pasts; pasts = p; seen_(p); }
}

void runs_saved(Base *b)                                                     /* its file now has everything that is here */
{
  Past *p; for (p = pasts; p && p->of != b; p = p->next) ;
  if (!p) { p = calloc(1, sizeof *p); p->of = b; p->next = pasts; pasts = p; }
  seen_(p);
}

static int was_at(const Past *p, const char *name, int from) { int i, k; for (k = 0; k < p->nwas; k++) { i = (from + k) % p->nwas; if (!strcasecmp(p->was[i].name, name)) return i; } return -1; }      /* they are nearly always in the same order */
static int is_var(const char *n) { int i; for (i = 0; i < NVAR; i++) if (!strcmp(vars[i].name, n)) return 1; return 0; }

static void look(void)                                                       /* what has changed since the last look, as commands */
{
  Past *p = rec.of; char *seen, *text; size_t z; FILE *g; int i, j, m, k = -1, n = 0, left = 0;
  if (!rec.f || play.on || keep_which() != p->of || rec.version == ents_version) return;
  rec.version = ents_version; seen = calloc(p->nwas + 1, 1); g = open_memstream(&text, &z);
  for (i = 0; i < nents; i++) {
    const Ent *e = &ents[i]; const Was *w; if ((j = was_at(p, e->name, k + 1)) >= 0) { k = j; seen[j] = 1; left++; if (p->was[j].sum == sum_of(e)) continue; }
    n++; fprintf(g, "%.3f ", rec.t); w = &p->was[j];
    if (j >= 0 && (strcasecmp(w->def, defs[e->def].name) || is_var(e->name))) seen[j] = 0;           /* another kind of thing altogether */
    if (j < 0 || !seen[j]) { ent_write(g, e); continue; }
    fputs("set ", g); word_write(g, e->name);
    for (m = 0; m < e->nkv; m++) { for (j = 0; j < w->nkv && strcmp(w->kv[j].k, e->kv[m].k); j++) ; if (j == w->nkv || strcmp(w->kv[j].v, e->kv[m].v)) { fprintf(g, " %s=", e->kv[m].k); word_write(g, e->kv[m].v); } }
    for (j = 0; j < w->nkv; j++) if (!ent_get(e, w->kv[j].k)) fprintf(g, " %s=", w->kv[j].k);
    fputc('\n', g);
  }
  fclose(g);
  if (p->nwas && !left) { fprintf(rec.f, "%.3f clear\n", rec.t); n++; }
  else for (j = 0; j < p->nwas; j++) if (!seen[j]) { fprintf(rec.f, "%.3f del ", rec.t); word_write(rec.f, p->was[j].name); fputc('\n', rec.f); n++; }
  for (i = 0; i < ndefs; i++) if (!defs[i].std && defs[i].src) { uint64_t h = sum(1, defs[i].src); for (j = 0; j < p->ndef && strcasecmp(p->def[j].name, defs[i].name); j++) ; if (j == p->ndef || p->def[j].sum != h) { fprintf(rec.f, "%.3f %s", rec.t, defs[i].src); n++; } }
  fputs(text, rec.f); free(text); free(seen);
  if (n) { rec.changes += n; seen_(p); fflush(rec.f); fdatasync(fileno(rec.f)); rec.wrote = rec.t; }
}

/* where you are goes down only as often as it takes: a straight line in time between the points kept passes within a pixel
   or two of everywhere you were */
static double height(const Eye *k) { return k->fly ? fmax(k->up, .3) * 1.5 : fmin(k->dist, 2e7); }      /* how big what you see is, m */
static double part(double a, double b, double u) { return a > .05 && b > .05 ? a * pow(b / a, u) : a + (b - a) * u; }
static int jumped(const Eye *a, const Eye *b) { return b->t - a->t < .11 && hypot((a->la - b->la) * m_per_lat(a->la), remainder(a->lo - b->lo, 360) * m_per_lon(a->la)) > 2 * fmax(height(a), height(b)); }      /* from one frame to the next: it was not on the way */
static Eye between(const Eye *a, const Eye *b, double t)
{
  Eye k = *a; double u = b->t > a->t ? clampd((t - a->t) / (b->t - a->t), 0, 1) : 1; k.t = t; if (u >= 1) { k = *b; k.t = t; return k; } if (a->fly != b->fly || jumped(a, b)) return k;
  k.la += (b->la - a->la) * u; k.lo = remainder(a->lo + remainder(b->lo - a->lo, 360) * u, 360); k.up = k.fly ? part(a->up, b->up, u) : a->up + (b->up - a->up) * u; k.dist = a->dist * pow(b->dist / a->dist, u);
  k.az = fmod(a->az + remainder(b->az - a->az, 360) * u + 720, 360); k.tilt += (b->tilt - a->tilt) * u;
  return k;
}
static int near(const Eye *a, const Eye *b)
{
  double h = height(b) * .0012; return a->fly == b->fly && hypot((a->la - b->la) * m_per_lat(b->la), remainder(a->lo - b->lo, 360) * m_per_lon(b->la)) < h && fabs(a->up - b->up) < h &&
    fabs(a->dist / b->dist - 1) < .002 && fabs(remainder(a->az - b->az, 360)) < .06 && fabs(a->tilt - b->tilt) < .06;
}
static int same(const Eye *a, const Eye *b) { return a->la == b->la && a->lo == b->lo && a->up == b->up && a->dist == b->dist && a->az == b->az && a->tilt == b->tilt && a->fly == b->fly; }
static void put(const Eye *k)
{
  double e = height(k) * 2e-5; int d = clampd(ceil(-log10(e / 111000)), 5, 15), u = clampd(ceil(-log10(e)), 0, 12); char w[32];
  if (k->fly) strcpy(w, "fly"); else snprintf(w, sizeof w, "%.6g", k->dist);
  fprintf(rec.f, "%.3f eye %.*f %.*f %.*f %s %.2f %.2f\n", k->t, d, k->la, d, k->lo, u, k->up, w, k->az, k->tilt); rec.put = *k; rec.nbuf = 0; rec.neye++;
}
static void where(void)
{
  Eye k = { rec.t, mpf_get_d(cam.at.lat), mpf_get_d(cam.at.lon), cam.up, cam.walk ? 1 : cam.dist, cam.az, cam.tilt, cam.walk != 0 }; int i;
  if (!rec.neye) { put(&k); rec.last = k; rec.still = 1; return; }
  if (same(&k, &rec.last)) { if (!rec.still) { put(&rec.last); rec.still = 1; } rec.last = k; return; }
  if (rec.still) { if (rec.last.t > rec.put.t) put(&rec.last); rec.still = 0; }              /* it stayed there until now */
  for (i = 0; i < rec.nbuf; i++) { Eye m = between(&rec.put, &k, rec.buf[i].t); if (!near(&m, &rec.buf[i])) break; }
  if (i < rec.nbuf || rec.nbuf == (int)(sizeof rec.buf / sizeof *rec.buf)) put(&rec.last);
  rec.buf[rec.nbuf++] = rec.last = k;
}
static void sunned(void)
{
  if (rec.sun && rec.fixed == sun_fixed && (sun_fixed ? rec.az == sun_az && rec.el == sun_el : rec.sun_rate == time_scale && fabs(world_time - rec.sun_w - (rec.t - rec.sun_t) * time_scale) < 1.5 * fmax(fabs(time_scale), 1))) return;
  if (sun_fixed) fprintf(rec.f, "%.3f sun %.6g %.6g\n", rec.t, sun_az, sun_el);
  else { time_t w = (time_t)world_time; struct tm tm; char b[40]; gmtime_r(&w, &tm); strftime(b, sizeof b, "%Y-%m-%d %H:%M:%SZ", &tm); fprintf(rec.f, "%.3f sun %s\n", rec.t, b); if (!rec.sun || rec.sun_rate != time_scale) fprintf(rec.f, "%.3f sun rate %g\n", rec.t, time_scale); }
  rec.sun = 1; rec.fixed = sun_fixed; rec.az = sun_az; rec.el = sun_el; rec.sun_rate = time_scale; rec.sun_w = world_time; rec.sun_t = rec.t;
}

static void name_of(char *out, size_t n, const char *ext) { snprintf(out, n, "%s/%s%s", rec.dir, rec.id, ext); }
static int finish(const char *name)                                          /* this run is over, and never changes again. 0: nothing happened in it */
{
  char p[1300], q[1300]; int ok; if (!rec.f) return 0;
  look(); if (rec.neye && rec.last.t > rec.put.t) put(&rec.last);
  if (name) { fprintf(rec.f, "%.3f savepoint ", rec.t); word_write(rec.f, name); fputc('\n', rec.f); }
  ok = !fflush(rec.f) && !fsync(fileno(rec.f)); if (fclose(rec.f)) ok = 0;
  rec.f = NULL; name_of(p, sizeof p, ".part"); name_of(q, sizeof q, ".run");
  if (ok && !name && !rec.changes && rec.neye < 3) { unlink(p); return 0; }
  if (!ok || rename(p, q)) con_print("could not finish writing %s: %s", p, strerror(errno));
  return 1;
}
static void begin(Base *b)
{
  char **id, p[1300]; int n; time_t t = time(NULL); struct tm tm = { 0 };
  Past *of; for (of = pasts; of && of->of != b; of = of->next) ;
  if (!of || !keep_mine(b)) { rec.refused = 1; return; }
  memset(&rec, 0, sizeof rec); rec.of = of; dir_of(keep_path(b), rec.dir, sizeof rec.dir); mkdir(rec.dir, 0755);
  n = list(rec.dir, ".run", &id);                             /* they are done in the order of their names, so this one has to come last */
  if (n && sscanf(id[n - 1], "%4d%2d%2d-%2d%2d%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) == 6) { time_t l; tm.tm_year -= 1900; tm.tm_mon--; l = timegm(&tm); if (t <= l) t = l + 1; }
  unlist(id, n); gmtime_r(&t, &tm); strftime(rec.id, sizeof rec.id, "%Y%m%d-%H%M%S", &tm); name_of(p, sizeof p, ".part");
  if (!(rec.f = fopen(p, "wbe"))) { con_print("this run is not being recorded: %s: %s", p, strerror(errno)); rec.refused = 1; return; }
  fprintf(rec.f, "// where the origin player went in %s and what they did there: seconds, and a command. See src/runs.c\n", keep_name());
  rec.version = ents_version - 1; look(); keep_moved();
}

int runs_said(const char *to, const char *text, const char *at, const char *card)
{
  if (!rec.f || play.on) return 0;
  look(); fprintf(rec.f, "%.3f said %s ", rec.t, to); word_write(rec.f, text); fputc(' ', rec.f); word_write(rec.f, at); fputc(' ', rec.f); word_write(rec.f, card); fputc('\n', rec.f);
  fflush(rec.f); fdatasync(fileno(rec.f)); rec.wrote = rec.t;
  return !runs_want;
}

/* ------------------------------------------------------------------ git */
static pid_t start(int *fd, char *const argv[])                              /* its output comes back through fd; it lives on if we are killed */
{
  extern char **environ; posix_spawn_file_actions_t a; posix_spawnattr_t at; int p[2]; pid_t pid; if (pipe2(p, O_CLOEXEC)) return 0;
  posix_spawn_file_actions_init(&a); posix_spawn_file_actions_addopen(&a, 0, "/dev/null", O_RDONLY, 0); posix_spawn_file_actions_adddup2(&a, p[1], 1); posix_spawn_file_actions_addopen(&a, 2, "/dev/null", O_WRONLY, 0);
  posix_spawnattr_init(&at); posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSID);
  if (posix_spawnp(&pid, argv[0], &a, &at, argv, environ)) pid = 0;
  posix_spawn_file_actions_destroy(&a); posix_spawnattr_destroy(&at); close(p[1]); if (pid) *fd = p[0]; else close(p[0]);
  return pid;
}
static int git_config(char *const more[], char *out, size_t n)
{
  char *argv[12] = { "git", "-C", root(), "config", "--local" }; int i, fd, st = -1; pid_t pid; ssize_t k; size_t l = 0; for (i = 0; more[i]; i++) argv[5 + i] = more[i];
  if (!(pid = start(&fd, argv))) return 0;
  while (l + 1 < n && ((k = read(fd, out + l, n - 1 - l)) > 0 || (k < 0 && errno == EINTR))) if (k > 0) l += k;
  out[l] = 0; close(fd); while (waitpid(pid, &st, 0) < 0 && errno == EINTR) ;
  return st == 0;
}
static int is_origin(void) { char b[64]; if (origin < 0) origin = git_config((char *[]){ "--type=bool", "--get", "pathwire.origin", NULL }, b, sizeof b) && !strncmp(b, "true", 4); return origin; }

static void send_(void)
{
  char p[1200]; if (share.pid || runs_want || !is_origin()) return;
  snprintf(p, sizeof p, "%s/tools/share.sh", root()); share.n = 0; share.pid = start(&share.fd, (char *[]){ "sh", p, NULL });
}
static int sent(int ms)                                                      /* has it got anything to say? 1 when it is done */
{
  struct pollfd pf = { share.fd, POLLIN, 0 }; ssize_t k; if (!share.pid) return 1;
  while (poll(&pf, 1, ms) > 0) {
    char b[256]; k = read(share.fd, b, sizeof b); if (k < 0 && errno == EINTR) continue;
    if (k > 0) { if (k > (ssize_t)sizeof share.said - 1 - share.n) k = sizeof share.said - 1 - share.n; memcpy(share.said + share.n, b, k); share.n += k; continue; }
    close(share.fd); waitpid(share.pid, NULL, 0); share.pid = 0; while (share.n && share.said[share.n - 1] == '\n') share.n--; share.said[share.n] = 0; if (share.n) con_print("%s", share.said);
    return 1;
  }
  return 0;
}

/* ------------------------------------------------------------------ playing one */
int runs_find(const char *s, int zero)                                       /* by number, name or date; NULL for the last. -1: there is none */
{
  char dir[1200], **id, *e; int i, n, k = -1; if (!keep_which()) { con_print("this world has no file, so it has no runs"); return -1; }
  dir_of(keep_path(keep_which()), dir, sizeof dir); n = list(dir, ".run", &id);
  if (!s) k = n - 1;
  else { long v = strtol(s, &e, 10); if (!*e && v <= n && v >= !zero) k = v - 1 + zero; else for (i = n - 1; i >= 0 && k < 0; i--) { Run r; if (!strncmp(id[i], s, strlen(s))) k = i + zero; else if (run_read(dir, id[i], ".run", &r)) { if (r.name && !strcasecmp(r.name, s)) k = i + zero; run_free(&r); } } }
  unlist(id, n); if (k < 0) con_print(s ? "there is no run %s (try: runs)" : "there are no runs of this world yet", s);
  return k;
}
void runs_list(void)
{
  char dir[1200], **id; int i, j, n; if (!keep_which()) { con_print("this world has no file, so it has no runs"); return; }
  dir_of(keep_path(keep_which()), dir, sizeof dir); n = list(dir, ".run", &id);
  for (i = 0; i < n; i++) {
    Run r; char w[40], l[40], f[96]; double far = 0; if (!run_read(dir, id[i], ".run", &r)) continue;
    for (j = 1; j < r.neye; j++) far += geo_dist(r.eye[j-1].la, r.eye[j-1].lo, r.eye[j].la, r.eye[j].lo, NULL);
    when(id[i], w, sizeof w); long_text(r.t, l, sizeof l); len_short(far, f, sizeof f, 0); j = changes(&r);
    con_print("%3d  %s  %9s  %9s  %d change%s%s%s", i + 1, w, l, f, j, j == 1 ? "" : "s", r.name ? "  " : "", r.name ? r.name : ""); run_free(&r);
  }
  unlist(id, n); if (!n) con_print("there are no runs of this world yet");
  if (rec.f) { char l[40]; long_text(rec.t, l, sizeof l); con_print("  +  this one, %s so far, %d change%s", l, rec.changes, rec.changes == 1 ? "" : "s"); } else if (n) con_print("play N shows one. rewind N is the world as it was after it, rewind 0 before any");
}
void runs_rewind(int n) { cmd_hush(1); ents_clear(); cmd_file(keep_path(keep_which())); apply(keep_path(keep_which()), n); *inside = 0; cmd_hush(0); }

int runs_playing(void) { return play.on; }
void runs_play(int n, double speed)
{
  char dir[1200], **id, w[40]; const char *world = keep_path(keep_which()); int k; Run r; size_t z; runs_stop(); look();
  dir_of(world, dir, sizeof dir); k = list(dir, ".run", &id); if (n >= k || !run_read(dir, id[n], ".run", &r) || !r.neye) { con_print("there is nothing to see in that run"); unlist(id, k); return; }
  world_text(&play.back, &z); cmd_hush(1); ents_clear(); cmd_file(world); play.did = strcmp(id[n], inside) > 0 ? 0 : r.ndid; apply(world, n); *inside = 0; cmd_hush(0); nas = 0;
  play.r = r; play.on = 1; play.eye = 0; play.n = n + 1; play.of = k; play.t = 0; play.quiet = 0; play.speed = clampd(speed, .01, 1000); when(id[n], w, sizeof w); unlist(id, k);
  con_print("run %d, %s. Escape or moving stops it and leaves you there", play.n, w);
}
void runs_stop(void)
{
  if (!play.on) return;
  play.on = 0; cmd_hush(1); ents_clear(); cmd_text(play.back); cmd_hush(0); free(play.back); play.back = NULL; run_free(&play.r); dirty = 1;
}
void runs_frame(double dt)                                                   /* the player and the world, a moment later */
{
  const Run *r = &play.r; Eye k; double next; if (!play.on) return;
  play.t += dt * play.speed;
  while (play.eye + 1 < r->neye && r->eye[play.eye + 1].t <= play.t) play.eye++;
  if (play.did < r->ndid && r->did[play.did].t <= play.t) { cmd_hush(1); while (play.did < r->ndid && r->did[play.did].t <= play.t) redo(r->did[play.did++].s); cmd_hush(0); play.quiet = 0; dirty = 1; }
  k = play.eye + 1 < r->neye ? between(&r->eye[play.eye], &r->eye[play.eye + 1], play.t) : r->eye[play.eye];
  if (play.eye + 1 < r->neye) { Eye a = r->eye[play.eye]; a.t = r->eye[play.eye + 1].t; if (same(&a, &r->eye[play.eye + 1])) play.quiet += dt; else play.quiet = 0; } else play.quiet += dt;
  next = play.eye + 1 < r->neye ? r->eye[play.eye + 1].t : r->t; if (play.did < r->ndid) next = fmin(next, r->did[play.did].t);
  if (play.quiet > 1.5 && next - play.t > .5 * play.speed) play.t = next - .5 * play.speed;                /* nobody wants to watch somebody think */
  geo_setd(&cam.at, k.la, k.lo, 0); cam.up = k.up; cam.walk = k.fly; if (!k.fly) cam.dist = k.dist; cam.az = k.az; cam.tilt = k.tilt; dirty = 1;
  if (play.t >= r->t) { int n = play.n; runs_stop(); con_print("that was run %d", n); }
}

/* ------------------------------------------------------------------ what the rest of pathwire calls */
int  runs_recording(void) { return rec.f != NULL; }
void runs_look(void) { look(); }
void runs_tick(double dt)
{
  Base *b = keep_which(); if (share.pid) sent(0);
  if (rec.f && rec.of->of != b) finish(NULL);
  if (!rec.f) {
    static Base *no; if (play.on || !b || (rec.refused && no == b) || !wanted()) return;
    begin(b); if (!rec.f) { no = b; return; }
    if (!runs_want) { static int told; if (!told++) con_print("recording. This run goes to GitHub, for anyone to see, when you close the window"); send_(); }
  }
  if (play.on) return;
  rec.t += dt; if (rec.version != ents_version && rec.t - rec.looked > .066) { look(); rec.looked = rec.t; }
  where(); sunned(); if (rec.t - rec.wrote > 1) { fflush(rec.f); rec.wrote = rec.t; }
}
void runs_savepoint(const char *name)
{
  char id[24]; if (!rec.f) { con_print("only the origin player's runs are recorded (see: origin)"); return; }
  snprintf(id, sizeof id, "%s", rec.id); finish(name); begin(keep_which()); con_print("savepoint%s%s: the world starts from here now", *name ? " " : "", name); send_();
}
/* the file of a world is about to be written with everything in it: the last run it has in it already, "" for none */
const char *runs_last(const char *world)
{
  static char last[24]; char dir[1200], **id, *full = realpath(world, NULL); int n; *last = 0;
  if (rec.f && full && !strcmp(full, keep_path(rec.of->of))) finish("");
  dir_of(full ? full : world, dir, sizeof dir); free(full); if ((n = list(dir, ".run", &id))) snprintf(last, sizeof last, "%s", id[n - 1]);
  unlist(id, n); return last;
}
void runs_origin(const char *s)
{
  char b[64]; int on;
  if (!s) { con_print(is_origin() ? "you are the origin player here: your runs are the world, and go to GitHub" : "you are not the origin player here: nothing is recorded (origin on changes that)"); return; }
  on = atoi(s) || !strcmp(s, "on");
  if (!git_config(on ? (char *[]){ "pathwire.origin", "true", NULL } : (char *[]){ "pathwire.origin", "false", NULL }, b, sizeof b)) { con_print("%s is not a git clone, so there is nowhere to send a run from", root()); return; }
  if (on) { origin = 1; rec.refused = 0; con_print("you are the origin player in this clone from here on"); }
  else con_print("%s", rec.f ? "after this run, nothing more is recorded here" : "nothing is recorded here");
}
int runs_say(char *out, size_t n)                                            /* for the top of the picture: 1 recording, 2 playing */
{
  char a[40], b[40]; if (play.on) { long_text(play.t, a, sizeof a); long_text(play.r.t, b, sizeof b); snprintf(out, n, "run %d of %d   %s of %s", play.n, play.of, a, b); return 2; }
  if (rec.f) { snprintf(out, n, "recording"); return 1; }
  return 0;
}
void runs_end(void)                                                          /* the window is gone */
{
  if (!finish(NULL) || runs_want || !is_origin()) return;
  if (share.pid) sent(120000);
  printf("sending this run to GitHub...\n"); fflush(stdout); send_(); if (!sent(120000)) printf("that is taking long, and goes on by itself\n");
}
