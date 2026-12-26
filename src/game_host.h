// A game's recompiled code as a DLL (made on the player's PC by --prepare, see prepare.c): it reaches
// the program's variables and functions through this table. cpu_rt.h includes this instead of its
// extern declarations when STRIKE_GAME_DLL is defined.
#pragma once

#define GAME_HOST_ABI (1u << 16 | (uint32_t)sizeof(GameHost))  // raise the 1 when GameHost or Cpu65816 changes

typedef struct GameHost {
  Cpu65816* cpu;
  const uint8_t** rdPage;
  uint8_t** wrPage;
  int32_t *cyc, *evt, *speed;
  uint8_t *wai, *stp;
  int* curGame;
  uint8_t (*busRead)(uint32_t);
  void (*busWrite)(uint32_t, uint8_t);
  void (*swint)(int);
  int (*dsSpriteX)(uint16_t);
  void (*jsStripBuilt)(void);
  void (*usStart)(void);
  void (*usNmiBegin)(void);
  void (*usNmiEnd)(void);
  void (*usWindow)(void);
  void (*usStep)(int);
} GameHost;

// the DLL's one export, "strike_game": NULL if it was made for another version of the program
typedef const RecompEntry* (*GameDllEntry)(const GameHost* host, uint32_t abi, int* count, const char** romSha1);

#ifdef STRIKE_GAME_DLL
extern GameHost g_host;
#define g_cpu (*g_host.cpu)
#define g_rdPage (g_host.rdPage)
#define g_wrPage (g_host.wrPage)
#define g_cyc (*g_host.cyc)
#define g_evt (*g_host.evt)
#define g_speed (*g_host.speed)
#define g_wai (*g_host.wai)
#define g_stp (*g_host.stp)
#define g_curGame (*g_host.curGame)
#define bus_read g_host.busRead
#define bus_write g_host.busWrite
#define cpu_swint g_host.swint
#define ws_ds_sprite_x g_host.dsSpriteX
#define ws_js_strip_built g_host.jsStripBuilt
#define ws_us_start g_host.usStart
#define us_nmi_begin g_host.usNmiBegin
#define us_nmi_end g_host.usNmiEnd
#define ws_us_window g_host.usWindow
#define ws_us_step g_host.usStep
#endif
