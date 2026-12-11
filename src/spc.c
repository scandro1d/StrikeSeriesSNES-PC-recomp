// Sound: the SPC700 sound CPU (interpreted: it runs the music driver the game uploads at boot) and
// the S-DSP (8 BRR sample voices with ADSR / GAIN envelopes, gaussian interpolation, noise, pitch
// modulation and echo with an 8-tap FIR filter). The SPC700 is run lazily: whenever the main CPU
// touches an APU port, and at the end of each frame, it catches up to the main CPU's time.
#include <string.h>
#include <math.h>
#include "snes.h"

int g_spcVoiceMask = 0xff;

#define S g_m.spc
#define D g_m.spc.dsp

static const uint8_t kIpl[64] = {
  0xCD, 0xEF, 0xBD, 0xE8, 0x00, 0xC6, 0x1D, 0xD0, 0xFC, 0x8F, 0xAA, 0xF4, 0x8F, 0xBB, 0xF5, 0x78,
  0xCC, 0xF4, 0xD0, 0xFB, 0x2F, 0x19, 0xEB, 0xF4, 0xD0, 0xFC, 0x7E, 0xF4, 0xD0, 0x0B, 0xE4, 0xF5,
  0xCB, 0xF4, 0xD7, 0x00, 0xFC, 0xD0, 0xF3, 0xAB, 0x01, 0x10, 0xEF, 0x7E, 0xF4, 0x10, 0xEB, 0xBA,
  0xF6, 0xDA, 0x00, 0xBA, 0xF4, 0xC4, 0xF4, 0xDD, 0x5D, 0xD0, 0xDB, 0x1F, 0x00, 0x00, 0xC0, 0xFF};

static const uint8_t kCycles[256] = {
  2,8,4,5,3,4,3,6,2,6,5,4,5,4,6,8, 2,8,4,5,4,5,5,6,5,5,6,5,2,2,4,6,
  2,8,4,5,3,4,3,6,2,6,5,4,5,4,5,4, 2,8,4,5,4,5,5,6,5,5,6,5,2,2,3,8,
  2,8,4,5,3,4,3,6,2,6,4,4,5,4,6,6, 2,8,4,5,4,5,5,6,5,5,4,5,2,2,4,3,
  2,8,4,5,3,4,3,6,2,6,4,4,5,4,5,5, 2,8,4,5,4,5,5,6,5,5,5,5,2,2,3,6,
  2,8,4,5,3,4,3,6,2,6,5,4,5,2,4,5, 2,8,4,5,4,5,5,6,5,5,5,5,2,2,12,5,
  3,8,4,5,3,4,3,6,2,6,4,4,5,2,4,4, 2,8,4,5,4,5,5,6,5,5,5,5,2,2,3,4,
  3,8,4,5,4,5,4,7,2,5,6,4,5,2,4,9, 2,8,4,5,5,6,6,7,4,5,5,5,2,2,6,3,
  2,8,4,5,3,4,3,6,2,4,5,3,4,3,4,3, 2,8,4,5,4,5,5,6,3,4,5,4,2,2,4,3};

static const int64_t kMasterHz = 21477272;
static const int64_t kSpcHz = 1024000;

// ------------------------------------------------------------------ DSP tables
static int16_t s_gauss[512];
static bool s_tables;
static const int kRates[32] = {0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80,
                               64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1};
static const int kRateOffset[32] = {1, 0, 1040, 536, 0, 1040, 536, 0, 1040, 536, 0, 1040, 536, 0, 1040, 536,
                                    0, 1040, 536, 0, 1040, 536, 0, 1040, 536, 0, 1040, 536, 0, 1040, 0, 0};

static void make_tables(void) {
  // gaussian interpolation kernel: gauss[j] = K((511 - j) / 256), the four taps summing to ~2048
  double k[512], norm = 0;
  for (int j = 0; j < 512; j++) { double d = (511 - j) / 256.0; k[j] = exp(-d * d * 1.25); }
  norm = k[255] + k[511] + k[256] + k[0];
  for (int j = 0; j < 512; j++) s_gauss[j] = (int16_t)(k[j] * 2048.0 / norm + 0.5);
  s_tables = true;
}

// ------------------------------------------------------------------ output buffer (32 kHz stereo)
#define OUT_CAP 16384
static int16_t s_out[OUT_CAP * 2];
static int s_outCount;
static double s_resamplePos;

void spc_drop_samples(void) { s_outCount = 0; s_resamplePos = 0; }

int spc_take_samples(int16_t* stereo, int maxFrames, double outRate) {
  double step = 32000.0 / outRate;
  int n = 0;
  while (n < maxFrames && s_resamplePos + 1 < s_outCount) {
    int i = (int)s_resamplePos;
    double f = s_resamplePos - i;
    for (int c = 0; c < 2; c++) {
      double v = s_out[i * 2 + c] * (1 - f) + s_out[(i + 1) * 2 + c] * f;
      stereo[n * 2 + c] = (int16_t)v;
    }
    n++;
    s_resamplePos += step;
  }
  int used = (int)s_resamplePos;
  if (used > 0) {
    memmove(s_out, s_out + used * 2, (size_t)(s_outCount - used) * 4);
    s_outCount -= used;
    s_resamplePos -= used;
  }
  return n;
}

