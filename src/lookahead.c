// Widescreen look-ahead: the games only load the map for the 256 pixels they show, so the extra
// side areas of the extended view would show nothing where the camera has not been. After each
// frame, the game's own scrolling code is run in a sandbox with the camera moved further to the
// left and to the right; the map columns it queues for upload go to the PPU's look-ahead tilemap
// (ppu_la_put), and everything the sandbox changed is put back.
//
// Desert Strike (found by tracing the game):
//   02:C960  scroll the camera left by A pixels; queues the new left map column when one appears
//   02:C9C7  the same to the right
//   7E:00A1  end of the VRAM upload queue (the NMI handler uploads it: entries of 10 bytes going
//            down from 7E:06FF; see 13:F19F)
//   02:83FE-8406  the main loop waiting for the next frame (a safe point: no map update half done)
#include <string.h>
#include "rt.h"
#include "snes.h"
#include "games.h"

static uint8_t s_wramSave[sizeof(g_wram)];
static Machine s_mSave;
static int s_clipL, s_clipR;

// the uploads queued since the queue end was at 'from' (now at 'to') into the look-ahead tilemap
static void take_uploads(uint16_t from, uint16_t to) {
  static const uint8_t kPattern[8][4] = {
    {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}, {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}};
  for (uint32_t b = from; b > to && b >= 0x600 + 9; b -= 10) {
    uint8_t bbus = g_wram[b], vmain = g_wram[b - 1], ctrl = g_wram[b - 4], bank = g_wram[b - 5];
    uint16_t vaddr = (uint16_t)(g_wram[b - 3] | g_wram[b - 2] << 8);
    uint16_t src = (uint16_t)(g_wram[b - 7] | g_wram[b - 6] << 8);
    uint16_t size = (uint16_t)(g_wram[b - 9] | g_wram[b - 8] << 8);
    if (size & 0x8000) break;                          // end of queue / special entry
    if (bbus != 0x18 || !(vmain & 0x80) || (vmain & 0x0c)) continue;  // only plain VRAM word uploads
    int inc = (vmain & 3) == 0 ? 1 : (vmain & 3) == 1 ? 32 : 128;
    int mode = ctrl & 7, step = (ctrl & 0x08) ? 0 : (ctrl & 0x10) ? -1 : 1;
    uint32_t a = (uint32_t)bank << 16 | src;
    uint8_t lo = 0;
    for (int i = 0; i < size; i++) {
      uint8_t v = RD(a);
      a = (a & 0xff0000) | (uint16_t)(a + step);
      int port = 0x18 + kPattern[mode][i & 3];
      if (port == 0x18) lo = v;
      else if (port == 0x19) {
        ppu_la_put(vaddr, (uint16_t)(lo | v << 8));
        vaddr = (uint16_t)(vaddr + inc);
      }
    }
  }
}

static void ds_lookahead(void) {
  Ppu* p = &g_m.ppu;
  if ((p->bgmode & 7) != 1 || p->bgsc[0] != 0x21 || p->bgsc[1] != 0x29 || (p->inidisp & 0x80)) return;
  if (!(p->tm & 1)) { s_clipL = s_clipR = 0; return; }  // status screen (Start): same layout, no BG1
  // the camera (7E:008B, its left edge; the picture starts 8 pixels further right) stays within
  // 01F8-18F8 while flying; the mission briefing has the same screen layout with the camera at 0
  int camX = g_wram[0x8b] | g_wram[0x8c] << 8;
  if (camX < 0x1f8 || camX > 0x18f8) { s_clipL = s_clipR = 0; return; }
  if (g_cpu.pb != 0x02 || g_cpu.pc < 0x83fe || g_cpu.pc > 0x8406) {
    g_ppuEnh.clipL = s_clipL;  // (keep last frame's limits)
    g_ppuEnh.clipR = s_clipR;
    return;
  }
  // beside the picture, what lies beyond the camera's range is outside the playing area, shown black
  g_ppuEnh.clipL = s_clipL = 0x1f8 - camX;
  g_ppuEnh.clipR = s_clipR = 256 + 0x18f8 - camX;
  int cols = (g_ppuEnh.ext + 7) / 8 + 2;  // map columns needed beside each edge (scrolling: +1)
  memcpy(s_wramSave, g_wram, sizeof(g_wram));
  s_mSave = g_m;
  for (int dir = 0; dir < 2; dir++) {
    for (int k = 0; k < cols; k++) {
      uint16_t from = (uint16_t)(g_wram[0xa1] | g_wram[0xa2] << 8);
      if (!rt_call(dir ? 0x02c9c7 : 0x02c960, 8, 0, 0, 0x7e, 100000)) break;
      uint16_t to = (uint16_t)(g_wram[0xa1] | g_wram[0xa2] << 8);
      take_uploads(from, to);
      g_wram[0xa1] = (uint8_t)from;  // keep the queue from filling up
      g_wram[0xa2] = (uint8_t)(from >> 8);
    }
    memcpy(g_wram, s_wramSave, sizeof(g_wram));
    g_m = s_mSave;
  }
}

