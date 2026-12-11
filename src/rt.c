// Runtime core: memory map (LoROM), CPU I/O registers, DMA / HDMA, the scanline timeline with its
// interrupts, the block dispatcher with its interpreter fallback, logging of entry points the
// static recompiler missed, overclocking (remove slowdown) and save states.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rt.h"
#include "snes.h"

Cpu65816 g_cpu;
const uint8_t* g_rdPage[2048];
uint8_t* g_wrPage[2048];
int32_t g_cyc, g_evt, g_speed = 8;
uint8_t g_wai, g_stp;
Machine g_m;
uint8_t g_wram[0x20000];
uint8_t g_sram[0x8000];
uint16_t g_padState[2];
int g_overclockLines;
RtStats g_rtStats;
bool g_rtForceInterp;
bool g_frameDone;

static uint8_t* s_rom;
static int s_romSize;
static int s_sramSize;
static uint8_t s_openPage[0x2000];  // reads of unmapped ROM-area pages

// ------------------------------------------------------------------ cartridge / memory map
bool cart_load(const uint8_t* data, int size) {
  if (size % 0x8000 == 512) { data += 512; size -= 512; }  // copier header
  if (size < 0x8000) return false;
  free(s_rom);
  s_rom = malloc(size);
  memcpy(s_rom, data, size);
  s_romSize = size;
  uint8_t ss = s_rom[0x7fd8];
  s_sramSize = ss && ss <= 5 ? (1024 << ss) : 0;
  if (s_sramSize > (int)sizeof(g_sram)) s_sramSize = sizeof(g_sram);
  mem_map();
  return true;
}

void mem_map(void) {
  for (int bank = 0; bank < 256; bank++) {
    for (int page = 0; page < 8; page++) {
      int i = bank * 8 + page;
      uint32_t addr = page * 0x2000;
      const uint8_t* r = NULL;
      uint8_t* w = NULL;
      if (bank == 0x7e || bank == 0x7f) {
        r = w = &g_wram[(bank - 0x7e) * 0x10000 + addr];
      } else if (page >= 4) {
        r = &s_rom[((bank & 0x7f) * 0x8000 + (addr - 0x8000)) % s_romSize];
      } else if (!(bank & 0x40)) {
        if (page == 0) r = w = &g_wram[addr];  // low 8 KB of WRAM in every system bank
        // pages 1-3: I/O and expansion -> bus
      } else if ((bank & 0x7f) >= 0x70 && s_sramSize) {
        // SRAM (70-7D / F0-FF, 0000-7FFF) goes through the bus (size mirroring)
      } else {
        r = &s_rom[((bank & 0x7f) * 0x8000 + addr) % s_romSize];  // LoROM mirror
      }
      g_rdPage[i] = r;
      g_wrPage[i] = w;
    }
  }
  (void)s_openPage;
}

// ------------------------------------------------------------------ DMA
static const uint8_t kDmaPattern[8][4] = {
  {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}, {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}};
static const uint8_t kDmaLen[8] = {1, 2, 2, 4, 4, 4, 2, 4};

static uint8_t bbus_read(uint8_t b);
static void bbus_write(uint8_t b, uint8_t v);

// A-bus side of a DMA: no access to the B bus or the DMA registers through it
static uint8_t abus_read(uint32_t a) {
  uint16_t o = (uint16_t)a;
  if (!(a & 0x400000) && ((o >= 0x2100 && o < 0x2200) || (o >= 0x4300 && o < 0x4380))) return g_m.openBus;
  return RD(a);
}
static void abus_write(uint32_t a, uint8_t v) {
  uint16_t o = (uint16_t)a;
  if (!(a & 0x400000) && ((o >= 0x2100 && o < 0x2200) || (o >= 0x4300 && o < 0x4380))) return;
  WR(a, v);
}