// ------------------------------------------------------------------ DSP
static inline int clamp16(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }
#define VREG(v, r) D.reg[((v) << 4) | (r)]

static uint8_t dsp_read(uint8_t a) { return D.reg[a & 0x7f]; }

static void dsp_write(uint8_t a, uint8_t v) {
  if (a >= 0x80) return;
  D.reg[a] = v;
  if (a == 0x4c) D.konLatch |= v;
  else if (a == 0x7c) D.reg[0x7c] = 0;  // writing ENDX clears it
}

static void voice_start(int v) {
  uint16_t dir = (uint16_t)(D.reg[0x5d] << 8) + VREG(v, 4) * 4;
  D.v[v].brrAddr = S.ram[dir] | S.ram[(uint16_t)(dir + 1)] << 8;
  D.v[v].brrOff = 0;
  memset(D.v[v].buf, 0, sizeof(D.v[v].buf));
  D.v[v].bufPos = 0;
  D.v[v].pitchCounter = 0;
  D.v[v].env = 0;
  D.v[v].hiddenEnv = 0;
  D.v[v].envMode = 0;
  D.v[v].keyOnDelay = 5;
  D.reg[0x7c] &= (uint8_t)~(1 << v);
}

// next sample of a voice's BRR stream
static int brr_next(int v) {
  int a = D.v[v].brrAddr & 0xffff;
  uint8_t hdr = S.ram[a];
  uint8_t byte = S.ram[(a + 1 + (D.v[v].brrOff >> 1)) & 0xffff];
  int nib = (D.v[v].brrOff & 1) ? (byte & 0x0f) : (byte >> 4);
  int s = (int)(int8_t)(nib << 4) >> 4;
  int shift = hdr >> 4, filter = hdr & 0x0c;
  s = (s << shift) >> 1;
  if (shift >= 0xd) s = s < 0 ? -2048 : 0;
  int16_t* b = D.v[v].buf;
  int p = D.v[v].bufPos;
  int p1 = b[(p + 11) % 12], p2 = b[(p + 10) % 12] >> 1;
  if (filter >= 8) {
    s += p1;
    s -= p2;
    if (filter == 8) { s += p2 >> 4; s += (p1 * -3) >> 6; }
    else { s += (p1 * -13) >> 7; s += (p2 * 3) >> 4; }
  } else if (filter) {
    s += p1 >> 1;
    s += (-p1) >> 5;
  }
  s = clamp16(s);
  s = (int16_t)(s * 2);
  b[p] = (int16_t)s;
  D.v[v].bufPos = (p + 1) % 12;
  if (++D.v[v].brrOff == 16) {
    D.v[v].brrOff = 0;
    if (hdr & 1) {
      D.reg[0x7c] |= (uint8_t)(1 << v);
      if (hdr & 2) {
        uint16_t dir = (uint16_t)(D.reg[0x5d] << 8) + VREG(v, 4) * 4;
        D.v[v].brrAddr = S.ram[(uint16_t)(dir + 2)] | S.ram[(uint16_t)(dir + 3)] << 8;
      } else {
        D.v[v].envMode = 3;
        D.v[v].env = 0;
      }
    } else {
      D.v[v].brrAddr = (D.v[v].brrAddr + 9) & 0xffff;
    }
  }
  return s;
}

static inline bool rate_fires(int rate) {
  if (!rate) return false;
  return (D.counter + kRateOffset[rate]) % kRates[rate] == 0;
}

static void envelope(int v) {
  int env = D.v[v].env;
  uint8_t adsr1 = VREG(v, 5), adsr2 = VREG(v, 6), gain = VREG(v, 7);
  if (D.v[v].envMode == 3) {
    env -= 8;
    if (env < 0) env = 0;
    D.v[v].env = env;
    return;
  }
  int rate, mode = D.v[v].envMode;
  if (adsr1 & 0x80) {
    if (mode == 0) {
      rate = (adsr1 & 0x0f) * 2 + 1;
      if (rate_fires(rate)) env += rate == 31 ? 1024 : 32;
    } else if (mode == 1) {
      rate = ((adsr1 >> 4) & 7) * 2 + 16;
      if (rate_fires(rate)) env -= ((env - 1) >> 8) + 1;
    } else {
      rate = adsr2 & 0x1f;
      if (rate_fires(rate)) env -= ((env - 1) >> 8) + 1;
    }
  } else if (!(gain & 0x80)) {
    env = (gain & 0x7f) << 4;
  } else {
    rate = gain & 0x1f;
    if (rate_fires(rate)) {
      switch ((gain >> 5) & 3) {
        case 0: env -= 32; break;
        case 1: env -= ((env - 1) >> 8) + 1; break;
        case 2: env += 32; break;
        default: env += D.v[v].hiddenEnv < 0x600 ? 32 : 8; break;
      }
    }
  }
  if (mode == 1 && (adsr1 & 0x80) && (env >> 8) == (adsr2 >> 5)) D.v[v].envMode = 2;
  if (env > 0x7ff) {
    env = 0x7ff;
    if (mode == 0) D.v[v].envMode = 1;
  }
  if (env < 0) env = 0;
  D.v[v].hiddenEnv = env;
  D.v[v].env = env;
}

