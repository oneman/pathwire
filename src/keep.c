/* keep.c - what you place stays where you put it.
 *
 * The file a world is loaded from is left alone. Next to it, in NAME.placed.cfg,
 * is what has been done to it since: what was added, changed or taken away, as
 * commands. That is written a moment after every change and when the window
 * closes, and read back after the world. So the world can be brought up to date
 * under the things placed in it.
 *
 * What the origin player does is not kept here but in their runs, which are part
 * of the world itself; see runs.c.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
#include "pw.h"

struct Base {                              /* a world as its file has it */
  char *name, path[1100];                  /* as it was asked for, and in full */
  char **ent, **line; int n;               /* its things: their names, and the lines that make them */
  char **def, **src; int ndef;
  char **lost; int nlost;                  /* lines of ours that make no sense at the moment */
  char *last; int lock;                    /* what was last written; -1 no lock yet, -2 another pathwire has it */
  Base *next;
};
static Base *bases, *base; int keeping, keep_reading; static double due; static int aside;

static int by_itself(void) { return keeping && runs_want >= 0 && !runs_bare; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void beside(const Base *b, const char *what, char *out, size_t n) { size_t l = strlen(b->path); if (l > 4 && !strcmp(b->path + l - 4, ".cfg")) l -= 4; snprintf(out, n, "%.*s.%s", (int)l, b->path, what); }
static char *line_of(const Ent *e) { char *t; size_t n; FILE *f = open_memstream(&t, &n); ent_write(f, e); fclose(f); return t; }
static void drop(char ***a, int *n) { int i; for (i = 0; i < *n; i++) free((*a)[i]); free(*a); *a = NULL; *n = 0; }
static void push(char ***a, int *n, char *s) { *a = realloc(*a, (*n + 1) * sizeof **a); (*a)[(*n)++] = s; }

static void snapshot(Base *b)
{
  int i, n = b->n;
  drop(&b->ent, &n); drop(&b->line, &b->n); n = b->ndef; drop(&b->def, &n); drop(&b->src, &b->ndef);
  for (i = 0; i < nents; i++) { n = b->n; push(&b->ent, &n, strdup(ents[i].name)); push(&b->line, &b->n, line_of(&ents[i])); }
  for (i = 0; i < ndefs; i++) if (!defs[i].std && defs[i].src) { n = b->ndef; push(&b->def, &n, strdup(defs[i].name)); push(&b->src, &b->ndef, strdup(defs[i].src)); }
}

static int locked(Base *b)                 /* two windows on one world would write over each other */
{
  char p[1200]; if (b->lock != -1) return b->lock != -2;
  beside(b, "placed.lock", p, sizeof p); b->lock = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0644); if (b->lock < 0) { b->lock = -1; return 1; }      /* writing will say what is wrong */
  if (flock(b->lock, LOCK_EX | LOCK_NB) && errno == EWOULDBLOCK) { close(b->lock); b->lock = -2; con_print("another pathwire has this world open, so what you place in this one will not be kept"); return 0; }
  return 1;
}

static int seek(char **a, int n, const char *s, int from)      /* they are nearly always in the same order */
{
  int i, k; for (k = 0; k < n; k++) { i = from + k; if (i >= n) i -= n; if (!strcasecmp(a[i], s)) return i; }
  return -1;
}

/* the commands that make the world as it is out of the world as it came; how many things of ours there are */
static int ours(const Base *b, char **out)
{
  size_t z; FILE *f = open_memstream(out, &z); char *was = calloc(b->n + 1, 1), *add = NULL; size_t za; FILE *g = open_memstream(&add, &za); int i, k = -1, n = 0, left = 0;     /* was: 1 there and the same, 2 there but changed */
  for (i = 0; i < nents; i++) {
    char *l = line_of(&ents[i]); int j = seek(b->ent, b->n, ents[i].name, k + 1);
    if (j >= 0) { k = j; left++; was[j] = strcmp(b->line[j], l) ? 2 : 1; }
    if (j < 0 || was[j] == 2) { fputs(l, g); n++; }
    free(l);
  }
  fclose(g);
  if (b->n && !left) fputs("clear\n", f); else for (i = 0; i < b->n; i++) if (was[i] != 1) { fputs("del ", f); word_write(f, b->ent[i]); fputc('\n', f); }
  for (i = 0; i < ndefs; i++) if (!defs[i].std && defs[i].src) { int j = seek(b->def, b->ndef, defs[i].name, 0); if (j < 0 || strcmp(b->src[j], defs[i].src)) fputs(defs[i].src, f); }
  fputs(add, f); for (i = 0; i < b->nlost; i++) fputs(b->lost[i], f);
  free(add); free(was); fclose(f);
  return n + b->nlost;
}