static void dma_run(uint8_t mask) {
  for (int ch = 0; ch < 8; ch++) {
    if (!(mask & (1 << ch))) continue;
    Dma* d = &g_m.dma[ch];
    int mode = d->ctrl & 7, step = (d->ctrl & 0x08) ? 0 : (d->ctrl & 0x10) ? -1 : 1;
    uint32_t count = d->size ? d->size : 0x10000;
    g_cyc += 8 * 8;
    for (uint32_t i = 0; i < count; i++) {
      uint8_t b = (uint8_t)(d->bAddr + kDmaPattern[mode][i & 3]);
      uint32_t a = (uint32_t)d->aBank << 16 | d->aAddr;
      if (d->ctrl & 0x80) abus_write(a, bbus_read(b));
      else bbus_write(b, abus_read(a));
      d->aAddr = (uint16_t)(d->aAddr + step);
    }
    g_cyc += (int32_t)count * 8;
    d->size = 0;
  }
}

static void hdma_init(void) {
  for (int ch = 0; ch < 8; ch++) {
    Dma* d = &g_m.dma[ch];
    d->hdmaDone = 1;
    if (!(g_m.hdmaen & (1 << ch))) continue;
    d->tableAddr = d->aAddr;
    d->lineCounter = RD((uint32_t)d->aBank << 16 | d->tableAddr++);
    if (d->ctrl & 0x40) {
      d->size = RD16((uint32_t)d->aBank << 16 | d->tableAddr);
      d->tableAddr += 2;
    }
    d->hdmaDone = d->lineCounter == 0;
    d->hdmaDoTransfer = 1;
    g_m.cpuStall += 8 * 3;
  }
}

static void hdma_run(void) {
  for (int ch = 0; ch < 8; ch++) {
    Dma* d = &g_m.dma[ch];
    if (!(g_m.hdmaen & (1 << ch)) || d->hdmaDone) continue;
    int mode = d->ctrl & 7;
    g_m.cpuStall += 8 * 2;
    if (d->hdmaDoTransfer) {
      for (int i = 0; i < kDmaLen[mode]; i++) {
        uint32_t a = (d->ctrl & 0x40) ? ((uint32_t)d->indBank << 16 | d->size++) : ((uint32_t)d->aBank << 16 | d->tableAddr++);
        uint8_t b = (uint8_t)(d->bAddr + kDmaPattern[mode][i]);
        if (d->ctrl & 0x80) abus_write(a, bbus_read(b));
        else bbus_write(b, abus_read(a));
      }
      g_m.cpuStall += 8 * kDmaLen[mode];
    }
    d->lineCounter--;
    d->hdmaDoTransfer = d->lineCounter & 0x80;
    if (!(d->lineCounter & 0x7f)) {
      d->lineCounter = RD((uint32_t)d->aBank << 16 | d->tableAddr++);
      if (d->ctrl & 0x40) {
        d->size = RD16((uint32_t)d->aBank << 16 | d->tableAddr);
        d->tableAddr += 2;
      }
      if (!d->lineCounter) d->hdmaDone = 1;
      d->hdmaDoTransfer = 1;
    }
  }
}

// ------------------------------------------------------------------ timeline
static bool s_irqThisLine;

static int hirq_pos(void) { return g_m.htime * 4 + 14; }

static void line_start(void) {
  int L = g_m.line;
  s_irqThisLine = false;
  if (L == 0) {
    g_m.nmiFlag = 0;
    ppu_frame_start();
    hdma_init();
  }
  if (L == VBLANK_LINE) {
    g_frameDone = true;
    g_m.nmiFlag = 1;
    if (!(g_m.ppu.inidisp & 0x80)) g_m.ppu.oamaddr = g_m.ppu.oamaddrReload;
    if (g_m.nmitimen & 1) {
      g_m.autoJoyBusy = 1;
      for (int i = 0; i < 2; i++) g_m.joy[i] = g_padState[i];
      g_m.joy[2] = g_m.joy[3] = 0;
    }
    if (g_overclockLines > 0) {
      g_m.ocBudget = g_overclockLines * MASTER_PER_LINE;
      if (g_m.nmitimen & 0x80) g_m.ocNmiDeferred = 1;
    } else if (g_m.nmitimen & 0x80) {
      g_m.nmiPending = 1;
    }
  }
  if (L == VBLANK_LINE + 3) g_m.autoJoyBusy = 0;
  if ((g_m.nmitimen & 0x30) == 0x20 && L == g_m.vtime) { g_m.irqFlag = 1; g_m.irqLine = 1; }
}

static void at_hblank(void) {
  int L = g_m.line;
  if (L >= 1 && L <= 224) ppu_render_line(L);
  if (L < 224) hdma_run();
}

