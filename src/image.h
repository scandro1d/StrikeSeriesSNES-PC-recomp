// Box art: PNG / JPEG decoding (Windows Imaging Component) and a good-quality resize.
#pragma once
#include <stdint.h>
#include <stdbool.h>

// pixels as RGBA bytes (R in the low byte of each uint32), malloc'd; path is UTF-8
bool image_load(const char* path, uint32_t** px, int* w, int* h);
// area-averaging (down) / bilinear (up) resize
void image_resize(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh);
