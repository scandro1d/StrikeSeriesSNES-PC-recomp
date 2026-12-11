// Settings menu (from the Double Dragon NES Collection), drawn into a small RGBA canvas in Desert Strike's menu font. It opens from the game
// selection screen, or in a game with F2 / Esc / L3+R3 (the game is paused while it is open).
// The settings are shared by all three games.
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include "menu.h"
#include "config.h"

#define CW MENU_W
#define CH MENU_H
static uint32_t s_canvas[CW * CH];

#include "uifont.h"
#include "launcher.h"  // launcher_click_sound
#include "games.h"

static inline uint32_t rgba(int r, int g, int b, int a) { return (uint32_t)(r | (g << 8) | (b << 16) | (a << 24)); }

static void fill(int x, int y, int w, int h, uint32_t c) {
  for (int j = y; j < y + h; j++) {
    if (j < 0 || j >= CH) continue;
    for (int i = x; i < x + w; i++) if (i >= 0 && i < CW) s_canvas[j * CW + i] = c;
  }
}

static int text(int x, int y, uint32_t c, const char* s) { return uifont_draw(s_canvas, CW, CH, x, y, 2, c, s); }
static int text_w(const char* s) { return uifont_width(s, 2); }

// ------------------------------------------------------------------ menu model
enum { IT_PAGE, IT_CHOICE, IT_INT, IT_BOOL, IT_ACTION, IT_CONFIRM, IT_KEY, IT_PAD, IT_HOTKEY, IT_INFO, IT_BACK };
enum { P_MAIN, P_LMAIN, P_DISPLAY, P_EFFECTS, P_COLOR, P_ENH, P_AUDIO, P_KEYS1, P_KEYS2, P_PAD1, P_PAD2, P_HOTKEYS,
       P_LEXTRAS, P_X0, P_X1, P_X2, P_CONFIRM, P_COUNT };   // P_X0..2: one game's extras

typedef struct Item {
  const char* label;
  int type;
  int* val;
  int lo, hi, step;
  const char* const* names;
  int arg;      // page / action / player * 16 + button
  const char* help;
  int restart;  // only takes effect after restarting the game
} Item;

static const char* const kOnOff[] = {"Off", "On"};
static const char* const kWs[] = {"Off (4:3)", "Extended view", "Stretch", "Zoom (crop)"};
static const char* const kWsShape[] = {"16:9", "16:10"};
static const char* const kFilter[] = {"Nearest", "Sharp bilinear", "Bilinear", "Scale2x smooth"};
static const char* const kShader[] = {"Clean", "CRT aperture grille", "CRT slot mask", "CRT shadow mask",
                                      "Scanlines", "LCD grid", "Composite video"};
static const char* const kAspect[] = {"4:3 (original TV)", "Square pixels", "Stretch"};
static const char* const kSync[] = {"Auto (lock to 60/120/180/240 Hz)", "Timed (any refresh rate)"};
static const char* const kHz[] = {"Repeat frames", "Black frame insertion", "Frame blending"};
static const char* const kRes[] = {"Window size", "1080p", "1440p", "4K (2160p)"};
static const char* const kFsRes[] = {"Desktop", "1920x1080", "2560x1440", "3840x2160 (4K)"};
static const char* const kFsMode[] = {"Borderless", "Exclusive"};
static const char* const kRate[] = {"Desktop", "60 Hz", "120 Hz", "144 Hz", "240 Hz"};
static const char* const kBorder[] = {"Black", "Blurred game image"};
static const char* const kColor[] = {"Raw RGB", "CRT-like"};
static const char* const kScale[] = {"", "1x", "2x", "3x", "4x", "5x", "6x", "7x", "8x"};
static const char* const kOc[] = {"Off (original)", "2x CPU", "3x CPU", "4x CPU"};
static const char* const kSr[] = {"44100 Hz", "48000 Hz", "96000 Hz"};
static const char* const kPadFR[] = {"Off", "Triggers: RT fast, LT rewind", "Shoulders: RB fast, LB rewind"};
static const char* const kPadSL[] = {"Off", "Triggers: RT save, LT load", "Shoulders: RB save, LB load"};
static const char* const kLat[] = {"Low (25 ms)", "Normal (45 ms)", "Safe (90 ms)"};

static const char* kPageTitle[P_COUNT] = {
  "STRIKE SERIES", "SETTINGS - ALL THREE GAMES", "DISPLAY", "SCREEN EFFECTS", "COLOUR", "ENHANCEMENTS", "AUDIO",
  "KEYBOARD - PLAYER 1", "KEYBOARD - PLAYER 2", "GAMEPAD - PLAYER 1", "GAMEPAD - PLAYER 2", "HOTKEYS",
  "EXTRAS", "EXTRAS - DESERT STRIKE", "EXTRAS - JUNGLE STRIKE", "EXTRAS - URBAN STRIKE", "ARE YOU SURE?"};