static void dsp_sample(void) {
  if (!s_tables) make_tables();
  D.everyOther ^= 1;
  if (D.everyOther) {
    uint8_t kon = D.konLatch;
    D.konLatch = 0;
    for (int v = 0; v < 8; v++) {
      if (kon & (1 << v)) voice_start(v);
      else if (D.reg[0x5c] & (1 << v)) D.v[v].envMode = 3;
    }
  }
  if (D.reg[0x6c] & 0x80) {  // soft reset: all voices off
    for (int v = 0; v < 8; v++) { D.v[v].envMode = 3; D.v[v].env = 0; }
  }
  // noise
  int nrate = D.reg[0x6c] & 0x1f;
  if (rate_fires(nrate)) {
    int n = D.noise ? D.noise : 0x4000;
    D.noise = (n >> 1) | (((n << 14) ^ (n << 13)) & 0x4000);
  }
  int mainL = 0, mainR = 0, echoL = 0, echoR = 0;
  int prevOut = 0;
  for (int v = 0; v < 8; v++) {
    int out = 0;
    if (D.v[v].keyOnDelay > 0) {
      D.v[v].keyOnDelay--;
      if (!D.v[v].keyOnDelay) {
        // prime the interpolation with the first samples of the stream
        for (int i = 0; i < 3; i++) brr_next(v);
      }
    } else {
      int pitch = (VREG(v, 2) | VREG(v, 3) << 8) & 0x3fff;
      if (v > 0 && (D.reg[0x2d] & (1 << v))) {
        pitch += ((prevOut >> 5) * pitch) >> 10;
        if (pitch < 0) pitch = 0;
        if (pitch > 0x3fff) pitch = 0x3fff;
      }
      // gaussian interpolation of the last four samples
      int16_t* b = D.v[v].buf;
      int p = D.v[v].bufPos;
      int in0 = b[(p + 8) % 12], in1 = b[(p + 9) % 12], in2 = b[(p + 10) % 12], in3 = b[(p + 11) % 12];
      int off = (D.v[v].pitchCounter >> 4) & 0xff;
      int s = (s_gauss[255 - off] * in0) >> 11;
      s += (s_gauss[511 - off] * in1) >> 11;
      s += (s_gauss[256 + off] * in2) >> 11;
      s = (int16_t)s;
      s += (s_gauss[off] * in3) >> 11;
      s = clamp16(s) & ~1;
      if (D.reg[0x3d] & (1 << v)) s = (int16_t)(D.noise << 1);
      envelope(v);
      out = ((s * D.v[v].env) >> 11) & ~1;
      D.v[v].pitchCounter += pitch;
      while (D.v[v].pitchCounter >= 0x1000) {
        D.v[v].pitchCounter -= 0x1000;
        brr_next(v);
      }
    }
    D.v[v].out = out;
    prevOut = out;
    VREG(v, 8) = (uint8_t)(D.v[v].env >> 4);
    VREG(v, 9) = (uint8_t)(out >> 8);
    int l = (out * (int8_t)VREG(v, 0)) >> 7, r = (out * (int8_t)VREG(v, 1)) >> 7;
    if (!(g_spcVoiceMask & (1 << v))) l = r = 0;   // test runs: record chosen voices only
    mainL = clamp16(mainL + l);
    mainR = clamp16(mainR + r);
    if (D.reg[0x4d] & (1 << v)) { echoL = clamp16(echoL + l); echoR = clamp16(echoR + r); }
  }
  D.counter = (D.counter + 1) % 30720;

  // echo: read the buffer, FIR filter, feedback
  uint16_t ea = (uint16_t)((D.reg[0x6d] << 8) + D.echoPos);
  int inL = (int16_t)(S.ram[ea] | S.ram[(uint16_t)(ea + 1)] << 8) >> 1;
  int inR = (int16_t)(S.ram[(uint16_t)(ea + 2)] | S.ram[(uint16_t)(ea + 3)] << 8) >> 1;
  D.echoHistPos = (D.echoHistPos + 1) & 7;
  D.echoHist[D.echoHistPos][0] = (int16_t)inL;
  D.echoHist[D.echoHistPos][1] = (int16_t)inR;
  int fir[2] = {0, 0};
  for (int c = 0; c < 2; c++) {
    int sum = 0;
    for (int i = 0; i < 7; i++) sum += (D.echoHist[(D.echoHistPos + 1 + i) & 7][c] * (int8_t)D.reg[(i << 4) | 0x0f]) >> 6;
    sum = (int16_t)sum;
    sum += (D.echoHist[D.echoHistPos][c] * (int8_t)D.reg[0x7f]) >> 6;
    fir[c] = clamp16(sum) & ~1;
  }
  int outL = clamp16(((mainL * (int8_t)D.reg[0x0c]) >> 7) + ((fir[0] * (int8_t)D.reg[0x2c]) >> 7));
  int outR = clamp16(((mainR * (int8_t)D.reg[0x1c]) >> 7) + ((fir[1] * (int8_t)D.reg[0x3c]) >> 7));
  if (D.reg[0x6c] & 0x40) outL = outR = 0;
  if (!(D.reg[0x6c] & 0x20)) {
    int wl = clamp16(echoL + (int16_t)((fir[0] * (int8_t)D.reg[0x0d]) >> 7)) & ~1;
    int wr = clamp16(echoR + (int16_t)((fir[1] * (int8_t)D.reg[0x0d]) >> 7)) & ~1;
    S.ram[ea] = (uint8_t)wl; S.ram[(uint16_t)(ea + 1)] = (uint8_t)(wl >> 8);
    S.ram[(uint16_t)(ea + 2)] = (uint8_t)wr; S.ram[(uint16_t)(ea + 3)] = (uint8_t)(wr >> 8);
  }
  if (D.echoPos == 0) D.echoLen = (D.reg[0x7d] & 0x0f) ? (D.reg[0x7d] & 0x0f) * 0x800 : 4;
  D.echoPos += 4;
  if (D.echoPos >= D.echoLen) D.echoPos = 0;

  if (s_outCount < OUT_CAP) {
    s_out[s_outCount * 2] = (int16_t)outL;
    s_out[s_outCount * 2 + 1] = (int16_t)outR;
    s_outCount++;
  }
}

