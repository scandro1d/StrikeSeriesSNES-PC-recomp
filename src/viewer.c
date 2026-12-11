// 3D viewers for each game's box, cartridge and manual, opened from Settings > Extras (the game
// being played) or the game selection screen's Extras button (any of the three).
// The pictures and the cartridge model are staged in extras\ by tools\prepare_extras.py and
// decoded here with WIC (Windows Imaging Component). Drawing is plain OpenGL 3.3: depth-tested,
// 4x multisampled, lit by a key / fill / rim light; the cartridge uses its normal and occlusion /
// roughness maps. The text on top (title, Controls button and table) is drawn by menu.c in the
// game's font.
//
// Mouse: left-drag rotates, right-drag pans, the wheel zooms, a click turns a manual page.
// Controller: right stick rotates, left stick pans, triggers zoom, LB / RB turn pages, Y resets.
// Keyboard: arrows rotate (Left / Right turn pages in the manual), +/- zoom, R resets.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL.h>
#include <SDL_opengl.h>
#include "viewer.h"
#include "video.h"
#include "menu.h"
#include "games.h"

#define GLFUNCS \
  X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource) \
  X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
  X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
  X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
  X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLDELETESHADERPROC, glDeleteShader) \
  X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
  X(PFNGLUNIFORM1IPROC, glUniform1i) X(PFNGLUNIFORM1FPROC, glUniform1f) X(PFNGLUNIFORM3FPROC, glUniform3f) \
  X(PFNGLUNIFORM4FPROC, glUniform4f) X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv) \
  X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
  X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLBINDBUFFERPROC, glBindBuffer) X(PFNGLBUFFERDATAPROC, glBufferData) \
  X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) \
  X(PFNGLACTIVETEXTUREPROC, glActiveTexture) X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap) \
  X(PFNGLBINDSAMPLERPROC, glBindSampler) X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) \
  X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer) \
  X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers) X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer) \
  X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, glRenderbufferStorageMultisample) \
  X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer) X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) \
  X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers) X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays)

#define X(t, n) static t q_##n;
GLFUNCS
#undef X
#define glCreateShader q_glCreateShader
#define glShaderSource q_glShaderSource
#define glCompileShader q_glCompileShader
#define glGetShaderiv q_glGetShaderiv
#define glGetShaderInfoLog q_glGetShaderInfoLog
#define glCreateProgram q_glCreateProgram
#define glAttachShader q_glAttachShader
#define glLinkProgram q_glLinkProgram
#define glGetProgramiv q_glGetProgramiv
#define glDeleteShader q_glDeleteShader
#define glUseProgram q_glUseProgram
#define glGetUniformLocation q_glGetUniformLocation
#define glUniform1i q_glUniform1i
#define glUniform1f q_glUniform1f
#define glUniform3f q_glUniform3f
#define glUniform4f q_glUniform4f
#define glUniformMatrix4fv q_glUniformMatrix4fv
#define glGenVertexArrays q_glGenVertexArrays
#define glBindVertexArray q_glBindVertexArray
#define glGenBuffers q_glGenBuffers
#define glBindBuffer q_glBindBuffer
#define glBufferData q_glBufferData
#define glVertexAttribPointer q_glVertexAttribPointer
#define glEnableVertexAttribArray q_glEnableVertexAttribArray
#define glActiveTexture q_glActiveTexture
#define glGenerateMipmap q_glGenerateMipmap
#define glBindSampler q_glBindSampler
#define glGenFramebuffers q_glGenFramebuffers
#define glBindFramebuffer q_glBindFramebuffer
#define glFramebufferRenderbuffer q_glFramebufferRenderbuffer
#define glGenRenderbuffers q_glGenRenderbuffers
#define glBindRenderbuffer q_glBindRenderbuffer
#define glRenderbufferStorageMultisample q_glRenderbufferStorageMultisample
#define glBlitFramebuffer q_glBlitFramebuffer
#define glCheckFramebufferStatus q_glCheckFramebufferStatus
#define glDeleteBuffers q_glDeleteBuffers
#define glDeleteVertexArrays q_glDeleteVertexArrays

#ifndef GL_TEXTURE_MAX_ANISOTROPY
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#endif

static const double PI = 3.14159265358979323846;
static const double FOV = 35 * 3.14159265358979323846 / 180;

// ------------------------------------------------------------------ shaders
static const char* kVs =
  "#version 330 core\n"
  "layout(location = 0) in vec3 aPos; layout(location = 1) in vec3 aNrm;\n"
  "layout(location = 2) in vec2 aUv; layout(location = 3) in vec4 aTan;\n"
  "uniform mat4 uModelView, uProj;\n"
  "out vec3 vPos; out vec3 vNrm; out vec2 vUv; out vec4 vTan;\n"
  "void main() {\n"
  "  vec4 p = uModelView * vec4(aPos, 1.0);\n"
  "  mat3 m = mat3(uModelView);\n"
  "  vPos = p.xyz; vNrm = m * aNrm; vTan = vec4(m * aTan.xyz, aTan.w); vUv = aUv;\n"
  "  gl_Position = uProj * p;\n"
  "}\n";

// lighting in view space (the lights stay put while the object turns): warm key light from the
// upper left, cool fill from the right, a rim light from behind, sky / ground ambient
static const char* kFs =
  "#version 330 core\n"
  "in vec3 vPos; in vec3 vNrm; in vec2 vUv; in vec4 vTan; out vec4 oColor;\n"
  "uniform sampler2D uColor, uNormal, uOrm;\n"
  "uniform int uHasTex, uHasNormal, uHasOrm;\n"
  "uniform vec4 uTint; uniform float uRough, uSpec;\n"
  "vec3 light(vec3 n, vec3 v, vec3 l, vec3 c, float sh, float sp) {\n"
  "  float d = max(dot(n, l), 0.0);\n"
  "  vec3 h = normalize(l + v);\n"
  "  float s = pow(max(dot(n, h), 0.0), sh) * (sh + 8.0) / 25.0 * sp * step(0.0, dot(n, l));\n"
  "  return c * d + c * s;\n"
  "}\n"
  "void main() {\n"
  "  vec3 n = normalize(vNrm);\n"
  "  if (!gl_FrontFacing) n = -n;\n"
  "  vec4 base = uTint;\n"
  "  if (uHasTex == 1) base *= texture(uColor, vUv);\n"
  "  vec3 alb = pow(base.rgb, vec3(2.2));\n"
  "  float ao = 1.0, rough = uRough;\n"
  "  if (uHasOrm == 1) { vec3 o = texture(uOrm, vUv).rgb; ao = mix(1.0, o.r, 0.85); rough = clamp(o.g, 0.08, 1.0); }\n"
  "  if (uHasNormal == 1) {\n"
  "    vec3 t = vTan.xyz - n * dot(n, vTan.xyz);\n"
  "    if (dot(t, t) > 1e-8) {\n"
  "      t = normalize(t); vec3 b = cross(n, t) * vTan.w;\n"
  "      vec3 tn = texture(uNormal, vUv).xyz * 2.0 - 1.0;\n"
  "      n = normalize(tn.x * t + tn.y * b + tn.z * n);\n"
  "    }\n"
  "  }\n"
  "  vec3 v = normalize(-vPos);\n"
  "  float sh = 2.0 / max(rough * rough * rough * rough, 0.002) - 2.0;\n"
  "  sh = clamp(sh, 2.0, 400.0);\n"
  "  float sp = uSpec * (1.0 - rough * 0.7);\n"
  "  vec3 c = vec3(0.0);\n"
  "  c += light(n, v, normalize(vec3(-0.45, 0.65, 0.62)), vec3(1.00, 0.95, 0.86) * 2.2, sh, sp);\n"
  "  c += light(n, v, normalize(vec3(0.75, 0.10, 0.45)), vec3(0.55, 0.65, 0.85) * 0.9, sh, sp * 0.6);\n"
  "  c += light(n, v, normalize(vec3(0.20, 0.50, -0.85)), vec3(0.75, 0.85, 1.00) * 1.1, sh, sp);\n"
  "  vec3 amb = mix(vec3(0.10, 0.09, 0.08), vec3(0.22, 0.27, 0.36), n.y * 0.5 + 0.5);\n"
  "  vec3 col = alb * (c * 0.55 + amb) * ao;\n"
  "  col = col / (1.0 + col * 0.15);\n"
  "  oColor = vec4(pow(clamp(col, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);\n"
  "}\n";

