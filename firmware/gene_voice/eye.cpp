#pragma GCC optimize("O2")
#include "eye.h"
#include "raster.h"
#include <Arduino_GFX_Library.h>
#include <esp_heap_caps.h>

// ---- panel (CO5300 over QSPI) and pins, from the Waveshare ESP32-S3-Touch-AMOLED-1.75 BSP
#define LCD_CS 12
#define LCD_SCLK 38
#define LCD_D0 4
#define LCD_D1 5
#define LCD_D2 6
#define LCD_D3 7
#define LCD_RST 39
static const int W = 466, H = 466;
static const float CX = W / 2.0f, CY = H / 2.0f, R = 233.0f;     // gene_eyes: translate(w/2, h/2), scale(min(w,h)/2)
static Arduino_DataBus *s_bus; static Arduino_CO5300 *s_panel;
static SemaphoreHandle_t s_busMx;

// ---- expressions: gene_eyes.EMOTES, same numbers
struct Params { float top, tilt, bot, curve, hue, sat, lit, iris, pupil, heart, tear, glow, fear, beam; };
static const int NP = sizeof(Params) / sizeof(float);
struct Emote { const char *name; Params p; };
static const Emote EMOTES[] = {
  {"neutral",    {-0.72f, 0.00f,  0.95f, 0.00f,  164, 72,  50, 0.72f, 0.46f, 0, 0, 1.0f, 0, 0}},
  {"happy",      {-0.95f, 0.00f,  0.72f, 0.32f,  158, 74,  53, 0.74f, 0.48f, 0, 0, 1.1f, 0, 0}},
  {"sad",        {-0.30f, -0.40f, 0.88f, 0.00f,  215, 70,  50, 0.68f, 0.52f, 0, 1, 0.8f, 0, 0}},
  {"angry",      {-0.22f, 0.50f,  0.80f, 0.00f,  356, 92,  48, 0.66f, 0.38f, 0, 0, 1.2f, 0, 0}},
  {"surprised",  {-1.10f, 0.00f,  1.10f, 0.00f,  168, 82,  57, 0.80f, 0.37f, 0, 0, 1.3f, 0, 0}},
  {"sleepy",     {0.12f,  -0.12f, 0.72f, 0.00f,  170, 45,  40, 0.68f, 0.56f, 0, 0, 0.6f, 0, 0}},
  {"love",       {-1.00f, 0.00f,  1.00f, 0.00f,  335, 90,  58, 0.72f, 0.46f, 1, 0, 1.2f, 0, 0}},
  {"wink",       {-0.75f, 0.00f,  0.72f, 0.32f,  158, 74,  53, 0.74f, 0.48f, 0, 0, 1.1f, 0, 0}},
  {"loading",    {-0.80f, 0.00f,  1.15f, 0.00f,  164, 62,  38, 0.56f, 0.42f, 0, 0, 0.7f, 0, 0}},
  {"flashlight", {-1.25f, 0.00f,  1.25f, 0.00f,  46,  100, 86, 0.90f, 0.36f, 0, 0, 2.0f, 0, 1}},
  {"scary",      {-0.46f, 0.62f,  0.80f, -0.10f, 0,   100, 40, 0.88f, 0.36f, 0, 0, 1.8f, 1, 0}},
};
static const int NE = sizeof EMOTES / sizeof *EMOTES;

// The AMOLED's camera hub covers r < 0.41 of the screen (0.34 on the LCD): the pupil stays outside it (README).
static float HUB = 0.41f;              // (a snapshot can set 0.34 to compare with the LCD drawing)

// ---- state
static int s_em = 0;                    // index into EMOTES
static Params s_p = EMOTES[0].p;        // eased
static bool s_closed; static float s_lid; static float s_pct = -1, s_shown;
static float s_tiltGoal, s_turn; static bool s_turnSet; static uint32_t s_levelUntil; static float s_levelLen;
static int s_inner = 1, s_base = 90;
static double s_t0;                     // clock offset (s)
static float s_pulse, s_blink, s_gx, s_gy, s_tx, s_ty;
static double s_blinkStart = -1, s_nextBlink = 2.5, s_nextGaze = 0;
static bool s_auto = true; static uint32_t s_lastEvent;
static uint32_t s_frameMs, s_lastFrame;
static int s_bright = 100;

double eye::now() { return millis() / 1000.0 + s_t0; }
void eye::setClock(double t) {
  double off = t - millis() / 1000.0;
  if (fabs(off - s_t0) > 0.05) s_t0 = off;
}
const char *eye::emote() { return EMOTES[s_em].name; }
bool eye::setEmote(const char *n) {
  for (int i = 0; i < NE; i++) if (!strcmp(n, EMOTES[i].name)) {
    if (i != s_em) {
      s_em = i; s_pulse = 1;
      if (!strcmp(n, "surprised") && s_auto) { s_blinkStart = -1; s_nextBlink = now() + 1.5; }
    }
    return true;
  }
  return false;
}
void eye::setClosed(bool c) { s_closed = c; }
void eye::setPercent(float p) { s_pct = p; }
void eye::setTilt(float d) { s_tiltGoal = constrain(d, -45.0f, 45.0f); if (!s_turnSet) { s_turn = s_tiltGoal; s_turnSet = true; } }
void eye::showLevel(float sec) { s_levelLen = 10; s_levelUntil = millis() + (uint32_t)(sec * 1000); }
void eye::setInner(int s) { s_inner = s >= 0 ? 1 : -1; }
void eye::setBaseRotation(int d) { s_base = d; }
void eye::blink() { s_auto = false; s_lastEvent = millis(); s_blinkStart = now(); }
void eye::gaze(float tx, float ty) { s_auto = false; s_lastEvent = millis(); s_tx = tx; s_ty = ty; s_pulse = fmaxf(s_pulse, 0.35f); }
uint32_t eye::frameMs() { return s_frameMs; }
void eye::pulse(float p) { s_pulse = fmaxf(s_pulse, fminf(1, p)); }
static uint32_t s_frames; uint32_t eye::frames() { return s_frames; } int eye::edges() { return rs::edgeCount(); }

