// OpenGL 3.3 presentation: filters, CRT / LCD / composite screen effects, colour controls,
// frame blending, blurred border and the menu overlay.
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <SDL.h>
#include <SDL_opengl.h>
#include "video.h"
#include "config.h"

#define GLFUNCS \
  X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource) \
  X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
  X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
  X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
  X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
  X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
  X(PFNGLUNIFORM1IPROC, glUniform1i) X(PFNGLUNIFORM1FPROC, glUniform1f) X(PFNGLUNIFORM2FPROC, glUniform2f) \
  X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
  X(PFNGLACTIVETEXTUREPROC, glActiveTexture) X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap) \
  X(PFNGLGENSAMPLERSPROC, glGenSamplers) X(PFNGLBINDSAMPLERPROC, glBindSampler) \
  X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri) X(PFNGLDELETESHADERPROC, glDeleteShader) \
  X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) \
  X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D) X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer)

#define X(t, n) static t p_##n;
GLFUNCS
#undef X
#define glCreateShader p_glCreateShader
#define glShaderSource p_glShaderSource
#define glCompileShader p_glCompileShader
#define glGetShaderiv p_glGetShaderiv
#define glGetShaderInfoLog p_glGetShaderInfoLog
#define glCreateProgram p_glCreateProgram
#define glAttachShader p_glAttachShader
#define glLinkProgram p_glLinkProgram
#define glGetProgramiv p_glGetProgramiv
#define glGetProgramInfoLog p_glGetProgramInfoLog
#define glUseProgram p_glUseProgram
#define glGetUniformLocation p_glGetUniformLocation
#define glUniform1i p_glUniform1i
#define glUniform1f p_glUniform1f
#define glUniform2f p_glUniform2f
#define glGenVertexArrays p_glGenVertexArrays
#define glBindVertexArray p_glBindVertexArray
#define glActiveTexture p_glActiveTexture
#define glGenerateMipmap p_glGenerateMipmap
#define glGenSamplers p_glGenSamplers
#define glBindSampler p_glBindSampler
#define glSamplerParameteri p_glSamplerParameteri
#define glDeleteShader p_glDeleteShader
#define glGenFramebuffers p_glGenFramebuffers
#define glBindFramebuffer p_glBindFramebuffer
#define glFramebufferTexture2D p_glFramebufferTexture2D
#define glBlitFramebuffer p_glBlitFramebuffer

static const char* kVert =
  "#version 330 core\n"
  "out vec2 vUv;\n"
  "void main() {\n"
  "  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
  "  vUv = vec2(p.x, 1.0 - p.y) * 1.0;\n"
  "  vUv = vec2(p.x, 1.0 - p.y);\n"
  "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
  "}\n";

