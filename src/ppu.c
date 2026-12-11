// SNES picture processing unit: registers and a scanline renderer (BG modes 0-7 with Mode 7,
// sprites, windows, colour math, mosaic, brightness). Each line can be drawn wider than the
// original 256 pixels (16:9 extended view): the backgrounds simply continue from video memory, and
// sprites that the game places just past the screen edge show in the extra area.
#include <string.h>
#include "snes.h"
#include "cpu_rt.h"  // RD

#define P g_m.ppu

uint32_t g_fb[PPU_FB_H * PPU_FB_W];
uint32_t g_fbBg[PPU_FB_H * PPU_FB_W];
uint8_t g_sprMask[PPU_FB_H * PPU_FB_W];
int16_t g_lineScroll[PPU_FB_H];
int16_t g_lineScrollY[PPU_FB_H];
PpuEnh g_ppuEnh;

static uint32_t s_rgb[32768];  // BGR555 -> XRGB8888
static bool s_lutReady;

// ------------------------------------------------------------------ registers
// Widescreen (extended view): the games only keep the 256 pixels they show up to date, so what lies
// beyond them in a tilemap is unloaded map, or old map from where the camera was before (the tilemap
// wraps around). Each background's scroll is followed without wrapping (per line, so split screens
// work), giving every tile on screen a world position. A tilemap entry remembers the world position
// it was last shown at in the normal picture, and is drawn in the extra side areas only when it sits
// at that same world position there. An entry the game has written but not yet shown (the map it
// streams in just ahead of the camera) is taken to belong where it first shows up in a side area.
#define SEEN_NONE ((int32_t)0x80808080)
#define SEEN_FRESH ((int32_t)0x80808081)
static int32_t s_seenX[0x8000], s_seenY[0x8000];
static int32_t s_worldX[4][PPU_FB_H + 2], s_worldY[4][PPU_FB_H + 2];  // unwrapped scroll per line
static int16_t s_prevH[4][PPU_FB_H + 2], s_prevV[4][PPU_FB_H + 2];   // scroll registers last frame
static uint8_t s_worldOk[4][PPU_FB_H + 2];
static int s_lastLine[4] = {-9, -9, -9, -9}, s_lastH[4], s_lastV[4];  // previous line drawn, this frame

// Look-ahead (lookahead.c): tilemap entries the game would write if the camera were further to
// the side, with the world position (as s_seenX / s_seenY) each one belongs to.
static uint16_t s_la[0x8000];
static int32_t s_laX[0x8000], s_laY[0x8000];

static void seen_clear(void) {
  memset(s_seenX, 0x80, sizeof(s_seenX));
  memset(s_seenY, 0x80, sizeof(s_seenY));
  memset(s_laX, 0x80, sizeof(s_laX));
}

static int near_mod(int v, int m, int center) {  // the value = v (mod m) nearest to center
  int d = ((v - center) % m + m) % m;
  if (d >= m / 2) d -= m;
  return center + d;
}

void ppu_la_put(uint16_t vaddr, uint16_t entry) {
  vaddr &= 0x7fff;
  int mode = P.bgmode & 7;
  if (mode == 7) return;
  for (int n = 0; n < 4; n++) {
    uint8_t sc = P.bgsc[n];
    int base = (sc & 0xfc) << 8, wide = sc & 1, tall = (sc >> 1) & 1;
    int words = 0x400 << (wide + tall);
    if (vaddr < base || vaddr >= base + words) continue;
    int li = 113;  // the middle of the picture, as drawn last frame
    if (!s_worldOk[n][li]) continue;
    bool bigY = (P.bgmode & (0x10 << n)) != 0, bigX = bigY || mode == 5 || mode == 6;
    int tsx = bigX ? 16 : 8, tsy = bigY ? 16 : 8;
    int o = vaddr - base;
    int c = o & 31, r = (o >> 5) & 31;
    if (wide && (o & 0x400)) c += 32;
    if (tall && (o & (wide ? 0x800 : 0x400))) r += 32;
    int mw = wide ? 64 : 32, mh = tall ? 64 : 32;
    int cc = (s_worldX[n][li] + 128) >> (tsx == 16 ? 4 : 3);
    int cr = (s_worldY[n][li] + 112) >> (tsy == 16 ? 4 : 3);
    s_la[vaddr] = entry;
    s_laX[vaddr] = near_mod(c, mw, cc);
    s_laY[vaddr] = near_mod(r, mh, cr);
    return;
  }
}

void ppu_reset(void) {
  seen_clear();
  memset(s_worldOk, 0, sizeof(s_worldOk));
  memset(&P, 0, sizeof(P));
  P.inidisp = 0x80;
  if (!s_lutReady) {
    for (int c = 0; c < 32768; c++) {
      int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
      r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
      s_rgb[c] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
    }
    s_lutReady = true;
  }
}

void ppu_frame_start(void) { P.mosaicStart = 1; }

void ppu_latch_counters(void) {
  P.hcount = (uint16_t)(g_m.hpos / 4);
  P.vcount = (uint16_t)g_m.line;
  P.latched = 1;
}

static uint16_t vram_remap(uint16_t a) {
  switch ((P.vmain >> 2) & 3) {
    case 1: return (uint16_t)((a & 0xff00) | ((a & 0x1f) << 3) | ((a >> 5) & 7));
    case 2: return (uint16_t)((a & 0xfe00) | ((a & 0x3f) << 3) | ((a >> 6) & 7));
    case 3: return (uint16_t)((a & 0xfc00) | ((a & 0x7f) << 3) | ((a >> 7) & 7));
    default: return a;
  }
}

