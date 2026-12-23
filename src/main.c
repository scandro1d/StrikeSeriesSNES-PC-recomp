// Strike Series SNES Collection - frontend (from the Double Dragon NES Collection): game selection
// screen, window, display modes, frame pacing, smooth scrolling, audio, input, settings menu, save
// states, screenshots and a headless test mode. One program holds all three recompiled games; the
// settings are shared by all of them.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL.h>
#include <SDL_opengl.h>
#include "rt.h"
#include "snes.h"
#include "config.h"
#include "video.h"
#include "menu.h"
#include "input_map.h"
#include "games.h"
#include "launcher.h"
#include "uifont.h"
#include "viewer.h"
#include "game_dll.h"

#define APP_NAME "Strike Series SNES Collection"
static const double kFrameRate = 21477272.0 / (1364.0 * 262.0);  // NTSC SNES, 60.09 Hz
#define VIS_Y0 0                             // the frame buffer holds the 224 visible lines
#define VIS_H 224
static char s_base[1024];
static SDL_Window* s_win;
static SDL_AudioDeviceID s_audio;
static int s_audioRate = 48000, s_audioTargetMs = 45;
static int s_game = -1;                      // game running, -1 = game selection screen
static char s_iniPath[1100];

static void path_join(char* out, size_t n, const char* name) { snprintf(out, n, "%s%s", s_base, name); }
// files the program writes: next to the exe, or in the data folder a launcher gives (game_dll.h)
static void data_join(char* out, size_t n, const char* name) { snprintf(out, n, "%s%s", g_dataDir[0] ? g_dataDir : s_base, name); }