// backdrop: the game selection screen's desert night, a warm glow behind the object
static const char* kBgVs =
  "#version 330 core\n"
  "out vec2 vUv;\n"
  "void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); vUv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.999, 1.0); }\n";
static const char* kBgFs =
  "#version 330 core\n"
  "in vec2 vUv; out vec4 oColor; uniform float uAspect;\n"
  "void main() {\n"
  "  float y = vUv.y;\n"
  "  vec3 top = vec3(0.05, 0.04, 0.035), mid = vec3(0.30, 0.19, 0.08), low = vec3(0.03, 0.025, 0.02);\n"
  "  vec3 c = y > 0.38 ? mix(mid, top, smoothstep(0.38, 1.0, y)) : mix(low, mid, smoothstep(0.0, 0.38, y));\n"
  "  vec2 d = (vUv - 0.5) * vec2(uAspect, 1.0);\n"
  "  c *= 1.0 - 0.35 * dot(d, d);\n"
  "  oColor = vec4(c, 1.0);\n"
  "}\n";

// ------------------------------------------------------------------ small math
typedef struct { double x, y, z; } V3;
static V3 v3(double x, double y, double z) { V3 r = {x, y, z}; return r; }
static V3 vadd(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 vsub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 vmul(V3 a, double s) { return v3(a.x * s, a.y * s, a.z * s); }
static double vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 vcross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static V3 vnorm(V3 a) { double l = sqrt(vdot(a, a)); return l > 0 ? vmul(a, 1 / l) : a; }
static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

typedef struct { double m[3][3]; } M3;
static M3 m3_id(void) { M3 r = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}; return r; }
static M3 m3_mul(M3 a, M3 b) {
  M3 r;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
  return r;
}
static M3 rot_x(double a) { M3 r = m3_id(); r.m[1][1] = cos(a); r.m[1][2] = -sin(a); r.m[2][1] = sin(a); r.m[2][2] = cos(a); return r; }
static M3 rot_y(double a) { M3 r = m3_id(); r.m[0][0] = cos(a); r.m[0][2] = sin(a); r.m[2][0] = -sin(a); r.m[2][2] = cos(a); return r; }
static void orthonormalize(M3* r) {   // keep it a rotation (drift from many small updates)
  V3 a = vnorm(v3(r->m[0][0], r->m[1][0], r->m[2][0])), b = v3(r->m[0][1], r->m[1][1], r->m[2][1]);
  b = vnorm(vsub(b, vmul(a, vdot(a, b))));
  V3 c = vcross(a, b);
  r->m[0][0] = a.x; r->m[1][0] = a.y; r->m[2][0] = a.z;
  r->m[0][1] = b.x; r->m[1][1] = b.y; r->m[2][1] = b.z;
  r->m[0][2] = c.x; r->m[1][2] = c.y; r->m[2][2] = c.z;
}

// ------------------------------------------------------------------ textures (WIC)
typedef struct { GLuint id; int w, h; } Tex;
static IWICImagingFactory* s_wic;
static float s_aniso = 1;
static int s_maxTex = 4096;

static bool wic_ready(void) {
  if (s_wic) return true;
  HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
  (void)hr;  // S_FALSE / RPC_E_CHANGED_MODE: COM is already up, which is fine for WIC
  return SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void**)&s_wic));
}

// decodes an image file into 32-bit BGRA (rows top first); free() the result
static uint8_t* decode(const char* path, int* w, int* h) {
  if (!wic_ready()) return NULL;
  wchar_t wp[1200];
  if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, 1200)) return NULL;
  IWICBitmapDecoder* dec = NULL;
  IWICBitmapFrameDecode* fr = NULL;
  IWICFormatConverter* cv = NULL;
  uint8_t* px = NULL;
  if (SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(s_wic, wp, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
      SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &fr)) && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(s_wic, &cv)) &&
      SUCCEEDED(IWICFormatConverter_Initialize(cv, (IWICBitmapSource*)fr, &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                               NULL, 0.0, WICBitmapPaletteTypeCustom))) {
    UINT uw = 0, uh = 0;
    IWICFormatConverter_GetSize(cv, &uw, &uh);
    px = malloc((size_t)uw * uh * 4);
    if (px && FAILED(IWICFormatConverter_CopyPixels(cv, NULL, uw * 4, uw * uh * 4, px))) { free(px); px = NULL; }
    *w = (int)uw;
    *h = (int)uh;
  }
  if (cv) IWICFormatConverter_Release(cv);
  if (fr) IWICBitmapFrameDecode_Release(fr);
  if (dec) IWICBitmapDecoder_Release(dec);
  if (!px) SDL_Log("viewer: could not decode %s", path);
  return px;
}

// halves a BGRA image until it fits the GPU's texture size limit
static void fit_limit(uint8_t** px, int* w, int* h) {
  while (*w > s_maxTex || *h > s_maxTex) {
    int nw = *w / 2, nh = *h / 2;
    uint8_t* o = malloc((size_t)nw * nh * 4);
    for (int y = 0; y < nh; y++)
      for (int x = 0; x < nw; x++)
        for (int c = 0; c < 4; c++) {
          const uint8_t* s = *px + ((size_t)(2 * y) * *w + 2 * x) * 4 + c;
          o[((size_t)y * nw + x) * 4 + c] = (uint8_t)((s[0] + s[4] + s[*w * 4] + s[*w * 4 + 4] + 2) / 4);
        }
    free(*px);
    *px = o; *w = nw; *h = nh;
  }
}