static void vram_inc(void) {
  static const int kInc[4] = {1, 32, 128, 128};
  P.vaddr = (uint16_t)(P.vaddr + kInc[P.vmain & 3]);
}

static void update_mul(void) { P.m7mul = (int32_t)P.m7[0] * (int8_t)(P.m7[1] >> 8); }

void ppu_write(uint16_t a, uint8_t v) {
  switch (a & 0xff) {
    case 0x00: P.inidisp = v; break;
    case 0x01: P.obsel = v; break;
    case 0x02: P.oamaddrReload = (uint16_t)((P.oamaddrReload & 0x200) | v << 1); P.oamaddr = P.oamaddrReload; break;
    case 0x03: P.oamaddrReload = (uint16_t)((v & 1) << 9 | (P.oamaddrReload & 0x1fe)); P.oamPrio = v & 0x80; P.oamaddr = P.oamaddrReload; break;
    case 0x04:
      if (P.oamaddr < 0x200) {
        if (!(P.oamaddr & 1)) P.oamLatch = v;
        else { P.oam[P.oamaddr - 1] = P.oamLatch; P.oam[P.oamaddr] = v; }
      } else {
        P.oam[0x200 + (P.oamaddr & 0x1f)] = v;
      }
      P.oamaddr = (P.oamaddr + 1) & 0x3ff;
      break;
    case 0x05: P.bgmode = v; break;
    case 0x06: P.mosaic = v; P.mosaicStart = g_m.line; break;
    case 0x07: case 0x08: case 0x09: case 0x0a: P.bgsc[(a & 0xff) - 7] = v; break;
    case 0x0b: P.bgnba[0] = v; break;
    case 0x0c: P.bgnba[1] = v; break;
    case 0x0d: case 0x0f: case 0x11: case 0x13: {
      int n = ((a & 0xff) - 0x0d) >> 1;
      P.hofs[n] = (uint16_t)((v << 8) | (P.bgLatch & ~7) | ((P.hofs[n] >> 8) & 7));
      P.bgLatch = v;
      if (n == 0) { P.m7hofs = (uint16_t)((v << 8) | P.m7Latch); P.m7Latch = v; }
      break;
    }
    case 0x0e: case 0x10: case 0x12: case 0x14: {
      int n = ((a & 0xff) - 0x0e) >> 1;
      P.vofs[n] = (uint16_t)((v << 8) | P.bgLatch);
      P.bgLatch = v;
      if (n == 0) { P.m7vofs = (uint16_t)((v << 8) | P.m7Latch); P.m7Latch = v; }
      break;
    }
    case 0x15: P.vmain = v; break;
    case 0x16: P.vaddr = (uint16_t)((P.vaddr & 0xff00) | v); P.vbuf = P.vram[vram_remap(P.vaddr) & 0x7fff]; break;
    case 0x17: P.vaddr = (uint16_t)((P.vaddr & 0x00ff) | v << 8); P.vbuf = P.vram[vram_remap(P.vaddr) & 0x7fff]; break;
    case 0x18: {
      uint16_t w = vram_remap(P.vaddr) & 0x7fff;
      P.vram[w] = (uint16_t)((P.vram[w] & 0xff00) | v);
      s_seenX[w] = SEEN_FRESH;
      if (!(P.vmain & 0x80)) vram_inc();
      break;
    }
    case 0x19: {
      uint16_t w = vram_remap(P.vaddr) & 0x7fff;
      P.vram[w] = (uint16_t)((P.vram[w] & 0x00ff) | v << 8);
      s_seenX[w] = SEEN_FRESH;
      if (P.vmain & 0x80) vram_inc();
      break;
    }
    case 0x1a: P.m7sel = v; break;
    case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x1f: case 0x20: {
      int i = (a & 0xff) - 0x1b;
      P.m7[i] = (int16_t)((v << 8) | P.m7Latch);
      P.m7Latch = v;
      if (i < 2) update_mul();
      break;
    }
    case 0x21: P.cgaddr = v; P.cgHigh = 0; break;
    case 0x22:
      if (!P.cgHigh) P.cgLatch = v;
      else { P.cgram[P.cgaddr] = (uint16_t)(((v & 0x7f) << 8) | P.cgLatch); P.cgaddr++; }
      P.cgHigh ^= 1;
      break;
    case 0x23: P.w12sel = v; break;
    case 0x24: P.w34sel = v; break;
    case 0x25: P.wobjsel = v; break;
    case 0x26: case 0x27: case 0x28: case 0x29: P.wh[(a & 0xff) - 0x26] = v; break;
    case 0x2a: P.wbglog = v; break;
    case 0x2b: P.wobjlog = v; break;
    case 0x2c: P.tm = v; break;
    case 0x2d: P.ts = v; break;
    case 0x2e: P.tmw = v; break;
    case 0x2f: P.tsw = v; break;
    case 0x30: P.cgwsel = v; break;
    case 0x31: P.cgadsub = v; break;
    case 0x32:
      if (v & 0x20) P.fixedR = v & 31;
      if (v & 0x40) P.fixedG = v & 31;
      if (v & 0x80) P.fixedB = v & 31;
      break;
    case 0x33: P.setini = v; break;
    default: break;
  }
}

