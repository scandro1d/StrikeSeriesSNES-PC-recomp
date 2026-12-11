// SNES hardware state: PPU, DMA / HDMA, CPU I/O registers, sound CPU (SPC700) and DSP. Everything
// that is saved in a save state lives in one plain struct (no pointers), so states are a straight copy.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "cpu_rt.h"

#define PPU_MAX_EXT 112                  // widescreen: extra pixels per side
#define PPU_FB_W (256 + 2 * PPU_MAX_EXT)
// widescreen: pixels drawn beyond each side of the picture (not shown), so that smooth scrolling has
// real picture to bring in at the edges when it shifts the background
#define PPU_SMOOTH_MARGIN 8
static inline int ppu_margin(int ext) {
  int m = ext > 0 ? PPU_SMOOTH_MARGIN : 0;
  return ext + m > PPU_MAX_EXT ? PPU_MAX_EXT - ext : m;
}
#define PPU_FB_H 224                     // visible lines 1..224

#define MASTER_PER_LINE 1364
#define LINES_PER_FRAME 262
#define VBLANK_LINE 225
#define HBLANK_HPOS 1096                 // where a line is drawn and HDMA runs

typedef struct Ppu {
  uint16_t vram[0x8000];
  uint16_t cgram[256];
  uint8_t oam[544];
  // registers
  uint8_t inidisp, obsel, bgmode, mosaic, bgsc[4], bgnba[2], vmain, m7sel, w12sel, w34sel, wobjsel;
  uint8_t wh[4], wbglog, wobjlog, tm, ts, tmw, tsw, cgwsel, cgadsub, setini;
  uint16_t hofs[4], vofs[4], m7hofs, m7vofs;
  int16_t m7[6];               // A B C D X Y
  uint8_t fixedR, fixedG, fixedB;
  uint16_t oamaddr, oamaddrReload;
  uint8_t oamLatch, oamPrio;
  uint16_t vaddr, vbuf;
  uint8_t cgaddr, cgHigh, cgLatch;
  uint8_t bgLatch, bgLatchH, m7Latch;
  uint16_t mulResult;          // $2134-2136 (signed 16 x 8)
  int32_t m7mul;
  uint16_t hcount, vcount;     // latched by $2137
  uint8_t hFlip, vFlip, latched;
  uint8_t ppu1Open, ppu2Open;
  int mosaicStart;
} Ppu;

typedef struct Dma {
  uint8_t ctrl, bAddr, aBank, indBank, lineCounter, unused;
  uint16_t aAddr, size;        // size doubles as the HDMA indirect address
  uint16_t tableAddr;          // HDMA current table address
  uint8_t hdmaDone, hdmaDoTransfer;
} Dma;

typedef struct Dsp {
  uint8_t reg[128];
  // per voice
  struct {
    int32_t brrAddr, brrOff;   // current BRR block, nibble offset in it (0..15)
    int16_t buf[12];           // decoded samples (ring of the last 12)
    int bufPos;
    uint32_t pitchCounter;
    int envMode;               // 0 attack, 1 decay, 2 sustain, 3 release
    int env, hiddenEnv;
    int out;                   // last output (for pitch modulation)
    int keyOnDelay;
    uint8_t brrHeader;
  } v[8];
  int counter;                 // envelope / noise rate counter
  int noise;
  int echoPos, echoLen;
  int16_t echoHist[8][2];
  int echoHistPos;
  uint8_t konLatch, koffLatch, everyOther;
} Dsp;

typedef struct Spc {
  uint8_t ram[0x10000];
  uint8_t a, x, y, sp, psw;
  uint16_t pc;
  uint8_t inPort[4], outPort[4];  // CPU -> SPC, SPC -> CPU
  uint8_t control, dspAddr, timerTarget[3], timerOut[3], timerEnable[3];
  int timerDiv[3], timerCnt[3];
  int32_t cycles;                 // SPC cycles towards the next DSP sample (32)
  int64_t debt;                   // master clocks owed to the SPC (scaled, see spc.c)
  uint8_t stopped;
  Dsp dsp;
} Spc;

typedef struct Machine {
  uint32_t magic, version;
  Ppu ppu;
  Dma dma[8];
  Spc spc;
  // timing
  int line, hpos;              // hpos in master clocks 0..1363
  uint32_t frame;
  uint64_t masterClock;
  // CPU I/O
  uint8_t nmitimen, wrio, memsel, hdmaen;
  uint16_t htime, vtime;
  uint8_t wrmpya, wrmpyb;
  uint16_t wrdiv, rddiv, rdmpy;
  uint8_t nmiFlag, irqFlag, nmiPending, irqLine, autoJoyBusy;
  uint16_t joy[4];             // auto-read results
  uint8_t joyStrobe;
  uint32_t joyShift[2];
  int32_t cpuStall;            // master clocks the CPU loses to HDMA
  // overclock ("remove slowdown"): CPU time given at vblank start while the hardware waits
  int32_t ocBudget;
  uint8_t ocNmiDeferred;
  uint8_t openBus;
  uint32_t wmaddr;             // $2181-2183: WRAM port address
  int32_t spcAhead;            // master clocks the SPC ran ahead of the CPU (overclock)
} Machine;