// ------------------------------------------------------------------ SHA-1 (ROM check)
typedef struct { uint32_t h[5]; } Sha1;
static uint32_t rol(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
static void sha1_block(Sha1* s, const uint8_t* p) {
  uint32_t w[80];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
  for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
  for (int i = 0; i < 80; i++) {
    uint32_t f, k;
    if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
    else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
    else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
    else { f = b ^ c ^ d; k = 0xCA62C1D6; }
    uint32_t t = rol(a, 5) + f + e + k + w[i];
    e = d; d = c; c = rol(b, 30); b = a; a = t;
  }
  s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}
void sha1_hex(const uint8_t* data, size_t len, char out[41]) {
  Sha1 s = {{0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}};
  size_t i = 0;
  for (; i + 64 <= len; i += 64) sha1_block(&s, data + i);
  uint8_t tail[128] = {0};
  size_t r = len - i;
  memcpy(tail, data + i, r);
  tail[r] = 0x80;
  size_t tl = r + 1 + 8 <= 64 ? 64 : 128;
  uint64_t bits = (uint64_t)len * 8;
  for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (uint8_t)(bits >> (8 * k));
  sha1_block(&s, tail);
  if (tl == 128) sha1_block(&s, tail + 64);
  for (int k = 0; k < 5; k++) sprintf(out + k * 8, "%08x", s.h[k]);
}

// ------------------------------------------------------------------ ROM loading
uint8_t* read_file(const char* path, int* size) {
  FILE* f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t* d = malloc(n > 0 ? n : 1);
  if (fread(d, 1, n, f) != (size_t)n) { free(d); fclose(f); return NULL; }
  fclose(f);
  *size = (int)n;
  return d;
}

// SHA-1 of the ROM without a copier header (some dumps carry an extra 512-byte header)
bool rom_matches(const uint8_t* d, int n, const char* sha1) {
  char hex[41];
  if (n % 0x8000 == 512) { d += 512; n -= 512; }
  sha1_hex(d, n, hex);
  return !strcmp(hex, sha1);
}

// a game's ROM: the path remembered in the settings, its usual name next to the exe, or any
// .nes file there with the right SHA-1. NULL (and *problem set) if there is none.
static uint8_t* find_rom(int game, int* size, const char** problem) {
  const GameInfo* g = &g_games[game];
  *problem = NULL;
  GameCode code;
  if (!game_code(game, &code)) { *problem = "This game was built without its ROM - run builder.exe"; return NULL; }
  char def[1200];
  path_join(def, sizeof(def), g->romFile);
  const char* cands[2] = {g_set.romPath[game], def};
  for (int i = 0; i < 2; i++) {
    if (!cands[i][0]) continue;
    uint8_t* d = read_file(cands[i], size);
    if (!d) continue;
    if (rom_matches(d, *size, code.sha1)) {
      if (cands[i] != g_set.romPath[game]) snprintf(g_set.romPath[game], sizeof(g_set.romPath[game]), "%s", cands[i]);
      return d;
    }
    free(d);
  }
  static const char* const kPatterns[] = {"*.sfc", "*.smc"};
  for (int k = 0; k < 2; k++) {
    char pat[1200];
    path_join(pat, sizeof(pat), kPatterns[k]);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      char p[1200];
      path_join(p, sizeof(p), fd.cFileName);
      uint8_t* d = read_file(p, size);
      if (d && rom_matches(d, *size, code.sha1)) {
        FindClose(h);
        snprintf(g_set.romPath[game], sizeof(g_set.romPath[game]), "%s", p);
        return d;
      }
      free(d);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
  }
  *problem = "ROM not found: put it next to StrikeCollection.exe";
  return NULL;
}

static bool s_noDialogs;  // test runs: never show message boxes

// ------------------------------------------------------------------ helpers
static void apply_enhancements(void) {
  g_ppuEnh.ext = video_ext_for_mode(ws_effective(), g_set.aspect);
  g_ppuEnh.noSpriteLimit = g_set.noSpriteLimit != 0;
  g_ppuEnh.smoothBuffers = g_set.smoothScroll != 0;
  g_ppuEnh.dsHud = g_set.dsHud != 0;
  g_overclockLines = settings_overclock_lines(g_set.overclock);
}

static void state_path(char* out, size_t n) {
  char nm[64];
  snprintf(nm, sizeof(nm), "%s.state", g_games[s_game].id);
  data_join(out, n, nm);
}

static void save_state(void) {
  char p[1100];
  state_path(p, sizeof(p));
  uint8_t* d;
  int n = rt_save_state(&d);
  FILE* f = fopen(p, "wb");
  if (f) { fwrite(d, 1, n, f); fclose(f); menu_toast("State saved"); }
  else menu_toast("Could not write save state");
  free(d);
}

static void load_state(void) {
  char p[1100];
  state_path(p, sizeof(p));
  int n;
  uint8_t* d = read_file(p, &n);
  if (!d) { menu_toast("No save state yet"); return; }
  menu_toast(rt_load_state(d, n) ? "State loaded" : "Save state is from another version");
  free(d);
}

static void save_frame_bmp(const char* path, int ext) {
  SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(g_fb + VIS_Y0 * PPU_FB_W + (PPU_MAX_EXT - ext), 256 + 2 * ext,
                                                       VIS_H, 32, PPU_FB_W * 4, SDL_PIXELFORMAT_XRGB8888);
  if (s) { SDL_SaveBMP(s, path); SDL_FreeSurface(s); }
}

static void save_canvas_bmp(const char* path, const uint32_t* px, int w, int h) {
  SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom((void*)px, w, h, 32, w * 4, SDL_PIXELFORMAT_ABGR8888);
  if (s) { SDL_SaveBMP(s, path); SDL_FreeSurface(s); }
}

static void screenshot(int ext) {
  char dir[1100], p[1200];
  data_join(dir, sizeof(dir), "screenshots");
  CreateDirectoryA(dir, NULL);
  time_t t = time(NULL);
  struct tm* tm = localtime(&t);
  snprintf(p, sizeof(p), "%s\\%s_%04d%02d%02d_%02d%02d%02d.bmp", dir, g_games[s_game].id, tm->tm_year + 1900,
           tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec);
  save_frame_bmp(p, ext);
  menu_toast("Screenshot saved");
}

static void window_size_for_scale(int scale, int* w, int* h) {
  int ext = video_ext_for_mode(ws_effective(), g_set.aspect);
  double par = g_set.aspect == ASPECT_SQUARE ? 1.0 : 8.0 / 7.0;
  *h = VIS_H * scale;
  *w = (int)((256 + 2 * ext) * par * scale + 0.5);
  if (ws_effective() == WS_STRETCH || ws_effective() == WS_ZOOM) *w = (int)(*h * 16.0 / 9.0 + 0.5);
}

static int display_refresh(void) {
  SDL_DisplayMode m;
  if (SDL_GetWindowDisplayMode(s_win, &m) == 0 && m.refresh_rate > 0 && (SDL_GetWindowFlags(s_win) & SDL_WINDOW_FULLSCREEN) &&
      !((SDL_GetWindowFlags(s_win) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP))
    return m.refresh_rate;
  int idx = SDL_GetWindowDisplayIndex(s_win);
  if (SDL_GetCurrentDisplayMode(idx < 0 ? 0 : idx, &m) == 0 && m.refresh_rate > 0) return m.refresh_rate;
  return 60;
}

// fullscreen / windowed, borderless or exclusive with a chosen resolution + refresh rate
static void apply_fullscreen(void) {
  if (!g_set.fullscreen) { SDL_SetWindowFullscreen(s_win, 0); return; }
  if (g_set.fsMode == FS_BORDERLESS) { SDL_SetWindowFullscreen(s_win, SDL_WINDOW_FULLSCREEN_DESKTOP); return; }
  static const int resW[RES_MODES] = {0, 1920, 2560, 3840}, resH[RES_MODES] = {0, 1080, 1440, 2160};
  static const int rates[RATE_MODES] = {0, 60, 120, 144, 240};
  int idx = SDL_GetWindowDisplayIndex(s_win);
  if (idx < 0) idx = 0;
  SDL_DisplayMode desk, want, got;
  SDL_GetDesktopDisplayMode(idx, &desk);
  want = desk;
  if (resW[g_set.fsResolution]) { want.w = resW[g_set.fsResolution]; want.h = resH[g_set.fsResolution]; }
  if (rates[g_set.refreshRate]) want.refresh_rate = rates[g_set.refreshRate];
  if (!SDL_GetClosestDisplayMode(idx, &want, &got)) got = desk;
  SDL_SetWindowFullscreen(s_win, 0);
  SDL_SetWindowDisplayMode(s_win, &got);
  SDL_SetWindowFullscreen(s_win, SDL_WINDOW_FULLSCREEN);
  if (got.w != want.w || got.h != want.h || (want.refresh_rate && got.refresh_rate != want.refresh_rate))
    menu_toast("Display mode %dx%d %d Hz (closest supported)", got.w, got.h, got.refresh_rate);
}

static void open_audio(void) {
  if (s_audio) { SDL_CloseAudioDevice(s_audio); s_audio = 0; }
  static const int targetMs[LAT_MODES] = {25, 45, 90}, bufSamples[LAT_MODES] = {256, 512, 1024};
  SDL_AudioSpec want = {0}, have;
  want.freq = settings_sample_rate(g_set.sampleRate);
  want.format = AUDIO_S16SYS;
  want.channels = 2;
  want.samples = (Uint16)(bufSamples[g_set.latency] * (want.freq > 48000 ? 2 : 1));
  s_audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
  s_audioRate = s_audio ? have.freq : want.freq;
  s_audioTargetMs = targetMs[g_set.latency];
  if (s_audio) SDL_PauseAudioDevice(s_audio, 0);
}

// the game selection screen's click: a short menu blip from Urban Strike (strike_ui.bin, taken from
// the ROM when the collection was built), at the device's rate
void launcher_click_sound(void) {
  int clickN = 0, clickRate = 0;
  const int16_t* click = uifont_click(&clickN, &clickRate);
  if (!s_audio || !g_set.audio || !click) return;
  static int16_t buf[2 * 16384];
  int n = (int)((int64_t)clickN * s_audioRate / clickRate);
  if (n > 16384) n = 16384;
  for (int i = 0; i < n; i++) {
    int64_t pos = (int64_t)i * clickRate * 256 / s_audioRate;
    int k = (int)(pos >> 8), f = (int)(pos & 255);
    if (k >= clickN) break;
    int a = click[k], b = k + 1 < clickN ? click[k + 1] : 0;
    int v = (a * (256 - f) + b * f) >> 8;
    v = v * g_set.volume / 100;
    buf[2 * i] = buf[2 * i + 1] = (int16_t)v;
  }
  SDL_ClearQueuedAudio(s_audio);
  SDL_QueueAudio(s_audio, buf, (Uint32)n * 4);
}

// ------------------------------------------------------------------ smooth scrolling
// The SNES scrolls in whole pixels, and games often move unevenly (2 px, 0, 2 px ... or a step every
// few frames). Each line's background is shown at the average of its last two scroll positions,
// horizontally and vertically, which turns such steps into even motion, and on a 120 Hz+ display the
// refreshes in between carry on at that speed. The background trails the game by at most half its
// last step; sprites are left where the game put them, and lines that do not scroll (status bars)
// stay put.
static int16_t s_scrollPrev2[PPU_FB_H], s_scrollPrev[PPU_FB_H], s_scrollCur[PPU_FB_H];
static int16_t s_scrollPrev2Y[PPU_FB_H], s_scrollPrevY[PPU_FB_H], s_scrollCurY[PPU_FB_H];
static uint32_t s_smoothBuf[VIS_H * PPU_FB_W];
static int s_lastExt;

static void smooth_note_frame(void) {
  memcpy(s_scrollPrev2, s_scrollPrev, sizeof(s_scrollPrev));
  memcpy(s_scrollPrev, s_scrollCur, sizeof(s_scrollCur));
  memcpy(s_scrollCur, g_lineScroll, sizeof(s_scrollCur));
  memcpy(s_scrollPrev2Y, s_scrollPrevY, sizeof(s_scrollPrevY));
  memcpy(s_scrollPrevY, s_scrollCurY, sizeof(s_scrollCurY));
  memcpy(s_scrollCurY, g_lineScrollY, sizeof(s_scrollCurY));
}

static void smooth_forget(void) {
  for (int i = 0; i < PPU_FB_H; i++)
    s_scrollPrev2[i] = s_scrollPrev[i] = s_scrollCur[i] = s_scrollPrev2Y[i] = s_scrollPrevY[i] = s_scrollCurY[i] = -1;
}

// one frame's scroll step of a line (10-bit scroll registers), 0 if unknown or a jump rather than scrolling
static int scroll_step(int a, int b) {
  if (a < 0 || b < 0) return 0;
  int d = ((b - a) % 1024 + 1024 + 512) % 1024 - 512;
  return (d < -8 || d > 8) ? 0 : d;
}

static inline uint32_t lerp_px(uint32_t c0, uint32_t c1, int fr) {
  uint32_t rb = ((c0 & 0xff00ff) * (256 - fr) + (c1 & 0xff00ff) * fr) >> 8 & 0xff00ff;
  uint32_t g = ((c0 & 0x00ff00) * (256 - fr) + (c1 & 0x00ff00) * fr) >> 8 & 0x00ff00;
  return 0xff000000u | rb | g;
}

// the picture t (0..1) of a frame after the last one; returns false if it is the frame as it is
static bool smooth_build(float t) {
  int ext = s_lastExt, w = 256 + 2 * ext, mg = ppu_margin(ext);  // mg: drawn beyond each side
  bool any = false;
  for (int y = 0; y < VIS_H; y++) {
    int ly = y + VIS_Y0;
    const uint32_t* fb = g_fb + ly * PPU_FB_W + PPU_MAX_EXT - ext;
    uint32_t* o = s_smoothBuf + y * w;
    int d1 = scroll_step(s_scrollPrev[ly], s_scrollCur[ly]);
    int d0 = s_scrollPrev2[ly] >= 0 ? scroll_step(s_scrollPrev2[ly], s_scrollPrev[ly]) : d1;
    int e1 = scroll_step(s_scrollPrevY[ly], s_scrollCurY[ly]);
    int e0 = s_scrollPrev2Y[ly] >= 0 ? scroll_step(s_scrollPrev2Y[ly], s_scrollPrevY[ly]) : e1;
    // shown at the average of the last two positions, moving on at the average speed
    float offX = -0.5f * d1 + t * 0.5f * (d0 + d1);
    float offY = -0.5f * e1 + t * 0.5f * (e0 + e1);
    if (g_ppuEnh.smoothWhole) {  // whole pixels: sharp, never blended
      offX = roundf(offX);
      offY = roundf(offY);
    }
    if (offX > -0.01f && offX < 0.01f && offY > -0.01f && offY < 0.01f) { memcpy(o, fb, w * 4); continue; }
    any = true;
    const uint8_t* m = g_sprMask + ly * PPU_FB_W + PPU_MAX_EXT - ext;
    int ix = (int)floorf(offX), iy = (int)floorf(offY);
    int fx = (int)((offX - ix) * 256.0f + 0.5f), fy = (int)((offY - iy) * 256.0f + 0.5f);
    // rows to sample: stay inside the picture and inside this line's scrolling area
    int r0 = ly + iy, r1 = r0 + 1;
    if (r0 < 0) r0 = 0;
    if (r0 > VIS_H - 1) r0 = VIS_H - 1;
    if (r1 < 0) r1 = 0;
    if (r1 > VIS_H - 1) r1 = VIS_H - 1;
    if (g_lineScrollY[r0] != g_lineScrollY[ly]) r0 = ly;
    if (g_lineScrollY[r1] != g_lineScrollY[ly]) r1 = ly;
    const uint32_t* bg0 = g_fbBg + r0 * PPU_FB_W + PPU_MAX_EXT - ext;
    const uint32_t* bg1 = g_fbBg + r1 * PPU_FB_W + PPU_MAX_EXT - ext;
    for (int x = 0; x < w; x++) {
      if (m[x]) { o[x] = fb[x]; continue; }  // sprites and what stays put
      int x0 = x + ix, x1 = x0 + 1;
      if (x0 < -mg) x0 = -mg;
      if (x0 > w - 1 + mg) x0 = w - 1 + mg;
      if (x1 < -mg) x1 = -mg;
      if (x1 > w - 1 + mg) x1 = w - 1 + mg;
      uint32_t top = lerp_px(bg0[x0], bg0[x1], fx);
      uint32_t bot = lerp_px(bg1[x0], bg1[x1], fx);
      o[x] = lerp_px(top, bot, fy);
    }
  }
  return any;
}

// ------------------------------------------------------------------ one emulated frame
static int16_t s_stereo[16384];
static uint32_t s_inputFrame;

static void run_game_frame(bool withAudio) {
  apply_enhancements();
  s_inputFrame++;
  bool menu = menu_is_open();
  g_padState[0] = menu ? 0 : pad_snes_buttons(0, s_inputFrame);
  g_padState[1] = menu ? 0 : pad_snes_buttons(1, s_inputFrame);
  // audio rate control: keep the queue near the latency target
  int queued = s_audio ? (int)(SDL_GetQueuedAudioSize(s_audio) / 4) : 0;
  int target = s_audioRate * s_audioTargetMs / 1000;
  double adj = s_audio ? (double)(target - queued) / target * 0.005 : 0;
  if (adj > 0.005) adj = 0.005;
  if (adj < -0.005) adj = -0.005;
  rt_run_frame();
  int n = spc_take_samples(s_stereo, 8192, s_audioRate * (1.0 - adj));
  if (s_audio && withAudio && g_set.audio && queued < target * 4) {
    int vol = g_set.volume;
    for (int i = 0; i < n * 2; i++) s_stereo[i] = (int16_t)(s_stereo[i] * vol / 100);
    SDL_QueueAudio(s_audio, s_stereo, n * 4);
  }
  if (g_ppuEnh.ext != s_lastExt) smooth_forget();
  s_lastExt = g_ppuEnh.ext;
  smooth_note_frame();
  video_upload_frame(g_fb + VIS_Y0 * PPU_FB_W, PPU_FB_W, PPU_MAX_EXT - s_lastExt, 256 + 2 * s_lastExt, VIS_H);
}

// ------------------------------------------------------------------ rewind
// a save state before every frame, kept for the last 10 seconds (about 170 MB)
#define REWIND_SLOTS 600
#define REWIND_SPEED 2  // frames stepped back per frame shown
static uint8_t* s_rw;
static int s_rwSize, s_rwHead, s_rwCount;

static void rewind_clear(void) { s_rwHead = s_rwCount = 0; }

static void rewind_push(void) {
  uint8_t* d;
  int n = rt_save_state(&d);
  if (!s_rw || n != s_rwSize) {
    free(s_rw);
    s_rwSize = n;
    s_rw = malloc((size_t)n * REWIND_SLOTS);
    rewind_clear();
  }
  if (s_rw) {
    memcpy(s_rw + (size_t)s_rwHead * s_rwSize, d, n);
    s_rwHead = (s_rwHead + 1) % REWIND_SLOTS;
    if (s_rwCount < REWIND_SLOTS) s_rwCount++;
  }
  free(d);
}

// go back REWIND_SPEED frames and show that frame (it is run again from its saved state,
// silently); false once the buffer is used up
static void rewind_run_default(void) { run_game_frame(false); }
static void (*s_rewindRun)(void) = rewind_run_default;  // test mode swaps in a headless runner

static bool rewind_step(void) {
  if (!s_rwCount) return false;
  int k = REWIND_SPEED + 1;  // +1: running the shown frame moves forward one again
  if (k > s_rwCount) k = s_rwCount;
  s_rwHead = (s_rwHead - k + REWIND_SLOTS) % REWIND_SLOTS;
  rt_load_state(s_rw + (size_t)s_rwHead * s_rwSize, s_rwSize);
  s_rwHead = (s_rwHead + 1) % REWIND_SLOTS;
  s_rwCount -= k - 1;
  s_rewindRun();
  return true;
}

static bool s_rewinding;

static void game_tick(void) {
  if (s_rewinding) { rewind_step(); return; }
  rewind_push();
  run_game_frame(true);
}

// ------------------------------------------------------------------ starting / leaving a game
static void set_title(void) {
  char t[200];
  if (s_game >= 0) snprintf(t, sizeof(t), "%s - %s", g_games[s_game].title, APP_NAME);
  else snprintf(t, sizeof(t), "%s", APP_NAME);
  if (s_win) SDL_SetWindowTitle(s_win, t);
}

static bool start_game(int game) {
  int size;
  const char* problem;
  uint8_t* rom = find_rom(game, &size, &problem);
  if (!rom) {
    launcher_set_available(game, problem);
    menu_toast("%s", problem);
    return false;
  }
  const GameInfo* g = &g_games[game];
  rt_flush_entries();
  GameCode code;
  bool ok = game_code(game, &code) && rt_init(rom, size, code.table, code.count);
  free(rom);
  if (!ok) { menu_toast("Could not load the ROM"); return false; }
  char ep[1100], nm[64];
  snprintf(nm, sizeof(nm), "entries_found_%s.txt", g->id);
  data_join(ep, sizeof(ep), nm);
  rt_set_entries_path(ep);
  s_game = game;
  g_curGame = game;
  g_set.lastGame = game;
  menu_set_game_title(g->title);
  menu_set_game(game);
  rewind_clear();
  smooth_forget();
  if (menu_restart_pending()) { open_audio(); menu_restart_done(); }
  if (s_audio) SDL_ClearQueuedAudio(s_audio);
  settings_save(s_iniPath);
  set_title();
  menu_toast("F2 or L3+R3: settings / back to game selection");
  if (!code.count) menu_toast("Recompiled code not found: running slower. Set the game up again");
  return true;
}

static void leave_game(void) {
  rt_flush_entries();
  s_game = -1;
  g_curGame = -1;
  rewind_clear();
  if (s_audio) SDL_ClearQueuedAudio(s_audio);
  settings_save(s_iniPath);
  set_title();
}

// relaunch the program (the game selection's Restart)
static void restart_app(void) {
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(NULL, exe, MAX_PATH);
  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  wchar_t cmd[MAX_PATH + 4];
  _snwprintf(cmd, MAX_PATH + 4, L"\"%s\"", exe);
  if (CreateProcessW(exe, g_dataDir[0] ? GetCommandLineW() : cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
  }
}

static void check_games(void) {
  for (int i = 0; i < GAME_COUNT; i++) {
    int size;
    const char* problem;
    uint8_t* rom = find_rom(i, &size, &problem);
    free(rom);
    launcher_set_available(i, problem);
  }
}

// ------------------------------------------------------------------ test mode
// StrikeCollection.exe --test --game=N --frames=N --dump=f1,f2 --press=Start@100+5,A@300+2
//   --ws=MODE --aspect=N --oc=N --nolimit / --limit --out=prefix --render=WxH --menu=Key,Key --launcher
//   --smooth=F (also write the in-between picture after frame F)   (writes <prefix>_*.bmp, _log.txt)
static uint16_t press_bits(const char* press, int f, int player) {
  uint16_t btn = 0;
  const char* p = press;
  while (*p) {
    char name[16] = {0};
    int at = 0, len = 1, k = 0, pl = 0;
    if (p[0] == '2' && p[1] == ':') { pl = 1; p += 2; }
    while (*p && *p != '@' && *p != ',' && k < 15) name[k++] = *p++;
    if (*p == '@') { p++; at = atoi(p); while (*p >= '0' && *p <= '9') p++; }
    if (*p == '+') { p++; len = atoi(p); while (*p >= '0' && *p <= '9') p++; }
    if (*p == ',') p++;
    static const char* const nm[12] = {"B", "Y", "Select", "Start", "Up", "Down", "Left", "Right", "A", "X", "L", "R"};
    for (int b = 0; b < 12; b++)
      if (pl == player && !SDL_strcasecmp(name, nm[b]) && f >= at && f < at + len) btn |= (uint16_t)(1u << (15 - b));
  }
  return btn;
}

static const char* s_testPress = "";
static int s_testDropped;
static void test_rewind_run(void) {
  int f = s_rwCount + s_testDropped;
  g_padState[0] = press_bits(s_testPress, f, 0);
  g_padState[1] = press_bits(s_testPress, f, 1);
  rt_run_frame();
  spc_take_samples(s_stereo, 8192, 48000.0);
}

static void test_menu(const char* keys, int context, const char* out, FILE* log) {
  menu_open(context);
  const char* p = keys;
  for (int step = 0;; step++) {
    int w, h;
    const uint32_t* cv = menu_render(&w, &h);
    char p2[1200];
    if (context == MENU_LAUNCHER) {
      cv = launcher_render(cv, &w, &h);
      snprintf(p2, sizeof(p2), "%s_lmenu%02d.bmp", out, step);
    } else {
      snprintf(p2, sizeof(p2), "%s_menu%02d.bmp", out, step);
    }
    if (cv) save_canvas_bmp(p2, cv, w, h);
    int act = menu_take_action();
    if (log) fprintf(log, "menu step %d: open=%d action=%d restartPending=%d\n", step, menu_is_open(), act, menu_restart_pending());
    if (!*p) break;
    char name[32] = {0};
    int k = 0;
    while (*p && *p != ',' && k < 31) name[k++] = *p++;
    if (*p == ',') p++;
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    if (!strncmp(name, "Pad:", 4)) {
      ev.type = SDL_CONTROLLERBUTTONDOWN;
      ev.cbutton.button = (Uint8)SDL_GameControllerGetButtonFromString(name + 4);
    } else {
      ev.type = SDL_KEYDOWN;
      ev.key.keysym.scancode = SDL_GetScancodeFromName(name);
    }
    if (!menu_is_open() && ev.type == SDL_KEYDOWN && menu_is_menu_key(ev.key.keysym.scancode)) menu_open(context);
    else menu_handle_event(&ev);
  }
  menu_close();
  menu_take_action();
}

static int run_test(int argc, char** argv) {
  int frames = 600, game = 0, smoothAt = 0, randAt = 0;
  const char* dumps = "";
  const char* press = "";
  int rewindAt = 0, rewindSteps = 0;
  char out[1100];
  path_join(out, sizeof(out), "test");
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (!strncmp(a, "--game=", 7)) game = atoi(a + 7) - 1;
    else if (!strncmp(a, "--out=", 6)) snprintf(out, sizeof(out), "%s", a + 6);
    else if (!strncmp(a, "--voices=", 9)) g_spcVoiceMask = (int)strtol(a + 9, NULL, 16);
  }
  g_videoHeadless = true;
  char logp[1200];
  snprintf(logp, sizeof(logp), "%s_log.txt", out);
  FILE* log = fopen(logp, "w");
  // --view=SPEC: render the 3D viewer for --game=N (box|cart|manual[:ARG][@yaw,pitch,zoom][#])
  // into <out>_view.bmp at --viewsize=WxH (default 1600x900) with a hidden OpenGL window
  for (int i = 1; i < argc; i++) {
    if (strncmp(argv[i], "--view=", 7)) continue;
    int vw = 1600, vh = 900;
    for (int j = 1; j < argc; j++) sscanf(argv[j], "--viewsize=%dx%d", &vw, &vh);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window* w = SDL_CreateWindow("test", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext ctx = w ? SDL_GL_CreateContext(w) : NULL;
    if (!ctx || !video_init(w)) { if (log) fprintf(log, "GL init failed: %s\n", SDL_GetError()); break; }
    viewer_init(NULL, s_base);
    if (!viewer_debug_open(game < 0 ? 0 : game, argv[i] + 7)) { if (log) fprintf(log, "bad --view spec\n"); break; }
    char p2[1200];
    snprintf(p2, sizeof(p2), "%s_view.bmp", out);
    double ms = 0;
    bool ok = viewer_render_to_bmp(vw, vh, p2, &ms);
    if (log) fprintf(log, "view %s: %s, first frame (with loading) %.0f ms\n", argv[i] + 7, ok ? "ok" : "GL error", ms);
    viewer_close();
    if (log) fclose(log);
    return 0;
  }
  // --launcher: the game selection screen (and --lmenu=keys: its settings menu)
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--launcher")) {
      check_games();
      for (int g = 0; g < GAME_COUNT; g++) {
        launcher_select(g);
        int w, h;
        const uint32_t* cv = launcher_render(NULL, &w, &h);
        char p2[1200];
        snprintf(p2, sizeof(p2), "%s_launcher%d.bmp", out, g + 1);
        save_canvas_bmp(p2, cv, w, h);
      }
      SDL_Event ev;
      memset(&ev, 0, sizeof(ev));
      ev.type = SDL_KEYDOWN;
      ev.key.keysym.scancode = SDL_SCANCODE_DOWN;
      launcher_handle_event(&ev);
      int w, h;
      const uint32_t* cv = launcher_render(NULL, &w, &h);
      char p2[1200];
      snprintf(p2, sizeof(p2), "%s_launcher_settings.bmp", out);
      save_canvas_bmp(p2, cv, w, h);
      g_set.altCovers = !g_set.altCovers;  // the other set of covers (never saved: test ini)
      cv = launcher_render(NULL, &w, &h);
      snprintf(p2, sizeof(p2), "%s_launcher_covers.bmp", out);
      save_canvas_bmp(p2, cv, w, h);
      g_set.altCovers = !g_set.altCovers;
      if (log) {
        for (int g = 0; g < GAME_COUNT; g++) {
          int size;
          const char* problem;
          uint8_t* rom = find_rom(g, &size, &problem);
          free(rom);
          fprintf(log, "game %d: %s\n", g + 1, problem ? problem : "ok");
        }
      }
    }
    if (!strncmp(argv[i], "--lmenu=", 8)) test_menu(argv[i] + 8, MENU_LAUNCHER, out, log);
  }
  for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--launcher") || !strncmp(argv[i], "--lmenu=", 8)) {
    if (log) fclose(log);
    return 0;
  }
  // --rom=PATH: the ROM to run (tools\make_ui.py, before the builder has stored the paths)
  for (int i = 1; i < argc; i++)
    if (!strncmp(argv[i], "--rom=", 6) && game >= 0 && game < GAME_COUNT)
      snprintf(g_set.romPath[game], sizeof(g_set.romPath[game]), "%s", argv[i] + 6);
  if (!start_game(game < 0 ? 0 : game)) {
    if (log) { fprintf(log, "game %d could not start\n", game + 1); fclose(log); }
    return 1;
  }
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (!strncmp(a, "--frames=", 9)) frames = atoi(a + 9);
    else if (!strncmp(a, "--dump=", 7)) dumps = a + 7;
    else if (!strncmp(a, "--press=", 8)) press = a + 8;
    else if (!strncmp(a, "--ws=", 5)) g_set.widescreen = atoi(a + 5);
    else if (!strncmp(a, "--aspect=", 9)) g_set.aspect = atoi(a + 9);
    else if (!strncmp(a, "--oc=", 5)) g_set.overclock = atoi(a + 5);
    else if (!strncmp(a, "--smooth=", 9)) smoothAt = atoi(a + 9);
    else if (!strncmp(a, "--rand=", 7)) randAt = atoi(a + 7);
    else if (!strcmp(a, "--hud")) g_set.dsHud = 1;
    else if (!strcmp(a, "--nolimit")) g_set.noSpriteLimit = 1;
    else if (!strcmp(a, "--limit")) g_set.noSpriteLimit = 0;
    else if (!strcmp(a, "--interp")) g_rtForceInterp = true;
    else if (!strncmp(a, "--rewind=", 9)) sscanf(a + 9, "%d:%d", &rewindAt, &rewindSteps);
    else if (!strncmp(a, "--load=", 7)) {
      int n;
      uint8_t* d = read_file(a + 7, &n);
      if (d) { rt_load_state(d, n); free(d); }
    }
  }
  FILE* wav = NULL;
  long wavSamples = 0;
  for (int i = 1; i < argc; i++)
    if (!strcmp(argv[i], "--wav")) {
      char wp[1200];
      snprintf(wp, sizeof(wp), "%s.wav", out);
      wav = fopen(wp, "wb");
      static const uint8_t hdr[44] = {0};
      if (wav) fwrite(hdr, 1, 44, wav);
    }
  Uint64 t0 = SDL_GetPerformanceCounter();
  long lagFrames = 0;
  s_testPress = press;
  s_rewindRun = test_rewind_run;
  for (int f = 1; f <= frames; f++) {
    if (rewindAt) rewind_push();
    g_padState[0] = press_bits(press, f, 0);
    g_padState[1] = press_bits(press, f, 1);
    if (randAt && f >= randAt) {  // --rand=F: mash random A/B/directions from frame F (coverage / scroll tests)
      static uint32_t seed = 44, held = 0;
      if (f % 6 == 0) { seed = seed * 1103515245u + 12345u; held = (seed >> 8) & 0xCFF0; }
      g_padState[0] |= (uint16_t)held;
    }
    apply_enhancements();
    rt_run_frame();
    s_lastExt = g_ppuEnh.ext;
    smooth_note_frame();
    int n = spc_take_samples(s_stereo, 8192, 48000.0);
    if (wav) {
      fwrite(s_stereo, 4, n, wav);
      wavSamples += n;
    }
    lagFrames = g_rtStats.lagFrames;
    bool dump = false;
    for (const char* d = dumps; *d;) {
      if (atoi(d) == f) dump = true;
      while (*d && *d != ',') d++;
      if (*d == ',') d++;
    }
    if (dump) {
      char p2[1200];
      snprintf(p2, sizeof(p2), "%s_%04d.bmp", out, f);
      save_frame_bmp(p2, g_ppuEnh.ext);
      if (log) fprintf(log, "frame %d: pc=%02X:%04X blocks=%u interp=%u totalBlocks=%llu totalInterp=%llu new=%d lag=%ld "
                       "mode=%d tm=%02X scroll=%d,%d inidisp=%02X nmitimen=%02X h=%d v=%d wai=%d i=%d line=%d spc=%04X in=%02X%02X%02X%02X out=%02X%02X%02X%02X\n", f, g_cpu.pb, g_cpu.pc, g_rtStats.frameBlocks,
                       g_rtStats.frameInterp, (unsigned long long)g_rtStats.blocks, (unsigned long long)g_rtStats.interp,
                       g_rtStats.newEntries, lagFrames, g_m.ppu.bgmode & 7, g_m.ppu.tm, g_lineScroll[112], g_lineScrollY[112],
                       g_m.ppu.inidisp, g_m.nmitimen, g_m.htime, g_m.vtime, g_wai, g_cpu.i, g_m.line, g_m.spc.pc,
                       g_m.spc.inPort[0], g_m.spc.inPort[1], g_m.spc.inPort[2], g_m.spc.inPort[3], g_m.spc.outPort[0],
                       g_m.spc.outPort[1], g_m.spc.outPort[2], g_m.spc.outPort[3]);
      // developers: dumped frames also write the machine state (PPU incl. VRAM first) and WRAM
      if (getenv("STRIKE_DUMPMEM")) {
        snprintf(p2, sizeof(p2), "%s_%04d.mem", out, f);
        FILE* mf = fopen(p2, "wb");
        if (mf) { fwrite(&g_m.ppu, sizeof(g_m.ppu), 1, mf); fwrite(g_wram, 1, sizeof(g_wram), mf); fclose(mf); }
        if (log) fprintf(log, "  mframe=%u bgmode=%02X bgsc=%02X,%02X,%02X,%02X nba=%02X,%02X hofs=%d,%d,%d,%d vofs=%d,%d,%d,%d tm=%02X ts=%02X obsel=%02X\n",
                         g_m.frame, g_m.ppu.bgmode, g_m.ppu.bgsc[0], g_m.ppu.bgsc[1], g_m.ppu.bgsc[2], g_m.ppu.bgsc[3],
                         g_m.ppu.bgnba[0], g_m.ppu.bgnba[1], g_m.ppu.hofs[0], g_m.ppu.hofs[1], g_m.ppu.hofs[2], g_m.ppu.hofs[3],
                         g_m.ppu.vofs[0], g_m.ppu.vofs[1], g_m.ppu.vofs[2], g_m.ppu.vofs[3], g_m.ppu.tm, g_m.ppu.ts, g_m.ppu.obsel);
      if (getenv("STRIKE_DUMPMEM") && log) {
        fprintf(log, "  hdmaen=%02X", g_m.hdmaen);
        for (int c = 0; c < 8; c++)
          if (g_m.hdmaen & (1 << c)) fprintf(log, " ch%d:ctrl=%02X b=21%02X table=%02X:%04X", c, g_m.dma[c].ctrl, g_m.dma[c].bAddr, g_m.dma[c].aBank, g_m.dma[c].aAddr);
        fprintf(log, "\n");
      }
      }
    }
    // --seq=A-B: for frames A..B, what a 120 Hz display shows: <out>_sNNNN_0.bmp on the game frame
    // and <out>_sNNNN_5.bmp on the refresh between (with smooth scrolling as set)
    for (int i = 1; i < argc; i++) {
      int sa, sb;
      if (sscanf(argv[i], "--seq=%d-%d", &sa, &sb) != 2 || f < sa || f > sb) continue;
      int w = 256 + 2 * s_lastExt;
      for (int half = 0; half < 2; half++) {
        char p2[1200];
        snprintf(p2, sizeof(p2), "%s_s%04d_%d.bmp", out, f, half * 5);
        if (g_set.smoothScroll && smooth_build(half ? 0.5f : 0.0f)) {
          SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(s_smoothBuf, w, VIS_H, 32, w * 4, SDL_PIXELFORMAT_XRGB8888);
          if (s) { SDL_SaveBMP(s, p2); SDL_FreeSurface(s); }
        } else {
          save_frame_bmp(p2, g_ppuEnh.ext);
        }
      }
    }
    // --smooth=F: from frame F, the first frame that scrolls (or the last one) is written as
    // <out>_smooth.bmp (the halfway in-between picture) next to <out>_smoothsrc.bmp (the real frame)
    bool anyScroll = smoothAt && f >= smoothAt && smooth_build(0.5f);
    if (smoothAt && f >= smoothAt && (anyScroll || f == frames)) {
      bool any = anyScroll;
      smoothAt = 0;
      int w = 256 + 2 * s_lastExt;
      char p2[1200];
      snprintf(p2, sizeof(p2), "%s_smoothsrc.bmp", out);
      save_frame_bmp(p2, g_ppuEnh.ext);
      snprintf(p2, sizeof(p2), "%s_smooth.bmp", out);
      SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(s_smoothBuf, w, VIS_H, 32, w * 4, SDL_PIXELFORMAT_XRGB8888);
      if (s) { SDL_SaveBMP(s, p2); SDL_FreeSurface(s); }
      if (log) fprintf(log, "smooth frame %d: scrolling=%d\n", f, any);
    }
    for (int i = 1; i < argc; i++)
      if (!strncmp(argv[i], "--save=", 7) && atoi(argv[i] + 7) == f) {
        const char* c = strchr(argv[i] + 7, ':');
        uint8_t* d;
        int n2 = rt_save_state(&d);
        FILE* sf = c ? fopen(c + 1, "wb") : NULL;
        if (sf) { fwrite(d, 1, n2, sf); fclose(sf); }
        free(d);
      }
    if (rewindAt && f == rewindAt) {
      s_testDropped = f - s_rwCount;
      for (int k = 0; k < rewindSteps; k++) rewind_step();
      char p2[1200];
      snprintf(p2, sizeof(p2), "%s_rewind.bmp", out);
      save_frame_bmp(p2, g_ppuEnh.ext);
      f = s_rwCount + s_testDropped;
      if (log) fprintf(log, "rewound to frame %d\n", f);
      rewindAt = -1;
    }
  }
  double secs = (SDL_GetPerformanceCounter() - t0) / (double)SDL_GetPerformanceFrequency();
  // --render=WxH: render the last frame through every screen effect with OpenGL (hidden window)
  for (int i = 1; i < argc; i++) {
    int rw, rh;
    if (sscanf(argv[i], "--render=%dx%d", &rw, &rh) != 2) continue;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window* w = SDL_CreateWindow("test", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext ctx = w ? SDL_GL_CreateContext(w) : NULL;
    if (!ctx || !video_init(w)) { if (log) fprintf(log, "GL init failed: %s\n", SDL_GetError()); break; }
    int ext = g_ppuEnh.ext;
    video_upload_frame(g_fb + VIS_Y0 * PPU_FB_W, PPU_FB_W, PPU_MAX_EXT - ext, 256 + 2 * ext, VIS_H);
    uint32_t* px = malloc((size_t)rw * rh * 4);
    for (int sh = 0; sh < SH_MODES; sh++) {
      g_set.shader = sh;
      g_set.curvature = sh == SH_CRT_SHADOW ? 60 : 0;
      bool ok = video_render_offscreen(rw, rh, px);
      char p2[1200];
      snprintf(p2, sizeof(p2), "%s_shader%d.bmp", out, sh);
      SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(px, rw, rh, 32, rw * 4, SDL_PIXELFORMAT_XRGB8888);
      if (s) { SDL_SaveBMP(s, p2); SDL_FreeSurface(s); }
      if (log) fprintf(log, "render shader %d: %s\n", sh, ok ? "ok" : "GL error");
    }
    free(px);
    break;
  }
  for (int i = 1; i < argc; i++)
    if (!strncmp(argv[i], "--menu=", 7)) test_menu(argv[i] + 7, MENU_GAME, out, log);
  if (log) {
    fprintf(log, "%d frames in %.2fs (%.0f fps), lag frames %ld, new entries %d\n", frames, secs, frames / secs, lagFrames,
            g_rtStats.newEntries);
    fclose(log);
  }
  if (wav) {
    uint32_t data = (uint32_t)wavSamples * 4, riff = data + 36, sr = 48000, br = 48000 * 4, fmt = 16;
    uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
    fseek(wav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, wav); fwrite(&riff, 4, 1, wav); fwrite("WAVEfmt ", 1, 8, wav); fwrite(&fmt, 4, 1, wav);
    fwrite(&pcm, 2, 1, wav); fwrite(&ch, 2, 1, wav); fwrite(&sr, 4, 1, wav); fwrite(&br, 4, 1, wav);
    fwrite(&ba, 2, 1, wav); fwrite(&bits, 2, 1, wav); fwrite("data", 1, 4, wav); fwrite(&data, 4, 1, wav);
    fclose(wav);
  }
  rt_flush_entries();
  return 0;
}