static bool load_tex(Tex* t, const char* path) {
  int w, h;
  uint8_t* px = decode(path, &w, &h);
  if (!px) return false;
  fit_limit(&px, &w, &h);
  glGenTextures(1, &t->id);
  glBindTexture(GL_TEXTURE_2D, t->id);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, px);
  glGenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  if (s_aniso > 1) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, s_aniso);
  free(px);
  t->w = w;
  t->h = h;
  return true;
}
static void free_tex(Tex* t) { if (t->id) glDeleteTextures(1, &t->id); t->id = 0; }

// ------------------------------------------------------------------ state
static SDL_Window* s_win;
static char s_dir[1100];          // extras folder, with a trailing separator
static bool s_glReady;
static GLuint s_prog, s_bgProg, s_vao, s_vbo, s_ibo, s_bgVao;
static GLuint s_cartVao, s_cartVbo, s_cartIbo;
static int s_cartIdx;
static GLuint s_fbo, s_rbColor, s_rbDepth;
static int s_fbW, s_fbH, s_samples;

static int s_kind = -1;           // -1: closed
static int s_game;                // 0..2
static char s_gdir[1200];         // the game's folder in extras\, with a trailing separator
static bool s_closedFlag;
static bool s_needLoad;
static int s_loadFrame;
static Tex s_box[6];              // front back left right top bottom
static Tex s_cartTex[3];          // colour, normal, occlusion / roughness / metal
#define PAGES_MAX 64
static int s_pages = 2, s_leaves = 1;   // the open manual's page count (even) and leaves
#define PAGES s_pages
#define LEAVES s_leaves
static Tex s_page[PAGES_MAX];
static double s_turn, s_turnTarget;   // manual: leaves turned (animated)

// camera
static M3 s_rot;
static double s_panX, s_panY, s_dist = 3, s_distMin = 0.3, s_distMax = 8, s_radius = 1;

// input
static bool s_dragL, s_dragR, s_moved, s_ctlOpen, s_ctlDown;
static int s_downX, s_downY, s_winW = 1, s_winH = 1;
static int s_btn[4];              // Controls button, in drawable pixels
static Uint32 s_hintUntil;

// /view (test mode)
static int s_dbgArg = -1;
static double s_dbgYaw = 1e9, s_dbgPitch, s_dbgZoom = 1;

static const char* const kFolder[GAME_COUNT] = {"desertstrike", "junglestrike", "urbanstrike"};
// files each viewer needs; a leading '*' = shared by the games (in extras\ itself)
static const char* kNames[VIEW_KINDS][6] = {
  {"box_front.jpg", "box_back.jpg", "box_left.jpg", "box_right.jpg", "box_top.jpg", "box_bottom.jpg"},
  {"*cart.mesh", "cart_color.jpg", "*cart_normal.jpg", "*cart_orm.jpg"},
  {"manual_01.jpg", "manual_02.jpg"}};

static bool file_exists(const char* p) {
  DWORD a = GetFileAttributesA(p);
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static void game_dir(int game, char* out, size_t n) { snprintf(out, n, "%s%s\\", s_dir, kFolder[game]); }
static void file_of(int game, char* out, size_t n, const char* name) {
  if (name[0] == '*') { snprintf(out, n, "%s%s", s_dir, name + 1); return; }
  char d[1200];
  game_dir(game, d, sizeof(d));
  snprintf(out, n, "%s%s", d, name);
}
static void dir_file(char* out, size_t n, const char* name) {
  if (name[0] == '*') snprintf(out, n, "%s%s", s_dir, name + 1);
  else snprintf(out, n, "%s%s", s_gdir, name);
}

void viewer_init(SDL_Window* win, const char* base) {
  s_win = win;
  // next to the game, or the source tree's extras\ when run from build\Release
  const char* tries[] = {"extras\\", "..\\..\\extras\\", "..\\extras\\"};
  snprintf(s_dir, sizeof(s_dir), "%s%s", base, tries[0]);
  for (int i = 0; i < 3; i++) {
    char d[1100], p[1200];
    snprintf(d, sizeof(d), "%s%s", base, tries[i]);
    snprintf(p, sizeof(p), "%scart.mesh", d);
    if (file_exists(p)) { snprintf(s_dir, sizeof(s_dir), "%s", d); break; }
  }
}

bool viewer_available(int game, int kind) {
  if (kind < 0 || kind >= VIEW_KINDS || game < 0 || game >= GAME_COUNT) return false;
  for (int i = 0; i < 6 && kNames[kind][i]; i++) {
    char p[1200];
    file_of(game, p, sizeof(p), kNames[kind][i]);
    if (!file_exists(p)) return false;
  }
  return true;
}

// ------------------------------------------------------------------ GL setup
static GLuint compile(GLenum type, const char* src) {
  GLuint sh = glCreateShader(type);
  glShaderSource(sh, 1, &src, NULL);
  glCompileShader(sh);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetShaderInfoLog(sh, sizeof(log), NULL, log);
    SDL_Log("viewer shader: %s", log);
    FILE* f = fopen("shader_errors.txt", "a");
    if (f) { fprintf(f, "viewer: %s\n", log); fclose(f); }
  }
  return sh;
}
static GLuint link_prog(const char* vs, const char* fs) {
  GLuint p = glCreateProgram(), a = compile(GL_VERTEX_SHADER, vs), b = compile(GL_FRAGMENT_SHADER, fs);
  glAttachShader(p, a);
  glAttachShader(p, b);
  glLinkProgram(p);
  glDeleteShader(a);
  glDeleteShader(b);
  return p;
}

// vertex layout: position 3, normal 3, uv 2, tangent 4 (w: bitangent sign)
typedef struct { float p[3], n[3], uv[2], t[4]; } Vtx;
static void set_layout(void) {
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)0);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)(3 * sizeof(float)));
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)(6 * sizeof(float)));
  glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)(8 * sizeof(float)));
  for (int i = 0; i < 4; i++) glEnableVertexAttribArray(i);
}

static bool gl_setup(void) {
  if (s_glReady) return true;
#define X(t, n) q_##n = (t)SDL_GL_GetProcAddress(#n); if (!q_##n) { SDL_Log("viewer: missing GL function " #n); return false; }
  GLFUNCS
#undef X
  s_prog = link_prog(kVs, kFs);
  s_bgProg = link_prog(kBgVs, kBgFs);
  glGenVertexArrays(1, &s_vao);
  glGenBuffers(1, &s_vbo);
  glGenBuffers(1, &s_ibo);
  glBindVertexArray(s_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s_ibo);
  set_layout();
  glBindVertexArray(0);
  glGenVertexArrays(1, &s_bgVao);
  GLfloat an = 1;
  glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &an);
  glGetError();  // not every driver has it
  s_aniso = an > 8 ? 8 : an < 1 ? 1 : an;
  GLint mt = 4096;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mt);
  s_maxTex = mt > 8192 ? 8192 : mt;
  GLint ms = 4;
  glGetIntegerv(GL_MAX_SAMPLES, &ms);
  s_samples = ms >= 8 ? 8 : ms >= 4 ? 4 : ms < 1 ? 0 : ms;
  s_glReady = true;
  return true;
}

