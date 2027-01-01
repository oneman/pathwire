/* pw.h - everything pathwire is made of, as C structs.
 *
 * Two kinds of number:
 *   exact   GMP. Lengths are mpq_t rationals of a metre, so 1/8 in is 127/40000 m
 *           and nothing else; places are mpf_t with PREC bits, in degrees and in
 *           earth-centred metres.
 *   double  anything already relative to the eye or to its own object. It is
 *           reached by subtracting exact places, so it is good wherever you look.
 *
 * Axes: earth-centred earth-fixed (x to 0N 0E, z to the north pole). On the
 * ground east, north, up. Inside an object x is its length, y its width, z up,
 * origin at the middle of its footprint.
 */
#ifndef PW_H
#define PW_H
#include <gmp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PREC 256
#define PI 3.14159265358979323846
#define RAD (PI / 180)

typedef struct { double x, y, z; } V3;
static inline V3 v3(double x, double y, double z) { V3 v = { x, y, z }; return v; }
static inline V3 vadd(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline V3 vsub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline V3 vmul(V3 a, double k) { return v3(a.x * k, a.y * k, a.z * k); }
static inline V3 vmad(V3 a, V3 b, double k) { return v3(a.x + b.x * k, a.y + b.y * k, a.z + b.z * k); }
static inline double vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 vcross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
double vlen(V3 a);
V3 vnorm(V3 a);
static inline double clampd(double v, double a, double b) { return v < a ? a : v > b ? b : v; }

/* ---- units.c: exact lengths ---- */
/* "12in" "1/8in" "3-5/8in" "5ft8in" "5'8\"" "1.5km" "2" (metres). 1 = ok, and *end is after it */
int  len_parse(const char *s, const char **end, mpq_t out);
double len_d(const char *s, double otherwise);          /* the same, rounded to a double */
void len_text(double m, char *out, size_t n);           /* both ways: "2.74 m  9 ft 0 in" */
void len_short(double m, char *out, size_t n, int feet);

/* ---- geo.c: the earth ---- */
#define WGS_A 6378137.0                /* equatorial radius, m */
#define WGS_F (1 / 298.257223563)      /* flattening */
#define WGS_B (WGS_A * (1 - WGS_F))    /* polar radius */
#define WGS_E2 (WGS_F * (2 - WGS_F))

typedef struct { mpf_t lat, lon, alt; } Geo;     /* degrees north, degrees east, metres above sea level */
typedef struct { mpf_t x, y, z; } Fix;           /* earth-centred earth-fixed metres */
typedef struct { V3 e, n, u; } Enu;              /* east, north, up at a place */

void geo_start(void);
void geo_init(Geo *g);  void geo_free(Geo *g);  void geo_set(Geo *d, const Geo *s);
void geo_setd(Geo *g, double lat, double lon, double alt);
void fix_init(Fix *f);  void fix_free(Fix *f);
void fix_of_geo(Fix *f, const Geo *g);           /* exact to about PREC bits */
void fix_madd(Fix *f, const Fix *a, V3 d);       /* f = a + d */
V3   fix_sub(const Fix *a, const Fix *b);        /* a - b, subtracted exactly, then rounded */
V3   fix_d(const Fix *a);
V3   ecef(double lat, double lon, double alt);
void geodetic(V3 p, double *lat, double *lon, double *alt);
Enu  enu_at(double lat, double lon);
double geo_dist(double la1, double lo1, double la2, double lo2, double *bearing);  /* along the ellipsoid */
double m_per_lat(double lat);                    /* metres in one degree */
double m_per_lon(double lat);
double meridian_len(void);                       /* all the way round through the poles */
V3   sun_dir(double unixtime);                   /* unit, earth-fixed */

/* ---- data.c: what the ground is like ---- */
enum { C_NONE, C_TREE, C_SHRUB, C_GRASS, C_CROP, C_BUILT, C_BARE, C_SNOW, C_WATER, C_WET, C_MANGROVE, C_MOSS, NCOVER };
typedef struct {
  char name[32];
  int kind, w, h, nmip;                 /* kind 'h' height, 'w' water, 'c' cover, 's' how far out from the beach */
  double lat1, lon0, per, scale;        /* sample i is at (i + .5) / per degrees from the north west corner */
  void *mip[16]; int mw[16], mh[16];
} Layer;
typedef struct { int cls, name, n, lanes, ramp, up, under; float wide; double *pt; double la0, la1, lo0, lo1; } Line;   /* pt: lat lon pairs; lanes > 0: one carriageway, running the way its traffic does; up: it is on a bridge or a bank, see Slab; under: in a tunnel, so not to be seen */
typedef struct {                         /* a building: a footprint and a height */
  const char *name;
  int nring, n, ntri; int *ring; float *pt; unsigned short *tri;   /* east north pairs about the middle */
  double lat, lon, h, r; float base; V3 at; Enu f; int hide;
} Block;
typedef struct { V3 lo, hi; int kid, n; } Node;  /* n > 0: leaf of n blocks from kid */
/* A piece of a bridge, or of the bank up to one: a six sided block. Corners are metres east, north and up from its
   place, 0-3 the top going anticlockwise from above (the right side of the road at its start, then at its end), 4-7
   the bottom under them. Neighbours have the same corners. On a deck or a bank the top is road, a to b its line. */
enum { S_DECK, S_BANK, S_RAIL, S_PIER };
typedef struct {
  double lat, lon, msl; float c[8][3], a[2], b[2], s0, left, right; short kind, cls, lanes, ramp;
  int skip;                              /* 1 << side for the sides nothing can see: 0 right 1 end 2 left 3 start 4 bottom 5 top */
  V3 mid; float r; int of;               /* a ball round it, earth-fixed; which bridge it is part of */
} Slab;
typedef struct { int first, n; double lat, lon, msl, r; V3 at, mid; Enu f; } Bridge;   /* slabs one after another, all with the same place */

enum { MAXLAYER = 256 };
extern Layer layers[MAXLAYER]; extern int nlayers;
extern Line *lines; extern int nlines; extern const char **line_names;
extern Block *blocks; extern int nblocks; extern Node *nodes; extern int *block_order;
int    slab_under(V3 at, V3 way, double *t);         /* the nearest top a ray from at meets, t of its way along; -1 none */
int    deck_top(double lat, double lon, double *h, V3 *n);   /* how high the topmost road on a bridge or a bank is there, and which way it faces; 0 = none */
#define UP 3.5f                          /* roads on bridges are drawn up there while a pixel is no more than this many m, from further off flat on the ground; as in world.comp */
extern Slab *slabs; extern int nslabs; extern Bridge *bridges; extern int nbridges; extern Node *slab_nodes; extern int *slab_order;
int    data_load(const char *dir);
double ground(double lat, double lon, double res);     /* height, m; res: how fine you need it, m */
double shore_at(double lat, double lon);  double water_at(double lat, double lon, double res);   /* 0..1 */
int    cover_at(double lat, double lon, double res);
int    surveyed(double lat, double lon);
float  noise2(double x, double y);                     /* 0..1, smooth, one bump a unit; in render.c */
void   blocks_settle(void);                            /* put each building on the ground */
void   block_triangulate(Block *b);

/* ---- trees.c ---- */
typedef struct { double lat, lon; float h, r, turn; int kind; } Tree;
void   trees_start(void);
int    trees_in(double lat0, double lon0, double dla, double dlo, Tree **out);
double canopy(double la, double lo, double res);
void clearings(const float *seg, int n, double mx, double my, int m, unsigned char *clear);
int    tree_mesh(int kind, float (**v)[3], uint32_t **info);

/* ---- ent.c: what is on it ---- */
enum { P_BOX, P_TAPER, P_CYL, P_BALL, P_PRISM, P_BOARD, P_LOFT };
enum { M_PLAIN, M_STEEL, M_BRICK, M_CONCRETE, M_ASPHALT, M_WOOD, M_GLASS, M_WINDOWS, M_MARBLE, M_RUBBER, M_PAPER, M_LATTICE, M_BOARDS, M_SHINGLES, M_SASH, M_LEAVES, M_GLOW, NMAT };     /* boards: weatherboarding; sash: a window with its frame, panes and all */
extern const char *const MAT_NAME[NMAT];
typedef struct {
  int kind, mat, rule;                   /* rule: 1 inches in 1/16, 2 millimetres, 3 yards painted across a field */
  uint32_t color, ink; double narrow;     /* narrow: a board's letters this much narrower than usual, 0 as usual */
  mpq_t qp[3], qs[3], qt[2];             /* exact: place of the middle of the base, size, size of the top */
  double p[3], s[3], t[2];               /* the same, rounded */
  double yaw, pitch, roll;
  int n, ntri; double *poly; unsigned short *tri;   /* prism outline, x y pairs, counter-clockwise; the bottom one of a loft */
  double *top; int ntop; unsigned short *ttri;      /* loft: the top outline, corner for corner with the bottom one */
  char axis; char *text;                 /* which way a cylinder, prism or loft runs: x y z; board text, @ = the entity's own */
  V3 bx, by, bz, lo, hi, mid; double rad;   /* turned axes; a box and a ball round it, in the object's axes */
} Part;
typedef struct {
  char name[32], *about; Part *part; int *ord, npart, level; char *text;   /* ord: the parts, those that stand together next to each other; level: stands upright whatever the slope */
  char *src; int std;                    /* the lines it was made from; std: from world/standard.cfg */
  uint32_t main;                         /* the colour most of it is: what color= changes */
  double lo[3], hi[3], r;
} Def;
typedef struct { char *k, *v; } KV;
typedef struct {
  char name[48]; int def, nkv; KV *kv;   /* every fact about it lives in kv; the rest is worked out from it */
  Geo geo; Fix fix; int agl;             /* agl: alt is above the ground, not the sea */
  double yaw, pitch, roll, sc[3], show, clear, gz; uint32_t color; int hascolor, hide, close;      /* close: trees may stand in its circle, up to its parts */
  const char *label, *text;
  char *a, *b; int link;                 /* a link joins two others */
  V3 bx, by, bz, mid; double r;          /* earth-fixed axes; middle from fix; radius */
  V3 rel;                                /* fix - eye, this frame */
  unsigned round;                        /* when it was last worked out */
} Ent;
extern Def *defs; extern int ndefs;
extern Ent *ents; extern int nents, sel;
extern int ents_version;
int  def_find(const char *n);  int ent_find(const char *n);
const char *ent_get(const Ent *e, const char *k);
void ent_put(Ent *e, const char *k, const char *v);
void ent_work_out(Ent *e);  void ents_work_out(void);
int  ent_new(const char *def, const char *name);
void ent_del(int i);  void ents_clear(void);
Part *part_parse(int argc, char **argv, char *err, size_t nerr);
Def *def_begin(const char *name, const char *about);
void def_add(Def *d, Part *p);  void def_end(Def *d);  int def_use(Def *d, int argc, char **argv, char *err, size_t nerr);
void part_turn(Part *p);  void part_outline(Part *p, double *r, double *top, int n);  void parts_stand(Def *d, int from, const double at[3], double yaw);  int color_of(const char *s, uint32_t *c);  uint32_t material_color(int mat);
/* ---- house.c ---- */
int def_house(Def *d, int argc, char **argv, char *err, size_t nerr);  int def_fence(Def *d, int argc, char **argv, char *err, size_t nerr);  int def_chimney(Def *d, int argc, char **argv, char *err, size_t nerr);
void board_fit(const Part *p, const Ent *e, double *w, int *cols, int *rows, const char **text);

/* ---- render.c ---- */
typedef struct {
  Geo at; double up, dist, az, tilt, fov;    /* what is looked at, how far above the ground it is, and from where */
  int walk;                                  /* the eye is at `at`, up above it, looking az, tilt */
  int glide; double ground;                  /* glide: use this for the height of the ground there, not the bumps themselves */
} Cam;
extern Cam cam;
typedef struct {                             /* one frame's view, worked out from cam */
  Fix eye, focus; V3 r, u, f, eyed; double fx, fy, cx, cy, eyealt, eyelat, eyelon, ground, near;
  int w, h; V3 sun; double sunaz, sunel; Enu enu;
} View;
extern View view;
typedef struct { int kind, i; double lat, lon, alt, dist; V3 rel; } Pick;   /* kind 0 sky 1 ground 2 entity 3 block 4 bridge */
void render_start(int threads);
void view_set(int w, int h);
int  render(uint32_t *out, int w, int h, int stride, int reset);  /* returns samples so far */
void render_fast(uint32_t *out, int w, int h, int stride, int less, double ms);
double render_less_cost(int from, int to);
int  render_holes(void);
int  render_slow(uint32_t *out, int w, int h, int stride, int reset, double ms);
int  pick(double x, double y, int w, int h, Pick *p);   /* window pixels, last frame */
int  project(V3 rel, double *x, double *y);             /* eye-relative to view pixels; 0 = behind */
void ground_changed(void);
extern double render_ms, render_shade_ms; extern int render_tris, render_patches, render_pending;

void parallel(int n, void (*f)(int i, int thread));      /* f for every i below n, on every core */
int  ground_lines(double lat0, double lon0, double dla, double dlo, float **seg, int **cell);
extern double grid_lat, grid_lon;

/* ---- rt.c: the same picture by ray tracing, on a graphics card that can. render(), render_fast() and pick() use it when rt_on ---- */
extern int rt_on; extern char rt_name[256], rt_note[200]; extern double rt_ms, rt_cpu_ms, rt_scale;   /* what the last frame took on the card, and here; how much of the window's width was worked out */
int  rt_start(void *xcb, uint32_t win, int must);        /* win 0: no window. must: say why not, and use the processor's Vulkan if that is all there is */
int  rt_frame(int w, int h, int less, double ms, int show);    /* one while moving; returns how much ground is still to come */
int  rt_ready(int wait);                                /* after rt_start: 1 once it can draw, 0 not yet, -1 it cannot after all */
int  rt_lost(void);                                     /* the graphics card is gone */
double rt_less_cost(int from, int to);                  /* how much longer a frame takes at one sharpness than at another */
int  rt_still(int w, int h, int show);                   /* another of the same view, for the average; returns how many so far */
void rt_again(int w, int h);                             /* only the writing has changed */
void rt_read(uint32_t *out, int stride);
int  rt_holes(void);  int rt_sea(void);
int  rt_pick(double x, double y, int w, int h, Pick *p);
void rt_ground_changed(void);
uint32_t *rt_over(int w, int h);                         /* clear glass to write on */
void rt_stop(void);
extern int *over_lo, *over_hi;                           /* what has been written on in each row of it, NULL for none */

/* ---- pathwire_drm.c: the screen itself and no window. This is between it and rt.c, when that is built with PW_DRM ---- */
enum { SHEETS = 3 };                                     /* one on the screen, one about to be, one being drawn */
int  screen_layouts(uint64_t *mod, int room);            /* the ways (DRM format modifiers) a picture can lie in the card's memory and the screen can still read it. 0: none, copy it */
int  screen_offer(int i, int w, int h, int fd, uint32_t off, uint32_t pitch, uint64_t mod);      /* picture i, as a dma-buf, which is the screen's to close. 0: it will not do */
int  screen_sheet(int direct);                           /* one that is not in use; waits for it. -1: there will be none */
void screen_show(int i, int direct, int card);           /* it is next. card: when rt_done says that it is finished */
void screen_quiet(void);                                 /* wait until nothing is on its way to the screen */
int  rt_done(int i, const uint32_t **px);

/* ---- touch.c: what lies on what ---- */
int  ent_top(const Ent *e, double lat, double lon, double want, double *h, V3 *n);    /* how high the top of e is there, or whichever surface is nearest to want, m above the sea, and which way it faces; 0 = it is not there */
int  roof_top(double lat, double lon, double *h);                        /* the same for the plain buildings */
void lay(Ent *e);                                                        /* e has just been put at the cursor: rest it on what is there */
int  slide(int i, double x0, double y0, double x1, double y1);           /* move ents[i] as far as the cursor went, over what is under it */
void set_down(Ent *e);  int slide_over(int i, double x0, double y0, double x1, double y1);      /* the same two, on bridges as well */

/* ---- keep.c: what you place stays ---- */
typedef struct Base Base;
extern int keeping;                                /* a window is open: keep by itself. Else only when told to. */
extern int keep_reading;                           /* what was kept is being put back */
void keep_open(const char *name);                  /* this world has just been loaded: remember how it came, and put back what was placed in it */
void keep_saved(const char *path);                 /* this file now holds the world as it is */
void keep_later(void);  void keep_tick(void);      /* something changed; is it time to write it down */
int  keep_now(int always);
void keep_aside(void);  void keep_clear(void);     /* put what is kept in another file, now or before it is next written over */
int  keep_orphan(int argc, char **argv);           /* a line that makes no sense now, but may later: do not lose it */
const char *keep_name(void);
Base *keep_which(void);  void keep_use(Base *b);
const char *keep_path(const Base *b);              /* its file, in full */
int  keep_mine(Base *b);                           /* 0: another window has it */
void keep_moved(void);                             /* what was placed is in a run now */

/* ---- runs.c: every run of the origin player, and the world they add up to ---- */
extern int runs_want;                              /* 1 record though there is no window, -1 do not record at all */
extern int runs_bare;                              /* the world's file alone, without its runs */
void runs_open(Base *b, const char *world);        /* its file has just been read: do what was done in its runs */
void runs_saved(Base *b);  const char *runs_last(const char *world);  void runs_inside(const char *id);
void runs_tick(double dt);  void runs_look(void);  void runs_end(void);
int  runs_recording(void);  int runs_playing(void);  int runs_say(char *out, size_t n);
int  runs_find(const char *s, int zero);  void runs_list(void);
void runs_play(int n, double speed);  void runs_frame(double dt);  void runs_stop(void);
int  runs_said(const char *to, const char *text, const char *when, const char *card);    /* 1: it is in the run, and goes to GitHub with it */
void runs_rewind(int n);  void runs_savepoint(const char *name);  void runs_origin(const char *s);

/* ---- guide.c: a thing that leads you somewhere ---- */
extern int guide_asked;                            /* somebody said guide or follow: with --bare nothing leads before that */
extern double guide_near;                          /* the eye has to see things this near, whatever its height */
void guide_frame(double dt);                       /* once a frame, after everything else that moves you */
int  guide_leading(void);  int guide_riding(void); /* which entity is leading, -1 none; is it taking you along */
int  guide_say(char *out, size_t n);               /* where to, and how far */
void guide_ride(int on);

/* ---- chat.c: what you type in the box at the bottom, t: commands, and all else is for Claude ---- */
extern int chat_open;
void chat_open_(void);  void chat_say(const char *text);
int  chat_fits(const char *text);                  /* is this something pathwire can do as it stands? */
double chat_near(double near);                     /* how near the eye has to see, so as to see a sheet that hangs in front of it */
char *chat_cards(void);                            /* everything said that is in the world, as the commands that put it there */
void chat_key(int sc, int shift, int ctrl);  void chat_draw(uint32_t *fb, int w, int h);     /* these two are in con.c, with the letters */

/* ---- cmd.c: everything that can be done, as commands ---- */
typedef struct { const char *name; double v, lo, hi; const char *about; } Var;
enum { V_GRID, V_ROADS, V_BLOCKS, V_LABELS, V_SHADOW, V_FULLBRIGHT, V_WIRE, V_AA, V_FOV, V_HUD, V_RELIEF, V_AIR, V_FAST, V_SPEED, V_CONSCALE, V_GLIDE, V_TREES, V_HIDRAW, V_MOUSE, V_SOUND, V_WIND, V_SEA, V_SWELL, V_INVERT, V_POINTER, NVAR };
int eastern(double utc);
extern int shooting;
extern Var vars[];
#define VAR(i) (vars[i].v)
extern double sea_time, world_time, time_scale; extern int sun_fixed; extern double sun_az, sun_el;
extern int quit, dirty;
extern double mouse_x, mouse_y; extern int win_w, win_h;
void cmd_start(void);
void cmd(const char *line);             /* run one line, as if typed */
void cmdf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int  cmd_split(char *s, char **argv);   /* into words, 420 at most; it writes over s */
char *cmd_end(char *s);
int  cmd_known(const char *name);  int cmd_place(const char *s);      /* is there a command, or a place, called that? */
int  cmd_file(const char *path);
void cmd_text(const char *text);        /* many lines, as if from a file */
double eye_up(const char *s, double lat, double lon);
void cmd_hush(int on);                  /* until it is off again, commands change the world without a word, or an undo; then it is worked out once */
const char *cmd_find(const char *path, char *p, size_t n);      /* its whole path, NULL if there is none */
void cmd_key(const char *key, int down);
int  cmd_holds(const char *key);         /* 1 if the key is bound to something that lasts while it is down */
void cmd_frame(double dt);
void cmd_live(void);                    /* from here on movement glides; before that everything happens at once */
double run_secs(void);                  /* since pathwire was started */
void pointer_draw(uint32_t *px, int w, int h);      /* where the mouse is: ours, as the screen's own is hidden over the picture */
void cmd_let_go(double since);          /* the mouse has stopped dragging, since seconds after it last moved: coast */
extern int boost;                       /* shift is held: go faster */
int  cmd_complete(const char *s, char *out, size_t n);
void world_text(char **out, size_t *n);
void word_write(FILE *f, const char *s);           /* quoted if it has to be */
void ent_write(FILE *f, const Ent *e);             /* the line that makes it again */
void mp_text(const mpf_t v, int places, char *out, size_t n);
extern int con_open, con_mute;          /* con_mute: say nothing */
void con_print(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void con_key(int sc, int shift, int ctrl);  /* set 1 scancode */
void con_page(int d);
void con_draw(uint32_t *fb, int w, int h);
void hud_draw(uint32_t *fb, int w, int h, int samples);

/* ---- sound.c: what you would hear where the eye is ---- */
int  sound_start(void);  void sound_stop(void);          /* the player, PipeWire; 0: there is none */
void sound_hear(double dt);                              /* look round and set how loud each kind of thing is */
void sound_make(float *lr, int n);                       /* n samples, left and right */
int  sound_wav(const char *path, double secs);
void sound_say(void);  const char *sound_state(void);

/* ---- png.c ---- */
int png_write(const char *path, const uint32_t *px, int w, int h);
#endif