// ---- colour: colorsys.hls_to_rgb((h % 360) / 360, clamp(l) / 100, clamp(s) / 100)
static float hv(float m1, float m2, float h) {
  h = h - floorf(h);
  if (h < 1.f / 6) return m1 + (m2 - m1) * h * 6;
  if (h < 0.5f) return m2;
  if (h < 2.f / 3) return m1 + (m2 - m1) * (2.f / 3 - h) * 6;
  return m1;
}
static void hls(float hue, float sat, float lit, float *r, float *g, float *b) {
  float h = fmodf(hue, 360); if (h < 0) h += 360; h /= 360;
  float l = constrain(lit, 0.0f, 100.0f) / 100, s = constrain(sat, 0.0f, 100.0f) / 100;
  if (s == 0) { *r = *g = *b = l; return; }
  float m2 = l <= 0.5f ? l * (1 + s) : l + s - l * s, m1 = 2 * l - m2;
  *r = hv(m1, m2, h + 1.f / 3); *g = hv(m1, m2, h); *b = hv(m1, m2, h - 1.f / 3);
}
static rs::Paint col(float l, float a) { float r, g, b; hls(s_p.hue, s_p.sat, l, &r, &g, &b); return rs::flat(r, g, b, a); }
static inline uint32_t argb(float a, float r, float g, float b) {
  auto c = [](float v) { return (uint32_t)lrintf(fminf(1, fmaxf(0, v)) * 255); };
  return c(a) << 24 | c(r) << 16 | c(g) << 8 | c(b);
}
struct Stop { float off, r, g, b, a; };
static void stopsAt(const Stop *st, int n, float t, float *o) {     // linear between stops, padded
  if (t <= st[0].off) { o[0] = st[0].r; o[1] = st[0].g; o[2] = st[0].b; o[3] = st[0].a; return; }
  for (int i = 1; i < n; i++) if (t <= st[i].off) {
    float u = (t - st[i - 1].off) / (st[i].off - st[i - 1].off);
    o[0] = st[i - 1].r + (st[i].r - st[i - 1].r) * u; o[1] = st[i - 1].g + (st[i].g - st[i - 1].g) * u;
    o[2] = st[i - 1].b + (st[i].b - st[i - 1].b) * u; o[3] = st[i - 1].a + (st[i].a - st[i - 1].a) * u; return;
  }
  o[0] = st[n - 1].r; o[1] = st[n - 1].g; o[2] = st[n - 1].b; o[3] = st[n - 1].a;
}
static Stop hstop(float off, float l, float a) { Stop s; s.off = off; hls(s_p.hue, s_p.sat, l, &s.r, &s.g, &s.b); s.a = a; return s; }

// ---- look-up tables indexed by r^2 (r in screen radii)
static const int NB = 1024;
static uint32_t s_baseLut[NB];     // base layer: backdrop + glow + iris disk (or torch panel)
static float s_rTab[NB];               // r for each r^2 index
static uint16_t s_finLut[NB];           // rim vignette x the round clip, 0..256
static const int NG = 256;              // gradient LUTs (blades, heart): smooth, so fewer entries
static uint32_t s_blade[2][NG];         // blade gradients (two shades)
static uint32_t s_heartLut[NG];
static float s_kB;                      // index = d2 * s_kB (device px^2)

static float cover(float rad, float r) { return fminf(1, fmaxf(0, (rad - r) * R + 0.5f)); }