// multisampled colour + depth target at the window's size
static void ensure_fbo(int w, int h) {
  if (s_fbo && w == s_fbW && h == s_fbH) return;
  if (!s_fbo) { glGenFramebuffers(1, &s_fbo); glGenRenderbuffers(1, &s_rbColor); glGenRenderbuffers(1, &s_rbDepth); }
  glBindRenderbuffer(GL_RENDERBUFFER, s_rbColor);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, s_samples, GL_RGBA8, w, h);
  glBindRenderbuffer(GL_RENDERBUFFER, s_rbDepth);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, s_samples, GL_DEPTH_COMPONENT24, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, s_rbColor);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, s_rbDepth);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) SDL_Log("viewer: framebuffer incomplete");
  s_fbW = w;
  s_fbH = h;
}

// ------------------------------------------------------------------ loading
static bool load_cart_mesh(void) {
  char p[1200];
  dir_file(p, sizeof(p), "*cart.mesh");
  FILE* f = fopen(p, "rb");
  if (!f) return false;
  char magic[4];
  uint32_t nv = 0, ni = 0;
  bool ok = fread(magic, 1, 4, f) == 4 && !memcmp(magic, "PWMS", 4) && fread(&nv, 4, 1, f) == 1 && fread(&ni, 4, 1, f) == 1 &&
            nv > 0 && nv < 1000000 && ni > 0 && ni < 6000000;
  Vtx* v = ok ? malloc(nv * sizeof(Vtx)) : NULL;
  uint32_t* id = ok ? malloc(ni * 4) : NULL;
  ok = ok && v && id && fread(v, sizeof(Vtx), nv, f) == nv && fread(id, 4, ni, f) == ni;
  fclose(f);
  if (ok) {
    glGenVertexArrays(1, &s_cartVao);
    glGenBuffers(1, &s_cartVbo);
    glGenBuffers(1, &s_cartIbo);
    glBindVertexArray(s_cartVao);
    glBindBuffer(GL_ARRAY_BUFFER, s_cartVbo);
    glBufferData(GL_ARRAY_BUFFER, nv * sizeof(Vtx), v, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s_cartIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 4, id, GL_STATIC_DRAW);
    set_layout();
    glBindVertexArray(0);
    s_cartIdx = (int)ni;
  }
  free(v);
  free(id);
  return ok;
}

static void free_all(void) {
  for (int i = 0; i < 6; i++) free_tex(&s_box[i]);
  for (int i = 0; i < 3; i++) free_tex(&s_cartTex[i]);
  for (int i = 0; i < PAGES_MAX; i++) free_tex(&s_page[i]);
  if (s_cartVao) {
    glDeleteVertexArrays(1, &s_cartVao);
    glDeleteBuffers(1, &s_cartVbo);
    glDeleteBuffers(1, &s_cartIbo);
    s_cartVao = s_cartVbo = s_cartIbo = 0;
  }
}

// half sizes of the box, from its pictures: height 1, width from the front, depth from the top
static double BOX_W = 0.7194, BOX_H = 0.5, BOX_D = 0.1263;
// cartridge 134.6 x 89.1 x 22.3 mm, scaled to a height of 1
static const double CART_SCALE = 1 / 0.0891;
// manual page width (height 1), from its first page
static double PAGE_W = 554.0 / 810.0;
static const double PAGE_T = 0.0032;

static void reset_view(void) {
  s_rot = m3_mul(rot_x(0.24), rot_y(-0.5));
  if (s_kind == VIEW_CART) s_rot = m3_mul(rot_x(0.30), rot_y(-0.55));
  if (s_kind == VIEW_MANUAL) s_rot = m3_mul(rot_x(0.32), rot_y(-0.18));
  s_panX = s_panY = 0;
  s_dist = s_radius / sin(FOV / 2) * 1.08;
  s_distMin = s_radius * 0.25;
  s_distMax = s_dist * 3;
}

static void do_load(void) {
  char p[1200];
  if (s_kind == VIEW_BOX) {
    for (int i = 0; i < 6; i++) { dir_file(p, sizeof(p), kNames[VIEW_BOX][i]); load_tex(&s_box[i], p); }
    if (s_box[0].id && s_box[0].h) BOX_W = BOX_H * s_box[0].w / s_box[0].h;
    if (s_box[4].id && s_box[4].w) BOX_D = BOX_W * s_box[4].h / s_box[4].w;
    s_radius = sqrt(BOX_W * BOX_W + BOX_H * BOX_H + BOX_D * BOX_D) * 0.92;
  } else if (s_kind == VIEW_CART) {
    load_cart_mesh();
    for (int i = 0; i < 3; i++) { dir_file(p, sizeof(p), kNames[VIEW_CART][i + 1]); load_tex(&s_cartTex[i], p); }
    s_radius = 0.86;
  } else {
    int n = 0;
    while (n < PAGES_MAX) {
      char nm[32];
      snprintf(nm, sizeof(nm), "manual_%02d.jpg", n + 1);
      dir_file(p, sizeof(p), nm);
      if (!file_exists(p)) break;
      load_tex(&s_page[n], p);
      n++;
    }
    s_pages = n < 2 ? 2 : (n + 1) & ~1;   // an odd last page gets a blank back
    s_leaves = s_pages / 2;
    if (s_page[0].id && s_page[0].h) PAGE_W = (double)s_page[0].w / s_page[0].h;
    s_radius = 0.84;
  }
  reset_view();
  if (s_dbgYaw < 1e8) { s_rot = m3_mul(rot_x(s_dbgPitch * PI / 180), rot_y(s_dbgYaw * PI / 180)); s_dist *= s_dbgZoom; }
  if (s_dbgArg >= 0 && s_kind == VIEW_MANUAL) {
    s_turn = clampd(s_dbgArg / 100.0, 0, LEAVES);
    s_turnTarget = floor(s_turn + 0.5);
    if (s_dbgArg % 100) s_turnTarget = s_turn;  // keep a page mid-turn for the picture
  }
}

// ------------------------------------------------------------------ drawing
static float s_proj[16];
static int s_locMV, s_locProj, s_locTint, s_locRough, s_locSpec, s_locHasTex, s_locHasN, s_locHasOrm;

static void mat_model_view(float out[16], double scale) {
  // view = translate(pan, -dist) * rotation * scale
  for (int c = 0; c < 4; c++)
    for (int r = 0; r < 4; r++) out[c * 4 + r] = 0;
  for (int r = 0; r < 3; r++)
    for (int c = 0; c < 3; c++) out[c * 4 + r] = (float)(s_rot.m[r][c] * scale);
  out[12] = (float)s_panX;
  out[13] = (float)s_panY;
  out[14] = (float)-s_dist;
  out[15] = 1;
}