// ------------------------------------------------------------------ mouse
// window coordinates -> overlay canvas coordinates (the canvas is fitted to the window, centred)
static bool mouse_to_canvas(int mx, int my, int cw, int ch, int* cx, int* cy) {
  int ww, wh;
  SDL_GetWindowSize(s_win, &ww, &wh);
  if (ww <= 0 || wh <= 0) return false;
  double sc = fmin((double)ww / cw, (double)wh / ch);
  double ox = (ww - cw * sc) / 2, oy = (wh - ch * sc) / 2;
  *cx = (int)floor((mx - ox) / sc);
  *cy = (int)floor((my - oy) / sc);
  return true;
}

static void handle_mouse(const SDL_Event* e) {
  int what = -1, mx = 0, my = 0;
  if (e->type == SDL_MOUSEMOTION) { what = MOUSE_MOVE; mx = e->motion.x; my = e->motion.y; }
  else if (e->type == SDL_MOUSEBUTTONDOWN) {
    if (e->button.button == SDL_BUTTON_LEFT) what = MOUSE_LEFT;
    else if (e->button.button == SDL_BUTTON_RIGHT) what = MOUSE_RIGHT;
    mx = e->button.x; my = e->button.y;
  } else if (e->type == SDL_MOUSEWHEEL) {
    what = e->wheel.y > 0 ? MOUSE_WHEEL_UP : e->wheel.y < 0 ? MOUSE_WHEEL_DOWN : -1;
    SDL_GetMouseState(&mx, &my);
  }
  if (what < 0) return;
  int cx, cy;
  if (menu_is_open()) {
    if (mouse_to_canvas(mx, my, MENU_W, MENU_H, &cx, &cy)) menu_mouse(cx, cy, what);
  } else if (s_game < 0) {
    if (mouse_to_canvas(mx, my, LAUNCHER_W, LAUNCHER_H, &cx, &cy)) launcher_mouse(cx, cy, what);
  }
}