static void buildBase(float I, float beamFl, bool beam, bool heart) {
  static float key[8] = {-1};
  float k[8] = {I, beamFl, (float)beam, (float)heart, s_p.glow, s_p.hue, s_p.sat, s_p.lit};
  bool same = true; for (int i = 0; i < 8; i++) same &= fabsf(k[i] - key[i]) < (i == 1 ? 0.004f : i >= 5 ? 0.05f : 0.0008f);
  if (same) return;
  memcpy(key, k, sizeof k);
  const float c0[3] = {0x05 / 255.f, 0x0c / 255.f, 0x12 / 255.f}, c1[3] = {1 / 255.f, 3 / 255.f, 5 / 255.f};
  float Rg = I + 0.3f * s_p.glow;
  Stop glow[2] = {hstop(0, 58, 0.55f), hstop(1, 58, 0)};
  float ir, ig, ib; hls(s_p.hue, s_p.sat, s_p.lit - 25, &ir, &ig, &ib);
  Stop pan[3] = {{0, 1, 1, 250 / 255.f, beamFl}, hstop(0.85f, s_p.lit + 6, beamFl), hstop(1, s_p.lit - 6, beamFl)};
  for (int i = 0; i < NB; i++) {
    float r = s_rTab[i];
    float t = fminf(1, fmaxf(0, (r - 0.1f) / 0.9f));
    float o[3] = {c0[0] + (c1[0] - c0[0]) * t, c0[1] + (c1[1] - c0[1]) * t, c0[2] + (c1[2] - c0[2]) * t};
    auto over = [&](float r_, float g_, float b_, float a) { o[0] += (r_ - o[0]) * a; o[1] += (g_ - o[1]) * a; o[2] += (b_ - o[2]) * a; };
    float s[4];
    if (beam) {
      stopsAt(pan, 3, (r - HUB) / (1 - HUB), s); over(s[0], s[1], s[2], s[3]);
    } else if (!heart) {
      stopsAt(glow, 2, (r - I * 0.9f) / (Rg - I * 0.9f), s); over(s[0], s[1], s[2], s[3] * cover(Rg, r));
      over(ir, ig, ib, cover(I, r));
    }
    s_baseLut[i] = argb(1, o[0], o[1], o[2]) & 0xFFFFFF;   // the band buffer is 0x00RRGGBB
  }
}
static void buildGrad(uint32_t *lut, const Stop *st, int n, float r0, float r1, float rmax) {
  for (int i = 0; i < NG; i++) {
    float r = rmax * sqrtf((i + 0.5f) / NG), o[4];
    stopsAt(st, n, (r - r0) / (r1 - r0), o); lut[i] = argb(o[3], o[0], o[1], o[2]);
  }
}

// ---- the drawing: gene_eyes.Eye.render, unit coords (screen radius 1)
static bool s_noRand;                  // snapshots: random() = 0.5, like the reference renders
static float frand() { return s_noRand ? 0.5f : (float)esp_random() / 4294967296.0f; }
static void quad(float cx, float cy, float x, float y) { rs::quadTo(cx, cy, x, y); }

