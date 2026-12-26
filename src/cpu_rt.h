// Runtime interface used by the recompiled 65816 code (gen/*_gen_*.c) and the generated interpreter
// (gen/interp.c). Both are produced from the same templates in tools/recomp.py.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#if defined(__clang__)
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-label"
#endif

typedef struct Cpu65816 {
  uint16_t a, x, y, s, d, pc;
  uint8_t db, pb;
  uint8_t n, v, m, xf, df, i, z, c, e;  // flags, 0 or 1 (m / xf: 8-bit accumulator / index registers)
  uint8_t pad_;
} Cpu65816;

typedef void (*BlockFn)(void);
typedef struct RecompEntry {
  uint32_t key;    // bank << 16 | address | M << 24 | X << 25 | E << 26
  BlockFn fn;
} RecompEntry;

#define C g_cpu
#ifdef STRIKE_GAME_DLL
#include "game_host.h"
#else
extern Cpu65816 g_cpu;
// memory: 8 KB pages of the 24-bit address space, NULL = I/O or nothing (goes to the bus)
extern const uint8_t* g_rdPage[2048];
extern uint8_t* g_wrPage[2048];
extern int32_t g_cyc;    // master clocks not yet given to the hardware
extern int32_t g_evt;    // leave the block once g_cyc reaches this (interrupt or event due)
extern int32_t g_speed;  // master clocks per CPU cycle for the code running now (8 SlowROM, 6 FastROM)
extern uint8_t g_wai, g_stp;
extern int g_curGame;    // game running (0..2), -1 = none

uint8_t bus_read(uint32_t a);
void bus_write(uint32_t a, uint8_t v);
void interp_step(void);
void cpu_swint(int brk);  // BRK / COP (C.pc = return address)
int ws_ds_sprite_x(uint16_t target);
void ws_js_strip_built(void);
void ws_us_start(void);
void us_nmi_begin(void);
void us_nmi_end(void);
void rt_grant_time(int lines);
void rt_grant_end(void);
void ws_us_window(void);
void ws_us_step(int step);
#endif

#define CYC(n) (g_cyc += (n) * g_speed)
#define EVT() (g_cyc >= g_evt)

static inline uint8_t RD(uint32_t a) {
  const uint8_t* p = g_rdPage[(a >> 13) & 0x7ff];
  return p ? p[a & 0x1fff] : bus_read(a & 0xffffff);
}
static inline void WR(uint32_t a, uint8_t v) {
  uint8_t* p = g_wrPage[(a >> 13) & 0x7ff];
  if (p) p[a & 0x1fff] = v;
  else bus_write(a & 0xffffff, v);
}
static inline uint16_t RD16(uint32_t a) { return (uint16_t)(RD(a) | RD((a + 1) & 0xffffff) << 8); }
static inline void WR16(uint32_t a, uint16_t v) { WR(a, (uint8_t)v); WR((a + 1) & 0xffffff, (uint8_t)(v >> 8)); }
static inline uint16_t RD16B0(uint16_t a) { return (uint16_t)(RD(a) | RD((uint16_t)(a + 1)) << 8); }
static inline void WR16B0(uint16_t a, uint16_t v) { WR(a, (uint8_t)v); WR((uint16_t)(a + 1), (uint8_t)(v >> 8)); }
static inline uint32_t RD24B0(uint16_t a) { return RD16B0(a) | (uint32_t)RD((uint16_t)(a + 2)) << 16; }

static inline void ZN8(uint8_t v) { C.z = v == 0; C.n = v >> 7; }
static inline void ZN16(uint16_t v) { C.z = v == 0; C.n = v >> 15; }

static inline void PUSH8(uint8_t v) {
  WR(C.s, v);
  C.s--;
  if (C.e) C.s = (uint16_t)(0x100 | (C.s & 0xff));
}
static inline uint8_t PULL8(void) {
  C.s++;
  if (C.e) C.s = (uint16_t)(0x100 | (C.s & 0xff));
  return RD(C.s);
}
static inline void PUSH16(uint16_t v) { PUSH8((uint8_t)(v >> 8)); PUSH8((uint8_t)v); }
static inline uint16_t PULL16(void) { uint8_t l = PULL8(); return (uint16_t)(l | PULL8() << 8); }

static inline uint8_t GETP(void) {
  return (uint8_t)((C.n << 7) | (C.v << 6) | (C.m << 5) | (C.xf << 4) | (C.df << 3) | (C.i << 2) | (C.z << 1) | C.c);
}
static inline void SETP(uint8_t p) {
  C.n = (p >> 7) & 1; C.v = (p >> 6) & 1; C.m = (p >> 5) & 1; C.xf = (p >> 4) & 1;
  C.df = (p >> 3) & 1; C.i = (p >> 2) & 1; C.z = (p >> 1) & 1; C.c = p & 1;
  if (C.e) C.m = C.xf = 1;
  if (C.xf) { C.x &= 0xff; C.y &= 0xff; }
}

