#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <SDL.h>

void pad_init(void);
void pad_handle_event(const SDL_Event* e);
// SNES controller word for player 0/1 (bit 15 = B ... bit 4 = R); frame drives turbo
uint16_t pad_snes_buttons(int player, uint32_t frame);
bool pad_menu_combo(void);  // L3 + R3 held on any pad
int pad_count(void);
// gamepad hotkeys held right now (shoulders / triggers, as chosen in the menu)
enum { PADHK_FAST = 1, PADHK_REWIND = 2, PADHK_SAVE = 4, PADHK_LOAD = 8 };
unsigned pad_hotkeys(void);
SDL_GameController* pad_first(void);  // the first connected gamepad, or NULL
