// User settings (strikecollection.ini next to the executable), shared by all three games.
#pragma once
#include <stdbool.h>
#include "games.h"

// SNES buttons in controller shift order (bit 15 down to bit 4 of the pad word), then turbo buttons
enum { SNB_B, SNB_Y, SNB_SELECT, SNB_START, SNB_UP, SNB_DOWN, SNB_LEFT, SNB_RIGHT, SNB_A, SNB_X, SNB_L, SNB_R,
       SNB_TURBO_B, SNB_TURBO_Y, SNB_TURBO_A, SNB_BUTTONS };
// rebindable keyboard hotkeys, each on one of F1, F3-F10, F12 (F2 = menu and F11 = fullscreen are fixed)
enum { HK_SAVE, HK_LOAD, HK_FAST, HK_REWIND, HK_SCREENSHOT, HK_COUNT };
#define HOTKEY_CHOICES 11
extern const int g_hotkeyChoices[HOTKEY_CHOICES];  // -1 (off), then the allowed F keys
// gamepad buttons for fast forward / rewind and save / load state
enum { PADB_OFF, PADB_TRIGGERS, PADB_SHOULDERS, PADB_MODES };

enum { WS_OFF, WS_EXTEND, WS_STRETCH, WS_ZOOM, WS_MODES };
int ws_effective(void);
enum { FILTER_NEAREST, FILTER_SHARP, FILTER_BILINEAR, FILTER_SMOOTH, FILTER_MODES };
enum { SH_CLEAN, SH_CRT_APERTURE, SH_CRT_SLOT, SH_CRT_SHADOW, SH_SCANLINES, SH_LCD, SH_COMPOSITE, SH_MODES };
enum { ASPECT_4_3, ASPECT_SQUARE, ASPECT_STRETCH, ASPECT_MODES };
enum { SYNC_AUTO, SYNC_TIMED, SYNC_MODES };
enum { HZ_REPEAT, HZ_BFI, HZ_BLEND, HZ_MODES };
enum { RES_WINDOW, RES_1080, RES_1440, RES_2160, RES_MODES };
enum { FS_BORDERLESS, FS_EXCLUSIVE, FS_MODES };
enum { RATE_DESKTOP, RATE_60, RATE_120, RATE_144, RATE_240, RATE_MODES };
enum { SR_44100, SR_48000, SR_96000, SR_MODES };
enum { LAT_LOW, LAT_NORMAL, LAT_SAFE, LAT_MODES };

typedef struct Settings {
  // display
  int fullscreen;        // 0 window, 1 fullscreen
  int fsMode;            // FS_*: borderless desktop or exclusive (picks resolution + refresh rate)
  int fsResolution;      // RES_*: exclusive-mode resolution (RES_WINDOW = desktop size)
  int refreshRate;       // RATE_*: exclusive-mode refresh rate
  int windowScale;       // 1..8
  int vsync;
  int syncMode;          // SYNC_*
  int hzMode;            // HZ_*: what extra refreshes show on 120 Hz+ displays
  int renderRes;         // RES_*: resolution the screen effects are rendered at (supersampling)
  int aspect;            // ASPECT_* (4:3 picture shape)
  int integerScale;
  int widescreen;        // WS_*: 16:9 / 16:10 picture
  int wide1610;          // widescreen modes target 16:10 instead of 16:9
  int border;            // 0 black, 1 blurred game image behind the picture
  int showFps;
  // image
  int filter, shader, scanlines, mask, curvature, bloom, vignette, frameBlend;
  int brightness, contrast, saturation, gamma, colorCorrect;
  // game
  int noSpriteLimit;     // remove sprite flicker / dropout
  int smoothScroll;      // smooth scrolling / movement
  int altCovers;         // launcher: alternative box art
  int dsHud;             // fuel / armor / ammo strip along the top while flying
  int overclock;         // 0 off, 1..3: extra CPU time per frame (removes slowdown)
  int turboRate;         // turbo presses per second (5..30)
  // audio
  int audio;
  int volume;            // 0..100
  int sampleRate;        // SR_*      (restart)
  int latency;           // LAT_*     (restart)
  // input: SDL scancodes / SDL game controller buttons (-1 = unbound), per player
  int key[2][SNB_BUTTONS];
  int key2[2][SNB_BUTTONS];
  int pad[2][SNB_BUTTONS];
  int hotkey[HK_COUNT];
  int stickDeadzone;     // 0..100
  int padFastRewind;     // PADB_*: right = fast forward, left = rewind (held)
  int padStates;         // PADB_*: right = save state, left = load state
  // misc
  char romPath[GAME_COUNT][1024];  // where each game's ROM was found
  int lastGame;          // selected in the game selection last time
} Settings;

extern Settings g_set;
extern const char* const g_buttonNames[SNB_BUTTONS];
extern const char* const g_hotkeyNames[HK_COUNT];

void settings_defaults(Settings* s);
void settings_load(const char* path);
void settings_save(const char* path);
int settings_sample_rate(int sr);
int settings_overclock_lines(int oc);
// the two gamepad options can't share buttons: after one changes, move the other off them
void settings_fix_pad_binds(int* changed);
// move hotkey h to the next / previous allowed key; a key another hotkey had is swapped onto it
void settings_cycle_hotkey(int h, int dir);