static void render(double T, float blink, float gx, float gy, float closed, float pulse) {
  const Params &p = s_p; const float s = s_inner;
  rs::frameBegin();
  rs::translate(CX, CY); rs::rotate((s_base + s_turn) * (float)DEG_TO_RAD); rs::scale(R, R);
  const float P = fmaxf(HUB + 0.02f, p.pupil - 0.07f * pulse), I = p.iris;
  const bool loading = s_em == 8;
  const float spin = (0.9f - P) * 2.2f + gx * 0.35f + (loading ? (float)fmod(T * 3.5 * s, 2 * PI) : 0);
  const float focus = (float)fmod(T * 0.25 * (0.3 + fabsf(gx)), 2 * PI) + gx * 0.8f;
  const int N = 9;
  const bool beam = p.beam > 0.5f, heart = !beam && p.heart > 0.5f;
  float fl = beam ? fminf(1, p.beam) * (1 - 0.6f * pulse * frand()) : 0;
  extern uint32_t g_prof[6]; uint32_t qb = micros();
  buildBase(I, fl, beam, heart);
  if (heart) {
    float beat = 1 + 0.05f * sinf((float)fmod(T * 9, 2 * PI));
    rs::save(); rs::scale(0.82f * beat, 0.82f * beat); rs::translate(0, 0.08f);
    auto heartPath = []() {
      rs::newPath(); rs::moveTo(0, 0.95f);
      rs::curveTo(-1.25f, 0.1f, -0.75f, -0.95f, 0, -0.35f); rs::curveTo(0.75f, -0.95f, 1.25f, 0.1f, 0, 0.95f); rs::closePath();
    };
    for (int k = 6; k > 0; k--) { rs::save(); float sc = 1 + 0.035f * k * p.glow; rs::scale(sc, sc); heartPath(); rs::fill(col(60, 0.07f)); rs::restore(); }
    heartPath();
    Stop hs[2] = {hstop(0, p.lit + 15, 1), hstop(1, p.lit - 12, 1)};
    buildGrad(s_heartLut, hs, 2, 0.3f, 1.0f, 1.1f);
    rs::fill(rs::lutPaint(s_heartLut, NG, 0, -0.025f, 1.1f)); rs::restore();
  } else if (!beam) {
    // (glow and the iris disk are in the base layer)
    const float m = (P + I) * 0.55f;
    static float bkey[5] = {-1};
    float bk[5] = {P, I, p.hue, p.sat, p.lit}; bool same = true;
    for (int i = 0; i < 5; i++) same &= fabsf(bk[i] - bkey[i]) < (i >= 2 ? 0.05f : 0.0008f);
    if (!same) memcpy(bkey, bk, sizeof bk);
    for (int sh = 0; sh < 2 && !same; sh++) {
      float shade = p.lit + (sh ? 4 : -4);
      Stop st[3] = {hstop(0, shade + 22, 1), hstop(0.5f, shade + 4, 1), hstop(1, shade - 16, 1)};
      buildGrad(s_blade[sh], st, 3, P, I, I + 0.02f);
    }
    g_prof[3] += micros() - qb;   // (reported as buswait: LUT build time)
    for (int k = 0; k < N; k++) {
      float a0 = spin + k * 2 * PI / N, a1 = a0 + 2 * PI / N;
      rs::newPath(); rs::moveTo(cosf(a0) * P, sinf(a0) * P);
      quad(cosf(a0 + 0.45f) * m, sinf(a0 + 0.45f) * m, cosf(a0 + 0.75f) * I, sinf(a0 + 0.75f) * I);
      rs::arc(0, 0, I, a0 + 0.75f, a1 + 0.75f);
      quad(cosf(a1 + 0.45f) * m, sinf(a1 + 0.45f) * m, cosf(a1) * P, sinf(a1) * P);
      rs::closePath(); rs::fill(rs::lutPaint(s_blade[k % 2], NG, 0, 0, I + 0.02f));
      rs::moveTo(cosf(a0) * P, sinf(a0) * P);
      quad(cosf(a0 + 0.45f) * m, sinf(a0 + 0.45f) * m, cosf(a0 + 0.75f) * I, sinf(a0 + 0.75f) * I);
      rs::stroke(0.012f, rs::flat(0, 0, 0, 0.55f));
    }
    // the dark polygonal opening the lens looks out through
    rs::newPath();
    for (int k = 0; k <= N; k++) { float a = spin + k * 2 * PI / N; if (k) rs::lineTo(cosf(a) * P, sinf(a) * P); else rs::moveTo(cosf(a) * P, sinf(a) * P); }
    rs::fill(rs::flat(1 / 255.f, 2 / 255.f, 3 / 255.f, 1), true);
    rs::stroke(0.015f, col(p.lit + 30, 0.7f));
    // focus ring with engraved ticks, turning with gaze
    rs::circle(0, 0, I + 0.035f); rs::stroke(0.028f, col(p.lit + 28, 0.9f));
    for (int lg = 0; lg < 2; lg++) {           // long and short ticks, one path each (they don't overlap)
      rs::newPath();
      for (int k = 0; k < 60; k++) {
        bool isLong = k % 5 == 0; if (isLong != (lg == 1)) continue;
        float a = focus + k * PI / 30, r0 = I + 0.07f, r1 = I + (isLong ? 0.15f : 0.11f);
        rs::moveTo(cosf(a) * r0, sinf(a) * r0); rs::lineTo(cosf(a) * r1, sinf(a) * r1);
      }
      rs::stroke(lg ? 0.018f : 0.01f, col(p.lit + (lg ? 25 : 10), lg ? 0.85f : 0.5f));
    }
    if (loading) {
      // progress ring: filled to the real upgrade percentage; a comet of dots chases round inside it
      const float RR = I + 0.075f, a0 = -PI / 2;
      rs::circle(0, 0, RR); rs::stroke(0.075f, col(p.lit - 10, 0.55f), true);
      float frac = s_pct < 0 ? (float)fmod(T * 0.32, 1.0) : s_shown;
      const float wd[3] = {0.16f, 0.11f, 0.075f}, al[3] = {0.18f, 0.3f, 1};
      for (int i = 0; i < 3; i++) {
        rs::newPath(); rs::arc(0, 0, RR, a0, a0 + fmaxf(0.02f, frac) * 2 * PI);
        rs::stroke(wd[i], col(p.lit + 42, al[i]), true);
      }
      float hd = a0 + (float)fmod(T * 6 * s, 2 * PI);
      float cr, cg, cb; hls(p.hue, 90, 85, &cr, &cg, &cb);
      for (int q = 0; q < 8; q++) {
        float aq = hd - q * 0.22f * s, rq = (P + I) / 2;
        rs::circle(cosf(aq) * rq, sinf(aq) * rq, 0.05f * (1 - q / 12.f)); rs::fill(rs::flat(cr, cg, cb, 1 - q / 8.f));
      }
    }
    // catch-light on the blades, never on the lens itself
    rs::save(); rs::translate(-I * 0.52f, -I * 0.52f); rs::rotate(-0.8f); rs::scale(0.07f, 0.045f);
    rs::circle(0, 0, 1); rs::restore();
    rs::fill(rs::flat(1, 1, 1, 0.55f));
  }
  if (p.fear > 0.05f) {
    // slit pupil, veins creeping in from the rim, the whole screen twitching (the group's alpha goes on each part)
    float fr = fminf(1, p.fear), jit = frand() < 0.08f ? (frand() - 0.5f) * 0.12f : 0;
    rs::save(); rs::translate(jit, 0);
    float sw = 0.24f + 0.05f * sinf((float)fmod(T * 4, 2 * PI));
    rs::moveTo(0, -I * 1.02f); quad(sw, 0, 0, I * 1.02f); quad(-sw, 0, 0, -I * 1.02f);
    rs::fill(rs::flat(0, 0, 0, fr));
    rs::Paint vein = col(p.lit + 22, 0.85f * fr);
    rs::newPath();
    for (int k = 0; k < 14; k++) {
      float va = k * 2.39996f + 0.3f, vx = cosf(va), vy = sinf(va);
      float ln = 0.3f + 0.12f * sinf(k * 7.1f + (float)fmod(T, 2 * PI));
      float mx = vx * (1 - ln * 0.5f) + vy * 0.05f * sinf(k * 3.3f), my = vy * (1 - ln * 0.5f) - vx * 0.05f * sinf(k * 3.3f);
      rs::moveTo(vx, vy); quad(mx, my, vx * (1 - ln), vy * (1 - ln));
    }
    rs::stroke(0.026f, vein, true);
    for (int k = 0; k < 14; k++) {
      float va = k * 2.39996f + 0.3f, vx = cosf(va), vy = sinf(va);
      float ln = 0.3f + 0.12f * sinf(k * 7.1f + (float)fmod(T, 2 * PI));
      float mx = vx * (1 - ln * 0.5f) + vy * 0.05f * sinf(k * 3.3f), my = vy * (1 - ln * 0.5f) - vx * 0.05f * sinf(k * 3.3f);
      rs::moveTo(mx, my); rs::lineTo(mx + vy * 0.07f, my - vx * 0.07f);
    }
    rs::stroke(0.009f, vein, true);
    rs::restore();
  }
  // lids: tilted top edge, bottom edge that bows into a smile; gaze shifts them a little
  float top = p.top + gy * 0.10f, bot = p.bot + gy * 0.06f;
  if (blink > 0) top += (bot - 0.02f - top) * blink;
  if (closed > 0) { top = top + (0.35f - top) * closed; bot = bot + (0.36f - bot) * closed; }
  const float tilt = p.tilt * s + gx * 0.08f; const int M = 24;
  for (int lid = 0; lid < 2; lid++) {
    float corner = lid ? 1.2f : -1.2f;
    auto edgeY = [&](float x) { return lid ? bot - p.curve * (1 - x * x) : top + tilt * x * 0.5f; };
    rs::newPath(); rs::moveTo(-1.2f, corner);
    for (int k = 0; k <= M; k++) { float x = -1.2f + 2.4f * k / M; rs::lineTo(x, edgeY(x)); }
    rs::lineTo(1.2f, corner); rs::closePath();
    rs::fill(rs::flat(1 / 255.f, 3 / 255.f, 5 / 255.f, 1));
    rs::newPath();
    for (int k = 0; k <= M; k++) { float x = -1.2f + 2.4f * k / M; rs::lineTo(x, edgeY(x)); }
    rs::stroke(0.025f, col(p.lit + 10, 0.6f));
  }
  if (p.tear > 0.05f && closed < 0.5f) {
    float ty = 0.4f + (float)fmod(T * 0.4, 1.0) * 0.5f, tx = -s * 0.55f;
    rs::newPath(); rs::moveTo(tx, ty - 0.12f); quad(tx + 0.08f, ty, tx, ty + 0.05f); quad(tx - 0.08f, ty, tx, ty - 0.12f);
    rs::fill(col(p.lit + 20, 0.9f * fminf(1, p.tear)));
  }
  if (p.fear > 0.05f && closed < 0.5f) {
    // blood running from the lower lid, two drips per eye on their own clocks
    rs::Paint blood = col(p.lit - 8, fminf(1, p.fear));
    const float D[2][3] = {{-0.3f, 0.37f, 0}, {0.22f, 0.29f, 0.45f}};
    for (auto &d : D) {
      float dx = d[0] * s, u = (float)fmod(T * d[1] + d[2], 1.0), y0 = bot - p.curve * (1 - dx * dx), ln = 0.08f + u * 0.55f;
      rs::newPath(); rs::rect(dx - 0.018f, y0 - 0.01f, 0.036f, ln); rs::fill(blood);
      rs::circle(dx, y0 + ln, 0.045f); rs::fill(blood);
    }
  }
  if (s_em == 5 && s > 0) {             // sleepy: a "z" floats up from Gene's right eye
    float zz = (float)fmod(T * 0.6, 1.0);
    rs::save(); rs::translate(0.4f, -0.5f - zz * 0.3f); rs::scale(0.32f, 0.32f);
    static const float Z[][2] = {{0.03f, -0.53f}, {0.46f, -0.53f}, {0.46f, -0.45f}, {0.17f, -0.09f}, {0.48f, -0.09f},
                                 {0.48f, 0}, {0.02f, 0}, {0.02f, -0.08f}, {0.31f, -0.44f}, {0.03f, -0.44f}};
    rs::newPath(); for (int i = 0; i < 10; i++) { if (i) rs::lineTo(Z[i][0], Z[i][1]); else rs::moveTo(Z[i][0], Z[i][1]); }
    rs::closePath(); rs::restore();
    rs::fill(col(70, 0.8f * (1 - zz)));
  }
  // (the dark rim and the round clip are applied per pixel in the final pass)
  if (p.fear > 0.5f && frand() < 0.05f) {
    rs::newPath(); rs::rect(-1, 2 * frand() - 1, 2, 2 * (0.08f + frand() * 0.3f)); rs::fill(rs::flat(0, 0, 0, 0.85f));
  }
  int32_t lv = (int32_t)(s_levelUntil - millis());
  if (lv > 0) {
    // just turned by voice: a level line through the middle and a notch at the eye's top, turned with it
    float a = fminf(1, lv / 2000.0f);
    rs::newPath(); rs::moveTo(-0.97f, 0); rs::lineTo(0.97f, 0); rs::stroke(0.02f, rs::flat(1, 1, 1, 0.85f * a));
    rs::newPath(); rs::moveTo(-0.06f, -0.97f); rs::lineTo(0.06f, -0.97f); rs::lineTo(0, -0.82f); rs::closePath();
    rs::fill(rs::flat(1, 1, 1, 0.85f * a));
  }
}