static int next_event(void) {
  int h = g_m.hpos, d = MASTER_PER_LINE - h;
  if (h < HBLANK_HPOS && HBLANK_HPOS - h < d) d = HBLANK_HPOS - h;
  int m = g_m.nmitimen & 0x30;
  if ((m == 0x10 || (m == 0x30 && g_m.line == g_m.vtime))) {
    int p = hirq_pos();
    if (p > h && p - h < d) d = p - h;
  }
  return d;
}

static void advance(int n) {
  spc_add_master(n);
  g_m.masterClock += (uint64_t)n;
  while (n > 0) {
    int d = next_event();
    int step = n < d ? n : d;
    int h0 = g_m.hpos;
    g_m.hpos += step;
    n -= step;
    if (h0 < HBLANK_HPOS && g_m.hpos >= HBLANK_HPOS) at_hblank();
    int m = g_m.nmitimen & 0x30;
    if ((m == 0x10 || (m == 0x30 && g_m.line == g_m.vtime)) && h0 < hirq_pos() && g_m.hpos >= hirq_pos()) {

      g_m.irqFlag = 1;
      g_m.irqLine = 1;
    }
    if (g_m.hpos >= MASTER_PER_LINE) {
      g_m.hpos -= MASTER_PER_LINE;
      if (++g_m.line >= LINES_PER_FRAME) { g_m.line = 0; g_m.frame++; }
      line_start();
    }
  }
}

static void update_evt(void) {
  if (g_m.nmiPending || (g_m.irqLine && !C.i)) { g_evt = 0; return; }
  if (g_m.ocBudget > 0) { g_evt = g_m.ocBudget; return; }
  g_evt = next_event();
  if (g_evt < 1) g_evt = 1;
}

static void oc_end(void) {
  g_m.ocBudget = 0;
  if (g_m.ocNmiDeferred) { g_m.ocNmiDeferred = 0; g_m.nmiPending = 1; }
}

static int s_ocSpc;  // CPU clocks of overclock time since the last APU port read

// extra CPU time from now on, during which the picture and the timers stand still (as the overclock
// at the start of vblank; it ends early when the game reads $4200-4212), and its end
void rt_grant_time(int lines) {
  int n = lines * MASTER_PER_LINE;
  if (g_m.ocBudget < n) g_m.ocBudget = n;
  update_evt();
}

void rt_grant_end(void) {
  if (g_m.ocBudget > 0) oc_end();
  update_evt();
}
// inside rt_call (the widescreen look-ahead's sandbox): the hardware stands still and the sound CPU
// is left alone, since what it would play (or the picture lines it would draw) cannot be taken back
static bool s_sandbox;

static void hw_flush(void) {
  int n = g_cyc;
  g_cyc = 0;
  if (s_sandbox) return;
  if (n > 0) {
    if (g_m.ocBudget > 0) {
      int take = n < g_m.ocBudget ? n : g_m.ocBudget;
      g_m.ocBudget -= take;
      s_ocSpc += take;
      n -= take;
      if (g_m.ocBudget <= 0) oc_end();
    }
    if (n > 0) advance(n);
    while (g_m.cpuStall > 0) {
      int s = g_m.cpuStall;
      g_m.cpuStall = 0;
      advance(s);
    }
  }
  update_evt();
}

// debugging: STRIKE_TRACE=N writes every instruction / block start of frame N to strike_trace.txt
static FILE* s_trace;
static long s_traceFrame = -1, s_traceLast = -1;
static void trace_pc(void) {
  if (s_traceFrame < 0 || (long)g_m.frame < s_traceFrame || (long)g_m.frame > s_traceLast) return;
  if (!s_trace) {
    s_trace = fopen("strike_trace.txt", "w");
    FILE* r = fopen("strike_spcram.bin", "wb");
    if (r) { fwrite(g_m.spc.ram, 1, 0x10000, r); fclose(r); }
  }
  // STRIKE_WATCH=start-end (hex WRAM offsets): log each change in that range (made by the
  // instruction traced just before the WATCH line)
  static int wlo = -2, whi;
  static uint8_t wcopy[0x20000];
  if (wlo == -2) {
    const char* w = getenv("STRIKE_WATCH");
    wlo = -1;
    if (w) {
      wlo = (int)strtol(w, NULL, 16);
      const char* d = strchr(w, '-');
      whi = d ? (int)strtol(d + 1, NULL, 16) : wlo;
      if (whi > 0x1ffff) whi = 0x1ffff;
      memcpy(wcopy, g_wram, sizeof(wcopy));
    }
  }
  if (s_trace && wlo >= 0)
    for (int i = wlo; i <= whi; i++)
      if (wcopy[i] != g_wram[i]) {
        fprintf(s_trace, "WATCH %05X %02X->%02X\n", i, wcopy[i], g_wram[i]);
        wcopy[i] = g_wram[i];
      }
  if (s_trace) fprintf(s_trace, "%3d %4d %02X:%04X a=%04X x=%04X y=%04X s=%04X d=%04X db=%02X m%d x%d e%d i%d wai%d\n", g_m.line, g_m.hpos,
                       C.pb, C.pc, C.a, C.x, C.y, C.s, C.d, C.db, C.m, C.xf, C.e, C.i, g_wai);
}