// ------------------------------------------------------------------ SPC700 memory
static uint8_t rd(uint16_t a) {
  if (a >= 0xf0 && a < 0x100) {
    switch (a) {
      case 0xf2: return S.dspAddr;
      case 0xf3: return dsp_read(S.dspAddr);
      case 0xf4: case 0xf5: case 0xf6: case 0xf7: return S.inPort[a - 0xf4];
      case 0xfd: case 0xfe: case 0xff: { uint8_t r = S.timerOut[a - 0xfd]; S.timerOut[a - 0xfd] = 0; return r; }
      case 0xf8: case 0xf9: return S.ram[a];
      default: return 0;
    }
  }
  if (a >= 0xffc0 && (S.control & 0x80)) return kIpl[a - 0xffc0];
  return S.ram[a];
}

static void wr(uint16_t a, uint8_t v) {
  if (a >= 0xf0 && a < 0x100) {
    switch (a) {
      case 0xf1:
        for (int t = 0; t < 3; t++) {
          if ((v & (1 << t)) && !(S.control & (1 << t))) { S.timerCnt[t] = 0; S.timerOut[t] = 0; }
          S.timerEnable[t] = (v >> t) & 1;
        }
        if (v & 0x10) S.inPort[0] = S.inPort[1] = 0;
        if (v & 0x20) S.inPort[2] = S.inPort[3] = 0;
        S.control = v;
        break;
      case 0xf2: S.dspAddr = v; break;
      case 0xf3: dsp_write(S.dspAddr, v); break;
      case 0xf4: case 0xf5: case 0xf6: case 0xf7: S.outPort[a - 0xf4] = v; break;
      case 0xfa: case 0xfb: case 0xfc: S.timerTarget[a - 0xfa] = v; break;
      default: break;
    }
  }
  S.ram[a] = v;
}

static void timers(int cyc) {
  static const int kPeriod[3] = {128, 128, 16};
  for (int t = 0; t < 3; t++) {
    S.timerDiv[t] += cyc;
    while (S.timerDiv[t] >= kPeriod[t]) {
      S.timerDiv[t] -= kPeriod[t];
      if (!S.timerEnable[t]) continue;
      int target = S.timerTarget[t] ? S.timerTarget[t] : 256;
      if (++S.timerCnt[t] >= target) {
        S.timerCnt[t] = 0;
        S.timerOut[t] = (S.timerOut[t] + 1) & 15;
      }
    }
  }
}

// ------------------------------------------------------------------ SPC700 CPU
enum { FN = 0x80, FV = 0x40, FP = 0x20, FB = 0x10, FH = 0x08, FI = 0x04, FZ = 0x02, FC = 0x01 };
static inline uint8_t f8(void) { return rd(S.pc++); }
static inline uint16_t f16(void) { uint8_t l = f8(); return (uint16_t)(l | f8() << 8); }
static inline uint16_t dpa(uint8_t o) { return (uint16_t)(((S.psw & FP) ? 0x100 : 0) | o); }
static inline void nz(uint8_t v) { S.psw = (uint8_t)((S.psw & ~(FN | FZ)) | (v & 0x80) | (v ? 0 : FZ)); }
static inline void setf(uint8_t f, int on) { S.psw = on ? (S.psw | f) : (S.psw & ~f); }
static inline void push(uint8_t v) { S.ram[0x100 | S.sp--] = v; }
static inline uint8_t pop(void) { return S.ram[0x100 | ++S.sp]; }
static inline uint16_t rd16dp(uint8_t o) { return (uint16_t)(rd(dpa(o)) | rd(dpa((uint8_t)(o + 1))) << 8); }