uint8_t ppu_read(uint16_t a) {
  uint8_t r = P.ppu1Open;
  switch (a & 0xff) {
    case 0x34: r = (uint8_t)P.m7mul; break;
    case 0x35: r = (uint8_t)(P.m7mul >> 8); break;
    case 0x36: r = (uint8_t)(P.m7mul >> 16); break;
    case 0x37: if (g_m.wrio & 0x80) ppu_latch_counters(); return g_m.openBus;
    case 0x38:
      if (P.oamaddr < 0x200) r = P.oam[P.oamaddr];
      else r = P.oam[0x200 + (P.oamaddr & 0x1f)];
      P.oamaddr = (P.oamaddr + 1) & 0x3ff;
      break;
    case 0x39:
      r = (uint8_t)P.vbuf;
      if (!(P.vmain & 0x80)) { P.vbuf = P.vram[vram_remap(P.vaddr) & 0x7fff]; vram_inc(); }
      break;
    case 0x3a:
      r = (uint8_t)(P.vbuf >> 8);
      if (P.vmain & 0x80) { P.vbuf = P.vram[vram_remap(P.vaddr) & 0x7fff]; vram_inc(); }
      break;
    case 0x3b:
      r = P.cgHigh ? (uint8_t)(P.cgram[P.cgaddr] >> 8) : (uint8_t)P.cgram[P.cgaddr];
      if (P.cgHigh) P.cgaddr++;
      P.cgHigh ^= 1;
      break;
    case 0x3c: r = P.hFlip ? (uint8_t)(P.hcount >> 8) : (uint8_t)P.hcount; P.hFlip ^= 1; break;
    case 0x3d: r = P.vFlip ? (uint8_t)(P.vcount >> 8) : (uint8_t)P.vcount; P.vFlip ^= 1; break;
    case 0x3e: r = 0x01; break;
    case 0x3f:
      r = (uint8_t)((P.latched << 6) | 0x03 | ((g_m.frame & 1) << 7));
      P.latched = 0;
      P.hFlip = P.vFlip = 0;
      break;
    default: break;
  }
  P.ppu1Open = r;
  return r;
}

// ------------------------------------------------------------------ rendering
// per-line layer pixels for x in [-ext, 256 + ext), index x + PPU_MAX_EXT:
// 0 = transparent, else 0x8000 | priority << 8 | CGRAM index
static uint16_t s_bg[4][PPU_FB_W];
static uint16_t s_obj[PPU_FB_W];
static uint8_t s_unknown[PPU_FB_W];  // side-area pixel: 1 a layer has no known map there, 2 a layer has
static uint8_t s_win[6][PPU_FB_W];  // BG1-4, OBJ, colour window: 1 = inside

// z order (higher = in front) of [mode][layer][priority]; layer 4 = OBJ (priority 0-3)
static int zorder(int mode, int layer, int prio, bool bg3hi) {
  if (layer == 4) {
    static const int obj0[4] = {3, 6, 9, 12}, obj1[4] = {2, 4, 7, 10}, obj2[4] = {2, 4, 6, 8};
    return mode == 0 ? obj0[prio] : mode == 1 ? obj1[prio] : obj2[prio];
  }
  switch (mode) {
    case 0: {
      static const int z[4][2] = {{8, 11}, {7, 10}, {2, 5}, {1, 4}};
      return z[layer][prio];
    }
    case 1: {
      static const int z[3][2] = {{6, 9}, {5, 8}, {1, 3}};
      if (layer == 2 && prio && bg3hi) return 11;
      return layer < 3 ? z[layer][prio] : 0;
    }
    case 7:
      if (layer == 0) return 3;
      return prio ? 5 : 1;  // EXTBG
    default: {
      static const int z[2][2] = {{3, 7}, {1, 5}};
      return layer < 2 ? z[layer][prio] : 0;
    }
  }
}

static int bg_bpp(int mode, int n) {
  static const int t[8][4] = {{2, 2, 2, 2}, {4, 4, 2, 0}, {4, 4, 0, 0}, {8, 4, 0, 0},
                              {8, 2, 0, 0}, {4, 2, 0, 0}, {4, 0, 0, 0}, {8, 0, 0, 0}};
  return t[mode][n];
}