// ------------------------------------------------------------------ B bus ($21xx)
static uint8_t bbus_read(uint8_t b) {
  if (b >= 0x40 && b < 0x80) {
    if (s_sandbox) return spc_read_port(b & 3);
    hw_flush();  // bring the hardware (and so the sound CPU) up to this instruction
    // overclock: in the CPU's extra time the hardware stands still, but a CPU waiting on the sound CPU
    // must get its answer, so the SPC runs for the time the CPU spent since its last port access
    if (s_ocSpc > 0) spc_run_ahead(s_ocSpc < 4 * MASTER_PER_LINE ? s_ocSpc : 4 * MASTER_PER_LINE);
    s_ocSpc = 0;
    spc_catch_up();
    if (s_trace && (long)g_m.frame >= s_traceFrame && (long)g_m.frame <= s_traceLast)
      fprintf(s_trace, "%3d %4d R21%02X=%02X spcpc=%04X\n", g_m.line, g_m.hpos, b, spc_read_port(b & 3), g_m.spc.pc);
    return spc_read_port(b & 3);
  }
  if (b == 0x80) return g_wram[g_m.wmaddr++ & 0x1ffff];
  if (b >= 0x34 && b < 0x40) return ppu_read(0x2100 | b);
  return g_m.openBus;
}

static void bbus_write(uint8_t b, uint8_t v) {
  if (s_trace && (long)g_m.frame >= s_traceFrame && (long)g_m.frame <= s_traceLast)
    fprintf(s_trace, "%3d %4d W21%02X=%02X\n", g_m.line, g_m.hpos, b, v);
  if (b < 0x34) { ppu_write(0x2100 | b, v); return; }
  if (b >= 0x40 && b < 0x80) {
    if (s_sandbox) return;
    hw_flush(); spc_catch_up(); spc_write_port(b & 3, v); return; }
  switch (b) {
    case 0x80: g_wram[g_m.wmaddr++ & 0x1ffff] = v; break;
    case 0x81: g_m.wmaddr = (g_m.wmaddr & 0x1ff00) | v; break;
    case 0x82: g_m.wmaddr = (g_m.wmaddr & 0x100ff) | (uint32_t)v << 8; break;
    case 0x83: g_m.wmaddr = (g_m.wmaddr & 0x0ffff) | (uint32_t)(v & 1) << 16; break;
    default: break;
  }
}