static uint8_t adc(uint8_t a, uint8_t b) {
  int r = a + b + (S.psw & FC);
  setf(FV, (~(a ^ b) & (a ^ r)) & 0x80);
  setf(FH, (a ^ b ^ r) & 0x10);
  setf(FC, r > 0xff);
  nz((uint8_t)r);
  return (uint8_t)r;
}
static uint8_t alu(int g, uint8_t a, uint8_t b) {
  switch (g) {
    case 0: a |= b; nz(a); return a;
    case 1: a &= b; nz(a); return a;
    case 2: a ^= b; nz(a); return a;
    case 3: setf(FC, a >= b); nz((uint8_t)(a - b)); return a;
    case 4: return adc(a, b);
    default: return adc(a, (uint8_t)~b);
  }
}
static int s_extra;  // extra cycles of the instruction running (branch taken)
static inline void branch(bool c) {
  int8_t r = (int8_t)f8();
  if (c) { S.pc = (uint16_t)(S.pc + r); s_extra += 2; }
}
static uint8_t shift(int kind, uint8_t v) {
  int c;
  switch (kind) {
    case 0: setf(FC, v & 0x80); v = (uint8_t)(v << 1); break;                                  // ASL
    case 1: c = S.psw & FC; setf(FC, v & 0x80); v = (uint8_t)((v << 1) | c); break;            // ROL
    case 2: setf(FC, v & 1); v >>= 1; break;                                                    // LSR
    default: c = S.psw & FC; setf(FC, v & 1); v = (uint8_t)((v >> 1) | (c << 7)); break;       // ROR
  }
  nz(v);
  return v;
}

