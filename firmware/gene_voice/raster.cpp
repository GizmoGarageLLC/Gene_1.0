#pragma GCC optimize("O2")
#include "raster.h"
#include <Arduino.h>
#include <esp_heap_caps.h>

namespace rs {
static inline float hyp(float x, float y) { return sqrtf(x * x + y * y); }
static inline float mn(float a, float b) { return a < b ? a : b; }
static inline float mx(float a, float b) { return a > b ? a : b; }

struct Edge { float x0, y0, x1, y1; };
struct Item { int e0, e1; float y0, y1, x0, x1; Paint p; };

static const int MAX_EDGES = 12000, MAX_ITEMS = 400, MAX_PTS = 4096, MAX_SUB = 64;
static Edge *s_e; static int s_ne;
static Item *s_it; static int s_ni;
static int s_W, s_H;

static Mat s_m; static Mat s_stack[12]; static int s_sp;
// path: device points, subpaths [s_sub[i], s_sub[i+1])
static float *qx, *qy, *ox, *oy; static float *s_px, *s_py; static int s_np; static int s_sub[MAX_SUB + 1]; static bool s_closed[MAX_SUB]; static int s_ns;
static bool s_hasPt; static float s_ux, s_uy;      // current point (user), for curves

bool begin(int W, int H) {
  s_W = W; s_H = H;
  s_e = (Edge *)heap_caps_malloc(sizeof(Edge) * MAX_EDGES, MALLOC_CAP_SPIRAM);
  s_it = (Item *)heap_caps_malloc(sizeof(Item) * MAX_ITEMS, MALLOC_CAP_INTERNAL);
  s_px = (float *)heap_caps_malloc(sizeof(float) * MAX_PTS, MALLOC_CAP_SPIRAM);
  s_py = (float *)heap_caps_malloc(sizeof(float) * MAX_PTS, MALLOC_CAP_SPIRAM);
  qx = (float *)heap_caps_malloc(sizeof(float) * MAX_PTS * 2, MALLOC_CAP_SPIRAM); qy = qx + MAX_PTS / 2; ox = qx + MAX_PTS; oy = qx + MAX_PTS * 3 / 2;
  if (!qx) return false;
  frameBegin();
  return s_e && s_it && s_px && s_py;
}
int edgeCount() { return s_ne; }

void identity() { s_m = {1, 0, 0, 1, 0, 0}; }
void frameBegin() { s_ne = 0; s_ni = 0; s_sp = 0; identity(); newPath(); }
static void mul(const Mat &n) {      // s_m = s_m * n (n applied first, like cairo)
  Mat m = s_m;
  s_m.a = m.a * n.a + m.c * n.b; s_m.b = m.b * n.a + m.d * n.b;
  s_m.c = m.a * n.c + m.c * n.d; s_m.d = m.b * n.c + m.d * n.d;
  s_m.e = m.a * n.e + m.c * n.f + m.e; s_m.f = m.b * n.e + m.d * n.f + m.f;
}
void translate(float x, float y) { mul({1, 0, 0, 1, x, y}); }
void rotate(float a) { float c = cosf(a), s = sinf(a); mul({c, s, -s, c, 0, 0}); }
void scale(float sx, float sy) { mul({sx, 0, 0, sy, 0, 0}); }
void save() { if (s_sp < 12) s_stack[s_sp++] = s_m; }
void restore() { if (s_sp > 0) s_m = s_stack[--s_sp]; }
float devScale() { return sqrtf(fabsf(s_m.a * s_m.d - s_m.b * s_m.c)); }
void toDev(float x, float y, float *dx, float *dy) { *dx = s_m.a * x + s_m.c * y + s_m.e; *dy = s_m.b * x + s_m.d * y + s_m.f; }

void newPath() { s_np = 0; s_ns = 0; s_sub[0] = 0; s_hasPt = false; }
static void addDev(float x, float y) { if (s_np < MAX_PTS) { s_px[s_np] = x; s_py[s_np] = y; s_np++; } }
void moveTo(float x, float y) {
  if (s_ns > 0 && s_np - s_sub[s_ns - 1] <= 1) s_np = s_sub[s_ns - 1];    // an empty subpath is replaced
  else if (s_ns >= MAX_SUB) return;
  else s_ns++;
  s_sub[s_ns - 1] = s_np; s_closed[s_ns - 1] = false;
  float dx, dy; toDev(x, y, &dx, &dy); addDev(dx, dy); s_sub[s_ns] = s_np;
  s_hasPt = true; s_ux = x; s_uy = y;
}
void lineTo(float x, float y) {
  if (!s_hasPt) { moveTo(x, y); return; }
  float dx, dy; toDev(x, y, &dx, &dy); addDev(dx, dy); s_sub[s_ns] = s_np; s_ux = x; s_uy = y;
}
void closePath() {
  if (s_ns == 0) return;
  s_closed[s_ns - 1] = true;
  s_hasPt = false;        // the next segment starts a new subpath
}
void curveTo(float x1, float y1, float x2, float y2, float x, float y) {
  if (!s_hasPt) moveTo(x1, y1);
  float ax, ay, bx, by, cx, cy, dx, dy;
  toDev(s_ux, s_uy, &ax, &ay); toDev(x1, y1, &bx, &by); toDev(x2, y2, &cx, &cy); toDev(x, y, &dx, &dy);
  float len = hyp(bx - ax, by - ay) + hyp(cx - bx, cy - by) + hyp(dx - cx, dy - cy);
  int n = constrain((int)(sqrtf(len) * 1.2f), 2, 40);
  for (int i = 1; i <= n; i++) {
    float t = (float)i / n, u = 1 - t;
    float w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
    addDev(w0 * ax + w1 * bx + w2 * cx + w3 * dx, w0 * ay + w1 * by + w2 * cy + w3 * dy);
  }
  s_sub[s_ns] = s_np; s_ux = x; s_uy = y;
}
void quadTo(float cx, float cy, float x, float y) {      // canvas quadraticCurveTo, as gene_eyes does it
  float x0 = s_hasPt ? s_ux : cx, y0 = s_hasPt ? s_uy : cy;
  curveTo(x0 + 2.f / 3 * (cx - x0), y0 + 2.f / 3 * (cy - y0), x + 2.f / 3 * (cx - x), y + 2.f / 3 * (cy - y), x, y);
}
void arc(float cx, float cy, float r, float a0, float a1) {
  while (a1 < a0) a1 += 2 * PI;
  float rd = r * devScale();
  float step = rd > 0.6f ? 2 * acosf(fmaxf(-1, 1 - 0.2f / rd)) : 1;
  int n = constrain((int)ceilf((a1 - a0) / step), 2, 256);
  for (int i = 0; i <= n; i++) {
    float a = a0 + (a1 - a0) * i / n;
    float x = cx + r * cosf(a), y = cy + r * sinf(a);
    if (i == 0) { if (s_hasPt) lineTo(x, y); else moveTo(x, y); }
    else lineTo(x, y);
  }
}
void rect(float x, float y, float w, float h) { moveTo(x, y); lineTo(x + w, y); lineTo(x + w, y + h); lineTo(x, y + h); closePath(); }
void circle(float cx, float cy, float r) { s_hasPt = false; arc(cx, cy, r, 0, 2 * PI); closePath(); }

// ---- display list
static Item *s_cur;
static void addEdgeRaw(float x0, float y0, float x1, float y1) {
  if (y0 == y1 || s_ne >= MAX_EDGES) return;
  s_e[s_ne++] = {x0, y0, x1, y1};
  Item &it = *s_cur;
  it.y0 = mn(it.y0, mn(y0, y1)); it.y1 = mx(it.y1, mx(y0, y1));
  it.x0 = mn(it.x0, mn(x0, x1)); it.x1 = mx(it.x1, mx(x0, x1));
}
// clip to 0 <= x <= W: the parts outside become vertical runs on the border (same winding to their right).
// The edge keeps its direction (it carries the winding sign).
static void addEdge(float x0, float y0, float x1, float y1) {
  const float L = 0, Rr = (float)s_W;
  if (y0 == y1) return;
  bool rev = x0 > x1;
  if (rev) { float t; t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }   // left to right for clipping
  auto put = [&](float ax, float ay, float bx, float by) { if (rev) addEdgeRaw(bx, by, ax, ay); else addEdgeRaw(ax, ay, bx, by); };
  if (x1 <= L) { put(L, y0, L, y1); return; }
  if (x0 >= Rr) { put(Rr, y0, Rr, y1); return; }
  if (x0 < L) { float ym = y0 + (y1 - y0) * (L - x0) / (x1 - x0); put(L, y0, L, ym); x0 = L; y0 = ym; }
  if (x1 > Rr) { float ym = y0 + (y1 - y0) * (Rr - x0) / (x1 - x0); put(Rr, ym, Rr, y1); x1 = Rr; y1 = ym; }
  put(x0, y0, x1, y1);
}
static bool itemBegin(const Paint &p) {
  if (s_ni >= MAX_ITEMS) return false;
  s_cur = &s_it[s_ni]; s_cur->e0 = s_ne; s_cur->p = p;
  s_cur->y0 = s_cur->x0 = 1e9f; s_cur->y1 = s_cur->x1 = -1e9f;
  return true;
}
static void itemEnd() { s_cur->e1 = s_ne; if (s_cur->e1 > s_cur->e0 && s_cur->p.a > 0.001f) s_ni++; }

void fill(const Paint &p, bool preserve) {
  if (itemBegin(p)) {
    for (int s = 0; s < s_ns; s++) {
      int a = s_sub[s], b = s_sub[s + 1];
      if (b - a < 2) continue;
      for (int i = a; i < b; i++) { int j = i + 1 < b ? i + 1 : a; addEdge(s_px[i], s_py[i], s_px[j], s_py[j]); }
    }
    itemEnd();
  }
  if (!preserve) newPath();
}

// stroke: each subpath becomes an outline polygon (mitred offsets either side), closed ones a ring
void stroke(float width, const Paint &p, bool roundCap, bool preserve) {
  float hw = width * devScale() * 0.5f;
  if (itemBegin(p)) {
    for (int s = 0; s < s_ns; s++) {
      int a = s_sub[s], b = s_sub[s + 1];
      // drop repeated points
      int n = 0;  // qx/qy/ox/oy: scratch in PSRAM (internal RAM is kept for Wi-Fi and TLS)
      for (int i = a; i < b && n < MAX_PTS / 2; i++)
        if (n == 0 || fabsf(s_px[i] - qx[n - 1]) + fabsf(s_py[i] - qy[n - 1]) > 0.01f) { qx[n] = s_px[i]; qy[n] = s_py[i]; n++; }
      if (n < 2) continue;
      bool closed = s_closed[s] || (fabsf(qx[0] - qx[n - 1]) + fabsf(qy[0] - qy[n - 1]) < 0.05f && n > 2);
      if (closed && fabsf(qx[0] - qx[n - 1]) + fabsf(qy[0] - qy[n - 1]) < 0.05f) n--;
      if (n < 2) continue;
      // per-vertex offset (left normal)
      
      for (int i = 0; i < n; i++) {
        int ip = i - 1, in = i + 1;
        if (closed) { ip = (i + n - 1) % n; in = (i + 1) % n; }
        float nx = 0, ny = 0, n2x = 0, n2y = 0; bool hp = ip >= 0, hn = in < n;
        if (hp) { float dx = qx[i] - qx[ip], dy = qy[i] - qy[ip], l = hyp(dx, dy); nx = -dy / l; ny = dx / l; }
        if (hn) { float dx = qx[in] - qx[i], dy = qy[in] - qy[i], l = hyp(dx, dy); n2x = -dy / l; n2y = dx / l; }
        if (!hp) { nx = n2x; ny = n2y; } if (!hn) { n2x = nx; n2y = ny; }
        float mx = nx + n2x, my = ny + n2y, ml = hyp(mx, my);
        if (ml < 1e-3f) { mx = n2x; my = n2y; ml = 1; }
        mx /= ml; my /= ml;
        float c = mx * n2x + my * n2y; if (c < 0.25f) c = 0.25f;          // miter limit 4
        ox[i] = mx * hw / c; oy[i] = my * hw / c;
      }
      if (closed) {
        for (int i = 0; i < n; i++) { int j = (i + 1) % n; addEdge(qx[i] + ox[i], qy[i] + oy[i], qx[j] + ox[j], qy[j] + oy[j]); }
        for (int i = 0; i < n; i++) { int j = (i + 1) % n; addEdge(qx[j] - ox[j], qy[j] - oy[j], qx[i] - ox[i], qy[i] - oy[i]); }
        continue;
      }
      // open: left side forward, end cap, right side back, start cap
      float px0 = qx[0] + ox[0], py0 = qy[0] + oy[0], lx = px0, ly = py0;
      for (int i = 1; i < n; i++) { float x = qx[i] + ox[i], y = qy[i] + oy[i]; addEdge(lx, ly, x, y); lx = x; ly = y; }
      if (roundCap) {
        float dx = qx[n - 1] - qx[n - 2], dy = qy[n - 1] - qy[n - 2], l = hyp(dx, dy); dx /= l; dy /= l;
        float nx = -dy, ny = dx; int k = 10;
        for (int i = 1; i <= k; i++) { float t = PI * i / k; float x = qx[n - 1] + hw * (nx * cosf(t) + dx * sinf(t)), y = qy[n - 1] + hw * (ny * cosf(t) + dy * sinf(t)); addEdge(lx, ly, x, y); lx = x; ly = y; }
      } else { float x = qx[n - 1] - ox[n - 1], y = qy[n - 1] - oy[n - 1]; addEdge(lx, ly, x, y); lx = x; ly = y; }
      for (int i = n - 2; i >= 0; i--) { float x = qx[i] - ox[i], y = qy[i] - oy[i]; addEdge(lx, ly, x, y); lx = x; ly = y; }
      if (roundCap) {
        float dx = qx[1] - qx[0], dy = qy[1] - qy[0], l = hyp(dx, dy); dx /= l; dy /= l;
        float nx = -dy, ny = dx; int k = 10;
        for (int i = 1; i <= k; i++) { float t = PI * i / k; float x = qx[0] + hw * (-nx * cosf(t) - dx * sinf(t)), y = qy[0] + hw * (-ny * cosf(t) - dy * sinf(t)); addEdge(lx, ly, x, y); lx = x; ly = y; }
      }
      addEdge(lx, ly, px0, py0);
    }
    itemEnd();
  }
  if (!preserve) newPath();
}

Paint lutPaint(const uint32_t *lut, int n, float ux, float uy, float rmax, float alpha) {
  Paint p; p.kind = P_LUT; p.lut = lut; p.n = n; p.a = alpha;
  toDev(ux, uy, &p.cx, &p.cy);
  float rd = rmax * devScale(); p.k = n / (rd * rd);
  return p;
}

// ---- rendering (exact-area accumulation, after font-rs)
#define FX(v) ((int32_t)((v) * 65536.0f))     // truncation is symmetric, so +d and -d still cancel
static const int CAP = 240;                       // touched cells kept per row; more = that row is scanned
static uint16_t *s_cellBuf[2]; static uint16_t s_cnt[2][64];
#define TOUCH(xx) do { if (n < CAP) cl[n] = (uint16_t)(xx); n++; } while (0)
static IRAM_ATTR void accLine(int32_t *acc, int stride, int h, float x0, float y0, float x1, float y1, uint16_t *cells, uint16_t *cnt) {
  if (y0 == y1) return;
  float dir = 1;
  if (y0 > y1) { dir = -1; float t; t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
  if (y1 <= 0 || y0 >= h) return;
  float dxdy = (x1 - x0) / (y1 - y0), x = x0;
  if (y0 < 0) { x -= y0 * dxdy; y0 = 0; }
  if (y1 > h) y1 = h;
  int ys = (int)y0, ye = (int)y1; if ((float)ye < y1) ye++;          // y >= 0 here: truncation is floor
  for (int y = ys; y < ye; y++) {
    int32_t *row = acc + y * stride; uint16_t *cl = cells + y * CAP; int n = cnt[y];
    float yt = (float)(y + 1) < y1 ? (float)(y + 1) : y1, yb = (float)y > y0 ? (float)y : y0, dy = yt - yb;
    float xn = x + dxdy * dy, d = dy * dir;
    float xa = x < xn ? x : xn, xb = x < xn ? xn : x;
    int xai = (int)xa; float xaf = (float)xai; int xbi = (int)xb; if ((float)xbi < xb) xbi++; float xbc = (float)xbi;   // x >= 0
    if (xbi <= xai + 1) {
      float xmf = 0.5f * (x + xn) - xaf;
      int32_t q = FX(d * xmf); row[xai] += FX(d) - q; row[xai + 1] += q; TOUCH(xai); TOUCH(xai + 1);
    } else {
      float s = 1.0f / (xb - xa), x0f = xa - xaf, a0 = 0.5f * s * (1 - x0f) * (1 - x0f);
      float x1f = xb - xbc + 1, am = 0.5f * s * x1f * x1f;
      // the cells of one row must add up to exactly d, so the run of cells is filled with integers that do
      int32_t D = FX(d), q0 = FX(d * a0), qm = FX(d * am), used = q0 + qm;
      row[xai] += q0; for (int xi = xai; xi <= xbi; xi++) TOUCH(xi);
      if (xbi == xai + 2) row[xai + 1] += D - used;
      else {
        float a1 = s * (1.5f - x0f);
        int32_t q1 = FX(d * (a1 - a0)), qs = FX(d * s); row[xai + 1] += q1; used += q1;
        for (int xi = xai + 2; xi < xbi - 1; xi++) { row[xi] += qs; used += qs; }
        row[xbi - 1] += D - used;
      }
      row[xbi] += qm;
    }
    cnt[y] = (uint16_t)(n > CAP + 1 ? CAP + 1 : n);
    x = xn;
  }
}

static inline IRAM_ATTR uint32_t blend(uint32_t dst, uint32_t src, uint32_t a) {   // a 0..256, packed 0x00RRGGBB
  uint32_t ia = 256 - a;
  return ((((src & 0xFF00FF) * a + (dst & 0xFF00FF) * ia) >> 8) & 0xFF00FF) | ((((src & 0xFF00) * a + (dst & 0xFF00) * ia) >> 8) & 0xFF00);
}

// one span of constant coverage c (1..256) from x to e-1
static inline IRAM_ATTR void span(const Paint &p, uint32_t *out, int x, int e, uint32_t c, uint32_t al, uint32_t full, int32_t cx2, int32_t dy2, uint32_t kq) {
  if (p.kind == P_FLAT) {
    uint32_t a8 = c == 256 ? al : (c * al) >> 8;
    if (a8 >= 256) { for (; x < e; x++) out[x] = full; return; }
    if (!a8) return;
    uint32_t ia = 256 - a8, srb = (full & 0xFF00FF) * a8, sg = (full & 0xFF00) * a8;
    for (; x < e; x++) { uint32_t d = out[x]; out[x] = (((srb + (d & 0xFF00FF) * ia) >> 8) & 0xFF00FF) | (((sg + (d & 0xFF00) * ia) >> 8) & 0xFF00); }
    return;
  }
  const uint32_t ln = p.n; const uint32_t ca = c * al;
  for (; x < e; x++) {
    int32_t dx = 2 * x + 1 - cx2;
    uint32_t i = (((uint32_t)(dx * dx + dy2) >> 2) * kq) >> 14; if (i >= ln) i = ln - 1;
    uint32_t L = p.lut[i], la = L >> 24, a8 = ca == 65536 && la == 255 ? 256 : (ca * la) >> 16;
    if (a8 >= 256) out[x] = L & 0xFFFFFF; else if (a8) out[x] = blend(out[x], L, a8);
  }
}
static inline uint32_t cov(int32_t s) { uint32_t c = s < 0 ? -s : s; if (c > 65280) return 256; return c >> 8; }

bool cellsBegin(int ctx, int bh) { if (!s_cellBuf[ctx]) s_cellBuf[ctx] = (uint16_t *)heap_caps_malloc((bh + 1) * CAP * 2, MALLOC_CAP_INTERNAL); return s_cellBuf[ctx]; }

IRAM_ATTR void renderBand(int by, int bh, uint32_t *px, int32_t *acc, int stride, int ctx) {
  const int W = s_W;
  uint16_t *cells = s_cellBuf[ctx], *cnt = s_cnt[ctx];
  for (int ii = 0; ii < s_ni; ii++) {
    const Item &it = s_it[ii];
    if (it.y1 <= by || it.y0 >= by + bh) continue;
    int r0 = max(0, (int)floorf(it.y0) - by), r1 = min(bh, (int)ceilf(it.y1) - by + 1);
    for (int r = r0; r < r1; r++) cnt[r] = 0;
    for (int e = it.e0; e < it.e1; e++) {
      const Edge &E = s_e[e];
      if ((E.y0 < by && E.y1 < by) || (E.y0 >= by + bh && E.y1 >= by + bh)) continue;
      accLine(acc, stride, bh, E.x0, E.y0 - by, E.x1, E.y1 - by, cells, cnt);
    }
    int xa = max(0, (int)floorf(it.x0)), xb = min(W + 1, (int)ceilf(it.x1) + 1);
    const Paint &p = it.p;
    const uint32_t al = (uint32_t)lrintf(p.a * 256), full = (uint32_t)p.r << 16 | (uint32_t)p.g << 8 | p.b;
    const int32_t cx2 = lrintf(2 * p.cx), cy2 = lrintf(2 * p.cy);
    const uint32_t kq = (uint32_t)lrintf(p.k * 0.25f * 65536);
    for (int ry = r0; ry < r1; ry++) {
      int32_t *row = acc + ry * stride; uint32_t *out = px + ry * W;
      const int32_t dy = 2 * (by + ry) + 1 - cy2, dy2 = dy * dy;
      int n = cnt[ry];
      if (!n) continue;
      if (n > CAP) {                                             // too many cells: plain scan of the row
        int32_t s = 0;
        for (int x = xa; x <= xb; x++) {
          int32_t v = row[x]; if (v) { s += v; row[x] = 0; }
          if (!s || x >= W) continue;
          uint32_t c = cov(s); if (c) span(p, out, x, x + 1, c, al, full, cx2, dy2, kq);
        }
        continue;
      }
      uint16_t *cl = cells + ry * CAP;
      for (int i = 1; i < n; i++) { uint16_t v = cl[i]; int j = i - 1; while (j >= 0 && cl[j] > v) { cl[j + 1] = cl[j]; j--; } cl[j + 1] = v; }
      int32_t s = 0;
      for (int i = 0; i < n; i++) {
        int x = cl[i];
        if (i && x == cl[i - 1]) continue;
        s += row[x]; row[x] = 0;
        int nx = i + 1 < n ? cl[i + 1] : x + 1;                   // the next touched cell (duplicates are equal)
        while (nx == x && i + 1 < n) { i++; nx = i + 1 < n ? cl[i + 1] : x + 1; }
        if (!s) continue;
        uint32_t c = cov(s); if (!c) continue;
        int e = nx < W ? nx : W;
        if (x < W) span(p, out, x, e, c, al, full, cx2, dy2, kq);
      }
    }
  }
}
}  // namespace rs