static void set_material(const Tex* tex, float r, float g, float b, float rough, float spec) {
  glUniform4f(s_locTint, r, g, b, 1);
  glUniform1f(s_locRough, rough);
  glUniform1f(s_locSpec, spec);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex && tex->id ? tex->id : 0);
  glUniform1i(s_locHasTex, tex && tex->id ? 1 : 0);
}

// immediate quads / strips for the box and the manual: collected, then drawn per texture
#define MAXV 8192
#define MAXI 16384
static Vtx s_v[MAXV];
static uint32_t s_i[MAXI];
static int s_nv, s_ni;
static void put_v(V3 p, V3 n, double u, double v) {
  if (s_nv >= MAXV) return;
  Vtx* o = &s_v[s_nv++];
  o->p[0] = (float)p.x; o->p[1] = (float)p.y; o->p[2] = (float)p.z;
  o->n[0] = (float)n.x; o->n[1] = (float)n.y; o->n[2] = (float)n.z;
  o->uv[0] = (float)u; o->uv[1] = (float)v;
  o->t[0] = 1; o->t[1] = 0; o->t[2] = 0; o->t[3] = 1;
}
// quad a b c d = top-left, top-right, bottom-right, bottom-left seen from its front
static void put_quad(V3 a, V3 b, V3 c, V3 d, double u0, double v0, double u1, double v1) {
  if (s_nv + 4 > MAXV || s_ni + 6 > MAXI) return;
  V3 n = vnorm(vcross(vsub(d, a), vsub(b, a)));
  int k = s_nv;
  put_v(a, n, u0, v0); put_v(b, n, u1, v0); put_v(c, n, u1, v1); put_v(d, n, u0, v1);
  uint32_t ids[6] = {k, k + 3, k + 2, k, k + 2, k + 1};   // counter-clockwise seen from the front
  memcpy(s_i + s_ni, ids, sizeof(ids));
  s_ni += 6;
}
static void flush(void) {
  if (!s_ni) return;
  glBindVertexArray(s_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
  glBufferData(GL_ARRAY_BUFFER, s_nv * sizeof(Vtx), s_v, GL_STREAM_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s_ibo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, s_ni * 4, s_i, GL_STREAM_DRAW);
  glDrawElements(GL_TRIANGLES, s_ni, GL_UNSIGNED_INT, 0);
  s_nv = s_ni = 0;
}

static void draw_box(void) {
  const double W = BOX_W, H = BOX_H, D = BOX_D;
  struct { int t; V3 a, b, c, d; } f[6] = {
    {0, {-W, H, D}, {W, H, D}, {W, -H, D}, {-W, -H, D}},        // front
    {1, {W, H, -D}, {-W, H, -D}, {-W, -H, -D}, {W, -H, -D}},    // back
    {2, {-W, H, -D}, {-W, H, D}, {-W, -H, D}, {-W, -H, -D}},    // left side
    {3, {W, H, D}, {W, H, -D}, {W, -H, -D}, {W, -H, D}},        // right side
    {4, {-W, H, -D}, {W, H, -D}, {W, H, D}, {-W, H, D}},        // top: reads from the front
    {5, {-W, -H, D}, {W, -H, D}, {W, -H, -D}, {-W, -H, -D}}};   // bottom
  float mv[16];
  mat_model_view(mv, 1);
  glUniformMatrix4fv(s_locMV, 1, GL_FALSE, mv);
  for (int i = 0; i < 6; i++) {
    set_material(&s_box[f[i].t], s_box[f[i].t].id ? 1.0f : 0.1f, s_box[f[i].t].id ? 1.0f : 0.1f, s_box[f[i].t].id ? 1.0f : 0.12f, 0.55f, 0.35f);
    put_quad(f[i].a, f[i].b, f[i].c, f[i].d, 0, 0, 1, 1);
    flush();
  }
}

static void draw_cart(void) {
  if (!s_cartVao) return;
  float mv[16];
  mat_model_view(mv, CART_SCALE);
  glUniformMatrix4fv(s_locMV, 1, GL_FALSE, mv);
  set_material(&s_cartTex[0], 1, 1, 1, 0.5f, 0.9f);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s_cartTex[1].id);
  glUniform1i(s_locHasN, s_cartTex[1].id ? 1 : 0);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s_cartTex[2].id);
  glUniform1i(s_locHasOrm, s_cartTex[2].id ? 1 : 0);
  glBindVertexArray(s_cartVao);
  glDrawElements(GL_TRIANGLES, s_cartIdx, GL_UNSIGNED_INT, 0);
  glUniform1i(s_locHasN, 0);
  glUniform1i(s_locHasOrm, 0);
}

// The manual: 12 leaves stapled at the spine (x = shift). Leaf i shows page 2i on its front and
// page 2i+1 on its back; a turning leaf curls a little, its free edge trailing behind.
#define SEG 14
static void leaf_points(double phi, double curl, double shift, double zoff, V3 pts[SEG + 1], V3 nrm[SEG + 1]) {
  double x = 0, z = 0;
  for (int k = 0; k <= SEG; k++) {
    double u = (double)k / SEG, a = phi - curl * u;
    pts[k] = v3(shift + x, 0, zoff + z);
    nrm[k] = v3(-sin(a), 0, cos(a));
    if (k < SEG) {
      double am = phi - curl * (u + 0.5 / SEG);
      x += cos(am) * PAGE_W / SEG;
      z += sin(am) * PAGE_W / SEG;
    }
  }
}
static void put_leaf_side(const V3 pts[SEG + 1], const V3 nrm[SEG + 1], double off, bool back) {
  const double H = 0.5;
  if (s_nv + 2 * (SEG + 1) > MAXV || s_ni + 6 * SEG > MAXI) return;
  int k0 = s_nv;
  for (int k = 0; k <= SEG; k++) {
    V3 n = back ? vmul(nrm[k], -1) : nrm[k];
    V3 p = vadd(pts[k], vmul(nrm[k], off));
    double u = (double)k / SEG;
    if (back) u = 1 - u;   // the back page's outer edge is the free edge too, seen mirrored
    put_v(v3(p.x, H, p.z), n, u, 0);
    put_v(v3(p.x, -H, p.z), n, u, 1);
  }
  for (int k = 0; k < SEG; k++) {
    uint32_t a = k0 + 2 * k, b = a + 1, c = a + 2, d = a + 3;   // a top, b bottom, c next top, d next bottom
    uint32_t f[6] = {a, b, d, a, d, c}, r[6] = {a, d, b, a, c, d};
    memcpy(s_i + s_ni, back ? r : f, sizeof(f));
    s_ni += 6;
  }
}

