// The three games of the collection: names, files, and the recompiled code of each.
#pragma once
#include "cpu_rt.h"

#define GAME_COUNT 3

typedef struct GameInfo {
  const char* id;            // file prefix: ds.state, entries_found_ds.txt, ...
  const char* title;         // window title / in-game menu heading
  const char* line1;         // launcher: title under the art
  const char* line2;         // launcher: second line (subtitle and release year)
  const char* romFile;       // the ROM's usual file name (looked for next to the exe)
  const char* artFile;       // box art next to the exe
  const char* altArtFile;    // alternative box art (launcher "covers" button)
  const char* sha1;          // SHA-1 of the ROM this build was made from ("" = not built)
  const RecompEntry* table;  // recompiled blocks
  const int* count;
} GameInfo;

extern const GameInfo g_games[GAME_COUNT];