static const char* kFragGame =
  "#version 330 core\n"
  "in vec2 vUv; out vec4 oColor;\n"
  "uniform sampler2D uTex; uniform sampler2D uTexMip; uniform sampler2D uPrev;\n"
  "uniform vec2 uSrc, uOut;\n"
  "uniform int uFilter, uShader, uMode, uColor;\n"
  "uniform float uScan, uMask, uCurv, uBloom, uVig, uBlend, uBright, uContrast, uSat, uGamma;\n"
  "vec3 fetch(ivec2 p) {\n"
  "  p = clamp(p, ivec2(0), ivec2(uSrc) - 1);\n"
  "  vec3 c = texelFetch(uTex, p, 0).rgb;\n"
  "  if (uBlend > 0.0) c = mix(c, texelFetch(uPrev, p, 0).rgb, uBlend * 0.5);\n"
  "  return c;\n"
  "}\n"
  "vec3 bilinear(vec2 t) {\n"
  "  vec2 p = t - 0.5; ivec2 i = ivec2(floor(p)); vec2 f = fract(p);\n"
  "  return mix(mix(fetch(i), fetch(i + ivec2(1, 0)), f.x), mix(fetch(i + ivec2(0, 1)), fetch(i + ivec2(1, 1)), f.x), f.y);\n"
  "}\n"
  "vec3 sharp(vec2 t) {\n"
  "  vec2 sc = max(uOut / uSrc, vec2(1.0));\n"
  "  vec2 p = t - 0.5; vec2 i = floor(p); vec2 f = clamp((fract(p) - 0.5) * sc + 0.5, 0.0, 1.0);\n"
  "  return bilinear(i + f + 0.5);\n"
  "}\n"
  "bool same(vec3 a, vec3 b) { return all(lessThan(abs(a - b), vec3(0.03))); }\n"
  "vec3 scale2x(vec2 t) {\n"
  "  ivec2 p = ivec2(floor(t)); vec2 f = fract(t);\n"
  "  vec3 P = fetch(p), A = fetch(p + ivec2(0, -1)), B = fetch(p + ivec2(1, 0)), L = fetch(p + ivec2(-1, 0)), D = fetch(p + ivec2(0, 1));\n"
  "  bool r = f.x >= 0.5, d = f.y >= 0.5;\n"
  "  vec3 h = r ? B : L, v = d ? D : A, ho = r ? L : B, vo = d ? A : D;\n"
  "  return (same(h, v) && !same(h, vo) && !same(v, ho)) ? h : P;\n"
  "}\n"
  "vec3 sampleImg(vec2 uv) {\n"
  "  vec2 t = uv * uSrc;\n"
  "  if (uFilter == 0) return fetch(ivec2(floor(t)));\n"
  "  if (uFilter == 1) return sharp(t);\n"
  "  if (uFilter == 2) return bilinear(t);\n"
  "  return scale2x(t);\n"
  "}\n"
  "float mx3(vec3 c) { return max(c.r, max(c.g, c.b)); }\n"
  "vec3 rowSample(float tx, float row) {\n"
  "  float p = tx - 0.5; float i = floor(p); float f = fract(p);\n"
  "  f = (uFilter == 0) ? step(0.5, f) : smoothstep(0.0, 1.0, f);\n"
  "  if (uFilter == 1) f = clamp((f - 0.5) * 2.0 + 0.5, 0.0, 1.0);\n"
  "  return mix(fetch(ivec2(int(i), int(row))), fetch(ivec2(int(i) + 1, int(row))), f);\n"
  "}\n"
  "vec3 crt(vec2 uv) {\n"
  "  vec2 t = uv * uSrc;\n"
  "  float y = t.y - 0.5; float iy = floor(y); float fy = y - iy;\n"
  "  vec3 c0 = pow(rowSample(t.x, iy), vec3(2.2)), c1 = pow(rowSample(t.x, iy + 1.0), vec3(2.2));\n"
  "  float s0 = mix(0.26, 0.42, mx3(c0)), s1 = mix(0.26, 0.42, mx3(c1));\n"
  "  vec3 beam = c0 * exp(-fy * fy / (2.0 * s0 * s0)) + c1 * exp(-(1.0 - fy) * (1.0 - fy) / (2.0 * s1 * s1));\n"
  "  vec3 plain = mix(c0, c1, smoothstep(0.0, 1.0, fy));\n"
  "  vec3 col = mix(plain, beam * 1.35, uScan);\n"
  "  if (uShader >= 1 && uShader <= 3 && uMask > 0.0) {\n"
  "    vec2 fc = gl_FragCoord.xy; float d = 1.0 - 0.7 * uMask;\n"
  "    int m; vec3 mk;\n"
  "    if (uShader == 3) m = int(mod(fc.x + 1.5 * mod(floor(fc.y), 2.0), 3.0));\n"
  "    else m = int(mod(fc.x, 3.0));\n"
  "    mk = m == 0 ? vec3(1.0, d, d) : (m == 1 ? vec3(d, 1.0, d) : vec3(d, d, 1.0));\n"
  "    if (uShader == 2) { float cell = floor(fc.x / 3.0); if (mod(fc.y + 2.0 * mod(cell, 2.0), 4.0) < 1.0) mk *= d; }\n"
  "    col *= mk * (1.0 + 0.6 * uMask);\n"
  "  }\n"
  "  if (uBloom > 0.0) col += pow(textureLod(uTexMip, uv, 2.5).rgb, vec3(2.2)) * uBloom * 0.45;\n"
  "  return pow(max(col, 0.0), vec3(1.0 / 2.2));\n"
  "}\n"
  "vec3 lcd(vec2 uv) {\n"
  "  vec2 t = uv * uSrc; vec3 c = sampleImg(uv);\n"
  "  vec2 f = fract(t); vec2 sc = uOut / uSrc; vec2 e = clamp(1.2 / sc, 0.0, 0.5);\n"
  "  float g = smoothstep(0.0, e.x, f.x) * smoothstep(0.0, e.x, 1.0 - f.x) * smoothstep(0.0, e.y, f.y) * smoothstep(0.0, e.y, 1.0 - f.y);\n"
  "  return c * mix(1.0, 0.55 + 0.45 * g, uScan) + 0.02;\n"
  "}\n"
  "vec3 composite(vec2 uv) {\n"
  "  vec2 t = uv * uSrc; const mat3 toYiq = mat3(0.299, 0.596, 0.211, 0.587, -0.274, -0.523, 0.114, -0.322, 0.312);\n"
  "  const mat3 toRgb = mat3(1.0, 1.0, 1.0, 0.956, -0.272, -1.106, 0.621, -0.647, 1.703);\n"
  "  vec3 acc = vec3(0.0); float wy = 0.0, wc = 0.0; vec2 accC = vec2(0.0);\n"
  "  for (int k = -3; k <= 3; k++) {\n"
  "    vec3 q = toYiq * bilinear(t + vec2(float(k) * 0.5, 0.0));\n"
  "    float ky = exp(-float(k * k) / 1.5), kc = exp(-float(k * k) / 8.0);\n"
  "    acc.x += q.x * ky; wy += ky; accC += q.yz * kc; wc += kc;\n"
  "  }\n"
  "  vec3 c = toRgb * vec3(acc.x / wy, accC / wc);\n"
  "  float fy = fract(t.y); c *= mix(1.0, 0.75 + 0.25 * sin(3.14159 * fy), uScan);\n"
  "  return c;\n"
  "}\n"
  "vec2 warp(vec2 uv) {\n"
  "  vec2 c = uv * 2.0 - 1.0;\n"
  "  c *= 1.0 + vec2(c.y * c.y, c.x * c.x) * vec2(0.045, 0.065) * uCurv;\n"
  "  return c * 0.5 + 0.5;\n"
  "}\n"
  "void main() {\n"
  "  if (uMode == 1) { oColor = vec4(textureLod(uTexMip, vUv, 5.0).rgb * 0.32, 1.0); return; }\n"
  "  vec2 uv = vUv; float edge = 1.0;\n"
  "  if (uCurv > 0.0 && uShader >= 1 && uShader <= 3) {\n"
  "    uv = warp(uv);\n"
  "    vec2 d = min(uv, 1.0 - uv) * uOut;\n"
  "    edge = clamp(min(d.x, d.y) / 2.0, 0.0, 1.0);\n"
  "    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) { oColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
  "  }\n"
  "  vec3 col;\n"
  "  if (uShader >= 1 && uShader <= 4) col = crt(uv);\n"
  "  else if (uShader == 5) col = lcd(uv);\n"
  "  else if (uShader == 6) col = composite(uv);\n"
  "  else col = sampleImg(uv);\n"
  "  if (uColor == 1) {\n"
  "    col = pow(col, vec3(1.08));\n"
  "    col = mat3(0.92, 0.04, 0.02, 0.07, 0.92, 0.04, 0.01, 0.04, 0.94) * col * 1.04;\n"
  "  }\n"
  "  col = (col - 0.5) * uContrast + 0.5;\n"
  "  col *= uBright;\n"
  "  float l = dot(col, vec3(0.299, 0.587, 0.114));\n"
  "  col = mix(vec3(l), col, uSat);\n"
  "  col = pow(clamp(col, 0.0, 1.0), vec3(1.0 / uGamma));\n"
  "  if (uVig > 0.0) { float v = 16.0 * uv.x * uv.y * (1.0 - uv.x) * (1.0 - uv.y); col *= mix(1.0, pow(clamp(v, 0.0, 1.0), 0.3), uVig); }\n"
  "  oColor = vec4(col * edge, 1.0);\n"
  "}\n";