static void draw_manual(void) {
  const double H = 0.5, T = PAGE_T, E = T * 0.3;
  double pos = clampd(s_turn, 0, LEAVES);
  // centre the closed booklet; open, the spine is in the middle
  double shift = -PAGE_W / 2 * (1 - clampd(pos, 0, 1)) + PAGE_W / 2 * clampd(pos - (LEAVES - 1), 0, 1);
  float mv[16];
  mat_model_view(mv, 1);
  glUniformMatrix4fv(s_locMV, 1, GL_FALSE, mv);
  double zr0 = 1e9, zr1 = -1e9, zl0 = 1e9, zl1 = -1e9, zAll0 = 1e9, zAll1 = -1e9;
  for (int i = 0; i < LEAVES; i++) {
    double f = clampd(pos - i, 0, 1), s = f * f * (3 - 2 * f), phi = PI * s;
    double zr = (LEAVES - 1 - i) * T, zl = i * T;   // stacked on the right / on the left
    double zoff = zr + (zl - zr) * s + sin(phi) * 0.03 - (LEAVES - 1) * T / 2;
    double curl = 0.65 * sin(phi);
    V3 pts[SEG + 1], nrm[SEG + 1];
    leaf_points(phi, curl, shift, zoff, pts, nrm);
    if (f <= 0) { zr0 = fmin(zr0, zoff); zr1 = fmax(zr1, zoff); }
    else if (f >= 1) { zl0 = fmin(zl0, zoff); zl1 = fmax(zl1, zoff); }
    zAll0 = fmin(zAll0, zoff); zAll1 = fmax(zAll1, zoff);
    const Tex* fr = &s_page[2 * i];
    const Tex* bk = &s_page[2 * i + 1];
    set_material(fr, 1, 1, 1, 0.75f, 0.15f);
    put_leaf_side(pts, nrm, E, false);
    flush();
    set_material(bk, 1, 1, 1, 0.75f, 0.15f);
    put_leaf_side(pts, nrm, -E, true);
    flush();
  }
  // paper edges of the two stacks, and the folded spine
  set_material(NULL, 0.93f, 0.92f, 0.88f, 0.9f, 0.05f);
  for (int side = 0; side < 2; side++) {
    double z0 = side ? zl0 : zr0, z1 = side ? zl1 : zr1;
    if (z0 > z1) continue;
    z0 -= E; z1 += E;
    double xo = side ? shift - PAGE_W : shift + PAGE_W;
    if (!side) {
      put_quad(v3(xo, H, z1), v3(xo, H, z0), v3(xo, -H, z0), v3(xo, -H, z1), 0, 0, 1, 1);            // outer edge
      put_quad(v3(shift, H, z0), v3(xo, H, z0), v3(xo, H, z1), v3(shift, H, z1), 0, 0, 1, 1);        // top
      put_quad(v3(shift, -H, z1), v3(xo, -H, z1), v3(xo, -H, z0), v3(shift, -H, z0), 0, 0, 1, 1);    // bottom
    } else {
      put_quad(v3(xo, H, z0), v3(xo, H, z1), v3(xo, -H, z1), v3(xo, -H, z0), 0, 0, 1, 1);
      put_quad(v3(xo, H, z0), v3(shift, H, z0), v3(shift, H, z1), v3(xo, H, z1), 0, 0, 1, 1);
      put_quad(v3(xo, -H, z1), v3(shift, -H, z1), v3(shift, -H, z0), v3(xo, -H, z0), 0, 0, 1, 1);
    }
  }
  {
    double z0 = zAll0 - E, z1 = zAll1 + E, x = shift - T * 0.2;
    put_quad(v3(x, H, z0), v3(x, H, z1), v3(x, -H, z1), v3(x, -H, z0), 0, 0, 1, 1);
  }
  flush();
}

static void draw_background(int w, int h) {
  glDisable(GL_DEPTH_TEST);
  glUseProgram(s_bgProg);
  glUniform1f(glGetUniformLocation(s_bgProg, "uAspect"), (float)w / (h ? h : 1));
  glBindVertexArray(s_bgVao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

static const char* title_of(int k) { return k == VIEW_BOX ? "THE BOX" : k == VIEW_CART ? "THE CARTRIDGE" : "THE MANUAL"; }

static void draw_hud(int w, int h, bool loading) {
  ViewerHud hud;
  memset(&hud, 0, sizeof(hud));
  hud.title = title_of(s_kind);
  char sub[96];
  snprintf(sub, sizeof(sub), "%s", g_games[s_game].line1);
  if (s_kind == VIEW_MANUAL && !loading) {
    int k = (int)floor(s_turn + 0.5), l = (int)strlen(sub);
    if (k <= 0) snprintf(sub + l, sizeof(sub) - l, "  -  Front cover");
    else if (k >= LEAVES) snprintf(sub + l, sizeof(sub) - l, "  -  Back cover");
    else snprintf(sub + l, sizeof(sub) - l, "  -  Pages %d - %d of %d", 2 * k, 2 * k + 1, PAGES);
  }
  hud.sub = sub;
  hud.loading = loading;
  int n = 0;
#define ROW(a, b, c, d) do { hud.rows[n][0] = a; hud.rows[n][1] = b; hud.rows[n][2] = c; hud.rows[n][3] = d; n++; } while (0)
  ROW("", "Mouse", "Keyboard", "Controller");
  ROW("Rotate", "Left-drag", s_kind == VIEW_MANUAL ? "Up / Down" : "Arrow keys", "Right stick");
  ROW("Pan", "Right-drag", "", "Left stick");
  ROW("Zoom", "Wheel", "+ / -", "Triggers");
  if (s_kind == VIEW_MANUAL) ROW("Turn page", "Click left / right", "Left / Right", "LB / RB, D-pad");
  ROW("Reset view", "", "R or Home", "Y");
  ROW("Show / hide this", "Click Controls", "C", "X");
  ROW("Back to the menu", "", "Esc or F2", "B or Start");
#undef ROW
  hud.nrows = n;
  hud.ctlOpen = s_ctlOpen;
  hud.hint = !s_ctlOpen && SDL_GetTicks() < s_hintUntil
               ? (s_kind == VIEW_MANUAL ? "Drag to turn the manual, click a page to turn it" : "Drag to turn it, wheel to zoom")
               : NULL;
  int mx = -1, my = -1;
  if (s_win && SDL_GetMouseFocus() == s_win) SDL_GetMouseState(&mx, &my);
  int ww = 1, wh = 1;
  if (s_win) SDL_GetWindowSize(s_win, &ww, &wh);
  mx = mx * w / (ww ? ww : 1);
  my = my * h / (wh ? wh : 1);
  int cw = 0, ch = 0, b[4] = {0};
  // first pass gives the button's canvas rect; hover is from the previous frame's rect
  hud.hover = !s_dragL && !s_dragR && mx >= s_btn[0] && my >= s_btn[1] && mx < s_btn[0] + s_btn[2] && my < s_btn[1] + s_btn[3];
  const uint32_t* cv = menu_render_viewer_hud(w, h, &hud, &cw, &ch, b);
  // canvas -> drawable pixels (the canvas is fitted into the window keeping its shape)
  double sc = fmin((double)w / cw, (double)h / ch);
  double ox = (w - cw * sc) / 2, oy = (h - ch * sc) / 2;
  s_btn[0] = (int)(ox + b[0] * sc);
  s_btn[1] = (int)(oy + b[1] * sc);
  s_btn[2] = (int)(b[2] * sc);
  s_btn[3] = (int)(b[3] * sc);
  video_draw_overlay(w, h, cv, cw, ch);
}

void viewer_render(int w, int h) {
  if (s_kind < 0 || w <= 0 || h <= 0) return;
  s_winW = w;
  s_winH = h;
  if (!gl_setup()) { viewer_close(); return; }
  GLint target = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
  ensure_fbo(w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
  glViewport(0, 0, w, h);
  glDisable(GL_BLEND);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  draw_background(w, h);
  bool loading = s_needLoad;
  if (s_needLoad && s_loadFrame++ > 0) {   // show "Loading..." for one frame first
    do_load();
    s_needLoad = false;
    loading = false;
  }
  if (!loading) {
    // projection: perspective, near / far around the object
    double f = 1 / tan(FOV / 2), aspect = (double)w / h;
    double zn = fmax(0.01, s_dist - s_radius * 3), zf = s_dist + s_radius * 3;
    memset(s_proj, 0, sizeof(s_proj));
    s_proj[0] = (float)(f / aspect);
    s_proj[5] = (float)f;
    s_proj[10] = (float)((zf + zn) / (zn - zf));
    s_proj[11] = -1;
    s_proj[14] = (float)(2 * zf * zn / (zn - zf));
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glUseProgram(s_prog);
    s_locMV = glGetUniformLocation(s_prog, "uModelView");
    s_locProj = glGetUniformLocation(s_prog, "uProj");
    s_locTint = glGetUniformLocation(s_prog, "uTint");
    s_locRough = glGetUniformLocation(s_prog, "uRough");
    s_locSpec = glGetUniformLocation(s_prog, "uSpec");
    s_locHasTex = glGetUniformLocation(s_prog, "uHasTex");
    s_locHasN = glGetUniformLocation(s_prog, "uHasNormal");
    s_locHasOrm = glGetUniformLocation(s_prog, "uHasOrm");
    glUniformMatrix4fv(s_locProj, 1, GL_FALSE, s_proj);
    glUniform1i(glGetUniformLocation(s_prog, "uColor"), 0);
    glUniform1i(glGetUniformLocation(s_prog, "uNormal"), 1);
    glUniform1i(glGetUniformLocation(s_prog, "uOrm"), 2);
    glUniform1i(s_locHasN, 0);
    glUniform1i(s_locHasOrm, 0);
    for (int i = 0; i < 3; i++) glBindSampler(i, 0);
    if (s_kind == VIEW_BOX) draw_box();
    else if (s_kind == VIEW_CART) draw_cart();
    else draw_manual();
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
  }
  glBindFramebuffer(GL_READ_FRAMEBUFFER, s_fbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)target);
  glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)target);
  draw_hud(w, h, loading);
}