// Jungle Strike (found by tracing the game):
//   7E:0040/0042  camera x / y (= the BG2 scroll; BG2 is the ground: 32x32 map of 16x16 tiles at
//                 VRAM 0000)
//   80:E35D       the per-frame scroll: moves the camera by 7E:006C / 006E pixels; on crossing a
//                 tile it builds the new map column (the one at camera x + 256 going right, at the
//                 camera going left) and queues its upload
//   7E:2000 + (column & 31) * $200   that column of the whole world, top to bottom, one word per
//                 tile (the game uploads the 32 rows around the camera from it)
//   80:82F8-82FA  the main loop waiting for the next frame (a safe point)
// New rows (flying up or down) only cover the 4:3 picture, so for the columns beside it every row
// around the camera is taken from the column built in the sandbox.
// Jungle Strike in flight: BG2 the ground, BG1 the buildings / trees / fences strip
static bool js_flying_layout(void) {
  const Ppu* p = &g_m.ppu;
  return (p->bgmode & 7) == 1 && (p->bgmode & 0x20) && p->bgsc[0] == 0x04 && p->bgsc[1] == 0x00 && (p->tm & 2);
}

static int js_ext_cols(void) { return (g_ppuEnh.ext + 15) / 16 + 1; }

static void js_take_column(int worldCol, int camRow) {
  int slot = worldCol & 31;
  for (int r = camRow - 2; r < camRow + 17; r++) {
    if (r < 0 || r > 255) continue;
    uint32_t a = 0x2000 + (uint32_t)slot * 0x200 + (uint32_t)r * 2;
    ppu_la_put((uint16_t)(((r & 31) << 5) | slot), (uint16_t)(g_wram[a] | g_wram[a + 1] << 8));
  }
}

static void js_lookahead(void) {
  if (!js_flying_layout()) return;
  // the camera stays within 7F:0F70 (left) .. 7F:0F6C (right, exclusive) (80:9DCA): what lies
  // beyond, beside the picture, is outside the playing area and shown black
  int camX = g_wram[0x40] | g_wram[0x41] << 8;
  int minX = g_wram[0x10f70] | g_wram[0x10f71] << 8, maxX = g_wram[0x10f6c] | g_wram[0x10f6d] << 8;
  if (minX < maxX && maxX <= 0x4000 && camX >= minX && camX < maxX) {
    s_clipL = minX - camX;
    s_clipR = 256 + maxX - 1 - camX;
  } else {
    s_clipL = s_clipR = 0;
  }
  g_ppuEnh.clipL = s_clipL;
  g_ppuEnh.clipR = s_clipR;
  // the main loop must be waiting for the frame (the interrupt's return address on its stack)
  uint32_t ret = (uint32_t)g_wram[0x1dff] << 16 | g_wram[0x1dfe] << 8 | g_wram[0x1dfd];
  if (ret != 0x8082f8 && ret != 0x8082fa) return;
  int cols = js_ext_cols();
  memcpy(s_wramSave, g_wram, sizeof(g_wram));
  s_mSave = g_m;
  for (int dir = 0; dir < 2; dir++) {
    for (int k = 0; k < cols; k++) {
      int step = dir ? 16 : -16;
      g_wram[0x6c] = (uint8_t)step;
      g_wram[0x6d] = (uint8_t)(step >> 8);
      g_wram[0x6e] = g_wram[0x6f] = 0;
      if (!rt_call(0x80e35d, 0, 0, 0, 0x80, 200000)) break;
      int camX = g_wram[0x40] | g_wram[0x41] << 8, camY = g_wram[0x42] | g_wram[0x43] << 8;
      js_take_column((dir ? camX + 256 : camX) >> 4, camY >> 4);
    }
    memcpy(g_wram, s_wramSave, sizeof(g_wram));
    g_m = s_mSave;
  }
}