// ------------------------------------------------------------------ CPU bus (I/O)
uint8_t bus_read(uint32_t a) {
  uint8_t bank = (uint8_t)(a >> 16);
  uint16_t o = (uint16_t)a;
  if ((bank & 0x7f) >= 0x70 && (bank & 0x7f) < 0x7e && o < 0x8000 && s_sramSize)
    return g_sram[((bank & 0x0f) * 0x8000 + o) % s_sramSize];
  if (bank & 0x40) return g_m.openBus;
  hw_flush();
  uint8_t r = g_m.openBus;
  if (o >= 0x2100 && o < 0x2200) r = bbus_read((uint8_t)o);
  else if (o == 0x4016) r = (uint8_t)((g_m.openBus & 0xfc) | ((g_m.joyShift[0] >> 31) & 1));
  else if (o == 0x4017) r = (uint8_t)((g_m.openBus & 0xe0) | 0x1c | ((g_m.joyShift[1] >> 31) & 1));
  else if (o >= 0x4210 && o < 0x4220) {
    switch (o) {
      case 0x4210: r = (uint8_t)((g_m.nmiFlag << 7) | 0x02 | (g_m.openBus & 0x70)); g_m.nmiFlag = 0; break;
      case 0x4211: r = (uint8_t)((g_m.irqFlag << 7) | (g_m.openBus & 0x7f)); g_m.irqFlag = 0; g_m.irqLine = 0; break;
      case 0x4212: {
        bool vb = g_m.line >= VBLANK_LINE, hb = g_m.hpos >= HBLANK_HPOS || g_m.hpos < 4;
        r = (uint8_t)((vb << 7) | (hb << 6) | g_m.autoJoyBusy | (g_m.openBus & 0x3e));
        break;
      }
      case 0x4213: r = 0xff; break;
      case 0x4214: r = (uint8_t)g_m.rddiv; break;
      case 0x4215: r = (uint8_t)(g_m.rddiv >> 8); break;
      case 0x4216: r = (uint8_t)g_m.rdmpy; break;
      case 0x4217: r = (uint8_t)(g_m.rdmpy >> 8); break;
      default: { int i = (o - 0x4218) >> 1; r = (o & 1) ? (uint8_t)(g_m.joy[i] >> 8) : (uint8_t)g_m.joy[i]; break; }
    }
    // polling vblank / IRQ status: the game is waiting, so the extra CPU time is over
    if (g_m.ocBudget > 0 && o <= 0x4212) { oc_end(); update_evt(); }
  } else if (o >= 0x4300 && o < 0x4380) {
    Dma* d = &g_m.dma[(o >> 4) & 7];
    switch (o & 15) {
      case 0: r = d->ctrl; break;
      case 1: r = d->bAddr; break;
      case 2: r = (uint8_t)d->aAddr; break;
      case 3: r = (uint8_t)(d->aAddr >> 8); break;
      case 4: r = d->aBank; break;
      case 5: r = (uint8_t)d->size; break;
      case 6: r = (uint8_t)(d->size >> 8); break;
      case 7: r = d->indBank; break;
      case 8: r = (uint8_t)d->tableAddr; break;
      case 9: r = (uint8_t)(d->tableAddr >> 8); break;
      case 10: r = d->lineCounter; break;
      default: r = d->unused; break;
    }
  }
  g_m.openBus = r;
  return r;
}

