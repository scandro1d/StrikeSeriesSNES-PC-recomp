#pragma once
// 3D viewers for each game's box, cartridge and manual (Settings > Extras, and the game selection
// screen's Extras button)
#include <stdbool.h>
#include <SDL.h>

enum { VIEW_BOX, VIEW_CART, VIEW_MANUAL, VIEW_KINDS };

void viewer_init(SDL_Window* win, const char* baseDir);  // baseDir ends with a path separator
bool viewer_available(int game, int kind);
void viewer_open(int game, int kind);
void viewer_close(void);
bool viewer_active(void);
bool viewer_take_closed(void);                       // true once after the viewer was closed
bool viewer_event(const SDL_Event* e);               // true when the viewer used the event
void viewer_update(double dt, SDL_GameController* pad);
// draws the scene and its text into the bound framebuffer (drawable size winW x winH)
void viewer_render(int winW, int winH);
// test mode: "box|cart|manual[:ARG][@yaw,pitch,zoom][#]" (ARG: manual leaves turned x 100;
// '#': controls table open). Opens the viewer for `game` and loads everything at once.
bool viewer_debug_open(int game, const char* spec);
// test mode: renders one frame offscreen and saves it as a BMP (ms: time taken, with loading)
bool viewer_render_to_bmp(int w, int h, const char* path, double* ms);
