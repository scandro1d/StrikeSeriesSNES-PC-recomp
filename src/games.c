#include "games.h"

#define GAME_TABLE(p) \
  extern const RecompEntry p##_recomp_table[]; \
  extern const int p##_recomp_count; \
  extern const char p##_recomp_rom_sha1[];
GAME_TABLE(ds)
GAME_TABLE(js)
GAME_TABLE(us)

int g_curGame = -1;

const GameInfo g_games[GAME_COUNT] = {
  {"ds", "Desert Strike: Return to the Gulf", "Desert Strike", "Return to the Gulf (1992)",
   "Desert Strike - Return to the Gulf (USA).sfc", "desertstrike1.png", "altcovers/desertstrike2.png",
   ds_recomp_rom_sha1, ds_recomp_table, &ds_recomp_count},
  {"js", "Jungle Strike", "Jungle Strike", "(1995)",
   "Jungle Strike (USA).sfc", "junglestrike1.png", "altcovers/junglestrike2.png",
   js_recomp_rom_sha1, js_recomp_table, &js_recomp_count},
  {"us", "Urban Strike", "Urban Strike", "(1995)",
   "Urban Strike (USA).sfc", "urbanstrike1.png", "altcovers/urbanstrike2.png",
   us_recomp_rom_sha1, us_recomp_table, &us_recomp_count},
};