static const char* kFragOverlay =
  "#version 330 core\n"
  "in vec2 vUv; out vec4 oColor; uniform sampler2D uTex; uniform int uFlip;\n"
  "void main() { oColor = texture(uTex, uFlip == 1 ? vec2(vUv.x, 1.0 - vUv.y) : vUv); }\n";

bool g_videoHeadless;
static GLuint s_prog, s_progOverlay, s_vao;
static GLuint s_tex[2], s_overlayTex, s_mipSampler, s_nearestSampler;
static int s_cur, s_texW, s_texH, s_ovW, s_ovH;
static bool s_haveFrame;

static GLuint compile(GLenum type, const char* src) {
  GLuint sh = glCreateShader(type);
  glShaderSource(sh, 1, &src, NULL);
  glCompileShader(sh);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetShaderInfoLog(sh, sizeof(log), NULL, log);
    SDL_Log("shader compile failed:\n%s", log);
    FILE* f = fopen("shader_errors.txt", "a");
    if (f) { fprintf(f, "%s\n", log); fclose(f); }
    if (!g_videoHeadless) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Strike Series SNES Collection", log, NULL);
  }
  return sh;
}

static GLuint link(const char* vs, const char* fs) {
  GLuint p = glCreateProgram();
  GLuint a = compile(GL_VERTEX_SHADER, vs), b = compile(GL_FRAGMENT_SHADER, fs);
  glAttachShader(p, a);
  glAttachShader(p, b);
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetProgramInfoLog(p, sizeof(log), NULL, log);
    SDL_Log("shader link failed:\n%s", log);
  }
  glDeleteShader(a);
  glDeleteShader(b);
  return p;
}