void bus_write(uint32_t a, uint8_t v) {
  uint8_t bank = (uint8_t)(a >> 16);
  uint16_t o = (uint16_t)a;
  g_m.openBus = v;
  if ((bank & 0x7f) >= 0x70 && (bank & 0x7f) < 0x7e && o < 0x8000 && s_sramSize) {
    g_sram[((bank & 0x0f) * 0x8000 + o) % s_sramSize] = v;
    return;
  }
  if (bank & 0x40 || o >= 0x8000) return;  // ROM
  hw_flush();
  if (o >= 0x2100 && o < 0x2200) { bbus_write((uint8_t)o, v); update_evt(); return; }
  if (o == 0x4016) {
    uint8_t old = g_m.joyStrobe;
    g_m.joyStrobe = v & 1;
    if (old && !g_m.joyStrobe) { g_m.joyShift[0] = (uint32_t)g_padState[0] << 16 | 0xffff; g_m.joyShift[1] = (uint32_t)g_padState[1] << 16 | 0xffff; }
    return;
  }
  if (o >= 0x4200 && o < 0x4220) {
    switch (o) {
      case 0x4200: {
        uint8_t old = g_m.nmitimen;
        g_m.nmitimen = v;
        if (!(old & 0x80) && (v & 0x80) && g_m.nmiFlag) g_m.nmiPending = 1;
        if (!(v & 0x30)) { g_m.irqFlag = 0; g_m.irqLine = 0; }
        break;
      }
      case 0x4201:
        if ((g_m.wrio & 0x80) && !(v & 0x80)) ppu_latch_counters();
        g_m.wrio = v;
        break;
      case 0x4202: g_m.wrmpya = v; break;
      case 0x4203: g_m.wrmpyb = v; g_m.rdmpy = (uint16_t)(g_m.wrmpya * v); g_m.rddiv = v; break;
      case 0x4204: g_m.wrdiv = (uint16_t)((g_m.wrdiv & 0xff00) | v); break;
      case 0x4205: g_m.wrdiv = (uint16_t)((g_m.wrdiv & 0x00ff) | v << 8); break;
      case 0x4206:
        if (!v) { g_m.rddiv = 0xffff; g_m.rdmpy = g_m.wrdiv; }
        else { g_m.rddiv = (uint16_t)(g_m.wrdiv / v); g_m.rdmpy = (uint16_t)(g_m.wrdiv % v); }
        break;
      case 0x4207: g_m.htime = (uint16_t)((g_m.htime & 0x100) | v); break;
      case 0x4208: g_m.htime = (uint16_t)((g_m.htime & 0xff) | (v & 1) << 8); break;
      case 0x4209: g_m.vtime = (uint16_t)((g_m.vtime & 0x100) | v); break;
      case 0x420a: g_m.vtime = (uint16_t)((g_m.vtime & 0xff) | (v & 1) << 8); break;
      case 0x420b: dma_run(v); break;
      case 0x420c: g_m.hdmaen = v; break;
      case 0x420d: g_m.memsel = v & 1; break;
      default: break;
    }
    update_evt();
    return;
  }
  if (o >= 0x4300 && o < 0x4380) {
    Dma* d = &g_m.dma[(o >> 4) & 7];
    switch (o & 15) {
      case 0: d->ctrl = v; break;
      case 1: d->bAddr = v; break;
      case 2: d->aAddr = (uint16_t)((d->aAddr & 0xff00) | v); break;
      case 3: d->aAddr = (uint16_t)((d->aAddr & 0x00ff) | v << 8); break;
      case 4: d->aBank = v; break;
      case 5: d->size = (uint16_t)((d->size & 0xff00) | v); break;
      case 6: d->size = (uint16_t)((d->size & 0x00ff) | v << 8); break;
      case 7: d->indBank = v; break;
      case 8: d->tableAddr = (uint16_t)((d->tableAddr & 0xff00) | v); break;
      case 9: d->tableAddr = (uint16_t)((d->tableAddr & 0x00ff) | v << 8); break;
      case 10: d->lineCounter = v; break;
      default: d->unused = v; break;
    }
  }
}

// ------------------------------------------------------------------ block lookup
static uint32_t* s_keys;
static BlockFn* s_fns;
static uint32_t s_mask;

static void table_build(const RecompEntry* table, int count) {
  free(s_keys);
  free(s_fns);
  uint32_t size = 1;
  while (size < (uint32_t)count * 2u + 2) size <<= 1;
  s_keys = calloc(size, sizeof(uint32_t));
  s_fns = calloc(size, sizeof(BlockFn));
  s_mask = size - 1;
  for (int i = 0; i < count; i++) {
    if (!table[i].fn) continue;
    uint32_t k = table[i].key, h = (k * 0x9E3779B1u) & s_mask;
    while (s_keys[h]) h = (h + 1) & s_mask;
    s_keys[h] = k + 1;
    s_fns[h] = table[i].fn;
  }
}

static inline BlockFn table_find(uint32_t key) {
  uint32_t h = (key * 0x9E3779B1u) & s_mask;
  for (;;) {
    uint32_t k = s_keys[h];
    if (k == key + 1) return s_fns[h];
    if (!k) return NULL;
    h = (h + 1) & s_mask;
  }
}

// ------------------------------------------------------------------ discovered entries
static uint32_t* s_seen;
static const uint32_t s_seenMask = (1u << 17) - 1;
static uint32_t s_pending[4096];
static int s_npending;
static char s_entriesPath[1024];

void rt_set_entries_path(const char* path) { snprintf(s_entriesPath, sizeof(s_entriesPath), "%s", path); }

void rt_flush_entries(void) {
  if (!s_npending || !s_entriesPath[0]) { s_npending = 0; return; }
  FILE* f = fopen(s_entriesPath, "a");
  if (f) {
    for (int i = 0; i < s_npending; i++) fprintf(f, "%08X\n", s_pending[i]);
    fclose(f);
  }
  s_npending = 0;
}

