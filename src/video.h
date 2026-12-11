#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <SDL.h>

typedef struct VideoRect { int x, y, w, h; } VideoRect;

bool video_init(SDL_Window* win);
void video_shutdown(void);
// new game frame: rows of `stride` pixels, using columns [x0, x0 + w) and rows [0, h)
void video_upload_frame(const uint32_t* fb, int stride, int x0, int w, int h);
// replaces the current frame's pixels (smooth scrolling's in-between refreshes)
void video_replace_frame(const uint32_t* fb, int stride, int x0, int w, int h);
// draws the current frame (or black when `black`), then the optional RGBA overlay canvas
void video_draw(int winW, int winH, bool black, const uint32_t* overlay, int ow, int oh);
// blends an RGBA canvas over the bound framebuffer, fitted into the window keeping its shape
void video_draw_overlay(int winW, int winH, const uint32_t* overlay, int ow, int oh);
VideoRect video_game_rect(int winW, int winH, int srcW, int srcH);
int video_ext_for_mode(int wsMode, int aspectMode);
bool video_render_offscreen(int w, int h, uint32_t* out);
void video_set_blend_override(float b);  // < 0: use the frame blending setting
extern bool g_videoHeadless;  // no message boxes (test runs)
