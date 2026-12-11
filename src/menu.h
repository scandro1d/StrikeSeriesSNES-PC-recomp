#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <SDL.h>

// actions the menu asks the frontend to carry out
enum { MA_NONE, MA_SAVE, MA_LOAD, MA_RESET, MA_QUIT, MA_CLOSED, MA_LAUNCHER, MA_RESTART_APP };
// Extras: open the 3D viewer, action MA_VIEW_BASE + game * 3 + VIEW_BOX / VIEW_CART / VIEW_MANUAL
#define MA_VIEW_BASE 20
// where the menu was opened from: in a game, or on the game selection screen
enum { MENU_GAME, MENU_LAUNCHER };

#define MENU_W 1440  // overlay canvas size (the game selection screen's)
#define MENU_H 810

bool menu_is_open(void);
void menu_open(int context);
void menu_close(void);
void menu_set_game_title(const char* title);  // heading of the in-game menu
void menu_set_game(int game);                 // the game being played (its Extras page)
void menu_reopen(void);                       // back from a 3D viewer: the page it was opened from
void menu_open_launcher_extras(void);         // the game selection screen's Extras button
void menu_handle_event(const SDL_Event* e);
// mouse in canvas coordinates: move, left click, right click (back), wheel
enum { MOUSE_MOVE, MOUSE_LEFT, MOUSE_RIGHT, MOUSE_WHEEL_UP, MOUSE_WHEEL_DOWN };
void menu_mouse(int x, int y, int what);
int menu_take_action(void);
void menu_toast(const char* fmt, ...);
void menu_set_status(const char* text);   // small status line (fps / coverage), NULL to hide
// returns the RGBA overlay canvas (MENU_W x MENU_H), or NULL when there is nothing to draw
const uint32_t* menu_render(int* w, int* h);
// true for the keys that open / close the menu: F2 and Esc
bool menu_is_menu_key(SDL_Scancode sc);
// a setting marked [RESTART] changed since the game was last (re)started
bool menu_restart_pending(void);
void menu_restart_done(void);

// the 3D viewer's text: title, a hint, the Controls button and its table, in the menu font.
// The canvas has the window's shape (MENU_H high); btn receives the button's canvas rect x, y, w, h.
typedef struct ViewerHud {
  const char* title;
  const char* sub;
  const char* hint;
  const char* rows[12][4];
  int nrows;
  bool loading, ctlOpen, hover;
} ViewerHud;
const uint32_t* menu_render_viewer_hud(int winW, int winH, const ViewerHud* v, int* w, int* h, int btn[4]);