// Jungle Strike: BG1's strip (buildings, trees, fences) beside the picture. Every 4 frames the game
// draws the objects in view into a buffer (80:EBB4) and uploads the tiles they use, but only for the
// 4:3 picture, and it has room for the graphics of just 4 kinds of object. So for the side areas the
// objects are drawn here, over a wider view, with each tile's graphics taken straight from the ROM:
//   7F:11B2  the level's objects, $4C bytes each, up to one whose first word is 0:
//     +00 flags (bit 0: in BG1, bit 2: not shown)   +08 / +0A column / row (tiles)
//     +10 / +12 width / height (tiles)              +14 its map, from a base address in 7E
//     +1A / +1C bank / address of its kind's graphics
//   7F:1028  the maps' base address, for graphics slot 0 (the others only differ in the slot bits)
//   80:F8CF  where a map entry's tile is in the kind's graphics (128 bytes: 8x8 tiles top left, top
//            right, bottom left, bottom right)
// The last three builds are kept: the picture shows each only once its upload is done (ppu.c
// render_bg picks the one that BG1's scroll belongs to).
static int s_stripNew;

static int rd16w(uint32_t a) { return g_wram[a & 0x1ffff] | g_wram[(a + 1) & 0x1ffff] << 8; }

// 80:83FF JSR $EE01 (the upload), after a build on every 4th frame
void ws_js_strip_built(void) {
  if ((rd16w(0x8aa) & 3) || g_ppuEnh.ext <= 0 || !js_flying_layout()) return;
  s_stripNew = (s_stripNew + 1) % 3;
  JsStripBuild* b = &g_ppuEnh.jsStrips[s_stripNew];
  memset(b, 0, sizeof(*b));
  b->col = rd16w(0x38);
  b->row = rd16w(0x3a);
  int maps = rd16w(0x11028);
  for (uint32_t o = 0x111b2; o + 0x4c <= 0x20000 && rd16w(o); o += 0x4c) {
    if ((rd16w(o) & 5) != 1) continue;
    int w = rd16w(o + 0x10), h = rd16w(o + 0x12), map = maps + rd16w(o + 0x14);
    int c0 = (int16_t)(rd16w(o + 8) - b->col) + JS_STRIP_LEFT, r0 = (int16_t)(rd16w(o + 10) - b->row);
    uint32_t bank = (uint32_t)g_wram[o + 0x1a] << 16;
    int gfx = rd16w(o + 0x1c);
    // (later objects replace earlier ones where they overlap, blank tiles included, as in the game)
    for (int r = r0 < 0 ? 0 : r0; r < r0 + h && r < JS_STRIP_ROWS; r++)
      for (int c = c0 < 0 ? 0 : c0; c < c0 + w && c < JS_STRIP_W; c++) {
        uint16_t e = (uint16_t)rd16w((uint16_t)(map + ((r - r0) * w + c - c0) * 2));
        b->map[r][c] = e;
        b->gfx[r][c] = bank | (uint16_t)(gfx + RD16(0x80f8cf + ((e & 0x3e8) >> 2)));
      }
  }
  b->ok = true;
}

// Urban Strike (found by tracing the game; a conversion of the Genesis version, whose picture is 320
// pixels wide: the SNES one is its middle):
//   7F:1403 / 1405  camera y / x of the 320-pixel picture;  7E:00A2 = x moved at the world's sides by
//                   up to 32 pixels (7E:00AA), so that the SNES picture, which starts 32 further
//                   right, reaches them
//   7F:13BB, 1363   the two map layers (BG2: ground, BG1: buildings), 512x512 pixels, always filled:
//     +18 / +1A     the world y / x where the filled window starts
//     +2A / +2E     the least / greatest x it may have
//     +38..3F       camera y0, x0, y1, x1 that the window is good for (x1 = window x + 512 - 320);
//                   when the camera leaves that, the window moves by a tile (B2:A6D0) and the game
//                   loads the new column (ground, then the buildings on it)
//   7F:3D75         the level (address): +12 / +16 its left / right side
// For the extended view the camera's x range is made narrower on both sides, so each column is
// loaded by the game itself before the wider picture gets there.
#define US_BG2 0x113bb