// ------------------------------------------------------------------ interaction
static void turn_page(int d) { s_turnTarget = clampd(floor(s_turnTarget + 0.5) + d, 0, LEAVES); }
static void rotate_by(double ax, double ay) {
  s_rot = m3_mul(m3_mul(rot_y(ax), rot_x(ay)), s_rot);
  orthonormalize(&s_rot);
}
static void pan_by(double dx, double dy) {   // in drawable pixels
  double k = s_dist / (s_winH / 2.0 / tan(FOV / 2));
  double lim = s_radius * 2;
  s_panX = clampd(s_panX + dx * k, -lim, lim);
  s_panY = clampd(s_panY - dy * k, -lim, lim);
}
static void zoom_by(double f) { s_dist = clampd(s_dist * f, s_distMin, s_distMax); }

bool viewer_active(void) { return s_kind >= 0; }
bool viewer_take_closed(void) { bool c = s_closedFlag; s_closedFlag = false; return c; }

void viewer_open(int game, int kind) {
  s_kind = kind;
  s_game = game < 0 || game >= GAME_COUNT ? 0 : game;
  game_dir(s_game, s_gdir, sizeof(s_gdir));
  s_needLoad = true;
  s_loadFrame = 0;
  s_turn = s_turnTarget = 0;
  s_dragL = s_dragR = s_ctlDown = false;
  s_hintUntil = SDL_GetTicks() + 8000;
  memset(s_btn, 0, sizeof(s_btn));
}

void viewer_close(void) {
  if (s_kind < 0) return;
  s_kind = -1;
  s_closedFlag = true;
  s_dbgArg = -1;
  s_dbgYaw = 1e9;
  SDL_CaptureMouse(SDL_FALSE);
  if (s_glReady) free_all();
}

bool viewer_debug_open(int game, const char* spec) {
  char k[64];
  snprintf(k, sizeof(k), "%s", spec);
  char* hash = strchr(k, '#');
  if (hash) { memmove(hash, hash + 1, strlen(hash)); s_ctlOpen = true; }
  char* at = strchr(k, '@');
  if (at) {
    double y = 0, p = 0, z = 1;
    if (sscanf(at + 1, "%lf,%lf,%lf", &y, &p, &z) >= 2) { s_dbgYaw = y; s_dbgPitch = p; s_dbgZoom = z; }
    *at = 0;
  }
  int arg = -1;
  char* c = strchr(k, ':');
  if (c) { arg = atoi(c + 1); *c = 0; }
  int kind = !strcmp(k, "box") ? VIEW_BOX : !strcmp(k, "cart") ? VIEW_CART : !strcmp(k, "manual") ? VIEW_MANUAL : -1;
  if (kind < 0) return false;
  viewer_open(game, kind);
  s_dbgArg = arg;
  s_loadFrame = 1;   // load at once
  s_hintUntil = 0;
  return true;
}

static bool in_btn(int x, int y) {   // window coordinates
  int ww = 1, wh = 1;
  if (s_win) SDL_GetWindowSize(s_win, &ww, &wh);
  x = x * s_winW / (ww ? ww : 1);
  y = y * s_winH / (wh ? wh : 1);
  return s_btn[2] > 0 && x >= s_btn[0] && y >= s_btn[1] && x < s_btn[0] + s_btn[2] && y < s_btn[1] + s_btn[3];
}

