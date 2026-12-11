// Text in Desert Strike's menu font (see uifont.h).
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uifont.h"
#include "font5x7.h"

// the font from strike_ui.bin: 16x16 cells, two bits per pixel (0 clear, 1 bright, 2 mid, 3 dark),
// leftmost pixel in the top bits; x0 / w: the columns a glyph covers (for proportional spacing)
typedef struct { uint8_t x0, w; uint32_t row[16]; } DsGlyph;
static char DSFONT_CHARS[65];
static DsGlyph kDsFont[64];
static int16_t* s_click;
static int s_clickN, s_clickRate;

static uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

bool uifont_load(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  static uint8_t d[1 << 20];
  size_t n = fread(d, 1, sizeof(d), f);
  fclose(f);
  if (n < 13 || memcmp(d, "SUI1", 4)) return false;
  size_t p = 4;
  int nc = d[p++];
  if (nc > 64 || p + nc + (size_t)nc * 66 + 8 > n) return false;
  memcpy(DSFONT_CHARS, d + p, nc);
  DSFONT_CHARS[nc] = 0;
  p += nc;
  for (int i = 0; i < nc; i++, p += 66) {
    kDsFont[i].x0 = d[p];
    kDsFont[i].w = d[p + 1];
    for (int r = 0; r < 16; r++) kDsFont[i].row[r] = rd32(d + p + 2 + 4 * r);
    if (kDsFont[i].x0 + kDsFont[i].w > 16) { DSFONT_CHARS[0] = 0; return false; }
  }
  int rate = (int)rd32(d + p), ns = (int)rd32(d + p + 4);
  p += 8;
  if (ns > 0 && ns < 200000 && rate > 0 && p + (size_t)ns * 2 <= n) {
    free(s_click);
    s_click = malloc((size_t)ns * 2);
    if (s_click) {
      for (int i = 0; i < ns; i++) s_click[i] = (int16_t)(d[p + 2 * i] | d[p + 2 * i + 1] << 8);
      s_clickN = ns;
      s_clickRate = rate;
    }
  }
  return true;
}

const int16_t* uifont_click(int* samples, int* rate) {
  *samples = s_clickN;
  *rate = s_clickRate;
  return s_click;
}

#define GAP 1      // between letters (font pixels)
#define SPACE 6    // a space

static int glyph_index(int c) {
  const char* p = c ? strchr(DSFONT_CHARS, c) : NULL;
  return p ? (int)(p - DSFONT_CHARS) : -1;
}

static void blend(uint32_t* d, uint32_t s) {
  int a = s >> 24;
  if (a == 255) { *d = s; return; }
  if (!a) return;
  uint32_t o = *d;
  int oa = o >> 24;
  int r = ((s & 255) * a + (o & 255) * (255 - a)) / 255;
  int g = (((s >> 8) & 255) * a + ((o >> 8) & 255) * (255 - a)) / 255;
  int b = (((s >> 16) & 255) * a + ((o >> 16) & 255) * (255 - a)) / 255;
  int na = a + oa * (255 - a) / 255;
  *d = (uint32_t)(r | g << 8 | b << 16 | na << 24);
}

// font pixels (fx, fy) to (fx + n, fy + n) from (x, y), at hs / 2 canvas pixels each
static void dot(uint32_t* cv, int cw, int ch, int x, int y, int fx, int fy, int n, int hs, uint32_t c) {
  int x0 = x + fx * hs / 2, x1 = x + (fx + n) * hs / 2, y0 = y + fy * hs / 2, y1 = y + (fy + n) * hs / 2;
  for (int j = y0; j < y1; j++) {
    if (j < 0 || j >= ch) continue;
    for (int i = x0; i < x1; i++)
      if (i >= 0 && i < cw) blend(&cv[j * cw + i], c);
  }
}

// the font's three shades of a colour: bright, mid, dark
static uint32_t shade(uint32_t c, int v) {
  static const int k[4] = {0, 256, 160, 80};
  int r = (int)(c & 255) * k[v] >> 8, g = (int)((c >> 8) & 255) * k[v] >> 8, b = (int)((c >> 16) & 255) * k[v] >> 8;
  return (uint32_t)(r | g << 8 | b << 16) | (c & 0xff000000u);
}

static int char_advance(int c) {
  if (c == ' ') return SPACE;
  int gi = glyph_index(c);
  if (gi >= 0) return kDsFont[gi].w + GAP;
  return 10 + 2 * GAP;  // 5x7 at twice the size
}

int uifont_width(const char* s, int hs) {
  int w = 0;
  for (; *s; s++) w += char_advance(toupper((unsigned char)*s));
  return w > 0 ? (w - GAP) * hs / 2 : 0;
}

int uifont_draw(uint32_t* cv, int cw, int ch, int x, int y, int hs, uint32_t rgba, const char* s) {
  const uint32_t shadow = 0xc8000000u;  // black, alpha 200
  for (int pass = 0; pass < 2; pass++) {
    int adv = 0;  // font pixels so far
    for (const char* p = s; *p; p++) {
      int c = toupper((unsigned char)*p);
      int gi = c == ' ' ? -1 : glyph_index(c);
      if (c == ' ') {
      } else if (gi >= 0) {
        int x0 = kDsFont[gi].x0;
        for (int r = 0; r < 16; r++) {
          uint32_t row = kDsFont[gi].row[r];
          for (int b = 0; b < kDsFont[gi].w; b++) {
            int v = (row >> (2 * (15 - (x0 + b)))) & 3;
            if (!v) continue;
            if (pass == 0) dot(cv, cw, ch, x, y, adv + b + 1, r + 1, 1, hs, shadow);
            else dot(cv, cw, ch, x, y, adv + b, r, 1, hs, shade(rgba, v));
          }
        }
      } else {
        if (c < 32 || c > 95) c = '?';
        const uint8_t* g = kFont[c - 32];
        for (int r = 0; r < 7; r++)
          for (int b = 0; b < 5; b++)
            if (g[r] & (16 >> b)) {
              int fx = adv + b * 2, fy = 1 + r * 2;
              if (pass == 0) dot(cv, cw, ch, x, y, fx + 1, fy + 1, 2, hs, shadow);
              else dot(cv, cw, ch, x, y, fx, fy, 2, hs, rgba);
            }
      }
      adv += char_advance(c);
    }
    if (pass == 1) return x + adv * hs / 2;
  }
  return x;
}