static void render_bg(int n, int line, int bpp, int ext) {
  uint16_t* out = s_bg[n];
  int mode = P.bgmode & 7;
  uint8_t sc = P.bgsc[n];
  uint16_t mapBase = (uint16_t)((sc & 0xfc) << 8);
  bool wide = sc & 1, tall = sc & 2;
  uint16_t chrBase = (uint16_t)(((P.bgnba[n >> 1] >> ((n & 1) * 4)) & 0xf) << 12);
  bool bigY = (P.bgmode & (0x10 << n)) != 0, hires = mode == 5 || mode == 6;
  bool bigX = bigY || hires;
  int tsx = bigX ? 16 : 8, tsy = bigY ? 16 : 8;
  int hofs = P.hofs[n] & 0x3ff, vofs = P.vofs[n] & 0x3ff;
  int msize = (P.mosaic & (1 << n)) ? (P.mosaic >> 4) + 1 : 1;
  int ly = line;
  if (msize > 1) ly = line - ((line - P.mosaicStart) % msize + msize) % msize;
  int y = (ly + vofs) & 0x3ff;
  int ty = y / tsy;
  int palBase = mode == 0 ? n * 32 : 0;
  int words = bpp * 4;  // words per 8x8 tile
  // unwrapped scroll of this line: follows last frame's value for the line by the shortest step
  // around the map; a line scrolled like the one above it takes that line's value, so all lines
  // of one scrolling area agree
  int mw = (wide ? 64 : 32) * tsx, mh = (tall ? 64 : 32) * tsy;
  int li = line < PPU_FB_H + 2 ? line : PPU_FB_H + 1;
  static int32_t lastWX[4], lastWY[4];
  int32_t wx, wy;
  if (s_lastLine[n] == line - 1 && s_lastH[n] == hofs && s_lastV[n] == vofs) {
    wx = lastWX[n];
    wy = lastWY[n];
  } else if (s_worldOk[n][li]) {
    int dx = (hofs - s_prevH[n][li]) % mw, dy = (vofs - s_prevV[n][li]) % mh;
    if (dx >= mw / 2) dx -= mw; else if (dx < -mw / 2) dx += mw;
    if (dy >= mh / 2) dy -= mh; else if (dy < -mh / 2) dy += mh;
    wx = s_worldX[n][li] + dx;
    wy = s_worldY[n][li] + dy;
  } else {
    wx = hofs;
    wy = vofs;
  }
  s_worldX[n][li] = lastWX[n] = wx;
  s_worldY[n][li] = lastWY[n] = wy;
  s_prevH[n][li] = (int16_t)hofs;
  s_prevV[n][li] = (int16_t)vofs;
  s_worldOk[n][li] = 1;
  s_lastLine[n] = line;
  s_lastH[n] = hofs;
  s_lastV[n] = vofs;
  int shx = bigX ? 4 : 3;
  int mws = hires ? mw / 2 : mw;  // screen pixels before the map repeats
  int32_t wrow = (wy + ly) >> (bigY ? 4 : 3);
  int lastAddr = -1, lastFy = -1;
  uint32_t hideCols = g_ppuEnh.bgHideCols[n];
  // Jungle Strike's strip: BG1 scrolls by its left edge less than the ground (BG2), and map tile
  // (row r, column c) shows the build's cell (r + 1, c + 1), where the build's first column ($38) is 2 left of that edge (the same for rows)
  const JsStripBuild* strip = NULL;
  int stripHofs = hofs & 511;  // the strip's left edge as seen from the picture's left edge
  if (stripHofs >= 256) stripHofs -= 512;
  if (n == 0 && g_ppuEnh.jsStrip && tsx == 16 && tsy == 16 && !hires && msize == 1) {
    int edgeCol = ((P.hofs[1] - P.hofs[0]) & 0x3ff) >> 4, edgeRow = ((P.vofs[1] - P.vofs[0]) & 0x3ff) >> 4;
    for (int k = 0; k < 3; k++) {
      const JsStripBuild* b = &g_ppuEnh.jsStrips[k];
      if (b->ok && ((edgeCol - 2 - b->col) & 63) == 0 && ((edgeRow - 2 - b->row) & 63) == 0) strip = b;
    }
  }
  uint8_t pix[8] = {0};
  int wrapW = g_ppuEnh.wrapW[n];
  for (int x = -ext; x < 256 + ext; x++) {
    int sx = x;
    if (msize > 1) sx = x - (((x % msize) + msize) % msize);
    int px = ((hires ? sx * 2 : sx) + hofs) & 0x3ff;
    if (wrapW) px = (((hires ? sx * 2 : sx) + hofs) % wrapW + wrapW) % wrapW;
    int tx = px / tsx;
    uint16_t addr = (uint16_t)(mapBase + ((ty & 0x1f) << 5) + (tx & 0x1f));
    if ((tx & 0x20) && wide) addr += 0x400;
    if ((ty & 0x20) && tall) addr += wide ? 0x800 : 0x400;
    addr &= 0x7fff;
    int32_t wcol = (wx + (hires ? sx * 2 : sx)) >> shx;
    uint16_t e = P.vram[addr];
    uint32_t romTile = 0;
    bool side = x < 0 || x >= 256, fromStrip = side && strip;
    if (fromStrip) {
      int c = ((x + stripHofs) >> 4) + 1 + JS_STRIP_LEFT, r = (ty & 31) + 1;
      e = r < JS_STRIP_ROWS && c >= 0 && c < JS_STRIP_W ? strip->map[r][c] : 0;
      if (!e) { out[x + PPU_MAX_EXT] = 0; s_unknown[x + PPU_MAX_EXT] |= 2; continue; }
      romTile = strip->gfx[r][c];
    } else if (hideCols && side && ((hideCols >> (tx & 31)) & 1)) {
      out[x + PPU_MAX_EXT] = 0;
      continue;
    }
    if (!side) {
      s_seenX[addr] = wcol;
      s_seenY[addr] = wrow;
    } else if (fromStrip || wrapW) {
      // the strip's own map (above), or a repeating picture
    } else if (n < 2 && g_ppuEnh.mapWhole && sc == g_ppuEnh.mapSc[n]) {
      if (x < g_ppuEnh.mapL || x >= g_ppuEnh.mapR) {  // not loaded yet
        out[x + PPU_MAX_EXT] = 0;
        s_unknown[x + PPU_MAX_EXT] |= 1;
        continue;
      }
    } else if (mws <= 256) {
      // a map no wider than the picture has nothing beyond it (only the other side of the
      // picture again, or a sliver of its edge tile, which would come and go with the scroll)
      out[x + PPU_MAX_EXT] = 0;
      s_unknown[x + PPU_MAX_EXT] |= 1;
      continue;
    } else if (s_seenX[addr] == SEEN_FRESH && !(x - mws >= 0 && x - mws < 256) && !(x + mws >= 0 && x + mws < 256)) {
      s_seenX[addr] = wcol;  // new map beside the screen (not also shown in the middle this line)
      s_seenY[addr] = wrow;
    } else if (s_laX[addr] == wcol && s_laY[addr] == wrow) {
      e = s_la[addr];  // the game's own map for this spot, fetched ahead of the camera
    } else if (s_seenX[addr] != wcol || s_seenY[addr] != wrow) {
      out[x + PPU_MAX_EXT] = 0;
      s_unknown[x + PPU_MAX_EXT] |= 1;
      continue;
    }
    if (x < 0 || x >= 256) s_unknown[x + PPU_MAX_EXT] |= 2;  // this layer's map is known here
    int fx = px & (tsx - 1), fy = y & (tsy - 1);
    if (e & 0x4000) fx = tsx - 1 - fx;
    if (e & 0x8000) fy = tsy - 1 - fy;
    if (romTile) {  // the strip's graphics come from the ROM (4 bits per pixel), not from VRAM
      uint32_t a = romTile + (uint32_t)((fx >> 3) + (fy >> 3) * 2) * 32 + (uint32_t)(fy & 7) * 2;
#define STRIP_BYTE(o) RD((romTile & 0xff0000) | ((a + (o)) & 0xffff))
      int bit = 7 - (fx & 7);
      int c = ((STRIP_BYTE(0) >> bit) & 1) | ((STRIP_BYTE(1) >> bit) & 1) << 1 |
              ((STRIP_BYTE(16) >> bit) & 1) << 2 | ((STRIP_BYTE(17) >> bit) & 1) << 3;
#undef STRIP_BYTE
      out[x + PPU_MAX_EXT] = c ? (uint16_t)(0x8000 | ((e >> 13) & 1) << 8 | (((e >> 10) & 7) * 16 + c)) : 0;
      continue;
    }
    int tile = e & 0x3ff;
    tile += (fx >> 3) + ((fy >> 3) << 4);
    fx &= 7;
    fy &= 7;
    int ta = (chrBase + (tile & 0x3ff) * words) & 0x7fff;
    if (ta != lastAddr || fy != lastFy) {
      lastAddr = ta;
      lastFy = fy;
      for (int i = 0; i < 8; i++) pix[i] = 0;
      for (int p = 0; p < bpp / 2; p++) {
        uint16_t w = P.vram[(ta + p * 8 + fy) & 0x7fff];
        for (int i = 0; i < 8; i++)
          pix[i] |= (uint8_t)((((w >> (7 - i)) & 1) | (((w >> (15 - i)) & 1) << 1)) << (2 * p));
      }
    }
    int c = pix[fx];
    int idx = x + PPU_MAX_EXT;
    if (!c) { out[idx] = 0; continue; }
    int pal = (e >> 10) & 7;
    int ci = bpp == 8 ? c : bpp == 4 ? pal * 16 + c : palBase + pal * 4 + c;
    out[idx] = (uint16_t)(0x8000 | ((e >> 13) & 1) << 8 | (ci & 0xff));
  }
}