bool video_init(SDL_Window* win) {
  (void)win;
#define X(t, n) p_##n = (t)SDL_GL_GetProcAddress(#n); if (!p_##n) { SDL_Log("missing GL function " #n); return false; }
  GLFUNCS
#undef X
  s_prog = link(kVert, kFragGame);
  s_progOverlay = link(kVert, kFragOverlay);
  glGenVertexArrays(1, &s_vao);
  glGenTextures(2, s_tex);
  glGenTextures(1, &s_overlayTex);
  glGenSamplers(1, &s_mipSampler);
  glSamplerParameteri(s_mipSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glSamplerParameteri(s_mipSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glSamplerParameteri(s_mipSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(s_mipSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glGenSamplers(1, &s_nearestSampler);
  glSamplerParameteri(s_nearestSampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glSamplerParameteri(s_nearestSampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glSamplerParameteri(s_nearestSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(s_nearestSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return true;
}

void video_shutdown(void) {}

void video_upload_frame(const uint32_t* fb, int stride, int x0, int w, int h) {
  int next = s_cur ^ 1;
  if (w != s_texW || h != s_texH) {
    for (int i = 0; i < 2; i++) {
      glBindTexture(GL_TEXTURE_2D, s_tex[i]);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    s_texW = w; s_texH = h;
    s_haveFrame = false;
  }
  glBindTexture(GL_TEXTURE_2D, s_tex[next]);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, stride);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, x0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, fb);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  if (g_set.border || g_set.bloom) glGenerateMipmap(GL_TEXTURE_2D);
  if (!s_haveFrame) {  // first frame at this size: previous = current
    glBindTexture(GL_TEXTURE_2D, s_tex[s_cur]);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, stride);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, x0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, fb);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  }
  s_cur = next;
  s_haveFrame = true;
}

// smooth scrolling: replace the frame on screen (same size) without making it the "previous" frame
void video_replace_frame(const uint32_t* fb, int stride, int x0, int w, int h) {
  if (w != s_texW || h != s_texH || !s_haveFrame) return;
  glBindTexture(GL_TEXTURE_2D, s_tex[s_cur]);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, stride);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, x0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, fb);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  if (g_set.border || g_set.bloom) glGenerateMipmap(GL_TEXTURE_2D);
}

// test helper: draw into an offscreen w*h target and read it back as XRGB (top row first)
bool video_render_offscreen(int w, int h, uint32_t* out) {
  GLuint fbo, tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  video_draw(w, h, false, NULL, 0, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  for (int y = 0; y < h; y++) glReadPixels(0, h - 1 - y, w, 1, GL_BGRA, GL_UNSIGNED_BYTE, out + (size_t)y * w);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteTextures(1, &tex);
  return glGetError() == GL_NO_ERROR;
}

// widescreen target shape: 16:9 or 16:10 (setting)
static double wide_ratio(void) { return g_set.wide1610 ? 16.0 / 10.0 : 16.0 / 9.0; }

int video_ext_for_mode(int wsMode, int aspectMode) {
  if (wsMode != WS_EXTEND) return 0;
  double par = aspectMode == ASPECT_4_3 ? 8.0 / 7.0 : 1.0;
  int w = (int)(wide_ratio() * 224.0 / par + 0.5);
  int ext = ((w - 256) / 2 + 1) & ~1;
  if (ext < 0) ext = 0;
  if (ext > 112) ext = 112;
  return ext;
}

VideoRect video_game_rect(int winW, int winH, int srcW, int srcH) {
  VideoRect r = {0, 0, winW, winH};
  if (srcW <= 0 || srcH <= 0) return r;
  int ws = ws_effective();
  if (g_set.aspect == ASPECT_STRETCH && ws != WS_STRETCH && ws != WS_ZOOM) return r;
  double par = g_set.aspect == ASPECT_SQUARE ? 1.0 : 8.0 / 7.0;
  double aspect = srcW * par / srcH;
  if (ws == WS_STRETCH) aspect = wide_ratio();
  double h = winH, w = h * aspect;
  if (ws == WS_ZOOM) {
    // fill a 16:9 area edge to edge; the top and bottom of the picture are cropped
    double tw = winW, th = winH;
    if (tw / th > wide_ratio()) tw = th * wide_ratio();
    w = tw;
    h = w / aspect;
  } else {
    if (w > winW) { w = winW; h = w / aspect; }
    if (g_set.integerScale) {
      int sc = (int)(h / srcH);
      if (sc >= 1) {
        h = sc * srcH;
        w = h * aspect;
        if (w > winW) { w = winW; }
      }
    }
  }
  r.w = (int)(w + 0.5);
  r.h = (int)(h + 0.5);
  r.x = (winW - r.w) / 2;
  r.y = (winH - r.h) / 2;
  return r;
}

static float s_blendOverride = -1;
void video_set_blend_override(float b) { s_blendOverride = b; }

static GLuint s_ssFbo, s_ssTex;
static int s_ssW, s_ssH;

static void draw_scene(int winW, int winH, bool black);
#define draw_overlay video_draw_overlay

void video_draw(int winW, int winH, bool black, const uint32_t* overlay, int ow, int oh) {
  static const int kResH[RES_MODES] = {0, 1080, 1440, 2160};
  int rh = kResH[g_set.renderRes];
  if (rh && rh != winH && winH > 0) {
    // supersampling: draw the picture at the chosen resolution, then scale it to the window
    int rw = (int)((double)rh * winW / winH + 0.5);
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);  // read before binding our own target
    if (rw != s_ssW || rh != s_ssH) {
      if (!s_ssFbo) { glGenFramebuffers(1, &s_ssFbo); glGenTextures(1, &s_ssTex); }
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, s_ssTex);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rw, rh, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glBindFramebuffer(GL_FRAMEBUFFER, s_ssFbo);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_ssTex, 0);
      s_ssW = rw; s_ssH = rh;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, s_ssFbo);
    draw_scene(rw, rh, black);
    // scale to the window with the GPU's framebuffer blit (linear filtering)
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s_ssFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(0, 0, winW, winH);
    glBlitFramebuffer(0, 0, rw, rh, 0, 0, winW, winH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
  } else {
    draw_scene(winW, winH, black);
  }
  draw_overlay(winW, winH, overlay, ow, oh);
}

static void draw_scene(int winW, int winH, bool black) {
  glDisable(GL_BLEND);
  glViewport(0, 0, winW, winH);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glBindVertexArray(s_vao);

  if (!black && s_haveFrame) {
    glUseProgram(s_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_tex[s_cur]);
    glBindSampler(0, s_nearestSampler);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, s_tex[s_cur]);
    glBindSampler(1, s_mipSampler);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, s_tex[s_cur ^ 1]);
    glBindSampler(2, s_nearestSampler);
    glUniform1i(glGetUniformLocation(s_prog, "uTex"), 0);
    glUniform1i(glGetUniformLocation(s_prog, "uTexMip"), 1);
    glUniform1i(glGetUniformLocation(s_prog, "uPrev"), 2);
    VideoRect r = video_game_rect(winW, winH, s_texW, s_texH);
    if (g_set.border && (r.w < winW - 2 || r.h < winH - 2)) {
      glUniform1i(glGetUniformLocation(s_prog, "uMode"), 1);
      glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glViewport(r.x, winH - r.y - r.h, r.w, r.h);
    glUniform1i(glGetUniformLocation(s_prog, "uMode"), 0);
    glUniform2f(glGetUniformLocation(s_prog, "uSrc"), (float)s_texW, (float)s_texH);
    glUniform2f(glGetUniformLocation(s_prog, "uOut"), (float)r.w, (float)r.h);
    glUniform1i(glGetUniformLocation(s_prog, "uFilter"), g_set.filter);
    glUniform1i(glGetUniformLocation(s_prog, "uShader"), g_set.shader);
    glUniform1i(glGetUniformLocation(s_prog, "uColor"), g_set.colorCorrect);
    bool crt = g_set.shader != SH_CLEAN;
    glUniform1f(glGetUniformLocation(s_prog, "uScan"), crt ? g_set.scanlines / 100.0f : 0.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uMask"), g_set.mask / 100.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uCurv"), g_set.curvature / 100.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uBloom"), crt ? g_set.bloom / 100.0f : 0.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uVig"), g_set.vignette / 100.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uBlend"), s_blendOverride >= 0 ? s_blendOverride : g_set.frameBlend / 100.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uBright"), g_set.brightness / 100.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uContrast"), g_set.contrast / 100.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uSat"), g_set.saturation / 100.0f);
    glUniform1f(glGetUniformLocation(s_prog, "uGamma"), g_set.gamma / 100.0f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
}

void video_draw_overlay(int winW, int winH, const uint32_t* overlay, int ow, int oh) {
  if (overlay) {
    glBindVertexArray(s_vao);
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0, 0);
    glBindTexture(GL_TEXTURE_2D, s_overlayTex);
    if (ow != s_ovW || oh != s_ovH) {
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, ow, oh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      s_ovW = ow; s_ovH = oh;
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, ow, oh, GL_RGBA, GL_UNSIGNED_BYTE, overlay);
    // fit the overlay canvas (keeping its aspect) into the window
    double sc = fmin((double)winW / ow, (double)winH / oh);
    int w = (int)(ow * sc), h = (int)(oh * sc);
    glViewport((winW - w) / 2, (winH - h) / 2, w, h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(s_progOverlay);
    glUniform1i(glGetUniformLocation(s_progOverlay, "uTex"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
  }
}
