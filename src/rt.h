// Recompiled-game runtime: owns the emulated SNES hardware and runs recompiled blocks.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "cpu_rt.h"

typedef struct RtStats {
  uint64_t blocks, interp;            // totals
  uint32_t frameBlocks, frameInterp;  // last frame
  int newEntries;                     // entry points discovered this session
  long lagFrames;                     // NMIs that came while the game was not waiting for one (slowdown)
} RtStats;

extern RtStats g_rtStats;
extern bool g_rtForceInterp;  // debug: interpreter only

bool rt_init(const uint8_t* rom, int size, const RecompEntry* table, int count);
void rt_reset(void);
void rt_run_frame(void);                     // runs until the next vblank starts
void rt_set_entries_path(const char* path);  // where discovered entry points are appended
void rt_flush_entries(void);
int rt_save_state(uint8_t** out);            // returns size, *out malloc'd
bool rt_load_state(const uint8_t* data, int size);
int rt_state_size(void);
// runs a game subroutine (JSL / RTL) outside the frame: no interrupts, no hardware time; false if it
// did not return within maxSteps. Memory it changes stays changed (save / restore around it).
bool rt_call(uint32_t pc24, uint16_t a, uint16_t x, uint16_t y, uint8_t db, long maxSteps);
// widescreen look-ahead (lookahead.c): after each frame, fills the map beside the screen
void lookahead_frame(void);
// Urban Strike: flying (not on the status screen or another screen); the camera's x in *worldX
bool us_flying(int* worldX);
void hud_frame(void);  // hud.c: draws the optional stats strip into the finished frame