static int spc_step(void) {
  uint8_t op = f8();
  int cyc = kCycles[op];
  s_extra = 0;
  uint8_t lo = op & 0x0f, hi = op >> 4;
  // ALU groups: OR AND EOR CMP ADC SBC in columns 4-9 and 14-19
  if (hi < 0x0c && (lo >= 4 && lo <= 9) && op != 0x8d) {
    int g = hi >> 1;
    if (g >= 6) goto special;
    if (!(hi & 1)) {
      uint8_t b; uint16_t a;
      switch (lo) {
        case 4: b = rd(dpa(f8())); break;
        case 5: b = rd(f16()); break;
        case 6: b = rd(dpa(S.x)); break;
        case 7: { uint8_t o = f8(); a = rd16dp((uint8_t)(o + S.x)); b = rd(a); break; }
        case 8: b = f8(); break;
        default: {  // dp, dp
          uint8_t src = rd(dpa(f8()));
          uint16_t dst = dpa(f8());
          uint8_t r = alu(g, rd(dst), src);
          if (g != 3) wr(dst, r);
          return cyc;
        }
      }
      uint8_t r = alu(g, S.a, b);
      if (g != 3) S.a = r;
      return cyc;
    } else {
      uint8_t b; uint16_t a;
      switch (lo) {
        case 4: b = rd(dpa((uint8_t)(f8() + S.x))); break;
        case 5: b = rd((uint16_t)(f16() + S.x)); break;
        case 6: b = rd((uint16_t)(f16() + S.y)); break;
        case 7: { uint8_t o = f8(); a = (uint16_t)(rd16dp(o) + S.y); b = rd(a); break; }
        case 8: {  // dp, #imm
          uint8_t imm = f8();
          uint16_t dst = dpa(f8());
          uint8_t r = alu(g, rd(dst), imm);
          if (g != 3) wr(dst, r);
          return cyc;
        }
        default: {  // (X), (Y)
          uint8_t src = rd(dpa(S.y));
          uint16_t dst = dpa(S.x);
          uint8_t r = alu(g, rd(dst), src);
          if (g != 3) wr(dst, r);
          return cyc;
        }
      }
      uint8_t r = alu(g, S.a, b);
      if (g != 3) S.a = r;
      return cyc;
    }
  }
special:
  if (lo == 1) {  // TCALL n
    push((uint8_t)(S.pc >> 8)); push((uint8_t)S.pc);
    uint16_t v = (uint16_t)(0xffde - 2 * hi);
    S.pc = (uint16_t)(rd(v) | rd((uint16_t)(v + 1)) << 8);
    return cyc;
  }
  if (lo == 2) {  // SET1 / CLR1 d.b
    uint16_t a = dpa(f8());
    uint8_t bit = (uint8_t)(1 << (hi >> 1));
    uint8_t v = rd(a);
    wr(a, (hi & 1) ? (uint8_t)(v & ~bit) : (uint8_t)(v | bit));
    return cyc;
  }
  if (lo == 3) {  // BBS / BBC d.b, rel
    uint8_t v = rd(dpa(f8()));
    bool set = (v >> (hi >> 1)) & 1;
    branch((hi & 1) ? !set : set);
    return cyc + s_extra;
  }
  switch (op) {
    case 0x00: break;  // NOP
    case 0x10: branch(!(S.psw & FN)); break;
    case 0x30: branch(S.psw & FN); break;
    case 0x50: branch(!(S.psw & FV)); break;
    case 0x70: branch(S.psw & FV); break;
    case 0x90: branch(!(S.psw & FC)); break;
    case 0xb0: branch(S.psw & FC); break;
    case 0xd0: branch(!(S.psw & FZ)); break;
    case 0xf0: branch(S.psw & FZ); break;
    case 0x2f: { int8_t r = (int8_t)f8(); S.pc = (uint16_t)(S.pc + r); break; }  // BRA
    case 0x20: S.psw &= ~FP; break;
    case 0x40: S.psw |= FP; break;
    case 0x60: S.psw &= ~FC; break;
    case 0x80: S.psw |= FC; break;
    case 0xa0: S.psw |= FI; break;
    case 0xc0: S.psw &= ~FI; break;
    case 0xe0: S.psw &= ~(FV | FH); break;
    case 0xed: S.psw ^= FC; break;
    // OR1 / AND1 / EOR1 / MOV1 / NOT1
    case 0x0a: case 0x2a: case 0x4a: case 0x6a: case 0x8a: case 0xaa: case 0xca: case 0xea: {
      uint16_t w = f16(), a = w & 0x1fff;
      int bit = w >> 13;
      int m = (rd(a) >> bit) & 1, c = S.psw & FC;
      switch (op) {
        case 0x0a: setf(FC, c | m); break;
        case 0x2a: setf(FC, c | !m); break;
        case 0x4a: setf(FC, c & m); break;
        case 0x6a: setf(FC, c & !m); break;
        case 0x8a: setf(FC, c ^ m); break;
        case 0xaa: setf(FC, m); break;
        case 0xca: { uint8_t v = rd(a); wr(a, c ? (uint8_t)(v | (1 << bit)) : (uint8_t)(v & ~(1 << bit))); break; }
        default: wr(a, (uint8_t)(rd(a) ^ (1 << bit))); break;
      }
      break;
    }
    // shifts / inc / dec
    case 0x0b: case 0x2b: case 0x4b: case 0x6b: { uint16_t a = dpa(f8()); wr(a, shift((op >> 5) == 0 ? 0 : (op >> 5) == 1 ? 1 : (op >> 5) == 2 ? 2 : 3, rd(a))); break; }
    case 0x0c: case 0x2c: case 0x4c: case 0x6c: { uint16_t a = f16(); wr(a, shift(op >> 5, rd(a))); break; }
    case 0x1b: case 0x3b: case 0x5b: case 0x7b: { uint16_t a = dpa((uint8_t)(f8() + S.x)); wr(a, shift(op >> 5, rd(a))); break; }
    case 0x1c: case 0x3c: case 0x5c: case 0x7c: S.a = shift(op >> 5, S.a); break;
    case 0x8b: { uint16_t a = dpa(f8()); uint8_t v = (uint8_t)(rd(a) - 1); nz(v); wr(a, v); break; }
    case 0x8c: { uint16_t a = f16(); uint8_t v = (uint8_t)(rd(a) - 1); nz(v); wr(a, v); break; }
    case 0x9b: { uint16_t a = dpa((uint8_t)(f8() + S.x)); uint8_t v = (uint8_t)(rd(a) - 1); nz(v); wr(a, v); break; }
    case 0xab: { uint16_t a = dpa(f8()); uint8_t v = (uint8_t)(rd(a) + 1); nz(v); wr(a, v); break; }
    case 0xac: { uint16_t a = f16(); uint8_t v = (uint8_t)(rd(a) + 1); nz(v); wr(a, v); break; }
    case 0xbb: { uint16_t a = dpa((uint8_t)(f8() + S.x)); uint8_t v = (uint8_t)(rd(a) + 1); nz(v); wr(a, v); break; }
    case 0x9c: S.a--; nz(S.a); break;
    case 0xbc: S.a++; nz(S.a); break;
    case 0x1d: S.x--; nz(S.x); break;
    case 0x3d: S.x++; nz(S.x); break;
    case 0xdc: S.y--; nz(S.y); break;
    case 0xfc: S.y++; nz(S.y); break;
    // compares with X / Y
    case 0x1e: { uint8_t b = rd(f16()); setf(FC, S.x >= b); nz((uint8_t)(S.x - b)); break; }
    case 0x3e: { uint8_t b = rd(dpa(f8())); setf(FC, S.x >= b); nz((uint8_t)(S.x - b)); break; }
    case 0xc8: { uint8_t b = f8(); setf(FC, S.x >= b); nz((uint8_t)(S.x - b)); break; }
    case 0x5e: { uint8_t b = rd(f16()); setf(FC, S.y >= b); nz((uint8_t)(S.y - b)); break; }
    case 0x7e: { uint8_t b = rd(dpa(f8())); setf(FC, S.y >= b); nz((uint8_t)(S.y - b)); break; }
    case 0xad: { uint8_t b = f8(); setf(FC, S.y >= b); nz((uint8_t)(S.y - b)); break; }
    // stack
    case 0x0d: push(S.psw); break;
    case 0x2d: push(S.a); break;
    case 0x4d: push(S.x); break;
    case 0x6d: push(S.y); break;
    case 0x8e: S.psw = pop(); break;
    case 0xae: S.a = pop(); break;
    case 0xce: S.x = pop(); break;
    case 0xee: S.y = pop(); break;
    // bit test-and-set / clear
    case 0x0e: case 0x4e: { uint16_t a = f16(); uint8_t v = rd(a); nz((uint8_t)(S.a - v)); wr(a, op == 0x0e ? (uint8_t)(v | S.a) : (uint8_t)(v & ~S.a)); break; }
    // jumps / calls
    case 0x0f: {  // BRK
      push((uint8_t)(S.pc >> 8)); push((uint8_t)S.pc); push(S.psw);
      S.psw = (uint8_t)((S.psw | FB) & ~FI);
      S.pc = (uint16_t)(rd(0xffde) | rd(0xffdf) << 8);
      break;
    }
    case 0x1f: { uint16_t a = (uint16_t)(f16() + S.x); S.pc = (uint16_t)(rd(a) | rd((uint16_t)(a + 1)) << 8); break; }
    case 0x3f: { uint16_t a = f16(); push((uint8_t)(S.pc >> 8)); push((uint8_t)S.pc); S.pc = a; break; }
    case 0x4f: { uint8_t u = f8(); push((uint8_t)(S.pc >> 8)); push((uint8_t)S.pc); S.pc = (uint16_t)(0xff00 | u); break; }
    case 0x5f: S.pc = f16(); break;
    case 0x6f: { uint8_t l = pop(); S.pc = (uint16_t)(l | pop() << 8); break; }
    case 0x7f: { S.psw = pop(); uint8_t l = pop(); S.pc = (uint16_t)(l | pop() << 8); break; }
    // 16-bit
    case 0x1a: case 0x3a: {  // DECW / INCW
      uint8_t o = f8();
      uint16_t v = (uint16_t)(rd16dp(o) + (op == 0x3a ? 1 : -1));
      wr(dpa(o), (uint8_t)v); wr(dpa((uint8_t)(o + 1)), (uint8_t)(v >> 8));
      S.psw = (uint8_t)((S.psw & ~(FN | FZ)) | ((v >> 8) & 0x80) | (v ? 0 : FZ));
      break;
    }
    case 0x5a: {  // CMPW YA, d
      uint16_t ya = (uint16_t)(S.y << 8 | S.a), v = rd16dp(f8());
      uint16_t r = (uint16_t)(ya - v);
      setf(FC, ya >= v);
      S.psw = (uint8_t)((S.psw & ~(FN | FZ)) | ((r >> 8) & 0x80) | (r ? 0 : FZ));
      break;
    }
    case 0x7a: case 0x9a: {  // ADDW / SUBW
      uint16_t ya = (uint16_t)(S.y << 8 | S.a), v = rd16dp(f8());
      int r;
      if (op == 0x7a) {
        r = ya + v;
        setf(FV, (~(ya ^ v) & (ya ^ r)) & 0x8000);
        setf(FH, (ya ^ v ^ r) & 0x1000);
        setf(FC, r > 0xffff);
      } else {
        r = ya - v;
        setf(FV, ((ya ^ v) & (ya ^ r)) & 0x8000);
        setf(FH, !((ya ^ v ^ r) & 0x1000));
        setf(FC, r >= 0);
      }
      uint16_t w = (uint16_t)r;
      S.a = (uint8_t)w; S.y = (uint8_t)(w >> 8);
      S.psw = (uint8_t)((S.psw & ~(FN | FZ)) | ((w >> 8) & 0x80) | (w ? 0 : FZ));
      break;
    }
    case 0xba: {  // MOVW YA, d
      uint16_t v = rd16dp(f8());
      S.a = (uint8_t)v; S.y = (uint8_t)(v >> 8);
      S.psw = (uint8_t)((S.psw & ~(FN | FZ)) | ((v >> 8) & 0x80) | (v ? 0 : FZ));
      break;
    }
    case 0xda: { uint8_t o = f8(); wr(dpa(o), S.a); wr(dpa((uint8_t)(o + 1)), S.y); break; }
    // multiply / divide / decimal
    case 0xcf: { uint16_t r = (uint16_t)(S.y * S.a); S.a = (uint8_t)r; S.y = (uint8_t)(r >> 8); nz(S.y); break; }
    case 0x9e: {
      uint16_t ya = (uint16_t)(S.y << 8 | S.a);
      setf(FV, S.y >= S.x);
      setf(FH, (S.y & 15) >= (S.x & 15));
      if (S.y < (S.x << 1)) { S.a = (uint8_t)(ya / S.x); S.y = (uint8_t)(ya % S.x); }
      else { S.a = (uint8_t)(255 - (ya - (S.x << 9)) / (256 - S.x)); S.y = (uint8_t)(S.x + (ya - (S.x << 9)) % (256 - S.x)); }
      nz(S.a);
      break;
    }
    case 0xdf:
      if ((S.psw & FC) || S.a > 0x99) { S.a += 0x60; S.psw |= FC; }
      if ((S.psw & FH) || (S.a & 15) > 9) S.a += 6;
      nz(S.a);
      break;
    case 0xbe:
      if (!(S.psw & FC) || S.a > 0x99) { S.a -= 0x60; S.psw &= ~FC; }
      if (!(S.psw & FH) || (S.a & 15) > 9) S.a -= 6;
      nz(S.a);
      break;
    case 0x9f: S.a = (uint8_t)((S.a >> 4) | (S.a << 4)); nz(S.a); break;
    // branches on memory
    case 0x2e: { uint8_t v = rd(dpa(f8())); branch(v != S.a); break; }
    case 0xde: { uint8_t v = rd(dpa((uint8_t)(f8() + S.x))); branch(v != S.a); break; }
    case 0x6e: { uint16_t a = dpa(f8()); uint8_t v = (uint8_t)(rd(a) - 1); wr(a, v); branch(v != 0); break; }
    case 0xfe: S.y--; branch(S.y != 0); break;
    // moves
    case 0x5d: S.x = S.a; nz(S.x); break;
    case 0x7d: S.a = S.x; nz(S.a); break;
    case 0x9d: S.x = S.sp; nz(S.x); break;
    case 0xbd: S.sp = S.x; break;
    case 0xdd: S.a = S.y; nz(S.a); break;
    case 0xfd: S.y = S.a; nz(S.y); break;
    case 0x8d: S.y = f8(); nz(S.y); break;
    case 0xcd: S.x = f8(); nz(S.x); break;
    case 0xe8: S.a = f8(); nz(S.a); break;
    case 0x8f: { uint8_t imm = f8(); wr(dpa(f8()), imm); break; }
    case 0xfa: { uint8_t v = rd(dpa(f8())); wr(dpa(f8()), v); break; }
    case 0xaf: wr(dpa(S.x), S.a); S.x++; break;
    case 0xbf: S.a = rd(dpa(S.x)); S.x++; nz(S.a); break;
    case 0xc4: wr(dpa(f8()), S.a); break;
    case 0xc5: wr(f16(), S.a); break;
    case 0xc6: wr(dpa(S.x), S.a); break;
    case 0xc7: { uint8_t o = f8(); wr(rd16dp((uint8_t)(o + S.x)), S.a); break; }
    case 0xc9: wr(f16(), S.x); break;
    case 0xcb: wr(dpa(f8()), S.y); break;
    case 0xcc: wr(f16(), S.y); break;
    case 0xd4: wr(dpa((uint8_t)(f8() + S.x)), S.a); break;
    case 0xd5: wr((uint16_t)(f16() + S.x), S.a); break;
    case 0xd6: wr((uint16_t)(f16() + S.y), S.a); break;
    case 0xd7: { uint8_t o = f8(); wr((uint16_t)(rd16dp(o) + S.y), S.a); break; }
    case 0xd8: wr(dpa(f8()), S.x); break;
    case 0xd9: wr(dpa((uint8_t)(f8() + S.y)), S.x); break;
    case 0xdb: wr(dpa((uint8_t)(f8() + S.x)), S.y); break;
    case 0xe4: S.a = rd(dpa(f8())); nz(S.a); break;
    case 0xe5: S.a = rd(f16()); nz(S.a); break;
    case 0xe6: S.a = rd(dpa(S.x)); nz(S.a); break;
    case 0xe7: { uint8_t o = f8(); S.a = rd(rd16dp((uint8_t)(o + S.x))); nz(S.a); break; }
    case 0xe9: S.x = rd(f16()); nz(S.x); break;
    case 0xeb: S.y = rd(dpa(f8())); nz(S.y); break;
    case 0xec: S.y = rd(f16()); nz(S.y); break;
    case 0xf4: S.a = rd(dpa((uint8_t)(f8() + S.x))); nz(S.a); break;
    case 0xf5: S.a = rd((uint16_t)(f16() + S.x)); nz(S.a); break;
    case 0xf6: S.a = rd((uint16_t)(f16() + S.y)); nz(S.a); break;
    case 0xf7: { uint8_t o = f8(); S.a = rd((uint16_t)(rd16dp(o) + S.y)); nz(S.a); break; }
    case 0xf8: S.x = rd(dpa(f8())); nz(S.x); break;
    case 0xf9: S.x = rd(dpa((uint8_t)(f8() + S.y))); nz(S.x); break;
    case 0xfb: S.y = rd(dpa((uint8_t)(f8() + S.x))); nz(S.y); break;
    case 0xef: case 0xff: S.stopped = 1; S.pc--; break;  // SLEEP / STOP
    default: break;
  }
  return cyc + s_extra;
}

