/* units.c - lengths as exact rationals of a metre. */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pw.h"

static const struct { const char *n; long num, den; } UNIT[] = {
  { "nmi", 1852, 1 }, { "mi", 1609344, 1000 }, { "km", 1000, 1 }, { "mm", 1, 1000 }, { "cm", 1, 100 }, { "um", 1, 1000000 },
  { "nm", 1, 1000000000 }, { "in", 254, 10000 }, { "ft", 3048, 10000 }, { "yd", 9144, 10000 }, { "m", 1, 1 },
  { "'", 3048, 10000 }, { "\"", 254, 10000 },
};

/* an unsigned number: 12  1.5  .5  3/8  3-5/8 */
static const char *number(const char *s, mpq_t out)
{
  mpz_t n, d; int any = 0;
  mpz_init(n); mpz_init_set_ui(d, 1);
  for (; isdigit((unsigned char)*s); s++, any = 1) { mpz_mul_ui(n, n, 10); mpz_add_ui(n, n, *s - '0'); }
  if (*s == '.' && (any || isdigit((unsigned char)s[1])))
    for (s++; isdigit((unsigned char)*s); s++, any = 1) { mpz_mul_ui(n, n, 10); mpz_add_ui(n, n, *s - '0'); mpz_mul_ui(d, d, 10); }
  mpq_set_num(out, n); mpq_set_den(out, d); mpq_canonicalize(out);
  mpz_clear(n); mpz_clear(d);
  return any ? s : NULL;
}

int len_parse(const char *s, const char **end, mpq_t out)
{
  int neg = 0, any = 0; mpq_t a, b;
  mpq_init(a); mpq_init(b); mpq_set_ui(out, 0, 1);
  if (*s == '-' || *s == '+') neg = *s++ == '-';
  for (;;) {
    const char *e = number(s, a), *f; size_t u;
    if (!e) break;
    if (*e == '/' && (f = number(e + 1, b)) && mpq_sgn(b)) { mpq_div(a, a, b); e = f; }
    else if (*e == '-' && isdigit((unsigned char)e[1])) {              /* 3-5/8 */
      mpq_t c; mpq_init(c); f = number(e + 1, b);
      if (f && *f == '/' && (f = number(f + 1, c)) && mpq_sgn(c)) { mpq_div(b, b, c); mpq_add(a, a, b); e = f; }
      mpq_clear(c);
    }
    for (u = 0; u < sizeof UNIT / sizeof *UNIT; u++) if (!strncmp(e, UNIT[u].n, strlen(UNIT[u].n))) break;
    if (u < sizeof UNIT / sizeof *UNIT) { mpq_set_si(b, UNIT[u].num, UNIT[u].den); mpq_canonicalize(b); mpq_mul(a, a, b); e += strlen(UNIT[u].n); }
    mpq_add(out, out, a); s = e; any = 1;
    if (u == sizeof UNIT / sizeof *UNIT) break;                        /* a bare number ends it */
  }
  if (neg) mpq_neg(out, out);
  mpq_clear(a); mpq_clear(b);
  if (end) *end = s;
  return any;
}

double len_d(const char *s, double otherwise)
{
  mpq_t q; double d; const char *e;
  if (!s) return otherwise;
  mpq_init(q); d = len_parse(s, &e, q) && !*e ? mpq_get_d(q) : otherwise; mpq_clear(q);
  return d;
}

void len_short(double m, char *o, size_t n, int feet)
{
  double a = fabs(m);
  if (a < 1e-12) { snprintf(o, n, feet ? "0 ft" : "0 m"); return; }
  if (feet) {
    double in = m / .0254, ain = fabs(in);
    if (ain < 12 - 1e-9) {                                             /* to the 64th, in lowest terms */
      long k = lround(ain * 64), w, f = 64; const char *g = m < 0 ? "-" : "";
      if (ain < 1. / 128 || (ain < 1. / 16 && fabs(ain * 64 - k) > .01)) { snprintf(o, n, "%.3g in", in); return; }
      w = k / 64; k %= 64; while (k && !(k & 1)) { k >>= 1; f >>= 1; }
      if (!k) snprintf(o, n, "%s%ld in", g, w);
      else if (w) snprintf(o, n, "%s%ld-%ld/%ld in", g, w, k, f);
      else snprintf(o, n, "%s%ld/%ld in", g, k, f);
    } else if (ain < 1200) { long t = lround(ain * 10); snprintf(o, n, "%s%ld ft %g in", m < 0 ? "-" : "", t / 120, (t % 120) / 10.); }
    else if (ain < 63360) snprintf(o, n, "%.0f ft", in / 12);
    else snprintf(o, n, "%.*f mi", ain < 633600 ? 2 : ain < 6336000 ? 1 : 0, in / 63360);
  } else if (a < 1e-6) snprintf(o, n, "%.3g nm", m * 1e9);
  else if (a < 1e-3) snprintf(o, n, "%.3g um", m * 1e6);
  else if (a < 1) snprintf(o, n, "%.4g mm", m * 1e3);
  else if (a < 1000) snprintf(o, n, "%.*f m", a < 100 ? 2 : 1, m);
  else snprintf(o, n, "%.*f km", a < 1e4 ? 2 : a < 1e5 ? 1 : 0, m / 1e3);
}

void len_text(double m, char *o, size_t n)
{
  char a[48], b[48];
  len_short(m, a, sizeof a, 0); len_short(m, b, sizeof b, 1);
  snprintf(o, n, "%s  %s", a, b);
}
