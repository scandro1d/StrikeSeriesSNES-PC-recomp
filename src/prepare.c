// --prepare: sets games up on the player's PC without a window, for a launcher.
//   StrikeCollection.exe --prepare --data=DIR --rom-ds=ROM --rom-js=ROM --rom-us=ROM   (any of the three)
// Runs tools/recomp.py on each ROM and compiles the result into DIR\build\ID.dll, with the portable
// Python and TinyCC of the release zip (tools\python, tools\tcc). Prints "progress <0-1> <text>".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "config.h"
#include "game_dll.h"

static const char* const kInput[GAME_COUNT] = {"desert", "jungle", "urban"};  // recomplauncher.json's input ids

static const wchar_t* wide(const char* s) {  // the last few results stay valid
  static wchar_t buf[4][2048];
  static int k;
  wchar_t* w = buf[k = (k + 1) & 3];
  if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 2048)) w[0] = 0;
  return w;
}

static void say(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  putchar('\n');
  fflush(stdout);
}

static void remove_tree(const char* dir) {
  char p[2048];
  WIN32_FIND_DATAW fd;
  snprintf(p, sizeof(p), "%s\\*", dir);
  HANDLE h = FindFirstFileW(wide(p), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    char nm[800];
    if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
    WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, nm, sizeof(nm), NULL, NULL);
    snprintf(p, sizeof(p), "%s\\%s", dir, nm);
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(p);
    else DeleteFileW(wide(p));
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  RemoveDirectoryW(wide(dir));
}

// the files (not the folders) of an install folder into one below the work folder
static void copy_files(const char* rel, const char* pattern, const char* to) {
  char p[2048], q[2048], nm[800];
  WIN32_FIND_DATAW fd;
  CreateDirectoryW(wide(to), NULL);
  snprintf(p, sizeof(p), "%s%s\\%s", g_installDir, rel, pattern);
  HANDLE h = FindFirstFileW(wide(p), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, nm, sizeof(nm), NULL, NULL);
    snprintf(p, sizeof(p), "%s%s\\%s", g_installDir, rel, nm);
    snprintf(q, sizeof(q), "%s\\%s", to, nm);
    CopyFileW(wide(p), wide(q), FALSE);
  } while (FindNextFileW(h, &fd));
  FindClose(h);
}