static inline int sext13(int v) { return (v & 0x1000) ? (v | ~0x1fff) : (v & 0x1fff); }

static void render_mode7(int line, int ext, bool extbg) {
  int a = P.m7[0], b = P.m7[1], c = P.m7[2], d = P.m7[3];
  int cx = sext13(P.m7[4]), cy = sext13(P.m7[5]);
  int hs = sext13(P.m7hofs), vs = sext13(P.m7vofs);
  int msize = (P.mosaic & 1) ? (P.mosaic >> 4) + 1 : 1;
  int ly = line;
  if (msize > 1) ly = line - ((line - P.mosaicStart) % msize + msize) % msize;
  int yy = (P.m7sel & 2) ? 255 - ly : ly;
#define CLIP(v) (((v) & 0x2000) ? ((v) | ~0x3ff) : ((v) & 0x3ff))
  int bx = ((a * CLIP(hs - cx)) & ~63) + ((b * CLIP(vs - cy)) & ~63) + ((b * yy) & ~63) + (cx << 8);
  int by = ((c * CLIP(hs - cx)) & ~63) + ((d * CLIP(vs - cy)) & ~63) + ((d * yy) & ~63) + (cy << 8);
#undef CLIP
  int over = P.m7sel >> 6;
  for (int x = -ext; x < 256 + ext; x++) {
    int sx = x;
    if (msize > 1) sx = x - (((x % msize) + msize) % msize);
    int xx = (P.m7sel & 1) ? 255 - sx : sx;
    int px = (bx + a * xx) >> 8, py = (by + c * xx) >> 8;
    int idx = x + PPU_MAX_EXT;
    int tile;
    bool outside = (px | py) & ~0x3ff;
    if (outside && over == 2) { s_bg[0][idx] = s_bg[1][idx] = 0; continue; }
    if (outside && over == 3) tile = 0;
    else tile = P.vram[((py >> 3) & 127) * 128 + ((px >> 3) & 127)] & 0xff;
    int col = P.vram[(tile * 64 + (py & 7) * 8 + (px & 7)) & 0x7fff] >> 8;
    s_bg[0][idx] = col ? (uint16_t)(0x8000 | col) : 0;
    if (extbg) s_bg[1][idx] = (col & 0x7f) ? (uint16_t)(0x8000 | (col >> 7) << 8 | (col & 0x7f)) : 0;
  }
}