// ---- arithmetic (binary and decimal mode, as the 65816 does it)
static inline void ADC8(uint8_t d) {
  int a = C.a & 0xff, r;
  if (!C.df) {
    r = a + d + C.c;
    C.v = ((~(a ^ d) & (a ^ r)) >> 7) & 1;
  } else {
    r = (a & 0x0f) + (d & 0x0f) + C.c;
    if (r > 0x09) r += 0x06;
    int c = r > 0x0f;
    r = (a & 0xf0) + (d & 0xf0) + (c << 4) + (r & 0x0f);
    C.v = ((~(a ^ d) & (a ^ r)) >> 7) & 1;
    if (r > 0x9f) r += 0x60;
  }
  C.c = r > 0xff;
  C.a = (uint16_t)((C.a & 0xff00) | (r & 0xff));
  ZN8((uint8_t)r);
}
static inline void SBC8(uint8_t d) {
  if (!C.df) { ADC8((uint8_t)~d); return; }
  int a = C.a & 0xff;
  d = (uint8_t)~d;
  int r = (a & 0x0f) + (d & 0x0f) + C.c;
  if (r <= 0x0f) r -= 0x06;
  int c = r > 0x0f;
  r = (a & 0xf0) + (d & 0xf0) + (c << 4) + (r & 0x0f);
  C.v = ((~(a ^ d) & (a ^ r)) >> 7) & 1;
  if (r <= 0xff) r -= 0x60;
  C.c = r > 0xff;
  C.a = (uint16_t)((C.a & 0xff00) | (r & 0xff));
  ZN8((uint8_t)r);
}
static inline void ADC16(uint16_t d) {
  int a = C.a, r;
  if (!C.df) {
    r = a + d + C.c;
  } else {
    r = (a & 0x000f) + (d & 0x000f) + C.c;
    if (r > 0x0009) r += 0x0006;
    int c = r > 0x000f;
    r = (a & 0x00f0) + (d & 0x00f0) + (c << 4) + (r & 0x000f);
    if (r > 0x009f) r += 0x0060;
    c = r > 0x00ff;
    r = (a & 0x0f00) + (d & 0x0f00) + (c << 8) + (r & 0x00ff);
    if (r > 0x09ff) r += 0x0600;
    c = r > 0x0fff;
    r = (a & 0xf000) + (d & 0xf000) + (c << 12) + (r & 0x0fff);
  }
  C.v = ((~(a ^ d) & (a ^ r)) >> 15) & 1;
  if (C.df && r > 0x9fff) r += 0x6000;
  C.c = r > 0xffff;
  C.a = (uint16_t)r;
  ZN16(C.a);
}
static inline void SBC16(uint16_t d) {
  if (!C.df) { ADC16((uint16_t)~d); return; }
  int a = C.a;
  d = (uint16_t)~d;
  int r = (a & 0x000f) + (d & 0x000f) + C.c;
  if (r <= 0x000f) r -= 0x0006;
  int c = r > 0x000f;
  r = (a & 0x00f0) + (d & 0x00f0) + (c << 4) + (r & 0x000f);
  if (r <= 0x00ff) r -= 0x0060;
  c = r > 0x00ff;
  r = (a & 0x0f00) + (d & 0x0f00) + (c << 8) + (r & 0x00ff);
  if (r <= 0x0fff) r -= 0x0600;
  c = r > 0x0fff;
  r = (a & 0xf000) + (d & 0xf000) + (c << 12) + (r & 0x0fff);
  C.v = ((~(a ^ d) & (a ^ r)) >> 15) & 1;
  if (r <= 0xffff) r -= 0x6000;
  C.c = r > 0xffff;
  C.a = (uint16_t)r;
  ZN16(C.a);
}
static inline void CMP8(uint8_t r, uint8_t d) { C.c = r >= d; ZN8((uint8_t)(r - d)); }
static inline void CMP16(uint16_t r, uint16_t d) { C.c = r >= d; ZN16((uint16_t)(r - d)); }
static inline void BIT8(uint8_t d) { C.z = ((uint8_t)C.a & d) == 0; C.n = d >> 7; C.v = (d >> 6) & 1; }
static inline void BIT16(uint16_t d) { C.z = (C.a & d) == 0; C.n = d >> 15; C.v = (d >> 14) & 1; }
static inline uint8_t ASL8(uint8_t v) { C.c = v >> 7; v = (uint8_t)(v << 1); ZN8(v); return v; }
static inline uint8_t LSR8(uint8_t v) { C.c = v & 1; v >>= 1; ZN8(v); return v; }
static inline uint8_t ROL8(uint8_t v) { uint8_t r = (uint8_t)((v << 1) | C.c); C.c = v >> 7; ZN8(r); return r; }
static inline uint8_t ROR8(uint8_t v) { uint8_t r = (uint8_t)((v >> 1) | (C.c << 7)); C.c = v & 1; ZN8(r); return r; }
static inline uint8_t INC8(uint8_t v) { v++; ZN8(v); return v; }
static inline uint8_t DEC8(uint8_t v) { v--; ZN8(v); return v; }
static inline uint16_t ASL16(uint16_t v) { C.c = v >> 15; v = (uint16_t)(v << 1); ZN16(v); return v; }
static inline uint16_t LSR16(uint16_t v) { C.c = v & 1; v >>= 1; ZN16(v); return v; }
static inline uint16_t ROL16(uint16_t v) { uint16_t r = (uint16_t)((v << 1) | C.c); C.c = v >> 15; ZN16(r); return r; }
static inline uint16_t ROR16(uint16_t v) { uint16_t r = (uint16_t)((v >> 1) | (C.c << 15)); C.c = v & 1; ZN16(r); return r; }
static inline uint16_t INC16(uint16_t v) { v++; ZN16(v); return v; }
static inline uint16_t DEC16(uint16_t v) { v--; ZN16(v); return v; }

// MVN / MVP: the whole move at once (the CPU repeats the instruction once per byte)
static inline void BLOCKMOVE(uint8_t dst, uint8_t src, int dir) {
  C.db = dst;
  do {
    uint8_t v = RD((uint32_t)src << 16 | C.x);
    WR((uint32_t)dst << 16 | C.y, v);
    C.x = (uint16_t)(C.x + dir);
    C.y = (uint16_t)(C.y + dir);
    if (C.xf) { C.x &= 0xff; C.y &= 0xff; }
    CYC(7);
  } while (C.a-- != 0);
}