static void note_miss(uint32_t key) {
  uint32_t h = (key * 0x85EBCA6Bu) & s_seenMask;
  while (s_seen[h]) {
    if (s_seen[h] == key + 1) return;
    h = (h + 1) & s_seenMask;
  }
  if (g_rtStats.newEntries >= (int)(s_seenMask / 2)) return;
  s_seen[h] = key + 1;
  g_rtStats.newEntries++;
  s_pending[s_npending++] = key;
  if (s_npending == (int)(sizeof(s_pending) / sizeof(s_pending[0]))) rt_flush_entries();
}

// ------------------------------------------------------------------ execution
static bool s_logNext = true;

static void interrupt(uint16_t nativeVec, uint16_t emuVec, bool brk) {
  if (!C.e) PUSH8(C.pb);
  PUSH16(C.pc);
  uint8_t p = GETP();
  if (C.e) p = brk ? (p | 0x10) : (p & ~0x10);
  PUSH8(p);
  C.i = 1;
  C.df = 0;
  C.pb = 0;
  C.pc = RD16(C.e ? emuVec : nativeVec);
  g_cyc += 8 * 8;
}

void cpu_swint(int brk) {
  if (brk) interrupt(0xffe6, 0xfffe, true);
  else interrupt(0xffe4, 0xfff4, true);
}

static inline void rt_step(void) {
  trace_pc();
  if (g_m.nmiPending) {
    g_m.nmiPending = 0;
    if (!g_wai) g_rtStats.lagFrames++;  // the game was still busy when the frame ended
    g_wai = 0;
    interrupt(0xffea, 0xfffa, false);
    s_logNext = true;
    hw_flush();
    return;
  }
  if (g_m.irqLine) {
    g_wai = 0;
    if (!C.i) {
      interrupt(0xffee, 0xfffe, false);
      s_logNext = true;
      hw_flush();
      return;
    }
  }
  if (g_wai || g_stp) {
    if (g_wai && g_m.ocBudget > 0) oc_end();  // waiting for the NMI: the extra CPU time is over
    else g_cyc += g_evt > 0 ? g_evt : 8;
    hw_flush();
    return;
  }
  uint32_t pc24 = (uint32_t)C.pb << 16 | C.pc;
  g_speed = ((C.pb & 0x80) && (g_m.memsel & 1) && C.pc >= 0x8000) ? 6 : 8;
  bool rom = C.pc >= 0x8000 && C.pb != 0x7e && C.pb != 0x7f;
  if (rom && !g_rtForceInterp) {
    uint32_t key = pc24 | (uint32_t)C.m << 24 | (uint32_t)C.xf << 25 | (uint32_t)C.e << 26;
    BlockFn f = table_find(key);
    if (f) {
      f();
      hw_flush();
      g_rtStats.frameBlocks++;
      s_logNext = true;
      return;
    }
    if (s_logNext) note_miss(key);
  }
  uint8_t pb = C.pb;
  interp_step();
  g_rtStats.frameInterp++;
  s_logNext = C.pb != pb || C.pc < (uint16_t)pc24 || C.pc > (uint16_t)pc24 + 4;
  if (g_cyc >= g_evt) hw_flush();
}

void rt_run_frame(void) {
  g_rtStats.frameBlocks = g_rtStats.frameInterp = 0;
  g_frameDone = false;
  long guard = 0;
  while (!g_frameDone && guard++ < 4000000) rt_step();
  spc_catch_up();
  g_rtStats.blocks += g_rtStats.frameBlocks;
  g_rtStats.interp += g_rtStats.frameInterp;
  lookahead_frame();
  hud_frame();
}