// ---- bands: base layer, vector items, then rim/clip, dither and RGB565; two cores, one band each at a time
static const int BH = 8, STRIDE = W + 4;
struct Ctx { uint32_t *px; int32_t *acc; uint16_t *out; };
static Ctx s_ctx[2];
static SemaphoreHandle_t s_go, s_done;
static uint8_t s_bayer[16];
static uint16_t s_r5[264], s_g6[264], s_b5[264];
static float s_inner2;                // (2 * 0.86 R)^2: inside it the rim factor is 1      // channel (+ dither) -> big-endian RGB565 bits, saturating
static uint32_t s_kBi;
static bool s_snap565;                 // snapshot of the RGB565 actually sent to the panel
static uint8_t *s_snap;                // snapshot target (RGB888, full frame, rim applied, no dither)                // index = (d2 in quarter px^2) * s_kBi >> 20

uint32_t g_prof[6];
static IRAM_ATTR void band(Ctx &c, int y0) {
  uint32_t q0 = micros();
  int h = min(BH, H - y0);
  float dyMin = (y0 <= CY && CY <= y0 + h) ? 0 : fminf(fabsf(y0 - CY), fabsf(y0 + h - CY));
  int half = (int)ceilf(sqrtf(fmaxf(0, R * R - dyMin * dyMin))) + 2;
  int xa = max(0, ((int)CX - half) & ~1), xb = min(W, ((int)CX + half + 1) & ~1);
  if (xb - xa < 2) return;
  for (int ry = 0; ry < h; ry++) {
    int32_t dy = 2 * (y0 + ry) + 1 - H, dy2 = dy * dy; uint32_t *row = c.px + ry * W;
    for (int x = xa; x < xb; x++) { int32_t dx = 2 * x + 1 - W; uint32_t i = ((uint32_t)(dx * dx + dy2) * s_kBi) >> 20; row[x] = i < NB ? s_baseLut[i] : 0; }
  }
  uint32_t q1 = micros();
  rs::renderBand(y0, h, c.px, c.acc, STRIDE, &c == &s_ctx[0] ? 0 : 1);
  uint32_t q2 = micros();
  if (s_snap && !s_snap565) {
    for (int ry = 0; ry < h; ry++) {
      int32_t dy = 2 * (y0 + ry) + 1 - H, dy2 = dy * dy; uint8_t *o = s_snap + ((y0 + ry) * W) * 3;
      for (int x = 0; x < W; x++) {
        int32_t dx = 2 * x + 1 - W; uint32_t i = ((uint32_t)(dx * dx + dy2) * s_kBi) >> 20;
        uint32_t f = (x >= xa && x < xb && i < NB) ? s_finLut[i] : 0, v = c.px[ry * W + x];
        o[x * 3] = ((v >> 16) & 255) * f >> 8; o[x * 3 + 1] = ((v >> 8) & 255) * f >> 8; o[x * 3 + 2] = (v & 255) * f >> 8;
      }
    }
    return;
  }
  int w = xb - xa;
  for (int ry = 0; ry < h; ry++) {
    int32_t dy = 2 * (y0 + ry) + 1 - H, dy2 = dy * dy; uint32_t *row = c.px + ry * W; uint16_t *o = c.out + ry * w - xa;
    const int db = ((y0 + ry) & 3) * 4;
    // inside r < 0.86 the rim factor is 1: only dither + 565 there; the rim and the outside go through the table
    float in2 = s_inner2 - (float)dy2; int ia = xb, ib = xb;
    if (in2 > 0) { int hw = (int)(sqrtf(in2) * 0.5f) - 1; ia = max(xa, (int)CX - hw); ib = min(xb, (int)CX + hw); if (ib < ia) ia = ib = xb; }
    auto rim = [&](int from, int to) {
      for (int x = from; x < to; x++) {
        int32_t dx = 2 * x + 1 - W; uint32_t i = ((uint32_t)(dx * dx + dy2) * s_kBi) >> 20;
        uint32_t f = i < NB ? s_finLut[i] : 0;
        if (!f) { o[x] = 0; continue; }
        uint32_t v = row[x]; int d = s_bayer[db + (x & 3)];
        if (f < 256) v = ((((v & 0xFF00FF) * f) >> 8) & 0xFF00FF) | ((((v & 0xFF00) * f) >> 8) & 0xFF00);
        o[x] = s_r5[(v >> 16) + (d >> 1)] | s_g6[((v >> 8) & 255) + (d >> 2)] | s_b5[(v & 255) + (d >> 1)];
      }
    };
    rim(xa, ia);
    {
      const uint16_t *R4[4], *G4[4], *B4[4];
      for (int k = 0; k < 4; k++) { int d = s_bayer[db + k]; R4[k] = s_r5 + (d >> 1); G4[k] = s_g6 + (d >> 2); B4[k] = s_b5 + (d >> 1); }
      int x = ia;
      for (; x < ib && (x & 3); x++) { uint32_t v = row[x]; int k = x & 3; o[x] = R4[k][v >> 16] | G4[k][(v >> 8) & 255] | B4[k][v & 255]; }
      for (; x + 4 <= ib; x += 4) {
        uint32_t v0 = row[x], v1 = row[x + 1], v2 = row[x + 2], v3 = row[x + 3];
        uint16_t a0 = R4[0][v0 >> 16] | G4[0][(v0 >> 8) & 255] | B4[0][v0 & 255];
        uint16_t a1 = R4[1][v1 >> 16] | G4[1][(v1 >> 8) & 255] | B4[1][v1 & 255];
        uint16_t a2 = R4[2][v2 >> 16] | G4[2][(v2 >> 8) & 255] | B4[2][v2 & 255];
        uint16_t a3 = R4[3][v3 >> 16] | G4[3][(v3 >> 8) & 255] | B4[3][v3 & 255];
        o[x] = a0; o[x + 1] = a1; o[x + 2] = a2; o[x + 3] = a3;
      }
      for (; x < ib; x++) { uint32_t v = row[x]; int k = x & 3; o[x] = R4[k][v >> 16] | G4[k][(v >> 8) & 255] | B4[k][v & 255]; }
    }
    rim(ib, xb);
  }
  uint32_t q3 = micros();
  if (s_snap) {                          // s_snap565: decode what would be pushed
    for (int ry = 0; ry < h; ry++) for (int x = xa; x < xb; x++) {
      uint16_t be = c.out[ry * w + (x - xa)], v = (uint16_t)(be >> 8 | be << 8); uint8_t *o = s_snap + ((y0 + ry) * W + x) * 3;
      o[0] = (v >> 11) << 3; o[1] = ((v >> 5) & 63) << 2; o[2] = (v & 31) << 3;
    }
    return;
  }
  xSemaphoreTake(s_busMx, portMAX_DELAY);
  uint32_t q4 = micros(); (void)q3;
  s_panel->startWrite(); s_panel->writeAddrWindow(xa, y0, w, h); s_bus->writeBytes((uint8_t *)c.out, w * h * 2); s_panel->endWrite();
  xSemaphoreGive(s_busMx);
  if (&c == &s_ctx[0]) { g_prof[0] += q1 - q0; g_prof[1] += q2 - q1; g_prof[2] += q3 - q2; g_prof[4] += micros() - q4; }
}
static void worker(void *) {
  for (;;) {
    xSemaphoreTake(s_go, portMAX_DELAY);
    for (int y = BH; y < H; y += 2 * BH) band(s_ctx[1], y);
    xSemaphoreGive(s_done);
  }
}