static Item s_items[P_COUNT][24];
static int s_count[P_COUNT];

static void add(int page, Item it) { s_items[page][s_count[page]++] = it; }
static void addr(int page, Item it) { it.restart = 1; add(page, it); }

static void build(void) {
  if (s_count[P_MAIN]) return;
  Settings* s = &g_set;
  // in a game
  add(P_MAIN, (Item){"Resume", IT_ACTION, 0, 0, 0, 0, 0, MA_CLOSED, NULL});
  // on the game selection screen
  add(P_LMAIN, (Item){"Back to game selection", IT_ACTION, 0, 0, 0, 0, 0, MA_CLOSED, "Settings here apply to all three games"});
  for (int m = P_MAIN; m <= P_LMAIN; m++) {
    add(m, (Item){"Display", IT_PAGE, 0, 0, 0, 0, 0, P_DISPLAY, "Fullscreen, 4K, 60-240 Hz, aspect ratio"});
    add(m, (Item){"Screen effects", IT_PAGE, 0, 0, 0, 0, 0, P_EFFECTS, "CRT shaders, filters, scanlines"});
    add(m, (Item){"Colour", IT_PAGE, 0, 0, 0, 0, 0, P_COLOR, NULL});
    add(m, (Item){"Enhancements", IT_PAGE, 0, 0, 0, 0, 0, P_ENH, "16:9 / 16:10, smooth scrolling, flicker, slowdown"});
    add(m, (Item){"Audio", IT_PAGE, 0, 0, 0, 0, 0, P_AUDIO, NULL});
    add(m, (Item){"Keyboard - player 1", IT_PAGE, 0, 0, 0, 0, 0, P_KEYS1, "Remap every button"});
    add(m, (Item){"Keyboard - player 2", IT_PAGE, 0, 0, 0, 0, 0, P_KEYS2, "Remap every button"});
    add(m, (Item){"Gamepad - player 1", IT_PAGE, 0, 0, 0, 0, 0, P_PAD1, "First connected gamepad"});
    add(m, (Item){"Gamepad - player 2", IT_PAGE, 0, 0, 0, 0, 0, P_PAD2, "Second connected gamepad"});
    add(m, (Item){"Hotkeys", IT_PAGE, 0, 0, 0, 0, 0, P_HOTKEYS, NULL});
  }
  // Extras: in a game, that game's box / cartridge / manual (the page is picked in menu_open);
  // on the game selection screen, a page to pick one of the three games first
  add(P_MAIN, (Item){"Extras", IT_PAGE, 0, 0, 0, 0, 0, P_X0, "The box, the cartridge and the manual in 3D"});
  add(P_LMAIN, (Item){"Extras", IT_PAGE, 0, 0, 0, 0, 0, P_LEXTRAS, "Each game's box, cartridge and manual in 3D"});
  for (int g = 0; g < GAME_COUNT; g++) {
    add(P_LEXTRAS, (Item){g_games[g].line1, IT_PAGE, 0, 0, 0, 0, 0, P_X0 + g, "View its box, cartridge and manual"});
    add(P_X0 + g, (Item){"View box", IT_ACTION, 0, 0, 0, 0, 0, MA_VIEW_BASE + g * 3 + 0, "Turn it around, zoom in on the artwork"});
    add(P_X0 + g, (Item){"View cartridge", IT_ACTION, 0, 0, 0, 0, 0, MA_VIEW_BASE + g * 3 + 1, "The Game Pak, in 3D"});
    add(P_X0 + g, (Item){"View manual", IT_ACTION, 0, 0, 0, 0, 0, MA_VIEW_BASE + g * 3 + 2, "Leaf through the instruction booklet"});
  }
  add(P_MAIN, (Item){"Save state", IT_ACTION, 0, 0, 0, 0, 0, MA_SAVE, "Keyboard key: Hotkeys page"});
  add(P_MAIN, (Item){"Load state", IT_ACTION, 0, 0, 0, 0, 0, MA_LOAD, "Keyboard key: Hotkeys page"});
  add(P_MAIN, (Item){"Restart game", IT_CONFIRM, 0, 0, 0, 0, 0, MA_RESET, "Power-cycle the console (unsaved progress is lost)"});
  add(P_MAIN, (Item){"Back to game selection", IT_CONFIRM, 0, 0, 0, 0, 0, MA_LAUNCHER,
                     "Leave this game (unsaved progress is lost)"});
  add(P_MAIN, (Item){"Quit game", IT_CONFIRM, 0, 0, 0, 0, 0, MA_QUIT, "Save settings and exit to the desktop"});
  add(P_LMAIN, (Item){"Restart", IT_CONFIRM, 0, 0, 0, 0, 0, MA_RESTART_APP,
                      "Restart the collection (applies every [RESTART] setting)"});
  add(P_LMAIN, (Item){"Quit game", IT_CONFIRM, 0, 0, 0, 0, 0, MA_QUIT, "Save settings and exit to the desktop"});

  add(P_CONFIRM, (Item){"", IT_ACTION, 0, 0, 0, 0, 0, MA_NONE, NULL});
  add(P_CONFIRM, (Item){"Cancel", IT_BACK, 0, 0, 0, 0, 0, 0, NULL});

  add(P_DISPLAY, (Item){"Fullscreen", IT_BOOL, &s->fullscreen, 0, 1, 1, kOnOff, 0, "Also F11 / Alt+Enter"});
  add(P_DISPLAY, (Item){"Fullscreen type", IT_CHOICE, &s->fsMode, 0, FS_MODES - 1, 1, kFsMode, 0,
                        "Exclusive: pick resolution + refresh. Applies when the menu closes"});
  add(P_DISPLAY, (Item){"  Exclusive resolution", IT_CHOICE, &s->fsResolution, 0, RES_MODES - 1, 1, kFsRes, 0,
                        "Output resolution in exclusive fullscreen"});
  add(P_DISPLAY, (Item){"  Exclusive refresh rate", IT_CHOICE, &s->refreshRate, 0, RATE_MODES - 1, 1, kRate, 0,
                        "60 Hz up to 240 Hz, if your display supports it"});
  add(P_DISPLAY, (Item){"Render resolution", IT_CHOICE, &s->renderRes, 0, RES_MODES - 1, 1, kRes, 0,
                        "Screen effects drawn at up to 4K, then scaled to the window"});
  add(P_DISPLAY, (Item){"Window size", IT_CHOICE, &s->windowScale, 1, 8, 1, kScale, 0, "Used in windowed mode"});
  add(P_DISPLAY, (Item){"VSync", IT_BOOL, &s->vsync, 0, 1, 1, kOnOff, 0, NULL});
  add(P_DISPLAY, (Item){"Frame pacing", IT_CHOICE, &s->syncMode, 0, SYNC_MODES - 1, 1, kSync, 0,
                        "Auto gives perfectly even motion on 60/120/180/240 Hz"});
  add(P_DISPLAY, (Item){"120 Hz+ display mode", IT_CHOICE, &s->hzMode, 0, HZ_MODES - 1, 1, kHz, 0,
                        "What the extra refreshes show: BFI = CRT-like motion"});
  add(P_DISPLAY, (Item){"Aspect ratio", IT_CHOICE, &s->aspect, 0, ASPECT_MODES - 1, 1, kAspect, 0, NULL});
  add(P_DISPLAY, (Item){"Integer scaling", IT_BOOL, &s->integerScale, 0, 1, 1, kOnOff, 0, NULL});
  add(P_DISPLAY, (Item){"Border", IT_CHOICE, &s->border, 0, 1, 1, kBorder, 0, "Fills the sides in 4:3 mode"});
  add(P_DISPLAY, (Item){"Show FPS / stats", IT_BOOL, &s->showFps, 0, 1, 1, kOnOff, 0, NULL});

  add(P_EFFECTS, (Item){"Screen type", IT_CHOICE, &s->shader, 0, SH_MODES - 1, 1, kShader, 0, NULL});
  add(P_EFFECTS, (Item){"Upscaling filter", IT_CHOICE, &s->filter, 0, FILTER_MODES - 1, 1, kFilter, 0, NULL});
  add(P_EFFECTS, (Item){"Scanlines / grid", IT_INT, &s->scanlines, 0, 100, 5, 0, 0, NULL});
  add(P_EFFECTS, (Item){"Phosphor mask", IT_INT, &s->mask, 0, 100, 5, 0, 0, "Best at 1440p / 4K"});
  add(P_EFFECTS, (Item){"Curvature", IT_INT, &s->curvature, 0, 100, 5, 0, 0, NULL});
  add(P_EFFECTS, (Item){"Bloom / glow", IT_INT, &s->bloom, 0, 100, 5, 0, 0, NULL});
  add(P_EFFECTS, (Item){"Vignette", IT_INT, &s->vignette, 0, 100, 5, 0, 0, NULL});
  add(P_EFFECTS, (Item){"Frame blending", IT_INT, &s->frameBlend, 0, 100, 5, 0, 0,
                        "Phosphor persistence; also hides any leftover flicker"});

  add(P_COLOR, (Item){"Colour profile", IT_CHOICE, &s->colorCorrect, 0, 1, 1, kColor, 0, NULL});
  add(P_COLOR, (Item){"Brightness", IT_INT, &s->brightness, 50, 150, 5, 0, 0, NULL});
  add(P_COLOR, (Item){"Contrast", IT_INT, &s->contrast, 50, 150, 5, 0, 0, NULL});
  add(P_COLOR, (Item){"Saturation", IT_INT, &s->saturation, 0, 200, 5, 0, 0, NULL});
  add(P_COLOR, (Item){"Gamma", IT_INT, &s->gamma, 50, 150, 5, 0, 0, NULL});

  add(P_ENH, (Item){"Widescreen", IT_CHOICE, &s->widescreen, 0, WS_MODES - 1, 1, kWs, 0,
                    "Extended: more of the map at the sides"});
  add(P_ENH, (Item){"Widescreen shape", IT_CHOICE, &s->wide1610, 0, 1, 1, kWsShape, 0,
                    "16:9 TVs and most monitors, or 16:10 displays"});
  add(P_ENH, (Item){"Smooth scrolling", IT_BOOL, &s->smoothScroll, 0, 1, 1, kOnOff, 0,
                    "Evens out jerky scrolling; 120 Hz+: moves every refresh"});
  add(P_ENH, (Item){"Stats HUD", IT_BOOL, &s->dsHud, 0, 1, 1, kOnOff, 0,
                    "Fuel, armor, load, lives and ammo along the top"});
  add(P_ENH, (Item){"Remove sprite flicker", IT_BOOL, &s->noSpriteLimit, 0, 1, 1, kOnOff, 0,
                    "No 32-sprites-per-line limit: no dropout"});
  add(P_ENH, (Item){"Remove slowdown", IT_CHOICE, &s->overclock, 0, 3, 1, kOc, 0,
                    "Extra CPU time each frame so busy scenes stay full speed"});
  add(P_ENH, (Item){"Turbo speed", IT_INT, &s->turboRate, 5, 30, 1, 0, 0, "Presses per second for the turbo buttons"});

  add(P_AUDIO, (Item){"Audio", IT_BOOL, &s->audio, 0, 1, 1, kOnOff, 0, NULL});
  add(P_AUDIO, (Item){"Volume", IT_INT, &s->volume, 0, 100, 5, 0, 0, NULL});
  addr(P_AUDIO, (Item){"Sample rate", IT_CHOICE, &s->sampleRate, 0, SR_MODES - 1, 1, kSr, 0, NULL});
  addr(P_AUDIO, (Item){"Audio latency", IT_CHOICE, &s->latency, 0, LAT_MODES - 1, 1, kLat, 0,
                       "Lower = less delay; raise it if the sound crackles"});

  for (int b = 0; b < SNB_BUTTONS; b++) {
    add(P_KEYS1, (Item){g_buttonNames[b], IT_KEY, &s->key[0][b], 0, 0, 0, 0, b, "Enter: rebind, Right: second key, Del: clear"});
    add(P_KEYS2, (Item){g_buttonNames[b], IT_KEY, &s->key[1][b], 0, 0, 0, 0, 16 + b, "Enter: rebind, Right: second key, Del: clear"});
    add(P_PAD1, (Item){g_buttonNames[b], IT_PAD, &s->pad[0][b], 0, 0, 0, 0, b, "Enter / A: rebind, Del / X: clear"});
    add(P_PAD2, (Item){g_buttonNames[b], IT_PAD, &s->pad[1][b], 0, 0, 0, 0, 16 + b, "Enter / A: rebind, Del / X: clear"});
  }
  add(P_PAD1, (Item){"Stick deadzone", IT_INT, &s->stickDeadzone, 0, 100, 5, 0, 0, "Left stick works as the D-pad"});
  for (int p = P_PAD1; p <= P_PAD2; p++) {
    add(p, (Item){"Fast forward / rewind", IT_CHOICE, &s->padFastRewind, 0, PADB_MODES - 1, 1, kPadFR, 0,
                  "Hold to use. Any gamepad. Shared with save / load"});
    add(p, (Item){"Save / load state", IT_CHOICE, &s->padStates, 0, PADB_MODES - 1, 1, kPadSL, 0,
                  "Any gamepad. Swaps with fast / rewind if both match"});
  }
  static const char* const kF2[] = {"F2 (fixed)"}, *const kF11[] = {"F11 (fixed)"};
  add(P_HOTKEYS, (Item){"Menu", IT_INFO, 0, 0, 0, 0, kF2, 0, "Esc also opens the menu. Gamepad: L3 + R3"});
  add(P_HOTKEYS, (Item){"Fullscreen", IT_INFO, 0, 0, 0, 0, kF11, 0, "Alt+Enter also toggles fullscreen"});
  for (int h = 0; h < HK_COUNT; h++)
    add(P_HOTKEYS, (Item){g_hotkeyNames[h], IT_HOTKEY, &s->hotkey[h], 0, 0, 0, 0, h,
                          "F1, F3-F10, F12. Taken keys swap. F2 menu, F11 fullscreen"});
  for (int p = P_DISPLAY; p < P_CONFIRM; p++) add(p, (Item){"Back", IT_BACK, 0, 0, 0, 0, 0, 0, NULL});
}

