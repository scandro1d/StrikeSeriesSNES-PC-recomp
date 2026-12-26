#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <locale.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "config.h"
#include "game_dll.h"
#include "game_host.h"

char g_dataDir[1024], g_installDir[1024];
bool g_romGiven[GAME_COUNT];

// the (USA) ROMs without a copier header, as in tools/builder/Builder.cs
const char* const g_romSha1[GAME_COUNT] = {
  "b9f0e2cfac1ee39140cd495c8e9de99bc6d9d3e1", "8a37f3c440623306d7b60a484a9f83bd0daace26",
  "6ba4a5b8ba4552b6d1a6b8db20182092e5c8f884"};

void launch_data_dir(int argc, char** argv, const char* baseDir) {
  snprintf(g_installDir, sizeof(g_installDir), "%s", baseDir);
  wchar_t w[1024];
  char dir[1000] = "";
  DWORD n = GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", w, 1024);
  if (n && n < 1024) WideCharToMultiByte(CP_UTF8, 0, w, -1, dir, sizeof(dir), NULL, NULL);
  for (int i = 1; i < argc; i++) if (!strncmp(argv[i], "--data=", 7)) snprintf(dir, sizeof(dir), "%s", argv[i] + 7);
  if (!dir[0] || !MultiByteToWideChar(CP_UTF8, 0, dir, -1, w, 1024)) return;
  wchar_t full[1024];
  n = GetFullPathNameW(w, 1024, full, NULL);
  if (!n || n >= 1000) return;
  CreateDirectoryW(full, NULL);
  if (!SetCurrentDirectoryW(full)) return;  // files written without a path (shader_errors.txt) go there too
  setlocale(LC_CTYPE, ".UTF8");             // fopen takes the UTF-8 paths SDL and the launcher give
  SetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", full);  // for the test runs of tools/make_ui.py
  if (full[n - 1] != L'\\') wcscat(full, L"\\");
  WideCharToMultiByte(CP_UTF8, 0, full, -1, g_dataDir, sizeof(g_dataDir), NULL, NULL);
  CreateDirectoryW(L"logs", NULL);
  CreateDirectoryW(L"screenshots", NULL);
}

void launch_rom_args(int argc, char** argv) {
  for (int i = 1; i < argc; i++)
    for (int g = 0; g < GAME_COUNT; g++) {
      char nm[16];
      int n = snprintf(nm, sizeof(nm), "--rom-%s=", g_games[g].id);
      if (strncmp(argv[i], nm, n) || !argv[i][n]) continue;
      snprintf(g_set.romPath[g], sizeof(g_set.romPath[g]), "%s", argv[i] + n);
      g_romGiven[g] = true;
    }
}

void game_dll_path(int game, const char* ext, char* out, size_t n) {
  snprintf(out, n, "%sbuild\\%s.%s", g_dataDir, g_games[game].id, ext);
}

// what the DLL is made from: when a release changes none of these files, the DLL stays good
void game_dll_stamp(int game, char out[41]) {
  char entries[40], all[8 * 40 + 1] = "";
  snprintf(entries, sizeof(entries), "config\\entries_%s.txt", g_games[game].id);
  const char* const files[] = {"tools\\recomp.py", "tools\\ops65816.py", "tools\\make_ui.py", "src\\cpu_rt.h",
                               "src\\game_host.h", "src\\game_glue.c", "tools\\tcc\\libtcc.dll", entries};
  for (int i = 0; i < 8; i++) {
    char p[1200];
    int n = 0;
    snprintf(p, sizeof(p), "%s%s", g_installDir, files[i]);
    uint8_t* d = read_file(p, &n);
    if (d) sha1_hex(d, n, all + strlen(all));
    free(d);
  }
  sha1_hex((const uint8_t*)all, strlen(all), out);
}

bool game_dll_current(int game) {
  char p[1200], want[41];
  int n = 0;
  game_dll_path(game, "dll", p, sizeof(p));
  FILE* f = fopen(p, "rb");
  if (!f) return false;
  fclose(f);
  game_dll_path(game, "stamp", p, sizeof(p));
  uint8_t* d = read_file(p, &n);
  if (!d) return false;
  game_dll_stamp(game, want);
  bool ok = n == 40 && !memcmp(d, want, 40);
  free(d);
  return ok;
}

static bool load_dll(int game, GameCode* out) {
  static HMODULE s_mod[GAME_COUNT];
  char p[1200];
  wchar_t w[1200];
  if (!s_mod[game]) {
    if (!game_dll_current(game)) return false;
    game_dll_path(game, "dll", p, sizeof(p));
    if (!MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1200)) return false;
    s_mod[game] = LoadLibraryW(w);
    if (!s_mod[game]) return false;
  }
  GameDllEntry entry = (GameDllEntry)(void*)GetProcAddress(s_mod[game], "strike_game");
  const GameHost host = {&g_cpu, g_rdPage, g_wrPage, &g_cyc, &g_evt, &g_speed, &g_wai, &g_stp, &g_curGame,
                         bus_read, bus_write, cpu_swint, ws_ds_sprite_x, ws_js_strip_built, ws_us_start,
                         us_nmi_begin, us_nmi_end, ws_us_window, ws_us_step};
  out->table = entry ? entry(&host, GAME_HOST_ABI, &out->count, &out->sha1) : NULL;
  return out->table && out->count > 0 && !strcmp(out->sha1, g_romSha1[game]);
}

bool game_code(int game, GameCode* out) {
  static const RecompEntry kNone[1] = {{0, 0}};
  const GameInfo* g = &g_games[game];
  if (g->sha1[0] && *g->count) {  // compiled into this program (builder.exe / build.bat)
    *out = (GameCode){g->table, *g->count, g->sha1};
    return true;
  }
  if (!g_dataDir[0]) return false;
  if (!load_dll(game, out)) *out = (GameCode){kNone, 0, g_romSha1[game]};
  return true;
}
