// A small cairo-like vector rasterizer: paths (lines, quadratic/cubic curves, arcs) under an affine matrix,
// filled or stroked with exact-area anti-aliasing (non-zero winding), flat colour or a radial look-up gradient.
// A frame is recorded as a display list, then rendered in horizontal bands so each band fits in internal RAM.
#pragma once
#include <stdint.h>
#include <math.h>

namespace rs {
struct Mat { float a, b, c, d, e, f; };         // x' = a x + c y + e,  y' = b x + d y + f

enum : uint8_t { P_FLAT, P_LUT };
// P_LUT: colour = lut[min(n-1, ((x-cx)^2 + (y-cy)^2) * k)] in device pixels; lut entries are 0xAARRGGBB
struct Paint {
  uint8_t kind = P_FLAT; uint8_t r = 0, g = 0, b = 0; float a = 1;
  const uint32_t *lut = nullptr; uint16_t n = 0; float cx = 0, cy = 0, k = 0;
};
inline Paint flat(float r, float g, float b, float a) {   // 0..1 like cairo
  Paint p; p.r = (uint8_t)lrintf(fminf(1, fmaxf(0, r)) * 255); p.g = (uint8_t)lrintf(fminf(1, fmaxf(0, g)) * 255);
  p.b = (uint8_t)lrintf(fminf(1, fmaxf(0, b)) * 255); p.a = fminf(1, fmaxf(0, a)); return p;
}

bool begin(int W, int H);                       // allocates the display list
void frameBegin();                              // clears the display list and the matrix
// matrix
void identity(); void translate(float x, float y); void rotate(float a); void scale(float sx, float sy);
void save(); void restore();
float devScale();                               // device pixels per user unit (the matrices used are similarities)
void toDev(float x, float y, float *dx, float *dy);
// path
void newPath(); void moveTo(float x, float y); void lineTo(float x, float y);
void quadTo(float cx, float cy, float x, float y);
void curveTo(float x1, float y1, float x2, float y2, float x, float y);
void arc(float cx, float cy, float r, float a0, float a1);
void closePath(); void rect(float x, float y, float w, float h); void circle(float cx, float cy, float r);
void fill(const Paint &p, bool preserve = false);
void stroke(float width, const Paint &p, bool roundCap = false, bool preserve = false);
// a radial LUT paint centred on user point (ux,uy), covering user radius 0..rmax with n entries
Paint lutPaint(const uint32_t *lut, int n, float ux, float uy, float rmax, float alpha = 1);

// rendering: px is the band (w*h, 0x00RRGGBB, already holding the base layer), acc a zeroed int32 scratch of
// (h + 1) * accStride with accStride >= W + 4. acc is left zeroed.
bool cellsBegin(int ctx, int bandH);           // per-core scratch (ctx 0/1), bandH <= 63
void renderBand(int y0, int h, uint32_t *px, int32_t *acc, int accStride, int ctx);
int edgeCount();
}