static void render_obj(int line, int ext) {
  static const uint8_t kW[8][2] = {{8, 16}, {8, 32}, {8, 64}, {16, 32}, {16, 64}, {32, 64}, {16, 32}, {16, 32}};
  static const uint8_t kH[8][2] = {{8, 16}, {8, 32}, {8, 64}, {16, 32}, {16, 64}, {32, 64}, {32, 64}, {32, 32}};
  memset(s_obj, 0, sizeof(s_obj));
  int sz = P.obsel >> 5;
  uint16_t nameBase = (uint16_t)((P.obsel & 7) << 13);
  uint16_t nameSel = (uint16_t)((((P.obsel >> 3) & 3) + 1) << 12);
  int start = P.oamPrio ? ((P.oamaddrReload >> 2) & 0x7f) : 0;
  int list[128], n = 0;
  for (int k = 0; k < 128; k++) {
    int i = (start + k) & 127;
    uint8_t hi = P.oam[0x200 + (i >> 2)] >> ((i & 3) * 2);
    int big = (hi >> 1) & 1;
    int h = kH[sz][big];
    int y = P.oam[i * 4 + 1];
    int row = (line - 1 - y) & 0xff;
    if (row >= h) continue;
    int w = kW[sz][big];
    int x = P.oam[i * 4] | (hi & 1) << 8;
    int xs = x >= 256 ? x - 512 : x;
    bool onScreen = (xs > -w && xs < 256) || xs == -256;
    // widescreen: also a sprite just past the right edge (x up to 256+ext) or wholly in the left
    // extension (negative x down to -ext-w)
    if (!onScreen && !(ext && ((xs < 256 + ext && x < 256 + ext) || xs > -ext - w))) continue;
    if (!g_ppuEnh.noSpriteLimit && n >= 32) break;
    list[n++] = i;
  }
  int tilesLeft = g_ppuEnh.noSpriteLimit ? 1 << 30 : 34;
  // (the hardware fetches tiles from the last sprite in range backwards: when there are too many,
  // the frontmost sprites lose theirs)
  bool drop[128] = {false};
  if (!g_ppuEnh.noSpriteLimit) {
    for (int k = n - 1; k >= 0; k--) {
      int i = list[k];
      uint8_t hi = P.oam[0x200 + (i >> 2)] >> ((i & 3) * 2);
      int w = kW[sz][(hi >> 1) & 1];
      int x = P.oam[i * 4] | (hi & 1) << 8;
      int xs = x >= 256 ? x - 512 : x;
      int t = 0;
      for (int c = 0; c < w / 8; c++) if (xs + c * 8 > -8 && xs + c * 8 < 256) t++;
      if (t > tilesLeft) { drop[k] = true; tilesLeft = 0; }
      else tilesLeft -= t;
    }
  }
  for (int k = 0; k < n; k++) {
    if (drop[k]) continue;
    int i = list[k];
    uint8_t hi = P.oam[0x200 + (i >> 2)] >> ((i & 3) * 2);
    int big = (hi >> 1) & 1;
    int w = kW[sz][big], h = kH[sz][big];
    int x = P.oam[i * 4] | (hi & 1) << 8;
    int xs = x >= 256 ? x - 512 : x;
    // 16:9: a sprite parked just past the right edge shows there rather than off the left side
    if (ext && xs + w <= -ext && x < 256 + ext) xs = x;
    int y = P.oam[i * 4 + 1];
    uint8_t attr = P.oam[i * 4 + 3];
    int tileNum = P.oam[i * 4 + 2] | (attr & 1) << 8;
    int row = (line - 1 - y) & 0xff;
    if (attr & 0x80) row = h - 1 - row;
    int pal = (attr >> 1) & 7, prio = (attr >> 4) & 3;
    for (int c = 0; c < w / 8; c++) {
      int col = (attr & 0x40) ? (w / 8 - 1 - c) : c;
      int cx = ((tileNum & 0x0f) + col) & 0x0f;
      int cy = (((tileNum >> 4) & 0x0f) + (row >> 3)) & 0x0f;
      int tt = (tileNum & 0x100) | cy << 4 | cx;
      uint16_t ta = (uint16_t)((nameBase + ((tt & 0x100) ? nameSel : 0) + (tt & 0xff) * 16) & 0x7fff);
      uint16_t w0 = P.vram[(ta + (row & 7)) & 0x7fff], w1 = P.vram[(ta + 8 + (row & 7)) & 0x7fff];
      for (int px = 0; px < 8; px++) {
        int sx = xs + c * 8 + px;
        if (sx < -ext || sx >= 256 + ext) continue;
        int b = (attr & 0x40) ? px : 7 - px;
        int ci = ((w0 >> b) & 1) | ((w0 >> (b + 8)) & 1) << 1 | ((w1 >> b) & 1) << 2 | ((w1 >> (b + 8)) & 1) << 3;
        if (!ci) continue;
        uint16_t* o = &s_obj[sx + PPU_MAX_EXT];
        if (!*o) *o = (uint16_t)(0x8000 | prio << 8 | (128 + pal * 16 + ci));
      }
    }
  }
}