// ------------------------------------------------------------------ state
static bool s_open;
static int s_page, s_sel[P_COUNT], s_scroll[P_COUNT];
static int s_stack[8], s_depth;
static int s_action;
static int s_capture;        // 0 none, else item type being captured
static int s_captureSecond;  // keyboard: capturing the secondary key
static char s_toast[128];
static uint32_t s_toastUntil;
static char s_status[160];
static bool s_restartPending;  // a RESTART setting changed since the game was (re)started
static int s_context = MENU_GAME;
static int s_hover = -1;       // row under the mouse
static int s_gameIdx;          // the game being played (its Extras page)

bool menu_is_open(void) { return s_open; }
bool menu_restart_pending(void) { return s_restartPending; }
void menu_restart_done(void) { s_restartPending = false; }
bool menu_is_menu_key(SDL_Scancode sc) {
  return sc == SDL_SCANCODE_F2 || sc == SDL_SCANCODE_ESCAPE;
}
static int main_page(void) { return s_context == MENU_LAUNCHER ? P_LMAIN : P_MAIN; }
void menu_set_game_title(const char* t) { kPageTitle[P_MAIN] = t; }
void menu_set_game(int game) { s_gameIdx = game >= 0 && game < GAME_COUNT ? game : 0; }
void menu_open(int context) {
  build();
  for (int i = 0; i < s_count[P_MAIN]; i++)
    if (s_items[P_MAIN][i].type == IT_PAGE && s_items[P_MAIN][i].arg >= P_X0 && s_items[P_MAIN][i].arg <= P_X2)
      s_items[P_MAIN][i].arg = P_X0 + s_gameIdx;
  s_context = context;
  s_open = true;
  s_page = main_page();
  s_sel[s_page] = 0;
  s_depth = 0;
  s_capture = 0;
  s_hover = -1;
}
void menu_reopen(void) { s_open = true; s_capture = 0; s_hover = -1; }
void menu_open_launcher_extras(void) {
  menu_open(MENU_LAUNCHER);
  s_stack[s_depth++] = P_LMAIN;
  s_page = P_LEXTRAS;
  s_sel[P_LEXTRAS] = 0;
}
void menu_close(void) {
  s_open = false; s_capture = 0; s_action = MA_CLOSED;
  if (s_restartPending)
    menu_toast(s_context == MENU_LAUNCHER ? "Some changes apply when a game starts" : "Some changes apply after Restart game");
}
int menu_take_action(void) { int a = s_action; s_action = MA_NONE; return a; }