static int us_margin(void) {
  int m = g_ppuEnh.ext > 0 ? (g_ppuEnh.ext + 15) & ~7 : 0;
  return m > 88 ? 88 : m;  // (leaves at least 16 of the 192 pixels)
}

// B2:A369, a level starts: $08 = the window's x, the camera's: put the camera in its middle instead
// (the game keeps it within the level next)
void ws_us_start(void) {
  if (!us_margin()) return;
  int x = rd16w(0x08) - (512 - 320) / 2;
  if (x < 0) x = 0;
  g_wram[0x08] = (uint8_t)x;
  g_wram[0x09] = (uint8_t)(x >> 8);
}

// B2:97E5, a layer's window has moved (the layer: 7F:[$24]) and +38..3F are set
void ws_us_window(void) {
  int m = us_margin();
  if (!m) return;
  uint32_t l = 0x10000u + (uint32_t)rd16w(0x24);
  int x = (int16_t)rd16w(l + 0x1a), lo = x, hi = x + 512 - 320;
  if (x > (int16_t)rd16w(l + 0x2a)) lo += m;  // (at the world's sides there is no more to load)
  if (x < (int16_t)rd16w(l + 0x2e)) hi -= m;
  g_wram[l + 0x3a] = (uint8_t)lo;
  g_wram[l + 0x3b] = (uint8_t)(lo >> 8);
  g_wram[l + 0x3e] = (uint8_t)hi;
  g_wram[l + 0x3f] = (uint8_t)(hi >> 8);
}

// B2:A7DB / A7FD, A = how far the window is to move left / right, worked out for the 320-pixel
// picture: one tile for the wider one (a column is loaded per move)
void ws_us_step(int step) {
  if (!us_margin()) return;
  int a = (int16_t)g_cpu.a;
  if (step < 0 ? a > step : a < step) g_cpu.a = (uint16_t)step;
}

// in flight: the scroll registers follow the camera (on the status screen, also BG1 and BG2 with the
// same maps, $A2 is the status screen's own x)
bool us_flying(int* worldX) {
  const Ppu* p = &g_m.ppu;
  // (BG1 is switched to another map for the lines at the bottom while those show a message)
  if ((p->bgmode & 7) != 1 || p->bgsc[1] != 0x73 || (p->tm & 3) != 3) return false;
  // the scroll registers hold the camera as of the last upload
  int shift = (int16_t)(rd16w(0xa2) - rd16w(0x11405));
  if (shift < -32 || shift > 32) return false;
  int cam = rd16w(0xa2) + 32, d = ((p->hofs[1] - cam) & 0x3ff);
  if (d >= 0x200) d -= 0x400;
  if (d < -32 || d > 32) return false;
  *worldX = cam + d;
  return true;
}

// The vblank handler sometimes copies more than vblank has time for (it writes VRAM a word at a time
// with the picture blanked): the picture is then switched on late, a black band at the top that comes
// and goes (on the title screen often). It gets extra CPU time while the picture stands still.
void us_nmi_begin(void) { rt_grant_time(40); }
void us_nmi_end(void) { rt_grant_end(); }

static void us_lookahead(void) {
  int x;
  const Ppu* tp = &g_m.ppu;
  // the title screen: the city (BG2) scrolling up behind the title (BG1), both 320 pixels wide from
  // BG x 0 (BG1 holds a stray copy of a letter beyond that); the city is drawn repeating
  if ((tp->bgmode & 7) == 1 && tp->bgsc[0] == 0x63 && tp->bgsc[1] == 0x73 && tp->hofs[0] == 32 &&
      tp->hofs[1] == 32 && tp->vofs[0] == 0xfff3 && tp->vofs[1] != tp->vofs[0]) {
    g_ppuEnh.wrapW[0] = g_ppuEnh.wrapW[1] = 320;
    return;
  }
  if (!us_flying(&x)) {
    // the status screen (and its map / mission pages): 320 pixels wide from BG x 0, with whatever
    // the 512-pixel map holds on either side
    const Ppu* p = &g_m.ppu;
    int h = p->hofs[1] & 0x3ff;
    if (g_ppuEnh.ext > 0 && (p->bgmode & 7) == 1 && p->bgsc[1] == 0x73 && h < 64 && p->hofs[0] == p->hofs[1]) {
      g_ppuEnh.clipL = -h;
      g_ppuEnh.clipR = 320 - h;
    }
    return;
  }
  int win = (int16_t)rd16w(US_BG2 + 0x1a);
  uint32_t level = (uint32_t)rd16w(0x13d75) | (uint32_t)g_wram[0x13d77] << 16;
  int left = RD16((level + 0x12) & 0xffffff), right = RD16((level + 0x16) & 0xffffff);
  if (x < win || x + 256 > win + 512 || right < left + 512 || right > 0x4000) return;
  g_ppuEnh.mapWhole = true;
  g_ppuEnh.mapSc[0] = 0x63;
  g_ppuEnh.mapSc[1] = 0x73;
  g_ppuEnh.mapL = win - x;
  g_ppuEnh.mapR = win + 512 - x;
  g_ppuEnh.clipL = left - x;
  g_ppuEnh.clipR = right - x;
}