// Runs one of the game's subroutines (called as by JSL, so it ends with RTL) to its return, with
// no interrupts and no hardware time passing. The CPU registers come back as they were; memory
// and hardware registers the routine changes stay changed (the caller saves and restores them).
bool rt_call(uint32_t pc24, uint16_t a, uint16_t x, uint16_t y, uint8_t db, long maxSteps) {
  Cpu65816 saved = C;
  int32_t cyc = g_cyc, evt = g_evt, speed = g_speed;
  uint8_t wai = g_wai, stp = g_stp;
  C.e = 0; C.m = 0; C.xf = 0;
  C.a = a; C.x = x; C.y = y; C.d = 0; C.db = db;
  // return address 00:FFFF + 1 = 00:0000, never game code: that is the end
  PUSH8(0x00);
  PUSH16(0xffff);
  C.pb = (uint8_t)(pc24 >> 16);
  C.pc = (uint16_t)pc24;
  g_evt = INT32_MAX;
  g_wai = g_stp = 0;
  s_sandbox = true;
  bool ok = false;
  for (long n = 0; n < maxSteps; n++) {
    if (C.pb == 0 && C.pc == 0) { ok = true; break; }
    if (g_wai || g_stp) break;
    g_cyc = 0;
    g_speed = 8;
    bool rom = C.pc >= 0x8000 && C.pb != 0x7e && C.pb != 0x7f;
    BlockFn f = NULL;
    if (rom && !g_rtForceInterp) {
      uint32_t key = (uint32_t)C.pb << 16 | C.pc | (uint32_t)C.m << 24 | (uint32_t)C.xf << 25 | (uint32_t)C.e << 26;
      f = table_find(key);
    }
    if (f) f();
    else interp_step();
  }
  s_sandbox = false;
  C = saved;
  g_cyc = cyc;
  g_evt = evt;
  g_speed = speed;
  g_wai = wai;
  g_stp = stp;
  return ok;
}


static void power_on(void) {
  memset(&g_m, 0, sizeof(g_m));
  memset(g_wram, 0x55, sizeof(g_wram));
  memset(&C, 0, sizeof(C));
  ppu_reset();
  spc_reset();
  C.e = 1; C.m = C.xf = 1; C.i = 1;
  C.s = 0x1ff;
  C.pc = RD16(0xfffc);
  g_cyc = 0;
  g_wai = g_stp = 0;
  g_m.line = 0;
  g_m.hpos = 0;
  update_evt();
}

bool rt_init(const uint8_t* rom, int size, const RecompEntry* table, int count) {
  { const char* t = getenv("STRIKE_TRACE"); if (t) { s_traceFrame = s_traceLast = atol(t); const char* d = strchr(t, '-'); if (d) s_traceLast = atol(d + 1); } }
  rt_flush_entries();
  if (!cart_load(rom, size)) return false;
  table_build(table, count);
  if (!s_seen) s_seen = calloc(s_seenMask + 1, sizeof(uint32_t));
  else memset(s_seen, 0, (s_seenMask + 1) * sizeof(uint32_t));
  memset(&g_rtStats, 0, sizeof(g_rtStats));
  memset(g_sram, 0, sizeof(g_sram));
  power_on();
  return true;
}

void rt_reset(void) { power_on(); }

// ------------------------------------------------------------------ save states
#define STATE_MAGIC 0x31534e53u  // "SNS1"
#define STATE_VERSION 1

int rt_state_size(void) { return (int)(sizeof(g_m) + sizeof(g_cpu) + sizeof(g_wram) + sizeof(g_sram) + 2); }

int rt_save_state(uint8_t** out) {
  hw_flush();
  g_m.magic = STATE_MAGIC;
  g_m.version = STATE_VERSION;
  int size = rt_state_size();
  uint8_t* d = malloc(size);
  uint8_t* p = d;
  memcpy(p, &g_m, sizeof(g_m)); p += sizeof(g_m);
  memcpy(p, &g_cpu, sizeof(g_cpu)); p += sizeof(g_cpu);
  memcpy(p, g_wram, sizeof(g_wram)); p += sizeof(g_wram);
  memcpy(p, g_sram, sizeof(g_sram)); p += sizeof(g_sram);
  *p++ = g_wai;
  *p++ = g_stp;
  *out = d;
  return size;
}

bool rt_load_state(const uint8_t* d, int size) {
  if (size != rt_state_size()) return false;
  const Machine* m = (const Machine*)d;
  if (m->magic != STATE_MAGIC || m->version != STATE_VERSION) return false;
  const uint8_t* p = d;
  memcpy(&g_m, p, sizeof(g_m)); p += sizeof(g_m);
  memcpy(&g_cpu, p, sizeof(g_cpu)); p += sizeof(g_cpu);
  memcpy(g_wram, p, sizeof(g_wram)); p += sizeof(g_wram);
  memcpy(g_sram, p, sizeof(g_sram)); p += sizeof(g_sram);
  g_wai = *p++;
  g_stp = *p++;
  g_cyc = 0;
  spc_drop_samples();
  update_evt();
  return true;
}
