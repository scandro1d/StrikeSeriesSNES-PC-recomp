// Optional HUD (Desert, Jungle and Urban Strike): fuel, armor, load, lives and ammo in a strip along the top of the
// picture while flying (the game itself only shows them on the status screen, behind Start).
//
// Where the game keeps them (found from the status screen code, 02:9D45-9E19):
//   7E:255C  the player's helicopter (object address)
//            +28 armor; +30 / +34 / +38 the gun / Hydra / Hellfire records, each with its count at +10
//   7E:2098  fuel      7E:209C  load (people on board)      7E:209E  lives
#include <stdio.h>
#include <string.h>
#include "rt.h"
#include "snes.h"
#include "games.h"

// 3x5 glyphs (bit 2 = leftmost column) for '/', '0'..'9' and 'A'..'Z'
static const uint8_t kDigits[10][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
  {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{7,5,7,5,7},{7,5,7,1,7}};
static const uint8_t kLetters[26][5] = {
  {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},{7,4,6,4,4},{3,4,5,5,3},
  {5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},{5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{6,5,5,5,5},
  {2,5,5,5,2},{6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},{5,5,5,5,7},
  {5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},{7,1,2,4,7}};
static const uint8_t kSlash[5] = {1, 1, 2, 4, 4};

#define HUD_H 9   // strip height in lines
#define GLYPH_Y 2 // first glyph line

static uint32_t s_shade;  // colors are dimmed with the screen brightness (fades)

static uint32_t shade(uint32_t c) {
  uint32_t r = (c >> 16 & 0xff) * s_shade >> 4, g = (c >> 8 & 0xff) * s_shade >> 4, b = (c & 0xff) * s_shade >> 4;
  return 0xff000000u | r << 16 | g << 8 | b;
}

// draws s at picture x (-ext..) on the strip; returns the x after it
static int put_text(int x, const char* s, uint32_t color, bool draw) {
  uint32_t c = shade(color);
  for (; *s; s++, x += 4) {
    const uint8_t* g = NULL;
    if (*s >= '0' && *s <= '9') g = kDigits[*s - '0'];
    else if (*s >= 'A' && *s <= 'Z') g = kLetters[*s - 'A'];
    else if (*s == '/') g = kSlash;
    if (!g || !draw) continue;
    for (int r = 0; r < 5; r++)
      for (int b = 0; b < 3; b++)
        if (g[r] & (4 >> b)) {
          int i = (GLYPH_Y + r) * PPU_FB_W + PPU_MAX_EXT + x + b;
          g_fb[i] = c;
        }
  }
  return x;
}

static uint16_t rd16(uint32_t a) { return (uint16_t)(g_wram[a & 0x1ffff] | g_wram[(a + 1) & 0x1ffff] << 8); }

// the helicopter's stats, or false when not flying (title, briefing, status screen, map...)
static bool ds_stats(int v[7]) {
  const Ppu* p = &g_m.ppu;
  if ((p->bgmode & 7) != 1 || p->bgsc[0] != 0x21 || p->bgsc[1] != 0x29) return false;
  if (!(p->tm & 1)) return false;  // the status screen and the briefing: same layout, no BG1
  int camX = rd16(0x8b);
  if (camX < 0x1f8 || camX > 0x18f8) return false;
  uint16_t heli = rd16(0x255c);
  if (heli < 0x2000 || heli > 0xff00) return false;
  uint16_t gun = rd16(heli + 0x30), hyd = rd16(heli + 0x34), msl = rd16(heli + 0x38);
  if (gun < 0x2000 || hyd < 0x2000 || msl < 0x2000) return false;
  v[0] = rd16(0x2098);        // fuel
  v[1] = rd16(heli + 0x28);   // armor
  v[2] = rd16(0x209c);        // load
  v[3] = rd16(0x209e);        // lives
  v[4] = rd16(gun + 0x10);    // guns
  v[5] = rd16(msl + 0x10);    // missiles (Hellfires)
  v[6] = rd16(hyd + 0x10);    // Hydras
  return true;
}

// Jungle Strike (from the status screen code, 80:81CF-8206; bank 7F unless noted):
//   7E:0848  the player's helicopter (object address): +6A armor
//   7F:110A  the player's supplies (address): +00 load, +0E fuel, +10 Hellfires, +12 Hydras, +14 guns
//   7E:08B2  lives
static bool js_stats(int v[7]) {
  const Ppu* p = &g_m.ppu;
  // (the game blanks the last lines of every frame, so the forced blank bit says nothing here)
  if ((p->bgmode & 7) != 1 || !(p->bgmode & 0x20) || p->bgsc[0] != 0x04 || p->bgsc[1] != 0x00) return false;
  if (!(p->tm & 2)) return false;
  uint16_t heli = rd16(0x0848), sup = rd16(0x1110a);
  if (heli < 0x1000 || heli > 0xff00 || sup < 0x1000 || sup > 0xff00) return false;
  int armor = (int16_t)rd16(0x10000 + heli + 0x6a), fuel = (int16_t)rd16(0x10000 + sup + 0x0e);
  v[0] = fuel < 0 ? 0 : fuel;
  v[1] = armor < 0 ? 0 : armor;
  v[2] = rd16(0x10000 + sup);           // load
  v[3] = rd16(0x08b2);                  // lives
  v[4] = rd16(0x10000 + sup + 0x14);    // guns
  v[5] = rd16(0x10000 + sup + 0x10);    // missiles (Hellfires)
  v[6] = rd16(0x10000 + sup + 0x12);    // Hydras
  return true;
}

// Urban Strike (from the status screen code, B2:E7D0-E984; bank 7F):
//   7F:49E7  the player's helicopter (long address): +2C armor; +34 / +38 / +3C the gun / rocket /
//            missile records (long addresses), each with its count at +12
//   7F:10DB  fuel      7F:10DF  load      7F:10E3  lives
static uint32_t rd24(uint32_t a) { return rd16(a) | (uint32_t)g_wram[(a + 2) & 0x1ffff] << 16; }

static int us_count(uint32_t heli, int off) {
  uint32_t r = rd24(heli + off);
  if (!r) return 0;  // (no missiles in some helicopters)
  if ((r >> 16) != 0x7f) return -1;
  return (int16_t)rd16(0x10000 + (r & 0xffff) + 0x12);
}

static bool us_stats(int v[7]) {
  int x;
  if (!us_flying(&x)) return false;
  uint32_t heli = rd24(0x149e7);
  if ((heli >> 16) != 0x7f || (heli & 0xffff) < 0x1000) return false;
  heli = 0x10000 + (heli & 0xffff);
  int armor = (int16_t)rd16(heli + 0x2c), fuel = (int16_t)rd16(0x110db);
  int gun = us_count(heli, 0x34), rkt = us_count(heli, 0x38), msl = us_count(heli, 0x3c);
  if (gun < 0 || rkt < 0 || msl < 0) return false;
  v[0] = fuel < 0 ? 0 : fuel;
  v[1] = armor < 0 ? 0 : armor;
  v[2] = rd16(0x110df);  // load
  v[3] = rd16(0x110e3);  // lives
  v[4] = gun;
  v[5] = msl;
  v[6] = rkt;
  return true;
}

void hud_frame(void) {
  if (!g_ppuEnh.dsHud) return;
  int v[7], armorLow;
  if (g_curGame == 0) { if (!ds_stats(v)) return; armorLow = 150; }        // of 600
  else if (g_curGame == 1) { if (!js_stats(v)) return; armorLow = 250; }  // of 1000
  else { if (!us_stats(v)) return; armorLow = 250; }                       // of 1000
  if (g_ppuMidInidisp & 0x80) return;  // the picture was blanked
  s_shade = (uint32_t)(g_ppuMidInidisp & 0x0f) + 1;
  int ext = g_ppuEnh.ext, w = 256 + 2 * ext;

  static const char* const kLong[3][7] = {{"FUEL", "ARMOR", "LOAD", "LIVES", "GUNS", "MISSILES", "HYDRAS"},
                                          {"FUEL", "ARMOR", "LOAD", "LIVES", "GUNS", "HFIRE", "HYDRAS"},
                                          {"FUEL", "ARMOR", "LOAD", "LIVES", "GUNS", "MISSILES", "ROCKETS"}};
  static const char* const kShortNames[3][7] = {{"FUEL", "ARM", "LOAD", "LIVES", "GUN", "MSL", "HYD"},
                                                {"FUEL", "ARM", "LOAD", "LIVES", "GUN", "HFIRE", "HYD"},
                                                {"FUEL", "ARM", "LOAD", "LIVES", "GUN", "MSL", "RKT"}};
  int gi = g_curGame < 0 ? 0 : g_curGame > 2 ? 2 : g_curGame;
  const char* const* kShort = kShortNames[gi];
  char val[7][8];
  for (int i = 0; i < 7; i++) snprintf(val[i], sizeof(val[i]), "%d", v[i] > 99999 ? 99999 : v[i]);
  // full names when they fit with some room between the items, else short ones
  const char* const* names = kLong[gi];
  int total = 0;
  for (int pass = 0; pass < 2; pass++) {
    total = 0;
    for (int i = 0; i < 7; i++) total += put_text(0, names[i], 0, false) + 4 + put_text(0, val[i], 0, false) - 4;
    if (total + 8 * 8 <= w) break;
    names = kShort;
  }
  int gap = (w - total) / 8;

  // darkened strip
  for (int y = 0; y < HUD_H; y++) {
    uint32_t* row = &g_fb[y * PPU_FB_W + PPU_MAX_EXT - ext];
    uint8_t* m = &g_sprMask[y * PPU_FB_W + PPU_MAX_EXT - ext];
    for (int x = 0; x < w; x++) {
      uint32_t c = row[x];
      row[x] = 0xff000000u | ((c >> 2) & 0x3f3f3f);
      m[x] = 2;  // smooth scrolling leaves the strip where it is
    }
  }
  const uint32_t label = 0xd8a040, white = 0xf0f0f0, low = 0xff5040;
  bool warn[7] = {v[0] <= 20, v[1] <= armorLow, false, v[3] <= 1, v[4] == 0, v[5] == 0, v[6] == 0};
  int x = -ext + gap + ((w - total) - gap * 8) / 2;
  for (int i = 0; i < 7; i++) {
    x = put_text(x, names[i], label, true) + 4;
    x = put_text(x, val[i], warn[i] ? low : white, true) - 4 + gap;
  }
}