int keep_now(int always)                   /* always: even if nothing seems to have changed. How many things are kept, -1 if they could not be */
{
  char *t, p[1200], q[1200]; int n, ok; FILE *f;
  if (runs_recording()) { runs_look(); due = 0; return 0; }                /* it is all in the run */
  if (!always && !(due && by_itself())) return 0;
  due = 0; if (!base) { if (always) con_print("this world has no file to keep things beside; save it first: save world/NAME.cfg"); return -1; }
  if (!locked(base)) return -1;
  n = ours(base, &t); if (base->last && !strcmp(base->last, t)) { free(t); aside = 0; return n; }
  if (aside) keep_aside();
  beside(base, "placed.cfg", p, sizeof p); beside(base, "placed.new", q, sizeof q);
  if (!*t) ok = !unlink(p) || errno == ENOENT;
  else if ((ok = (f = fopen(q, "wb")) != NULL)) {                                    /* all of it or none of it, whatever happens in between */
    fprintf(f, "// what was placed in %s. pathwire writes this file itself and reads it after the world.\n", base->name); fputs(t, f);
    ok = !fflush(f) && !fsync(fileno(f)); if (ferror(f)) ok = 0; if (fclose(f)) ok = 0; if (ok) ok = !rename(q, p); else unlink(q);
  }
  if (!ok) { con_print("cannot keep what you placed: %s: %s", p, strerror(errno)); free(t); return -1; }
  free(base->last); base->last = t;
  return n;
}
void keep_later(void) { due = now(); }
void keep_tick(void) { if (due && by_itself() && now() - due > .3) keep_now(0); }

static Base *base_at(const char *name, const char *path)
{
  Base *b; char *n = strdup(name); for (b = bases; b && strcmp(b->path, path); b = b->next) ;
  if (!b) { b = calloc(1, sizeof *b); snprintf(b->path, sizeof b->path, "%s", path); b->lock = -1; b->next = bases; bases = b; }
  free(b->name); b->name = n;
  return b;
}

void keep_open(const char *name)
{
  char *full = realpath(name, NULL), p[1200]; int n; char *t;
  if (!full) { snprintf(p, sizeof p, "%s/%s", getenv("PATHWIRE") ? getenv("PATHWIRE") : ".", name); full = realpath(p, NULL); }
  base = NULL; due = 0; aside = 0; if (!full) return;
  base = base_at(name, full); free(full); drop(&base->lost, &base->nlost); runs_open(base, base->path); snapshot(base); free(base->last); base->last = NULL;
  beside(base, "placed.cfg", p, sizeof p);
  if (by_itself()) locked(base);
  if (runs_bare || access(p, R_OK)) { base->last = strdup(""); return; }
  keep_reading = 1; cmd_file(p); keep_reading = 0;
  n = ours(base, &t); free(t); if (n) con_print("%d thing%s placed earlier %s back where you left %s", n, n == 1 ? "" : "s", n == 1 ? "is" : "are", n == 1 ? "it" : "them");
}

void keep_saved(const char *path)
{
  char *full = realpath(path, NULL); if (!full) return;
  if (!base || !strcmp(base->path, full)) { base = base_at(base ? base->name : path, full); snapshot(base); runs_saved(base); free(base->last); base->last = NULL; if (locked(base)) keep_now(1); }
  free(full);
}

void keep_aside(void)
{
  char p[1200], q[1200], w[64]; time_t t = time(NULL); struct tm tm; aside = 0; if (!base) return;
  if (!locked(base)) return;
  beside(base, "placed.cfg", p, sizeof p); localtime_r(&t, &tm); strftime(w, sizeof w, "placed-%Y%m%d-%H%M%S.cfg", &tm); beside(base, w, q, sizeof q); if (!rename(p, q)) con_print("what was placed is still in %s", q);
  free(base->last); base->last = NULL;
}

void keep_clear(void) { keep_now(0); aside = !runs_recording(); }
void keep_moved(void) { char p[1200]; if (!base) return; beside(base, "placed.cfg", p, sizeof p); if (!access(p, F_OK)) { keep_aside(); con_print("and it is part of this run now"); } }

int keep_orphan(int argc, char **argv)
{
  char *t; size_t n; FILE *f; int i; if (!keep_reading || !base) return 0;
  f = open_memstream(&t, &n); for (i = 0; i < argc; i++) { char *v = i ? strchr(argv[i], '=') : NULL; if (i) fputc(' ', f); if (v) { fprintf(f, "%.*s=", (int)(v - argv[i]), argv[i]); word_write(f, v + 1); } else word_write(f, argv[i]); }
  fputc('\n', f); fclose(f); push(&base->lost, &base->nlost, t);
  return 1;
}
const char *keep_name(void) { return base ? base->name : NULL; }
Base *keep_which(void) { return base; }
const char *keep_path(const Base *b) { return b->path; }
int keep_mine(Base *b) { return locked(b); }
void keep_use(Base *b) { if (b != base) { keep_now(0); base = b; aside = 0; } keep_later(); }