extern Machine g_m;
extern uint8_t g_wram[0x20000];
extern uint8_t g_sram[0x8000];
extern uint32_t g_fb[PPU_FB_H * PPU_FB_W];      // XRGB8888, game pixel (0,0) at column PPU_MAX_EXT
// smooth scrolling: the picture without sprites, which pixels a sprite covers (1) or stay put (2:
// backgrounds that do not scroll, overlays), and each line's
// scroll position of the main background layer (-1 = none)
extern uint32_t g_fbBg[PPU_FB_H * PPU_FB_W];
extern uint8_t g_sprMask[PPU_FB_H * PPU_FB_W];
extern int16_t g_lineScroll[PPU_FB_H];
extern int16_t g_lineScrollY[PPU_FB_H];
extern uint16_t g_padState[2];  // SNES button bits as read: B Y Select Start Up Down Left Right A X L R (bit 15 .. 4)
extern bool g_frameDone;

// Jungle Strike: BG1's strip (buildings, trees, fences) for the side areas, as drawn by lookahead.c:
// the 21 columns the game's own strip covers and more on each side
#define JS_STRIP_ROWS 20
#define JS_STRIP_LEFT 16  // strip columns added on each side
#define JS_STRIP_W (JS_STRIP_LEFT + 21 + JS_STRIP_LEFT)
typedef struct JsStripBuild {
  bool ok;
  int col, row;  // the build's first column / row in the world (tiles; $38 / $3A)
  uint16_t map[JS_STRIP_ROWS][JS_STRIP_W];  // world column col + c at c + JS_STRIP_LEFT (0 = nothing)
  uint32_t gfx[JS_STRIP_ROWS][JS_STRIP_W];  // its tile's graphics (address in the ROM, 128 bytes)
} JsStripBuild;
typedef struct PpuEnh {
  int ext;              // extra pixels per side to render (0 = 4:3)
  bool noSpriteLimit;   // draw every sprite on a line (no 32-sprite / 34-tile dropout)
  bool smoothBuffers;   // fill g_fbBg / g_sprMask (smooth scrolling)
  int clipL, clipR;     // picture x outside [clipL, clipR) is black (beyond the map: look-ahead)
  bool dsHud;           // stats strip along the top (hud.c)
  // per game screen (lookahead.c, set each frame):
  uint32_t bgHideCols[4]; // map columns (bit = column 0-31) never shown beside the picture
  int smoothMain;         // smooth scrolling follows this background (-1: the first one shown)
  uint8_t smoothWith;     // backgrounds that move with it although their scroll differs
  bool smoothWhole;       // smooth scrolling in whole pixels (no blending between pixels)
  // Urban Strike in flight: the tilemaps at mapSc (as in $2107-2108) hold the map whole for picture
  // x from mapL to mapR - 1
  bool mapWhole;
  // title screens: a layer whose picture repeats every wrapW[n] pixels across (0: as usual): it is
  // drawn beside the picture as it is
  uint16_t wrapW[4];
  uint8_t mapSc[2];
  int mapL, mapR;
  // Jungle Strike in flight (lookahead.c): BG1's strip beside the picture, the last builds
  bool jsStrip;
  JsStripBuild jsStrips[3];
} PpuEnh;
extern PpuEnh g_ppuEnh;
extern int g_overclockLines;

// cartridge
bool cart_load(const uint8_t* data, int size);
void mem_map(void);

// PPU
void ppu_reset(void);
uint8_t ppu_read(uint16_t a);
void ppu_write(uint16_t a, uint8_t v);
void ppu_render_line(int line);
extern uint8_t g_ppuMidInidisp;  // $2100 at the middle of the last picture
void ppu_la_put(uint16_t vaddr, uint16_t entry);  // widescreen look-ahead: map entry beside the screen
void ppu_frame_start(void);
void ppu_latch_counters(void);

// sound
void spc_reset(void);
void spc_catch_up(void);             // run the SPC700 up to the CPU's time
void spc_add_master(int32_t clocks); // the CPU's time moved on
void spc_run_ahead(int32_t clocks);  // extra SPC time (overclock: the CPU waits on the SPC in its extra time)
uint8_t spc_read_port(int i);
void spc_write_port(int i, uint8_t v);
int spc_take_samples(int16_t* stereo, int maxFrames, double outRate);  // returns frames
extern int g_spcVoiceMask;  // voices heard (bit per voice); test runs record single voices
void spc_drop_samples(void);