bool eye::begin(int bright) {
  s_bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_D0, LCD_D1, LCD_D2, LCD_D3);
  s_panel = new Arduino_CO5300(s_bus, LCD_RST, 0, W, H, 6, 0, 0, 0);
  if (!s_panel->begin(80000000)) return false;
  s_panel->fillScreen(0);
  setBrightness(bright);
  if (!rs::begin(W, H)) return false;
  for (int i = 0; i < 2; i++) {
    s_ctx[i].px = (uint32_t *)heap_caps_malloc(W * BH * 4, MALLOC_CAP_SPIRAM);     // PSRAM: internal RAM is kept for TLS
    s_ctx[i].acc = (int32_t *)heap_caps_calloc((BH + 1) * STRIDE, 4, MALLOC_CAP_SPIRAM);
    s_ctx[i].out = (uint16_t *)heap_caps_malloc(W * BH * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!s_ctx[i].px || !s_ctx[i].acc || !s_ctx[i].out || !rs::cellsBegin(i, BH)) return false;
  }
  static const uint8_t B4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  for (int i = 0; i < 16; i++) s_bayer[i] = B4[i];
  for (int v = 0; v < 264; v++) {
    int c = min(v, 255); uint16_t r = (c >> 3) << 11, g = (c >> 2) << 5, b = c >> 3;
    s_r5[v] = (uint16_t)(r >> 8 | r << 8); s_g6[v] = (uint16_t)(g >> 8 | g << 8); s_b5[v] = (uint16_t)(b >> 8 | b << 8);
  }
  s_kB = NB / (R * R); s_kBi = (uint32_t)lrint(NB * 1048576.0 / (4.0 * R * R));
  for (int i = 0; i < NB; i++) s_rTab[i] = sqrtf((i + 0.5f) / NB);
  s_inner2 = (2 * 0.85f * R) * (2 * 0.85f * R);
  for (int i = 0; i < NB; i++) {        // rim: radial 0.86 -> 1, alpha 0 -> 0.85; then the round clip at r = 1
    float r = sqrtf((i + 0.5f) / NB), rimA = fminf(1, fmaxf(0, (r - 0.86f) / 0.14f)) * 0.85f;
    s_finLut[i] = (uint16_t)lrintf(256 * (1 - rimA) * cover(1, r));
  }
  s_busMx = xSemaphoreCreateMutex(); s_go = xSemaphoreCreateBinary(); s_done = xSemaphoreCreateBinary();
  // the second half of each frame renders on core 1 at the loop task's priority, so speech and network there keep their share
  xTaskCreatePinnedToCore(worker, "eyeband", 6144, nullptr, 1, nullptr, 1);
  s_lastFrame = millis();
  return true;
}
// one exact frame (no easing, no randomness, no dither) as RGB888 over Serial: a "SNAP 466 466" line, then the raw bytes
void eye::snapshot(const char *em, double t, float gx, float gy, float blink, float closed, float pulse, float pct,
                   int rot, float turn, int inner, float hub, bool raw) {
  s_snap565 = raw;
  uint8_t *buf = (uint8_t *)heap_caps_malloc(W * H * 3, MALLOC_CAP_SPIRAM);
  if (!buf) { Serial.println("{\"error\":\"snapshot memory\"}"); return; }
  int oldEm = s_em; Params oldP = s_p; float oldTurn = s_turn, oldPct = s_pct, oldShown = s_shown; int oldBase = s_base, oldInner = s_inner; float oldHub = HUB;
  for (int i = 0; i < NE; i++) if (!strcmp(em, EMOTES[i].name)) { s_em = i; s_p = EMOTES[i].p; }
  s_turn = turn; s_base = rot; s_inner = inner >= 0 ? 1 : -1; s_pct = pct; s_shown = pct / 100; HUB = hub; s_noRand = true;
  render(t, blink, gx, gy, closed, pulse);
  s_snap = buf; memset(buf, 0, W * H * 3);
  for (int y = 0; y < H; y += BH) band(s_ctx[0], y);
  s_snap = nullptr; s_noRand = false;
  s_em = oldEm; s_p = oldP; s_turn = oldTurn; s_pct = oldPct; s_shown = oldShown; s_base = oldBase; s_inner = oldInner; HUB = oldHub;
  Serial.printf("SNAP %d %d\n", W, H); Serial.flush();
  for (int i = 0; i < W * H * 3; i += 4096) { Serial.write(buf + i, min(4096, W * H * 3 - i)); }
  Serial.flush(); Serial.println(); free(buf);
}
void eye::setBrightness(int pct) { s_bright = constrain(pct, 0, 100); s_panel->setBrightness((uint8_t)(s_bright * 255 / 100)); }
void eye::blank() { xSemaphoreTake(s_busMx, portMAX_DELAY); s_panel->fillScreen(0); xSemaphoreGive(s_busMx); }