void menu_toast(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(s_toast, sizeof(s_toast), fmt, ap);
  va_end(ap);
  s_toastUntil = SDL_GetTicks() + 2500;
}
void menu_set_status(const char* t) { snprintf(s_status, sizeof(s_status), "%s", t ? t : ""); }

static int* key2_for(Item* it) { return &g_set.key2[it->arg >> 4][it->arg & 15]; }

static void change(Item* it, int dir) {
  if (!it->val) return;
  if (it->type == IT_HOTKEY) { settings_cycle_hotkey(it->arg, dir); return; }
  int step = it->step ? it->step : 1;
  int v = *it->val + dir * step;
  if (it->type == IT_INT) { if (v < it->lo) v = it->lo; if (v > it->hi) v = it->hi; }
  else { if (v < it->lo) v = it->hi; if (v > it->hi) v = it->lo; }
  if (*it->val != v && it->restart) s_restartPending = true;
  *it->val = v;
  if (it->val == &g_set.padFastRewind || it->val == &g_set.padStates) settings_fix_pad_binds(it->val);
}

static void activate(Item* it) {
  switch (it->type) {
    case IT_PAGE:
      if (s_depth < 8) s_stack[s_depth++] = s_page;
      s_page = it->arg;
      break;
    case IT_BACK:
      s_page = s_depth ? s_stack[--s_depth] : main_page();
      break;
    case IT_CONFIRM:
      s_items[P_CONFIRM][0].arg = it->arg;
      s_items[P_CONFIRM][0].label = it->arg == MA_QUIT ? "Yes, quit"
                                    : it->arg == MA_LAUNCHER ? "Yes, back to game selection"
                                    : it->arg == MA_RESTART_APP ? "Yes, restart the collection"
                                    : "Yes, restart the game";
      s_items[P_CONFIRM][0].help = s_items[P_CONFIRM][1].help = it->help;
      s_sel[P_CONFIRM] = 1;
      if (s_depth < 8) s_stack[s_depth++] = s_page;
      s_page = P_CONFIRM;
      break;
    case IT_ACTION:
      s_action = it->arg;
      if (it->arg == MA_CLOSED) menu_close();
      else if (it->arg != MA_QUIT) s_open = false;
      break;
    case IT_BOOL: case IT_CHOICE: change(it, +1); break;
    case IT_KEY: case IT_PAD: s_capture = it->type; s_captureSecond = 0; break;
    case IT_HOTKEY: settings_cycle_hotkey(it->arg, +1); break;
    default: break;
  }
}

