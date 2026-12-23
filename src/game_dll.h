// Running from a launcher: a data folder for everything the program writes, ROMs named on the command
// line, and recompiled code loaded from DLLs that --prepare makes (prepare.c). None of it is active
// unless --data=DIR is given or RECOMPLAUNCHER_DATA is set.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "games.h"

typedef struct GameCode {
  const RecompEntry* table;  // count 0: no recompiled code, the interpreter runs the game
  int count;
  const char* sha1;          // of the ROM it belongs to
} GameCode;

extern char g_dataDir[1024];              // UTF-8, with a trailing backslash; "" = next to the exe as always
extern char g_installDir[1024];           // the exe's folder, the same way
extern bool g_romGiven[GAME_COUNT];       // --rom-ds= / --rom-js= / --rom-us= was given

void launch_data_dir(int argc, char** argv, const char* baseDir);  // before the settings are loaded
void launch_rom_args(int argc, char** argv);                       // after
bool game_code(int game, GameCode* out);  // false: this game was built without its ROM

// the DLL's path / stamp, and whether it was made from the files this release ships
void game_dll_path(int game, const char* ext, char* out, size_t n);
void game_dll_stamp(int game, char out[41]);
bool game_dll_current(int game);
extern const char* const g_romSha1[GAME_COUNT];

int prepare_main(void);  // --prepare

// main.c
uint8_t* read_file(const char* path, int* size);
void sha1_hex(const uint8_t* data, size_t len, char out[41]);
bool rom_matches(const uint8_t* d, int n, const char* sha1);
