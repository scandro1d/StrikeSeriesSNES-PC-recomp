// Box art loading through the Windows Imaging Component (PNG, JPEG, BMP, ... all built into
// Windows), and an area-averaging resize so the art stays sharp when scaled down.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <wincodec.h>
#include <stdlib.h>
#include <math.h>
#include "image.h"
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

bool image_load(const char* path, uint32_t** px, int* w, int* h) {
  *px = NULL;
  HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
  IWICImagingFactory* fac = NULL;
  IWICBitmapDecoder* dec = NULL;
  IWICBitmapFrameDecode* frame = NULL;
  IWICBitmapSource* conv = NULL;
  bool ok = false;
  wchar_t wpath[1024];
  if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024)) goto done;
  if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void**)&fac)))
    goto done;
  if (FAILED(IWICImagingFactory_CreateDecoderFromFilename(fac, wpath, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)))
    goto done;
  if (FAILED(IWICBitmapDecoder_GetFrame(dec, 0, &frame))) goto done;
  if (FAILED(WICConvertBitmapSource(&GUID_WICPixelFormat32bppRGBA, (IWICBitmapSource*)frame, &conv))) goto done;
  UINT uw, uh;
  if (FAILED(IWICBitmapSource_GetSize(conv, &uw, &uh)) || !uw || !uh || uw > 16384 || uh > 16384) goto done;
  uint32_t* p = malloc((size_t)uw * uh * 4);
  if (!p) goto done;
  if (FAILED(IWICBitmapSource_CopyPixels(conv, NULL, uw * 4, uw * uh * 4, (BYTE*)p))) { free(p); goto done; }
  *px = p;
  *w = (int)uw;
  *h = (int)uh;
  ok = true;
done:
  if (conv) IWICBitmapSource_Release(conv);
  if (frame) IWICBitmapFrameDecode_Release(frame);
  if (dec) IWICBitmapDecoder_Release(dec);
  if (fac) IWICImagingFactory_Release(fac);
  if (SUCCEEDED(co)) CoUninitialize();
  return ok;
}

// one axis: each output sample averages the input span it covers (or interpolates when enlarging)
static void resample_1d(const float* in, int n, int stride, float* out, int m, int ostride) {
  double scale = (double)n / m;
  for (int i = 0; i < m; i++) {
    double a = i * scale, b = (i + 1) * scale;
    float acc[4] = {0, 0, 0, 0};
    if (scale <= 1.0) {
      double c = (i + 0.5) * scale - 0.5;
      int i0 = (int)floor(c);
      double f = c - i0;
      int i1 = i0 + 1;
      if (i0 < 0) i0 = 0;
      if (i1 > n - 1) i1 = n - 1;
      if (i0 > n - 1) i0 = n - 1;
      for (int k = 0; k < 4; k++) acc[k] = (float)(in[i0 * stride + k] * (1 - f) + in[i1 * stride + k] * f);
    } else {
      double wsum = 0;
      for (int j = (int)a; j < (int)ceil(b) && j < n; j++) {
        double lo = j < a ? a : j, hi = j + 1 > b ? b : j + 1;
        double wgt = hi - lo;
        for (int k = 0; k < 4; k++) acc[k] += (float)(in[j * stride + k] * wgt);
        wsum += wgt;
      }
      for (int k = 0; k < 4; k++) acc[k] = (float)(acc[k] / wsum);
    }
    for (int k = 0; k < 4; k++) out[i * ostride + k] = acc[k];
  }
}

void image_resize(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh) {
  // linear light would be nicer; for box art plain sRGB averaging looks fine
  float* a = malloc((size_t)sw * sh * 4 * sizeof(float));
  float* b = malloc((size_t)dw * sh * 4 * sizeof(float));
  float* c = malloc((size_t)dw * dh * 4 * sizeof(float));
  if (!a || !b || !c) { free(a); free(b); free(c); return; }
  for (int i = 0; i < sw * sh; i++)
    for (int k = 0; k < 4; k++) a[i * 4 + k] = (float)((src[i] >> (8 * k)) & 255);
  for (int y = 0; y < sh; y++) resample_1d(a + (size_t)y * sw * 4, sw, 4, b + (size_t)y * dw * 4, dw, 4);
  for (int x = 0; x < dw; x++) resample_1d(b + x * 4, sh, dw * 4, c + x * 4, dh, dw * 4);
  for (int i = 0; i < dw * dh; i++) {
    uint32_t v = 0;
    for (int k = 0; k < 4; k++) {
      int q = (int)(c[i * 4 + k] + 0.5f);
      v |= (uint32_t)(q < 0 ? 0 : q > 255 ? 255 : q) << (8 * k);
    }
    dst[i] = v;
  }
  free(a); free(b); free(c);
}