// title screens whose backgrounds repeat across (see wrapW)
static void title_screens(void) {
  const Ppu* p = &g_m.ppu;
  if ((p->bgmode & 7) != 1) return;
  if (g_curGame == 0 && p->bgsc[0] == 0x21 && p->bgsc[1] == 0x28 && p->bgsc[2] == 0x7c) {
    // Desert Strike: the desert (BG2) is one 256-pixel picture that scrolls round
    g_ppuEnh.wrapW[1] = 256;
  } else if (g_curGame == 1 && (p->bgmode & 0x30) == 0x30 && p->bgsc[0] == 0x00 && p->bgsc[1] == 0x04 &&
             p->bgsc[2] == 0x09) {
    // Jungle Strike: the sky (BG1, scrolled line by line by HDMA) and the jungle in front (BG2),
    // 512 pixels across each, repeating
    g_ppuEnh.wrapW[0] = g_ppuEnh.wrapW[1] = 512;
  }
}

void lookahead_frame(void) {
  g_ppuEnh.clipL = g_ppuEnh.clipR = 0;  // no limits unless the game's look-ahead sets them
  memset(g_ppuEnh.wrapW, 0, sizeof(g_ppuEnh.wrapW));
  memset(g_ppuEnh.bgHideCols, 0, sizeof(g_ppuEnh.bgHideCols));
  g_ppuEnh.smoothMain = -1;
  g_ppuEnh.smoothWith = 0;
  g_ppuEnh.smoothWhole = false;
  g_ppuEnh.jsStrip = false;
  g_ppuEnh.mapWhole = false;
  if (g_curGame == 1 && js_flying_layout()) {
    // Jungle Strike in flight. BG1 (the strip, see ws_js_strip_built) is uploaded as 23 map columns
    // from its left edge, but the game draws objects whole only into the first 21: the 22nd is cut
    // short and the 23rd holds the start of the next row. The original picture never reaches them.
    // Beside it the strip drawn by ws_js_strip_built is shown; until there is one, those columns are left out (else they would show stray pieces of buildings).
    g_ppuEnh.jsStrip = g_ppuEnh.ext > 0;
    g_ppuEnh.bgHideCols[0] = (1u << 21) | (1u << 22);
    // Smooth scrolling follows the ground (BG2); BG1 is part of the same world (its scroll only
    // differs by the strip's left edge, which jumps a tile at each redraw), so it moves with the
    // ground rather than staying put. The camera moves 3 pixels a frame, which would put the
    // in-between pictures on half pixels (blurred): they are shifted by whole pixels.
    g_ppuEnh.smoothMain = 1;
    g_ppuEnh.smoothWith = 1;
    g_ppuEnh.smoothWhole = true;
  } else {
    for (int k = 0; k < 3; k++) g_ppuEnh.jsStrips[k].ok = false;
  }
  if (g_ppuEnh.ext <= 0) return;
  title_screens();
  if (g_curGame == 0) ds_lookahead();
  else if (g_curGame == 1) js_lookahead();
  else us_lookahead();
}

// Desert Strike hook (tools/recomp.py HOOKS), at the sprite-piece writers' CMP #$0100: A is the
// piece's screen x (16 bits, not negative). The game hides pieces at x >= 256; in the extended view
// the ones up to its right edge go to the game's path for x < 0 ('target'), which stores the low 8
// bits and sets the 9th: the PPU shows such sprites at the right (ppu.c render_obj).
int ws_ds_sprite_x(uint16_t target) {
  int ext = g_ppuEnh.ext;
  if (ext <= 0 || g_cpu.a < 0x100 || g_cpu.a >= 256 + ext) return -1;
  return target;
}