static void compute_windows(int ext) {
  uint8_t sel[6] = {(uint8_t)(P.w12sel & 15), (uint8_t)(P.w12sel >> 4), (uint8_t)(P.w34sel & 15),
                    (uint8_t)(P.w34sel >> 4), (uint8_t)(P.wobjsel & 15), (uint8_t)(P.wobjsel >> 4)};
  uint8_t logic[6] = {(uint8_t)(P.wbglog & 3), (uint8_t)((P.wbglog >> 2) & 3), (uint8_t)((P.wbglog >> 4) & 3),
                      (uint8_t)((P.wbglog >> 6) & 3), (uint8_t)(P.wobjlog & 3), (uint8_t)((P.wobjlog >> 2) & 3)};
  for (int l = 0; l < 6; l++) {
    uint8_t s = sel[l];
    if (!(s & 0x0a)) { memset(s_win[l], 0, sizeof(s_win[l])); continue; }
    for (int x = -ext; x < 256 + ext; x++) {
      int xc = x < 0 ? 0 : x > 255 ? 255 : x;
      int w1 = (xc >= P.wh[0] && xc <= P.wh[1]) ^ (s & 1);
      int w2 = (xc >= P.wh[2] && xc <= P.wh[3]) ^ ((s >> 2) & 1);
      int r;
      if ((s & 2) && (s & 8)) {
        switch (logic[l]) {
          case 0: r = w1 | w2; break;
          case 1: r = w1 & w2; break;
          case 2: r = w1 ^ w2; break;
          default: r = !(w1 ^ w2); break;
        }
      } else {
        r = (s & 2) ? w1 : w2;
      }
      s_win[l][x + PPU_MAX_EXT] = (uint8_t)r;
    }
  }
}

// the frontmost pixel of one screen (main or sub): returns layer (0-3 BG, 4 OBJ, 5 backdrop) and its CGRAM index
static inline int top_pixel(int idx, uint8_t enable, uint8_t winMask, int mode, bool bg3hi, int nbg, bool noObj, int* ci) {
  int best = 5, bestZ = 0;
  *ci = 0;
  for (int l = 0; l < nbg; l++) {
    if (!(enable & (1 << l))) continue;
    uint16_t p = s_bg[l][idx];
    if (!p) continue;
    if ((winMask & (1 << l)) && s_win[l][idx]) continue;
    int z = zorder(mode, l, (p >> 8) & 1, bg3hi);
    if (z > bestZ) { bestZ = z; best = l; *ci = p & 0xff; }
  }
  if (!noObj && (enable & 0x10)) {
    uint16_t p = s_obj[idx];
    if (p && !((winMask & 0x10) && s_win[4][idx])) {
      int z = zorder(mode, 4, (p >> 8) & 3, bg3hi);
      if (z > bestZ) { best = 4; *ci = p & 0xff; }
    }
  }
  return best;
}

// smooth scrolling: backgrounds that do not scroll with the line's main background (text, status
// bars): kept out of the shifted background picture and left in place, like sprites
static uint8_t s_fixedBgs;

static void compose(int line, int ext, bool noObj, uint32_t* outRow, uint8_t* maskRow) {
  uint8_t keep = noObj ? (uint8_t)~s_fixedBgs : 0xff;
  int mode = P.bgmode & 7;
  bool bg3hi = (P.bgmode & 8) != 0;
  int nbg = mode == 0 ? 4 : mode == 1 ? 3 : mode == 7 ? ((P.setini & 0x40) ? 2 : 1) : (mode == 6 ? 1 : 2);
  int bright = P.inidisp & 15;
  uint16_t fixed = (uint16_t)(P.fixedR | P.fixedG << 5 | P.fixedB << 10);
  int clipMode = P.cgwsel >> 6, preventMode = (P.cgwsel >> 4) & 3;
  bool addSub = (P.cgwsel & 2) != 0, subtract = (P.cgadsub & 0x80) != 0, half = (P.cgadsub & 0x40) != 0;
  (void)line;
  for (int x = -ext; x < 256 + ext; x++) {
    int idx = x + PPU_MAX_EXT;
    int mci, sci;
    int ml = top_pixel(idx, P.tm & keep, P.tmw, mode, bg3hi, nbg, noObj, &mci);
    if (maskRow) maskRow[idx] = ml == 4 ? 1 : (ml < 4 && ((s_fixedBgs >> ml) & 1)) ? 2 : 0;
    uint16_t mc = P.cgram[mci];
    int inWin = s_win[5][idx];
    bool clip = clipMode == 3 || (clipMode == 1 && !inWin) || (clipMode == 2 && inWin);
    bool prevent = preventMode == 3 || (preventMode == 1 && !inWin) || (preventMode == 2 && inWin);
    if (clip) mc = 0;
    bool mathOn = !prevent && ((ml == 4) ? ((P.cgadsub & 0x10) && mci >= 192) : (P.cgadsub & (1 << ml)));
    if (mathOn) {
      uint16_t sc = fixed;
      bool halve = half && !clip;
      if (addSub) {
        int sl = top_pixel(idx, P.ts & keep, P.tsw, mode, bg3hi, nbg, noObj, &sci);
        if (sl != 5) sc = P.cgram[sci];
        else halve = false;
      }
      int r = mc & 31, g = (mc >> 5) & 31, b = (mc >> 10) & 31;
      int r2 = sc & 31, g2 = (sc >> 5) & 31, b2 = (sc >> 10) & 31;
      if (subtract) { r -= r2; g -= g2; b -= b2; if (r < 0) r = 0; if (g < 0) g = 0; if (b < 0) b = 0; }
      else { r += r2; g += g2; b += b2; }
      if (halve) { r >>= 1; g >>= 1; b >>= 1; }
      if (r > 31) r = 31;
      if (g > 31) g = 31;
      if (b > 31) b = 31;
      mc = (uint16_t)(r | g << 5 | b << 10);
    }
    uint32_t px = s_rgb[mc & 0x7fff];
    if (bright != 15) {
      uint32_t r = ((px >> 16) & 255) * bright / 15, g = ((px >> 8) & 255) * bright / 15, b = (px & 255) * bright / 15;
      px = 0xff000000u | r << 16 | g << 8 | b;
    }
    // nothing known to draw there: black, like a border, rather than the backdrop colour
    // (when no layer's map is known there: a known layer with a see-through pixel shows the
    // backdrop as usual, e.g. Desert Strike's sea is the backdrop colour under the wave tiles)
    if (ml == 5 && s_unknown[idx] == 1) px = 0xff000000u;
    // outside the area the game's camera can reach (look-ahead): black
    if (g_ppuEnh.clipR > g_ppuEnh.clipL && (x < g_ppuEnh.clipL || x >= g_ppuEnh.clipR)) px = 0xff000000u;
    outRow[idx] = px;
  }
}