bool viewer_event(const SDL_Event* e) {
  if (s_kind < 0) return false;
  switch (e->type) {
    case SDL_KEYDOWN:
      switch (e->key.keysym.sym) {
        case SDLK_ESCAPE: case SDLK_F2: case SDLK_BACKSPACE: if (!e->key.repeat) viewer_close(); return true;
        case SDLK_LEFT: if (s_kind == VIEW_MANUAL) turn_page(-1); else rotate_by(-0.12, 0); return true;
        case SDLK_RIGHT: if (s_kind == VIEW_MANUAL) turn_page(1); else rotate_by(0.12, 0); return true;
        case SDLK_PAGEUP: turn_page(-1); return true;
        case SDLK_PAGEDOWN: turn_page(1); return true;
        case SDLK_UP: rotate_by(0, -0.12); return true;
        case SDLK_DOWN: rotate_by(0, 0.12); return true;
        case SDLK_PLUS: case SDLK_EQUALS: case SDLK_KP_PLUS: zoom_by(0.88); return true;
        case SDLK_MINUS: case SDLK_KP_MINUS: zoom_by(1 / 0.88); return true;
        case SDLK_SPACE: case SDLK_RETURN: case SDLK_KP_ENTER: if (!e->key.repeat && s_kind == VIEW_MANUAL) turn_page(s_turnTarget >= LEAVES ? -LEAVES : 1); return true;
        case SDLK_r: case SDLK_HOME: reset_view(); return true;
        case SDLK_c: if (!e->key.repeat) s_ctlOpen = !s_ctlOpen; return true;
        default: return true;
      }
    case SDL_MOUSEBUTTONDOWN:
      // a press on the Controls button is not a drag or a click on the model
      if (e->button.button == SDL_BUTTON_LEFT && in_btn(e->button.x, e->button.y)) { s_ctlDown = true; return true; }
      if (e->button.button == SDL_BUTTON_LEFT) s_dragL = true;
      else if (e->button.button == SDL_BUTTON_RIGHT || e->button.button == SDL_BUTTON_MIDDLE) s_dragR = true;
      else if (e->button.button == SDL_BUTTON_X1) turn_page(-1);
      else if (e->button.button == SDL_BUTTON_X2) turn_page(1);
      s_downX = e->button.x;
      s_downY = e->button.y;
      s_moved = false;
      SDL_CaptureMouse(SDL_TRUE);
      return true;
    case SDL_MOUSEBUTTONUP:
      if (e->button.button == SDL_BUTTON_LEFT && s_ctlDown) {
        s_ctlDown = false;
        if (in_btn(e->button.x, e->button.y)) s_ctlOpen = !s_ctlOpen;
        return true;
      }
      if (e->button.button == SDL_BUTTON_LEFT) {
        if (s_dragL && !s_moved && s_kind == VIEW_MANUAL) {   // a click, not a drag
          int ww = 1;
          if (s_win) SDL_GetWindowSize(s_win, &ww, NULL);
          turn_page(e->button.x < ww / 2 ? -1 : 1);
        }
        s_dragL = false;
      } else if (e->button.button == SDL_BUTTON_RIGHT || e->button.button == SDL_BUTTON_MIDDLE) {
        s_dragR = false;
      }
      if (!s_dragL && !s_dragR) SDL_CaptureMouse(SDL_FALSE);
      return true;
    case SDL_MOUSEMOTION: {
      if ((s_dragL || s_dragR) && abs(e->motion.x - s_downX) + abs(e->motion.y - s_downY) > 4) s_moved = true;
      int ww = 1, wh = 1;
      if (s_win) SDL_GetWindowSize(s_win, &ww, &wh);
      if (s_dragL && s_moved) {   // a drag across the window height turns it about 200 degrees
        double k = 3.5 / (wh > 0 ? wh : 1);
        rotate_by(e->motion.xrel * k, e->motion.yrel * k);
      } else if (s_dragR) {
        pan_by(e->motion.xrel * (double)s_winW / ww, e->motion.yrel * (double)s_winH / wh);
      }
      return true;
    }
    case SDL_MOUSEWHEEL: {
      double y = e->wheel.preciseY != 0 ? e->wheel.preciseY : e->wheel.y;
      zoom_by(pow(0.88, y));
      return true;
    }
    case SDL_CONTROLLERBUTTONDOWN:
      switch (e->cbutton.button) {
        case SDL_CONTROLLER_BUTTON_B: case SDL_CONTROLLER_BUTTON_START: case SDL_CONTROLLER_BUTTON_BACK:
        case SDL_CONTROLLER_BUTTON_GUIDE:
          viewer_close();
          return true;
        case SDL_CONTROLLER_BUTTON_A: if (s_kind == VIEW_MANUAL) turn_page(s_turnTarget >= LEAVES ? -LEAVES : 1); return true;
        case SDL_CONTROLLER_BUTTON_Y: reset_view(); return true;
        case SDL_CONTROLLER_BUTTON_X: s_ctlOpen = !s_ctlOpen; return true;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: case SDL_CONTROLLER_BUTTON_DPAD_LEFT: turn_page(-1); return true;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: turn_page(1); return true;
        default: return true;
      }
    case SDL_KEYUP: case SDL_TEXTINPUT: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION:
      return true;
    default:
      return false;
  }
}

void viewer_update(double dt, SDL_GameController* pad) {
  if (s_kind < 0 || s_needLoad) return;
  if (dt > 0.1) dt = 0.1;
  if (pad) {
    double v[6];
    static const SDL_GameControllerAxis ax[4] = {SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY, SDL_CONTROLLER_AXIS_LEFTX,
                                                 SDL_CONTROLLER_AXIS_LEFTY};
    for (int i = 0; i < 4; i++) {
      double a = SDL_GameControllerGetAxis(pad, ax[i]) / 32767.0;
      v[i] = fabs(a) < 0.18 ? 0 : (a - (a > 0 ? 0.18 : -0.18)) / 0.82;
    }
    double zi = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 32767.0;
    double zo = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) / 32767.0;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP)) zi = 1;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) zo = 1;
    if (v[0] || v[1]) rotate_by(v[0] * fabs(v[0]) * 2.6 * dt, v[1] * fabs(v[1]) * 2.6 * dt);
    if (v[2] || v[3]) pan_by(v[2] * fabs(v[2]) * s_winH * 0.9 * dt, v[3] * fabs(v[3]) * s_winH * 0.9 * dt);
    if (zi > 0.05 || zo > 0.05) zoom_by(pow(0.25, (zi - zo) * dt));
  }
  double step = fmax(1.6, fabs(s_turnTarget - s_turn) * 2.5) * dt;
  if (s_turn < s_turnTarget) s_turn = fmin(s_turnTarget, s_turn + step);
  else if (s_turn > s_turnTarget) s_turn = fmax(s_turnTarget, s_turn - step);
}

bool viewer_render_to_bmp(int w, int h, const char* path, double* ms) {
  if (!gl_setup()) return false;
  GLuint fbo, tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
  PFNGLFRAMEBUFFERTEXTURE2DPROC fbTex = (PFNGLFRAMEBUFFERTEXTURE2DPROC)SDL_GL_GetProcAddress("glFramebufferTexture2D");
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  fbTex(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  Uint64 t0 = SDL_GetPerformanceCounter();
  viewer_render(w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  uint32_t* px = malloc((size_t)w * h * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  for (int y = 0; y < h; y++) glReadPixels(0, h - 1 - y, w, 1, GL_BGRA, GL_UNSIGNED_BYTE, px + (size_t)y * w);
  *ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency();
  bool ok = glGetError() == GL_NO_ERROR;
  SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormatFrom(px, w, h, 32, w * 4, SDL_PIXELFORMAT_XRGB8888);
  if (sf) { SDL_SaveBMP(sf, path); SDL_FreeSurface(sf); }
  free(px);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteTextures(1, &tex);
  return ok;
}
