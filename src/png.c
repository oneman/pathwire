/* png.c - write a window's pixels (0xRRGGBB) as a PNG. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "pw.h"

static void be(unsigned char *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void chunk(FILE *f, const char *t, const unsigned char *d, uint32_t n)
{
  unsigned char b[8]; uint32_t c;
  be(b, n); memcpy(b + 4, t, 4); fwrite(b, 1, 8, f); if (n) fwrite(d, 1, n, f);
  c = crc32(0, b + 4, 4); if (n) c = crc32(c, d, n);
  be(b, c); fwrite(b, 1, 4, f);
}

int png_write(const char *path, const uint32_t *px, int w, int h)
{
  size_t row = 1 + 3 * (size_t)w, n = row * h, x; int y, ok; uLongf zn = compressBound(n);
  unsigned char *a = malloc(n), *z = malloc(zn), hd[13] = { 0 }; FILE *f = fopen(path, "wb");
  if (!a || !z || !f) { free(a); free(z); if (f) fclose(f); return 0; }
  for (y = 0; y < h; y++) {
    unsigned char *r = a + row * y; *r++ = 0;
    for (x = 0; x < (size_t)w; x++) { uint32_t c = px[(size_t)y * w + x]; *r++ = c >> 16; *r++ = c >> 8; *r++ = c; }
  }
  compress2(z, &zn, a, n, 6);
  fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
  be(hd, w); be(hd + 4, h); hd[8] = 8; hd[9] = 2;
  chunk(f, "IHDR", hd, 13); chunk(f, "IDAT", z, zn); chunk(f, "IEND", NULL, 0);
  ok = !ferror(f); if (fclose(f)) ok = 0;
  free(a); free(z);
  return ok;
}