static void nav(int dy, int dx, bool ok, bool back, bool del) {
  int n = s_count[s_page];
  int* sel = &s_sel[s_page];
  Item* it = &s_items[s_page][*sel];
  if (dy) *sel = (*sel + dy + n) % n;
  if (dx) {
    if (it->type == IT_KEY && dx > 0) { s_capture = IT_KEY; s_captureSecond = 1; }
    else change(it, dx);
  }
  if (del && it->val && (it->type == IT_KEY || it->type == IT_PAD || it->type == IT_HOTKEY)) {
    *it->val = -1;
    if (it->type == IT_KEY) *key2_for(it) = -1;
  }
  if (ok || back || dx) launcher_click_sound();
  if (ok) activate(it);
  if (back) {
    if (s_page == main_page()) menu_close();
    else s_page = s_depth ? s_stack[--s_depth] : main_page();
  }
}

// ------------------------------------------------------------------ mouse
// layout shared with menu_render
#define PANEL_X 150
#define PANEL_Y 48
#define PANEL_W (CW - 300)
#define PANEL_H (CH - 96)
#define LIST_Y 76  // first row, below the page title
#define ROWS 20
#define ROW_H 24
static int row_at(int x, int y) {
  if (x < PANEL_X + 12 || x >= PANEL_X + PANEL_W - 12) return -1;
  int r = (y - (PANEL_Y + LIST_Y));
  if (r < 0) return -1;
  r /= ROW_H;
  int i = s_scroll[s_page] + r;
  if (r >= ROWS || i >= s_count[s_page]) return -1;
  return i;
}

