// The fixed part of a game's DLL (see game_host.h). Compiled by --prepare together with the game's
// recompiled code; GAME_TABLE / GAME_COUNT_ / GAME_SHA1 name that game's symbols.
#include "cpu_rt.h"

GameHost g_host;
extern const RecompEntry GAME_TABLE[];
extern const int GAME_COUNT_;
extern const char GAME_SHA1[];

__declspec(dllexport) const RecompEntry* strike_game(const GameHost* host, uint32_t abi, int* count, const char** romSha1) {
  if (abi != GAME_HOST_ABI) return 0;
  g_host = *host;
  *count = GAME_COUNT_;
  *romSha1 = GAME_SHA1;
  return GAME_TABLE;
}