// ------------------------------------------------------------------ timing / ports
void spc_reset(void) {
  memset(&S, 0, sizeof(S));
  for (int i = 0; i < 0x10000; i++) S.ram[i] = (i & 0x20) ? 0xff : 0x00;  // power-on RAM pattern
  S.control = 0x80;
  S.sp = 0xef;
  S.pc = 0xffc0;
  D.reg[0x6c] = 0xe0;
  D.echoLen = 4;
  D.noise = 0x4000;
  spc_drop_samples();
}

void spc_add_master(int32_t clocks) { S.debt += (int64_t)clocks * kSpcHz; }

void spc_run_ahead(int32_t clocks) { S.debt += (int64_t)clocks * kSpcHz; }

void spc_catch_up(void) {
  while (S.debt > 0) {
    int c = S.stopped ? 2 : spc_step();
    S.debt -= (int64_t)c * kMasterHz;
    timers(c);
    S.cycles += c;
    while (S.cycles >= 32) {  // one DSP sample every 32 SPC cycles (32 kHz)
      S.cycles -= 32;
      dsp_sample();
    }
  }
}

// the main CPU's side of the four APU ports ($2140-$2143)
uint8_t spc_read_port(int i) { return S.outPort[i & 3]; }
void spc_write_port(int i, uint8_t v) { S.inPort[i & 3] = v; }