void menu_mouse(int x, int y, int what) {
  if (!s_open) return;
  if (s_capture) { if (what == MOUSE_RIGHT) s_capture = 0; return; }
  int i = row_at(x, y);
  switch (what) {
    case MOUSE_MOVE: s_hover = i; break;
    case MOUSE_LEFT: {
      if (i < 0) break;
      s_sel[s_page] = i;
      Item* it = &s_items[s_page][i];
      // sliders: the left half of the row lowers, the right half raises
      if (it->type == IT_INT) { launcher_click_sound(); change(it, x < PANEL_X + PANEL_W - 210 ? -1 : +1); }
      else nav(0, 0, true, false, false);
      s_hover = -1;
      break;
    }
    case MOUSE_RIGHT: nav(0, 0, false, true, false); s_hover = -1; break;
    case MOUSE_WHEEL_UP: nav(-1, 0, false, false, false); break;
    case MOUSE_WHEEL_DOWN: nav(1, 0, false, false, false); break;
  }
}

void menu_handle_event(const SDL_Event* e) {
  if (!s_open) return;
  Item* it = &s_items[s_page][s_sel[s_page]];
  if (s_capture) {
    if (e->type == SDL_KEYDOWN && !e->key.repeat) {
      SDL_Scancode sc = e->key.keysym.scancode;
      if (sc == SDL_SCANCODE_ESCAPE) { s_capture = 0; return; }
      if (s_capture == IT_KEY) {
        if (s_captureSecond) *key2_for(it) = sc; else *it->val = sc;
        s_capture = 0;
      }
    } else if (e->type == SDL_CONTROLLERBUTTONDOWN && s_capture == IT_PAD) {
      *it->val = e->cbutton.button;
      s_capture = 0;
    }
    return;
  }
  if (e->type == SDL_KEYDOWN) {
    SDL_Scancode sc = e->key.keysym.scancode;
    if (sc != SDL_SCANCODE_ESCAPE && menu_is_menu_key(sc)) { if (!e->key.repeat) menu_close(); return; }
    switch (sc) {
      case SDL_SCANCODE_UP: nav(-1, 0, false, false, false); break;
      case SDL_SCANCODE_DOWN: nav(1, 0, false, false, false); break;
      case SDL_SCANCODE_LEFT: nav(0, -1, false, false, false); break;
      case SDL_SCANCODE_RIGHT: nav(0, 1, false, false, false); break;
      case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: nav(0, 0, true, false, false); break;
      case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: nav(0, 0, false, true, false); break;
      case SDL_SCANCODE_DELETE: nav(0, 0, false, false, true); break;
      default: break;
    }
  } else if (e->type == SDL_CONTROLLERBUTTONDOWN) {
    switch (e->cbutton.button) {
      case SDL_CONTROLLER_BUTTON_DPAD_UP: nav(-1, 0, false, false, false); break;
      case SDL_CONTROLLER_BUTTON_DPAD_DOWN: nav(1, 0, false, false, false); break;
      case SDL_CONTROLLER_BUTTON_DPAD_LEFT: nav(0, -1, false, false, false); break;
      case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: nav(0, 1, false, false, false); break;
      case SDL_CONTROLLER_BUTTON_A: nav(0, 0, true, false, false); break;
      case SDL_CONTROLLER_BUTTON_B: nav(0, 0, false, true, false); break;
      case SDL_CONTROLLER_BUTTON_X: nav(0, 0, false, false, true); break;
      case SDL_CONTROLLER_BUTTON_START: menu_close(); break;
      default: break;
    }
  }
}