uint8_t g_ppuMidInidisp;  // $2100 as the middle of the picture was drawn (for overlays: fades)

void ppu_render_line(int line) {
  int y = line - 1;
  if (y < 0 || y >= PPU_FB_H) return;
  if (y == 112) g_ppuMidInidisp = P.inidisp;
  int ext = g_ppuEnh.ext;
  if (ext > PPU_MAX_EXT) ext = PPU_MAX_EXT;
  ext += ppu_margin(ext);  // (drawn beyond the picture too, for smooth scrolling)
  // a dark / blanked screen means a new scene: what was shown before says nothing about the new one
  // (only on going dark: the new scene's map, written while dark, counts as fresh)
  static bool wasDark;
  if (y == 112) {
    bool dark = (P.inidisp & 0x80) || !(P.inidisp & 0x0f);
    if (dark && !wasDark) seen_clear();
    wasDark = dark;
  }
  uint32_t* row = &g_fb[y * PPU_FB_W];
  uint32_t* bgRow = &g_fbBg[y * PPU_FB_W];
  uint8_t* mask = &g_sprMask[y * PPU_FB_W];
  if (P.inidisp & 0x80) {
    for (int x = -ext; x < 256 + ext; x++) row[x + PPU_MAX_EXT] = bgRow[x + PPU_MAX_EXT] = 0xff000000u;
    memset(mask, 0, PPU_FB_W);
    g_lineScroll[y] = g_lineScrollY[y] = -1;
    return;
  }
  int mode = P.bgmode & 7;
  uint8_t used = P.tm | P.ts;
  memset(s_unknown, 0, sizeof(s_unknown));
  if (mode == 7) {
    memset(s_bg[1], 0, sizeof(s_bg[1]));
    if (used & 3) render_mode7(line, ext, (P.setini & 0x40) != 0);
    else memset(s_bg[0], 0, sizeof(s_bg[0]));
  } else {
    for (int n = 0; n < 4; n++) {
      int bpp = bg_bpp(mode, n);
      if (bpp && (used & (1 << n))) render_bg(n, line, bpp, ext);
      else memset(s_bg[n], 0, sizeof(s_bg[n]));
    }
  }
  if (used & 0x10) render_obj(line, ext);
  else memset(s_obj, 0, sizeof(s_obj));
  compute_windows(ext);
  s_fixedBgs = 0;
  int main = -1;  // as g_lineScroll below: the first background on the main screen (or the one asked for)
  if (mode != 7) {
    int want = g_ppuEnh.smoothMain;
    if (want >= 0 && want < 4 && bg_bpp(mode, want) && (P.tm & (1 << want))) main = want;
    for (int n = 0; n < 4 && main < 0; n++)
      if (bg_bpp(mode, n) && (P.tm & (1 << n))) main = n;
    if (main >= 0)
      for (int n = 0; n < 4; n++)
        if (n != main && bg_bpp(mode, n) && (used & (1 << n)) && !((g_ppuEnh.smoothWith >> n) & 1) &&
            ((P.hofs[n] & 0x3ff) != (P.hofs[main] & 0x3ff) || (P.vofs[n] & 0x3ff) != (P.vofs[main] & 0x3ff)))
          s_fixedBgs |= (uint8_t)(1 << n);
  }
  compose(line, ext, false, row, g_ppuEnh.smoothBuffers ? mask : NULL);
  if (g_ppuEnh.smoothBuffers) compose(line, ext, true, bgRow, NULL);
  // the main scrolling layer of this line (smooth scrolling)
  g_lineScroll[y] = g_lineScrollY[y] = -1;
  if (main >= 0) {
    g_lineScroll[y] = (int16_t)(P.hofs[main] & 0x3ff);
    g_lineScrollY[y] = (int16_t)(P.vofs[main] & 0x3ff);
  }
}
