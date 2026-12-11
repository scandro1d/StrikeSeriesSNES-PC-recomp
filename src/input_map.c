// Keyboard + gamepad -> SNES controllers. The first connected gamepad drives player 1, the
// second player 2; keyboard bindings exist for both players.
#include "input_map.h"
#include "config.h"

#define MAX_PADS 4
static SDL_GameController* s_pads[MAX_PADS];

static void open_pad(int index) {
  if (!SDL_IsGameController(index)) return;
  SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(index);
  for (int i = 0; i < MAX_PADS; i++)
    if (s_pads[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(s_pads[i])) == id) return;
  for (int i = 0; i < MAX_PADS; i++) {
    if (!s_pads[i]) {
      s_pads[i] = SDL_GameControllerOpen(index);
      return;
    }
  }
}

void pad_init(void) {
  for (int i = 0; i < SDL_NumJoysticks(); i++) open_pad(i);
}

int pad_count(void) {
  int n = 0;
  for (int i = 0; i < MAX_PADS; i++) n += s_pads[i] != NULL;
  return n;
}

void pad_handle_event(const SDL_Event* e) {
  if (e->type == SDL_CONTROLLERDEVICEADDED) {
    open_pad(e->cdevice.which);
  } else if (e->type == SDL_CONTROLLERDEVICEREMOVED) {
    for (int i = 0; i < MAX_PADS; i++) {
      if (s_pads[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(s_pads[i])) == e->cdevice.which) {
        SDL_GameControllerClose(s_pads[i]);
        s_pads[i] = NULL;
      }
    }
  }
}

// n-th connected pad
SDL_GameController* pad_first(void) {
  for (int i = 0; i < MAX_PADS; i++) if (s_pads[i]) return s_pads[i];
  return NULL;
}

static SDL_GameController* pad_for_player(int player) {
  int k = 0;
  for (int i = 0; i < MAX_PADS; i++) {
    if (!s_pads[i]) continue;
    if (k++ == player) return s_pads[i];
  }
  return NULL;
}

uint16_t pad_snes_buttons(int player, uint32_t frame) {
  uint32_t st = 0;
  const Uint8* ks = SDL_GetKeyboardState(NULL);
  for (int b = 0; b < SNB_BUTTONS; b++) {
    int k1 = g_set.key[player][b], k2 = g_set.key2[player][b];
    if ((k1 >= 0 && ks[k1]) || (k2 >= 0 && ks[k2])) st |= 1u << b;
  }
  SDL_GameController* p = pad_for_player(player);
  if (p) {
    for (int b = 0; b < SNB_BUTTONS; b++)
      if (g_set.pad[player][b] >= 0 && SDL_GameControllerGetButton(p, (SDL_GameControllerButton)g_set.pad[player][b]))
        st |= 1u << b;
    int dz = g_set.stickDeadzone * 32767 / 100;
    int ax = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTX);
    int ay = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTY);
    if (ax < -dz) st |= 1u << SNB_LEFT;
    if (ax > dz) st |= 1u << SNB_RIGHT;
    if (ay < -dz) st |= 1u << SNB_UP;
    if (ay > dz) st |= 1u << SNB_DOWN;
  }
  // turbo: held = pressed on alternate half-periods
  int period = 60 / (g_set.turboRate > 0 ? g_set.turboRate : 15);
  if (period < 2) period = 2;
  bool on = (frame % period) < (uint32_t)(period / 2);
  if ((st & (1u << SNB_TURBO_B)) && on) st |= 1u << SNB_B;
  if ((st & (1u << SNB_TURBO_Y)) && on) st |= 1u << SNB_Y;
  if ((st & (1u << SNB_TURBO_A)) && on) st |= 1u << SNB_A;
  // a real pad can't press opposite directions; the game misbehaves if it happens
  if ((st & (1u << SNB_LEFT)) && (st & (1u << SNB_RIGHT))) st &= ~((1u << SNB_LEFT) | (1u << SNB_RIGHT));
  if ((st & (1u << SNB_UP)) && (st & (1u << SNB_DOWN))) st &= ~((1u << SNB_UP) | (1u << SNB_DOWN));
  // the pad word as the SNES reads it: B is bit 15 ... R is bit 4
  uint16_t w = 0;
  for (int b = 0; b < 12; b++) if (st & (1u << b)) w |= (uint16_t)(1u << (15 - b));
  return w;
}

bool pad_menu_combo(void) {
  for (int i = 0; i < MAX_PADS; i++) {
    SDL_GameController* p = s_pads[i];
    if (!p) continue;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_LEFTSTICK) &&
        SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_RIGHTSTICK)) return true;
  }
  return false;
}

// fast forward / rewind / save / load on the shoulders or triggers of any connected gamepad
static bool side_held(int mode, bool right) {
  for (int i = 0; i < MAX_PADS; i++) {
    SDL_GameController* p = s_pads[i];
    if (!p) continue;
    if (mode == PADB_TRIGGERS) {
      int v = SDL_GameControllerGetAxis(p, right ? SDL_CONTROLLER_AXIS_TRIGGERRIGHT : SDL_CONTROLLER_AXIS_TRIGGERLEFT);
      if (v > 16000) return true;
    } else if (mode == PADB_SHOULDERS) {
      if (SDL_GameControllerGetButton(p, right ? SDL_CONTROLLER_BUTTON_RIGHTSHOULDER : SDL_CONTROLLER_BUTTON_LEFTSHOULDER))
        return true;
    }
  }
  return false;
}

unsigned pad_hotkeys(void) {
  unsigned r = 0;
  if (side_held(g_set.padFastRewind, true)) r |= PADHK_FAST;
  if (side_held(g_set.padFastRewind, false)) r |= PADHK_REWIND;
  if (side_held(g_set.padStates, true)) r |= PADHK_SAVE;
  if (side_held(g_set.padStates, false)) r |= PADHK_LOAD;
  return r;
}