// ------------------------------------------------------------------ main
int main(int argc, char** argv) {
  SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
  char* bp = SDL_GetBasePath();
  snprintf(s_base, sizeof(s_base), "%s", bp ? bp : ".\\");
  SDL_free(bp);
  launch_data_dir(argc, argv, s_base);
  data_join(s_iniPath, sizeof(s_iniPath), "strikecollection.ini");
  settings_load(s_iniPath);
  launch_rom_args(argc, argv);
  for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--prepare")) return prepare_main();
  bool test = false;
  for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--test")) test = true;
  s_noDialogs = test;
  if (test) {
    // test runs read the player's settings but must never write them back (they change options
    // from the command line): anything saved goes to a throwaway file in %TEMP%
    char tmp[MAX_PATH];
    DWORD n = GetTempPathA(sizeof(tmp), tmp);
    snprintf(s_iniPath, sizeof(s_iniPath), "%sstrikecollection_test.ini", n ? tmp : ".\\");
  }
  if (test) for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--defaults")) {
    char rp[sizeof(g_set.romPath)];
    memcpy(rp, g_set.romPath, sizeof(rp));
    settings_defaults(&g_set);
    memcpy(g_set.romPath, rp, sizeof(rp));
  }

  SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");
  SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL, "1");
  SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, APP_NAME, SDL_GetError(), NULL);
    return 1;
  }
  char uiPath[1100];
  data_join(uiPath, sizeof(uiPath), "strike_ui.bin");
  uifont_load(uiPath);
  launcher_init(s_base);
  if (test) return run_test(argc, argv);
  check_games();
  launcher_select(g_set.lastGame);
  int autoGame = 0;  // --game=N: skip the game selection
  for (int i = 1; i < argc; i++) if (!strncmp(argv[i], "--game=", 7)) autoGame = atoi(argv[i] + 7);

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  int ww, wh;
  window_size_for_scale(g_set.windowScale, &ww, &wh);
  s_win = SDL_CreateWindow(APP_NAME, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh,
                           SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
  if (!s_win) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, APP_NAME, SDL_GetError(), NULL); return 1; }
  SDL_GLContext ctx = SDL_GL_CreateContext(s_win);
  if (!ctx || !video_init(s_win)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, APP_NAME, "OpenGL 3.3 is required.", s_win);
    return 1;
  }
  apply_fullscreen();
  SDL_GL_SetSwapInterval(g_set.vsync ? 1 : 0);
  viewer_init(s_win, s_base);
  pad_init();
  open_audio();
  // diagnostics: strikecollection_log.txt next to the exe (GL driver, display, window)
  char logPath[1100];
  data_join(logPath, sizeof(logPath), g_dataDir[0] ? "logs\\strikecollection.log" : "strikecollection_log.txt");
  FILE* dlog = fopen(logPath, "w");
  if (dlog) {
    SDL_DisplayMode dm;
    SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(s_win) < 0 ? 0 : SDL_GetWindowDisplayIndex(s_win), &dm);
    int dw0, dh0;
    SDL_GL_GetDrawableSize(s_win, &dw0, &dh0);
    fprintf(dlog, "GL %s | %s | %s\n", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER),
            (const char*)glGetString(GL_VENDOR));
    fprintf(dlog, "display %dx%d %d Hz, drawable %dx%d, window flags %08X, fullscreen=%d mode=%d renderRes=%d\n",
            dm.w, dm.h, dm.refresh_rate, dw0, dh0, SDL_GetWindowFlags(s_win), g_set.fullscreen, g_set.fsMode, g_set.renderRes);
    fflush(dlog);
  }
  int snapAt = 0;  // --snap=N: save what the window shows after N refreshes, then quit
  for (int i = 1; i < argc; i++) if (!strncmp(argv[i], "--snap=", 7)) snapAt = atoi(argv[i] + 7);
  int refreshes = 0;
  if (autoGame >= 1 && autoGame <= GAME_COUNT) start_game(autoGame - 1);
  set_title();

  int appliedFs = g_set.fullscreen, appliedFsMode = g_set.fsMode, appliedFsRes = g_set.fsResolution;
  int appliedRate = g_set.refreshRate, appliedVsync = g_set.vsync, appliedScale = g_set.windowScale;
  int appliedWs = ws_effective(), appliedAspect = g_set.aspect;
  const double frameDur = 1.0 / kFrameRate;
  const double freq = (double)SDL_GetPerformanceFrequency();
  Uint64 last = SDL_GetPerformanceCounter();
  double acc = 0;
  int refreshCount = 0;
  bool running = true, comboHeld = false, relaunch = false;
  unsigned padHkPrev = 0;
  Uint32 lastEntriesFlush = SDL_GetTicks(), fpsTimer = SDL_GetTicks();
  int fpsFrames = 0, fps = 0;

  while (running) {
    bool inGame = s_game >= 0;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      pad_handle_event(&e);
      if (e.type == SDL_QUIT) running = false;
      if (viewer_active()) {   // the 3D viewer takes the keyboard, mouse and controller
        if (e.type == SDL_KEYDOWN && !e.key.repeat &&
            ((e.key.keysym.scancode == SDL_SCANCODE_RETURN && (e.key.keysym.mod & KMOD_ALT)) || e.key.keysym.scancode == SDL_SCANCODE_F11))
          g_set.fullscreen ^= 1;
        else viewer_event(&e);
        continue;
      }
      if (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEWHEEL) { handle_mouse(&e); continue; }
      if (e.type == SDL_KEYDOWN && !e.key.repeat) {
        SDL_Scancode sc = e.key.keysym.scancode;
        if ((sc == SDL_SCANCODE_RETURN && (e.key.keysym.mod & KMOD_ALT)) || (sc == SDL_SCANCODE_F11 && !menu_is_open())) {
          g_set.fullscreen ^= 1;
          continue;
        }
        if (!menu_is_open()) {
          if (menu_is_menu_key(sc)) { menu_open(inGame ? MENU_GAME : MENU_LAUNCHER); continue; }
          if (inGame) {
            if (sc == g_set.hotkey[HK_SAVE]) save_state();
            if (sc == g_set.hotkey[HK_LOAD]) load_state();
            if (sc == g_set.hotkey[HK_SCREENSHOT]) screenshot(s_lastExt);
            continue;
          }
        }
      }
      if (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE && !menu_is_open()) {
        menu_open(inGame ? MENU_GAME : MENU_LAUNCHER);
        continue;
      }
      if (menu_is_open()) menu_handle_event(&e);
      else if (!inGame) launcher_handle_event(&e);
    }
    bool combo = pad_menu_combo();
    if (combo && !comboHeld) {
      if (viewer_active()) viewer_close();
      else if (menu_is_open()) menu_close();
      else menu_open(inGame ? MENU_GAME : MENU_LAUNCHER);
    }
    comboHeld = combo;
    if (viewer_take_closed()) menu_reopen();   // back from a viewer: to the page it was opened from

    if (!inGame) {
      int c = launcher_take_choice();
      if (c == LCH_SETTINGS) menu_open(MENU_LAUNCHER);
      else if (c == LCH_EXTRAS) menu_open_launcher_extras();
      else if (c == LCH_QUIT) running = false;
      else if (c == LCH_COVERS) settings_save(s_iniPath);
      else if (c >= 0 && c < GAME_COUNT) {
        // start_game clears (or reopens) the audio queue, so the click goes in again after it
        if (start_game(c)) { last = SDL_GetPerformanceCounter(); acc = 0; launcher_click_sound(); }
      }
    }

    // gamepad shoulder / trigger hotkeys
    unsigned padHk = menu_is_open() || !inGame || viewer_active() ? 0 : pad_hotkeys();
    if ((padHk & PADHK_SAVE) && !(padHkPrev & PADHK_SAVE)) save_state();
    if ((padHk & PADHK_LOAD) && !(padHkPrev & PADHK_LOAD)) load_state();
    padHkPrev = padHk;

    int act = menu_take_action();
    if (act >= MA_VIEW_BASE && act < MA_VIEW_BASE + GAME_COUNT * VIEW_KINDS) {
      int g = (act - MA_VIEW_BASE) / VIEW_KINDS, kind = (act - MA_VIEW_BASE) % VIEW_KINDS;
      if (viewer_available(g, kind)) viewer_open(g, kind);
      else { menu_reopen(); menu_toast("Pictures not found: run tools\\prepare_extras.py"); }
    }
    switch (act) {
      case MA_SAVE: if (s_game >= 0) save_state(); break;
      case MA_LOAD: if (s_game >= 0) load_state(); break;
      case MA_RESET:
        if (s_game < 0) break;
        rt_reset();
        rewind_clear();
        smooth_forget();
        if (menu_restart_pending()) { open_audio(); menu_restart_done(); }
        if (s_audio) SDL_ClearQueuedAudio(s_audio);
        settings_save(s_iniPath);
        menu_toast("Game restarted");
        break;
      case MA_LAUNCHER: leave_game(); break;
      case MA_RESTART_APP: relaunch = true; running = false; break;
      case MA_QUIT: running = false; break;
      case MA_CLOSED: settings_save(s_iniPath); break;
      default: break;
    }
    inGame = s_game >= 0;

    // apply display settings changed in the menu
    // display-mode switches take a second or two each (the screen blanks), so changes made in
    // the menu are applied once it closes; resolution / refresh only matter in exclusive mode
    bool fsModeChanged = appliedFsMode != g_set.fsMode ||
                         (g_set.fsMode == FS_EXCLUSIVE && (appliedFsRes != g_set.fsResolution || appliedRate != g_set.refreshRate));
    if (!menu_is_open() && (appliedFs != g_set.fullscreen || (g_set.fullscreen && fsModeChanged))) {
      apply_fullscreen();
      appliedFs = g_set.fullscreen; appliedFsMode = g_set.fsMode; appliedFsRes = g_set.fsResolution; appliedRate = g_set.refreshRate;
    }
    if (appliedVsync != g_set.vsync) { SDL_GL_SetSwapInterval(g_set.vsync ? 1 : 0); appliedVsync = g_set.vsync; }
    if (!g_set.fullscreen && (appliedScale != g_set.windowScale || appliedWs != ws_effective() || appliedAspect != g_set.aspect)) {
      window_size_for_scale(g_set.windowScale, &ww, &wh);
      SDL_SetWindowSize(s_win, ww, wh);
      SDL_SetWindowPosition(s_win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
    appliedScale = g_set.windowScale; appliedWs = ws_effective(); appliedAspect = g_set.aspect;

    // ---- pacing: lock to N refreshes per game frame on 60/120/180/240 Hz, otherwise run by the clock
    int refresh = display_refresh();
    int lockN = 0;
    if (g_set.syncMode == SYNC_AUTO && g_set.vsync) {
      int n = (int)floor(refresh / kFrameRate + 0.5);
      if (n >= 1 && fabs(refresh - n * kFrameRate) / refresh < 0.02) lockN = n;
    }
    Uint64 now = SDL_GetPerformanceCounter();
    double dt = (now - last) / freq;
    last = now;
    const Uint8* ks = SDL_GetKeyboardState(NULL);
    bool paused = menu_is_open() || !inGame || viewer_active();
    bool rewinding = !paused && ((g_set.hotkey[HK_REWIND] >= 0 && ks[g_set.hotkey[HK_REWIND]]) || (padHk & PADHK_REWIND));
    bool fast = !paused && !rewinding &&
                ((g_set.hotkey[HK_FAST] >= 0 && ks[g_set.hotkey[HK_FAST]]) || (padHk & PADHK_FAST));
    if (rewinding && !s_rewinding && s_audio) SDL_ClearQueuedAudio(s_audio);
    s_rewinding = rewinding;
    int framesRun = 0;
    if (!paused) {
      if (lockN) {
        if (++refreshCount >= lockN) { refreshCount = 0; game_tick(); framesRun++; }
      } else {
        acc += dt;
        if (acc > 0.25) acc = frameDur;
        while (acc >= frameDur) { game_tick(); acc -= frameDur; framesRun++; }
        refreshCount = framesRun ? 0 : refreshCount + 1;
      }
      if (fast) for (int i = 0; i < 4; i++) { rewind_push(); run_game_frame(false); framesRun++; }
    }
    fpsFrames += framesRun;

    // 120 Hz+: the refreshes between game frames show the background scrolled on part way
    // (smooth scrolling), or the frame again, black (BFI), or a blend
    bool between = !paused && !fast && !rewinding && ((lockN >= 2 && refreshCount != 0) || (!lockN && refresh >= 100 && !framesRun));
    bool smoothNow = false;
    if (g_set.smoothScroll && inGame && !paused && !fast && !rewinding) {
      float t = !between ? 0.0f : lockN >= 2 ? (float)refreshCount / lockN : (float)(acc / frameDur);
      if (t > 0.95f) t = 0.95f;
      smoothNow = smooth_build(t);
      int w = 256 + 2 * s_lastExt;
      if (smoothNow) video_replace_frame(s_smoothBuf, w, 0, w, VIS_H);
    }
    // the mouse pointer is only shown where it does something
    SDL_ShowCursor(inGame && !menu_is_open() && !viewer_active() ? SDL_DISABLE : SDL_ENABLE);
    bool showImage = !(between && !smoothNow && g_set.hzMode == HZ_BFI) && inGame;
    video_set_blend_override(between && !smoothNow && g_set.hzMode == HZ_BLEND ? 1.0f : -1.0f);

    if (SDL_GetTicks() - fpsTimer >= 1000) {
      fps = fpsFrames;
      fpsFrames = 0;
      fpsTimer = SDL_GetTicks();
    }
    if (g_set.showFps && inGame) {
      char st[160];
      snprintf(st, sizeof(st), "%d FPS  %d HZ%s  BLOCKS %u  INTERP %u  NEW %d", fps, refresh, lockN ? " LOCKED" : "",
               g_rtStats.frameBlocks, g_rtStats.frameInterp, g_rtStats.newEntries);
      menu_set_status(st);
    } else {
      menu_set_status(NULL);
    }

    int dw, dh;
    SDL_GL_GetDrawableSize(s_win, &dw, &dh);
    if (viewer_active()) {
      viewer_update(dt, pad_first());
      viewer_render(dw, dh);
    } else {
      int ow = 0, oh = 0;
      const uint32_t* ov = menu_render(&ow, &oh);
      if (!inGame) ov = launcher_render(ov, &ow, &oh);
      video_draw(dw, dh, !showImage, ov, ow, oh);
    }
    refreshes++;
    if (dlog && (refreshes == 1 || refreshes == 120)) {
      GLenum err = glGetError();
      fprintf(dlog, "refresh %d: drawable %dx%d, GL error %04X, frames run %u\n", refreshes, dw, dh, err, s_inputFrame);
      fflush(dlog);
    }
    if (snapAt && refreshes == snapAt) {
      uint32_t* px = malloc((size_t)dw * dh * 4);
      glPixelStorei(GL_PACK_ALIGNMENT, 4);
      glReadBuffer(GL_BACK);
      for (int y = 0; y < dh; y++) glReadPixels(0, dh - 1 - y, dw, 1, GL_BGRA, GL_UNSIGNED_BYTE, px + (size_t)y * dw);
      char sp[1200];
      data_join(sp, sizeof(sp), "snap.bmp");
      SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(px, dw, dh, 32, dw * 4, SDL_PIXELFORMAT_XRGB8888);
      if (s) { SDL_SaveBMP(s, sp); SDL_FreeSurface(s); }
      free(px);
      running = false;
    }
    SDL_GL_SwapWindow(s_win);
    if (!g_set.vsync || paused) SDL_Delay(paused ? 8 : 1);

    if (SDL_GetTicks() - lastEntriesFlush > 5000) { rt_flush_entries(); lastEntriesFlush = SDL_GetTicks(); }
  }
  rt_flush_entries();
  settings_save(s_iniPath);
  if (s_audio) SDL_CloseAudioDevice(s_audio);
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(s_win);
  SDL_Quit();
  if (relaunch) restart_app();
  return 0;
}