static void value_text(Item* it, char* buf, int n) {
  buf[0] = 0;
  switch (it->type) {
    case IT_BOOL: case IT_CHOICE: snprintf(buf, n, "%s", it->names[*it->val]); break;
    case IT_INT: snprintf(buf, n, "%d", *it->val); break;
    case IT_PAGE: case IT_CONFIRM: snprintf(buf, n, ">"); break;
    case IT_KEY: {
      const char* a = *it->val >= 0 ? SDL_GetScancodeName(*it->val) : "-";
      int k2 = *key2_for(it);
      const char* b = k2 >= 0 ? SDL_GetScancodeName(k2) : "-";
      snprintf(buf, n, "%s  /  %s", a, b);
      break;
    }
    case IT_HOTKEY: snprintf(buf, n, "%s", *it->val >= 0 ? SDL_GetScancodeName(*it->val) : "Off"); break;
    case IT_INFO: snprintf(buf, n, "%s", it->names[0]); break;
    case IT_PAD: {
      const char* p = *it->val >= 0 ? SDL_GameControllerGetStringForButton(*it->val) : NULL;
      snprintf(buf, n, "%s", p ? p : "-");
      break;
    }
    default: break;
  }
}

const uint32_t* menu_render(int* w, int* h) {
  bool toast = s_toast[0] && SDL_GetTicks() < s_toastUntil;
  if (!s_open && !toast && !s_status[0]) return NULL;
  memset(s_canvas, 0, sizeof(s_canvas));
  if (s_open) {
    const uint32_t panel = rgba(10, 8, 12, 222), hi = rgba(120, 96, 30, 235);
    const uint32_t white = rgba(235, 232, 230, 255), dim = rgba(150, 145, 140, 255);
    const uint32_t accent = rgba(255, 190, 70, 255), warn = rgba(255, 110, 90, 255);
    int px = PANEL_X, py = PANEL_Y, pw = PANEL_W, ph = PANEL_H;
    fill(px, py, pw, ph, panel);
    fill(px, py, pw, 3, accent);
    fill(px, py + ph - 3, pw, 3, accent);
    uifont_draw(s_canvas, CW, CH, px + 30, py + 22, 4, accent, kPageTitle[s_page]);
    int n = s_count[s_page], sel = s_sel[s_page];
    const int rows = ROWS, lh = ROW_H;
    int* scroll = &s_scroll[s_page];
    if (sel < *scroll) *scroll = sel;
    if (sel >= *scroll + rows) *scroll = sel - rows + 1;
    bool anyRestart = false;
    for (int i = 0; i < n; i++) anyRestart |= s_items[s_page][i].restart != 0;
    for (int r = 0; r < rows && *scroll + r < n; r++) {
      int i = *scroll + r;
      Item* it = &s_items[s_page][i];
      int y = py + LIST_Y + r * lh;
      if (i == sel) fill(px + 12, y, pw - 24, lh, hi);
      else if (i == s_hover) fill(px + 12, y, pw - 24, lh, rgba(70, 60, 25, 200));
      int lx = text(px + 30, y + 4, i == sel ? white : dim, it->label);
      if (it->restart) text(lx + 18, y + 4, warn, "[RESTART]");
      char v[96];
      value_text(it, v, sizeof(v));
      if (i == sel && s_capture) snprintf(v, sizeof(v), "%s", s_capture == IT_PAD ? "press a button..." : "press a key...");
      if (it->type == IT_INT) {
        int bw = 180, bx = px + pw - 30 - bw - 70;
        fill(bx, y + 9, bw, 6, rgba(70, 60, 60, 255));
        fill(bx, y + 9, bw * (*it->val - it->lo) / (it->hi - it->lo ? it->hi - it->lo : 1), 6, accent);
      }
      text(px + pw - 30 - text_w(v), y + 4, i == sel ? white : dim, v);
    }
    const char* help = s_items[s_page][sel].help;
    if (help) text(px + 30, py + ph - 34, dim, help);
    if (anyRestart)
      text(px + 30, py + ph - 60, warn, s_context == MENU_LAUNCHER ? "[RESTART] = applies when the next game starts"
                                                                   : "[RESTART] = applies after Restart game");
    else if (s_page == main_page() && s_restartPending)
      text(px + 30, py + ph - 60, warn, s_context == MENU_LAUNCHER ? "Some changed settings apply when a game starts"
                                                                   : "Some changed settings apply after Restart game");
  }
  if (toast) {
    int tw = text_w(s_toast) + 36;
    fill((CW - tw) / 2, CH - 90, tw, 32, rgba(0, 0, 0, 200));
    text((CW - tw) / 2 + 18, CH - 82, rgba(250, 235, 200, 255), s_toast);
  }
  if (s_status[0] && !s_open) text(12, 12, rgba(200, 255, 200, 255), s_status);
  *w = CW;
  *h = CH;
  return s_canvas;
}