// ---- gene_eyes tick(), at whatever rate frames come (each step is scaled to 25 fps ticks)
static float ease(float k, float n) { return 1 - powf(1 - k, n); }
void eye::frame() {
  uint32_t ms = millis(); float n = fminf(10, (ms - s_lastFrame) / 40.0f); s_lastFrame = ms;
  double t = now();
  if (!s_auto && ms - s_lastEvent > 6000) s_auto = true;      // the Pi has stopped sending blinks and glances
  const Params &goal = EMOTES[s_em].p;
  float *pp = (float *)&s_p; const float *gp = (const float *)&goal; float k = ease(0.18f, n);
  for (int i = 0; i < NP; i++) {
    float d = gp[i] - pp[i];
    if (i == 4) d = fmodf(fmodf(d, 360) + 540, 360) - 180;  // hue: the short way round the colour wheel
    pp[i] += d * k;
    if (i == 4) { pp[i] = fmodf(pp[i], 360); if (pp[i] < 0) pp[i] += 360; }
  }
  if (fabsf(s_tiltGoal - s_turn) > 0.05f) s_turn += (s_tiltGoal - s_turn) * ease(0.1f, n); else s_turn = s_tiltGoal;
  s_lid += ((s_closed ? 1.f : 0.f) - s_lid) * ease(0.45f, n);
  s_lid = s_lid > 0.99f ? 1 : s_lid < 0.01f ? 0 : s_lid;
  if (s_em == 8 && s_pct >= 0) s_shown += (s_pct / 100 - s_shown) * ease(0.12f, n);
  // blinks and glances: the Pi's events, or our own when it is quiet
  bool noBlink = s_em == 5 || s_em == 7 || s_em == 10 || s_em == 9;
  if (s_auto && !noBlink && s_blinkStart < 0 && t > s_nextBlink) s_blinkStart = t;
  float blink = 0;
  if (s_blinkStart >= 0) {
    float u = (float)((t - s_blinkStart) / 0.16);
    blink = u < 1 ? u : (u < 2 ? 2 - u : 0);
    if (u >= 2) { s_blinkStart = -1; s_nextBlink = t + 2.2 + frand() * 3.5; }
    if (noBlink) blink = 0;
  }
  if (s_em == 8) s_tx = s_ty = 0;                             // eyes steady on the progress while upgrading
  else if (s_auto && t > s_nextGaze) {
    s_tx = frand() * 2 - 1; s_ty = frand() * 1.4f - 0.7f;
    s_pulse = fmaxf(s_pulse, 0.35f); s_nextGaze = t + 0.9 + frand() * 1.8;
  }
  float kg = ease(0.2f, n); s_gx += (s_tx - s_gx) * kg; s_gy += (s_ty - s_gy) * kg;
  s_pulse *= powf(0.88f, n);
  s_blink = blink;

  uint32_t q = micros();
  render(t, blink, s_gx, s_gy, s_lid, s_pulse);
  g_prof[5] += micros() - q;
  xSemaphoreGive(s_go);
  for (int y = 0; y < H; y += 2 * BH) band(s_ctx[0], y);
  xSemaphoreTake(s_done, portMAX_DELAY);
  s_frameMs = millis() - ms; s_frames++;
}