// runs a program without a window, its output goes to ours; its exit code, or -1
static int run(const char* cmd, const char* cwd) {
  static wchar_t w[8192];
  if (!MultiByteToWideChar(CP_UTF8, 0, cmd, -1, w, 8192)) return -1;
  STARTUPINFOW si = {sizeof(si)};
  PROCESS_INFORMATION pi;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
  si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  SetHandleInformation(si.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  SetHandleInformation(si.hStdError, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  if (!CreateProcessW(NULL, w, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, wide(cwd), &si, &pi)) return -1;
  DWORD code = 1;
  WaitForSingleObject(pi.hProcess, INFINITE);
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  return (int)code;
}

static bool write_text(const char* path, const char* text) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  bool ok = fputs(text, f) >= 0;
  return fclose(f) == 0 && ok;
}

static bool is_rom(int game, const char* path, bool* readable) {
  int n = 0;
  uint8_t* d = path[0] ? read_file(path, &n) : NULL;
  *readable = d != NULL;
  bool ok = d && rom_matches(d, n, g_romSha1[game]);
  free(d);
  return ok;
}

static bool build_game(int game, const char* work, double from, double span) {
  const char* id = g_games[game].id;
  const char* name = g_games[game].line1;
  static char cmd[8192];
  char p[2048], q[2048], stamp[41];
  say("progress %.2f Recompiling %s", from, name);
  snprintf(cmd, sizeof(cmd), "\"%stools\\python\\python.exe\" -I -B -X utf8 \"%stools\\recomp.py\" \"%s\" gen --prefix %s"
           " --entries \"%sconfig\\entries_%s.txt\" --entries \"%sentries_found_%s.txt\"",
           g_installDir, g_installDir, g_set.romPath[game], id, g_installDir, id, g_dataDir, id);
  if (run(cmd, work)) { say("Could not recompile %s.", name); return false; }

  // everything the compiler reads is below the work folder: it can't open every path Windows allows
  say("progress %.2f Compiling %s", from + span * 0.6, name);
  snprintf(p, sizeof(p), "%s\\tcc", work);
  copy_files("tools\\tcc", "*.exe", p);
  copy_files("tools\\tcc", "*.dll", p);
  snprintf(p, sizeof(p), "%s\\tcc\\lib", work);
  copy_files("tools\\tcc\\lib", "*", p);
  snprintf(p, sizeof(p), "%s\\tcc\\include", work);
  copy_files("tools\\tcc\\include", "*", p);
  snprintf(p, sizeof(p), "%s\\src", work);
  copy_files("src", "*.h", p);
  copy_files("src", "game_glue.c", p);
  size_t n = (size_t)snprintf(cmd, sizeof(cmd), "\"%s\\tcc\\tcc.exe\" -Btcc -shared -DSTRIKE_GAME_DLL -DGAME_TABLE=%s_recomp_table"
                              " -DGAME_COUNT_=%s_recomp_count -DGAME_SHA1=%s_recomp_rom_sha1 -Isrc -o %s.dll src\\game_glue.c gen\\%s_table.c",
                              work, id, id, id, id, id);
  for (int i = 0; i < 1000 && n < sizeof(cmd) - 40; i++) {
    snprintf(p, sizeof(p), "%s\\gen\\%s_gen_%03d.c", work, id, i);
    if (GetFileAttributesW(wide(p)) == INVALID_FILE_ATTRIBUTES) break;
    n += (size_t)snprintf(cmd + n, sizeof(cmd) - n, " gen\\%s_gen_%03d.c", id, i);
  }
  if (run(cmd, work)) {
    say("Could not compile %s. If your antivirus stopped tcc.exe, allow it and set the game up again.", name);
    return false;
  }

  // the stamp is only there while the DLL next to it is finished
  game_dll_path(game, "stamp", p, sizeof(p));
  DeleteFileW(wide(p));
  snprintf(q, sizeof(q), "%s\\%s.dll", work, id);
  game_dll_path(game, "dll", p, sizeof(p));
  if (!MoveFileExW(wide(q), wide(p), MOVEFILE_REPLACE_EXISTING)) {
    say("Could not write %s. Close the game and set it up again.", p);
    return false;
  }
  game_dll_stamp(game, stamp);
  game_dll_path(game, "stamp", p, sizeof(p));
  return write_text(p, stamp);
}

int prepare_main(void) {
  bool todo[GAME_COUNT] = {false}, readable;
  int count = 0, done = 0, current = 0;
  char build[1100], work[1200], ready[1200], p[1200];
  if (!g_dataDir[0]) { say("--prepare needs --data=DIR."); return 2; }
  snprintf(build, sizeof(build), "%sbuild", g_dataDir);
  snprintf(work, sizeof(work), "%s\\work", build);
  snprintf(ready, sizeof(ready), "%s\\ready.txt", build);
  CreateDirectoryW(wide(build), NULL);

  // Windows lets go of the lock however this ends, so a cancelled setup never blocks the next one
  snprintf(p, sizeof(p), "%s\\setup.lock", build);
  HANDLE lock = CreateFileW(wide(p), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
  if (lock == INVALID_HANDLE_VALUE) { say("Another setup of this game is still running, or its folder can't be written to."); return 1; }
  remove_tree(work);  // what a cancelled setup left

  for (int g = 0; g < GAME_COUNT; g++) {
    bool ok = game_dll_current(g);
    current += ok;
    if (g_romGiven[g]) {
      bool match = is_rom(g, g_set.romPath[g], &readable);
      if (!match && (readable || !ok)) {
        say(readable ? "wrong-input %s This isn't the USA release of %s. Choose an unzipped .sfc or .smc ROM of that release."
                     : "wrong-input %s The %s ROM can't be read. Choose it again.", kInput[g], g_games[g].line1);
        return 1;
      }
      todo[g] = !ok;
    } else if (!ok) {  // set up before, by an older release: its ROM is remembered in the settings
      game_dll_path(g, "dll", p, sizeof(p));
      todo[g] = GetFileAttributesW(wide(p)) != INVALID_FILE_ATTRIBUTES && is_rom(g, g_set.romPath[g], &readable);
    }
    count += todo[g];
  }
  if (!count) {
    if (!current) { say("Choose at least one ROM: Desert Strike, Jungle Strike or Urban Strike (USA)."); return 1; }
    if (!write_text(ready, "ready\n")) { say("Could not write %s.", ready); return 1; }
    say("progress 1 Already built");
    return 0;
  }

  DeleteFileW(wide(ready));
  CreateDirectoryW(wide(work), NULL);
  bool ok = true;
  for (int g = 0; g < GAME_COUNT && ok; g++)
    if (todo[g]) ok = build_game(g, work, 0.9 * done++ / count, 0.9 / count);
  if (ok && (todo[0] || todo[2])) {  // the menu font (Desert Strike) and click (Urban Strike); plain without
    wchar_t exe[1024];
    char self[2048], cmd[8192];
    say("progress 0.92 Taking the menu font and click from the ROMs");
    GetModuleFileNameW(NULL, exe, 1024);
    WideCharToMultiByte(CP_UTF8, 0, exe, -1, self, sizeof(self), NULL, NULL);
    snprintf(cmd, sizeof(cmd), "\"%stools\\python\\python.exe\" -I -B \"%stools\\make_ui.py\" \"%s\" \"%s\" \"%s\" \"%sstrike_ui.bin\"",
             g_installDir, g_installDir, self, todo[0] ? g_set.romPath[0] : "-", todo[2] ? g_set.romPath[2] : "-", g_dataDir);
    if (run(cmd, work)) say("The menu font could not be made: the menus use the plain one.");
  }
  remove_tree(work);
  if (!ok) return 1;
  if (!write_text(ready, "ready\n")) { say("Could not write %s.", ready); return 1; }
  say("progress 1 Ready to play");
  return 0;
}