// ------------------------------------------------------------------ 3D viewer text
#define HUD_MAXW 2400   // the viewer's canvas: window-shaped, MENU_H high
static uint32_t s_hudCanvas[HUD_MAXW * CH];
static int s_hw;
static void hfill(int x, int y, int w, int h, uint32_t c) {
  for (int j = y < 0 ? 0 : y; j < y + h && j < CH; j++)
    for (int i = x < 0 ? 0 : x; i < x + w && i < s_hw; i++) s_hudCanvas[j * s_hw + i] = c;
}
static int htext(int x, int y, int hs, uint32_t c, const char* t) { return uifont_draw(s_hudCanvas, s_hw, CH, x, y, hs, c, t); }
static void hframe(int x, int y, int w, int h, uint32_t bg, uint32_t edge) {
  hfill(x, y, w, h, bg);
  hfill(x, y, w, 3, edge);
  hfill(x, y + h - 3, w, 3, edge);
  hfill(x, y, 3, h, edge);
  hfill(x + w - 3, y, 3, h, edge);
}

const uint32_t* menu_render_viewer_hud(int winW, int winH, const ViewerHud* v, int* w, int* h, int btn[4]) {
  int cw = winH > 0 ? (int)((double)CH * winW / winH + 0.5) : CW;
  if (cw < 1000) cw = 1000;            // narrower windows: the canvas is fitted with bars
  if (cw > HUD_MAXW) cw = HUD_MAXW;
  s_hw = cw;
  memset(s_hudCanvas, 0, (size_t)cw * CH * 4);
  const uint32_t accent = rgba(255, 190, 70, 255), white = rgba(235, 232, 230, 255), dim = rgba(200, 185, 170, 255);
  const uint32_t panel = rgba(10, 8, 12, 215), hi = rgba(120, 96, 30, 235);
  int tw = uifont_width(v->title, 4);
  htext((cw - tw) / 2, 22, 4, accent, v->title);
  if (v->sub && v->sub[0]) htext((cw - uifont_width(v->sub, 2)) / 2, 22 + 2 * UIFONT_H + 14, 2, white, v->sub);
  if (v->loading) {
    const char* l = "Loading...";
    htext((cw - uifont_width(l, 3)) / 2, CH / 2 - 12, 3, white, l);
  }
  // the Controls button at the bottom
  const char* bl = "Controls";
  int bw = uifont_width(bl, 2) + 44, bh = 40, bx = (cw - bw) / 2, by = CH - 58;
  hframe(bx, by, bw, bh, v->hover ? hi : panel, v->hover ? accent : rgba(110, 90, 50, 255));
  htext(bx + 22, by + (bh - UIFONT_H) / 2 + 1, 2, v->hover ? white : dim, bl);
  btn[0] = bx; btn[1] = by; btn[2] = bw; btn[3] = bh;
  if (v->hint && !v->loading) htext((cw - uifont_width(v->hint, 2)) / 2, by - 34, 2, white, v->hint);
  // the table of controls, above the button
  if (v->ctlOpen && v->nrows > 0) {
    int colw[4] = {0}, gap = 34, lh = 30;
    for (int r = 0; r < v->nrows; r++)
      for (int c = 0; c < 4; c++)
        if (v->rows[r][c] && uifont_width(v->rows[r][c], 2) > colw[c]) colw[c] = uifont_width(v->rows[r][c], 2);
    int tbw = colw[0] + colw[1] + colw[2] + colw[3] + 3 * gap + 48;
    int tbh = v->nrows * lh + 26;
    int tx = (cw - tbw) / 2, ty = by - 18 - tbh;
    hframe(tx, ty, tbw, tbh, panel, accent);
    for (int r = 0; r < v->nrows; r++) {
      int x = tx + 24, y = ty + 16 + r * lh;
      if (r == 1) hfill(tx + 16, y - 6, tbw - 32, 2, rgba(255, 190, 70, 120));
      for (int c = 0; c < 4; c++) {
        const char* t = v->rows[r][c];
        if (t && t[0]) htext(x, y, 2, r == 0 || c == 0 ? accent : white, t);
        x += colw[c] + gap;
      }
    }
  }
  *w = cw;
  *h = CH;
  return s_hudCanvas;
}
