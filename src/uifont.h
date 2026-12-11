// Text for the game selection screen and the settings menu, in Desert Strike's menu font.
// Characters the font lacks (punctuation) come from the 5x7 font at twice the size.
// The font (and the launcher's click) are taken from the player's ROMs when the collection is
// built (tools\make_ui.py writes strike_ui.bin next to the exe); without that file, all text uses
// the 5x7 font and there is no click.
#pragma once
#include <stdint.h>
#include <stdbool.h>

// reads strike_ui.bin; false when it is missing or not valid
bool uifont_load(const char* path);
// the click sound from strike_ui.bin (mono): NULL when there is none
const int16_t* uifont_click(int* samples, int* rate);

#define UIFONT_H 16  // line height at actual size (the letters cover lines 1-14)

// width of s at hs / 2 canvas pixels per font pixel (hs = 2: actual size, 3: 1.5x...)
int uifont_width(const char* s, int hs);
// draws s with its top left at (x, y) into an RGBA canvas (R in the low byte), with a drop shadow;
// returns the x after it
int uifont_draw(uint32_t* canvas, int cw, int ch, int x, int y, int hs, uint32_t rgba, const char* s);
