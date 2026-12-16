// Port of AirBubble's Bubble.cs (sprite, behaviour, sounds) and the ring/card parts of ArBubbles.cs.
// Function and constant names follow the C# so the two can be compared line by line.
#include "face.h"
#include "board.h"
#include "audio.h"
#include "card_font.h"
#include <Arduino_GFX_Library.h>
#include <math.h>

typedef uint32_t argb;                      // 0xAARRGGBB, not premultiplied (System.Drawing's Format32bppArgb)
static inline argb C(int a, int r, int g, int b) { return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; }
static inline argb WithA(int a, argb c) { return (c & 0xFFFFFF) | (uint32_t)a << 24; }   // Color.FromArgb(alpha, color)
static inline int Aof(argb c) { return c >> 24; }
static const double Deg = M_PI / 180;
static int Round(double v) { return (int)lrint(v); }          // Math.Round: ties to even

// ---------------------------------------------------------------- .NET Framework System.Random (seeded), for the pop frames
struct NetRandom {
  int SeedArray[56]; int inext, inextp;
  static const int MBIG = 2147483647, MSEED = 161803398;
  NetRandom(int Seed) {
    int subtraction = (Seed == INT32_MIN) ? INT32_MAX : abs(Seed);
    int mj = MSEED - subtraction, mk = 1;
    SeedArray[55] = mj;
    for (int i = 1; i < 55; i++) { int ii = (21 * i) % 55; SeedArray[ii] = mk; mk = mj - mk; if (mk < 0) mk += MBIG; mj = SeedArray[ii]; }
    for (int k = 1; k < 5; k++) for (int i = 1; i < 56; i++) { SeedArray[i] -= SeedArray[1 + (i + 30) % 55]; if (SeedArray[i] < 0) SeedArray[i] += MBIG; }
    inext = 0; inextp = 21;
  }
  int InternalSample() {
    int a = inext, b = inextp;
    if (++a >= 56) a = 1; if (++b >= 56) b = 1;
    int r = SeedArray[a] - SeedArray[b];
    if (r == MBIG) r--; if (r < 0) r += MBIG;
    SeedArray[a] = r; inext = a; inextp = b; return r;
  }
  double Sample() { return InternalSample() * (1.0 / MBIG); }
  int Next(int lo, int hi) { return (int)(Sample() * ((long long)hi - lo)) + lo; }
};
static double Rnd() { return (double)esp_random() / 4294967296.0; }   // m_Rng.NextDouble()

// ---------------------------------------------------------------- pixel art (Bubble.cs "pixel art")
static const int N = 32, PN = 48;
static const argb Outline = C(255, 40, 70, 150), Rim = C(235, 140, 196, 255), Fill = C(70, 220, 240, 255), Shade = C(120, 160, 205, 255);
static const argb Pink = C(150, 255, 170, 230), Mint = C(130, 175, 255, 215), Shine = C(255, 255, 255, 255), Ink = C(255, 26, 24, 46);
static const argb EyeW = C(255, 255, 255, 255), EyeS = C(255, 200, 214, 240), MouthC = C(255, 78, 14, 36), Tooth = C(255, 255, 255, 255);
static const argb ToothS = C(255, 196, 206, 228), Tongue = C(255, 232, 84, 124), TongueD = C(255, 170, 46, 82), PopYellow = C(255, 255, 224, 72);

static void Body(argb *b) {
  const double c = 16, R = 15.5;
  for (int y = 0; y < N; y++)
    for (int x = 0; x < N; x++) {
      double px = x + 0.5 - c, py = y + 0.5 - c, d = sqrt(px * px + py * py);
      if (d > R) continue;
      argb col;
      if (d > R - 1.1) col = Outline;
      else if (d > R - 2.3) col = Rim;
      else {
        double nx = px / d, ny = py / d, light = (nx + ny) * 0.707;   // lower right is in shadow
        bool dither = ((x + y) & 1) == 0;
        col = Fill;
        if (d > 8 && (light > 0.55 || (light > 0.35 && dither))) col = Shade;
        if (d > R - 4.3 && d <= R - 2.3) {
          if (nx < -0.2 && ny > 0.25) col = Pink;                              // iridescent sheen
          else if (nx > 0.3 && ny < -0.1 && (dither || ny < -0.5)) col = Mint;
        }
        double ang = atan2(py, px) / Deg;                                      // highlight streak (upper left)
        if (d > 10.4 && d < 12.4 && ang < -112 && ang > -160) col = Shine;
      }
      b[y * N + x] = col;
    }
  const int pts[5][2] = {{9, 9}, {10, 9}, {9, 10}, {23, 24}, {24, 23}};
  for (auto &p : pts) b[p[1] * N + p[0]] = Shine;
}

// mouth: 0 nearly closed, 1 half open, 2 the big grin
static void Face(argb *b, bool blink, int pdx, int pdy, int mouth) {
  memset(b, 0, N * N * 4);
  Body(b);
  auto Set = [&](int x, int y, argb c) { if (x >= 0 && y >= 0 && x < N && y < N) b[y * N + x] = c; };
  for (int ex : {8, 17}) {                                                     // eyes: big ovals, 7 x 9
    const int ey = 5, ew = 7, eh = 9;
    double cx = ex + ew / 2.0, cy = ey + eh / 2.0;
    if (blink) {                                                               // closed: happy arcs ^ ^
      for (int x = 0; x < ew; x++) { int yy = ey + 5 - (x == 0 || x == ew - 1 ? 0 : x == 1 || x == ew - 2 ? 1 : 2); Set(ex + x, yy, Ink); }
      continue;
    }
    for (int y = ey; y < ey + eh; y++)
      for (int x = ex; x < ex + ew; x++) {
        double u = (x + 0.5 - cx) / (ew / 2.0), v = (y + 0.5 - cy) / (eh / 2.0), r = u * u + v * v;
        if (r > 1.08) continue;
        Set(x, y, r > 0.62 ? Ink : (u + v > 0.55 ? EyeS : EyeW));
      }
    int px = ex + (ex == 8 ? 3 : 2) + pdx, py = ey + 3 + pdy;                  // pupil 2 x 3 with a glint
    for (int y = py; y < py + 3; y++) for (int x = px; x < px + 2; x++) Set(x, y, Ink);
    Set(px, py, EyeW);
  }
  const double mcx = 16, top = 16.5, halfW = 10;                               // a huge grin full of pointy teeth
  double depth = mouth == 2 ? 9 : mouth == 1 ? 6 : 3;
  for (int x = 6; x < 26; x++) {
    double u = (x + 0.5 - mcx) / halfW; if (fabs(u) >= 1) continue;
    int y0 = Round(top + u * u * 1.5), y1 = Round(top + depth * sqrt(1 - u * u));
    if (y1 <= y0 + 1) { Set(x, y0, Ink); continue; }
    for (int y = y0; y <= y1; y++) {
      argb col = MouthC;
      if (y == y0 || y == y1) col = Ink;
      else if (y == y0 + 1) col = x % 3 == 0 ? ToothS : Tooth;
      else if (y == y0 + 2 && y1 - y0 > 5) col = x % 3 == 1 ? Tooth : MouthC;
      else if (y == y1 - 1 && y1 - y0 > 4) col = x % 3 == 2 ? ToothS : Tooth;
      else if (y == y1 - 2 && y1 - y0 > 6) col = x % 3 == 0 ? Tooth : MouthC;
      else {
        double tu = (x + 0.5 - mcx) / 4.5, tv = (y + 0.5 - (y1 - 2.2)) / 2.4;   // tongue
        if (tu * tu + tv * tv < 1) col = tv > 0.1 ? TongueD : Tongue;
      }
      Set(x, y, col);
    }
    if (fabs(u) > 0.9) Set(x, y0, Ink);                                        // close the mouth corners
  }
}

static const char *s_Font[] = {"111101111100100", "111101101101111", "111101111100100", "010010010000010"};   // "POP!" 3x5

static void PopFrame(argb *b, int f, int frames) {
  memset(b, 0, PN * PN * 4);
  auto Set = [&](int x, int y, argb c) { b[y * PN + x] = c; };
  double k = (f + 1.0) / frames, c = PN / 2.0;
  NetRandom rng(7);
  if (f == 0) {                                                                // the skin tears: a broken ring and a flash
    for (int y = 0; y < PN; y++)
      for (int x = 0; x < PN; x++) {
        double px = x + 0.5 - c, py = y + 0.5 - c, d = sqrt(px * px + py * py), a = atan2(py, px) / Deg;
        if (d > 15 && d < 17.2 && (((int)((a + 180) / 22)) & 1) == 0) Set(x, y, (int)(a + 180) % 44 < 8 ? Shine : Rim);
        else if (d < 6 && ((x + y) & 1) == 0) Set(x, y, C(150, 255, 255, 255));
      }
    return;
  }
  int alpha = (int)(255 * (1 - k * 0.75));                                     // droplets flying out
  for (int i = 0; i < 14; i++) {
    double a = (i / 14.0 * 360 + rng.Next(-9, 9)) * Deg, r = 13 + k * (9 + rng.Next(0, 5));
    int x = (int)(c + cos(a) * r), y = (int)(c + sin(a) * r), s = f < 3 ? 2 : 1;
    argb col = WithA(alpha, i % 3 == 0 ? Shine : i % 3 == 1 ? Rim : Pink);
    for (int yy = y; yy < y + s; yy++) for (int xx = x; xx < x + s; xx++) if (xx >= 0 && yy >= 0 && xx < PN && yy < PN) Set(xx, yy, col);
  }
  for (int i = 0; i < 4 && f < frames - 1; i++) {                             // sparkles
    double a = (45 + i * 90) * Deg, r = 7 + k * 6;
    int x = (int)(c + cos(a) * r), y = (int)(c + sin(a) * r);
    const int P[5][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (auto &p : P) if (x + p[0] >= 0 && y + p[1] >= 0 && x + p[0] < PN && y + p[1] < PN) Set(x + p[0], y + p[1], WithA(alpha, PopYellow));
  }
  int tx = (PN - 15) / 2, ty = 6 - f;                                          // "POP!" rising
  for (int ch = 0; ch < 4; ch++)
    for (int i = 0; i < 15; i++) {
      if (s_Font[ch][i] != '1') continue;
      int x = tx + ch * 4 + i % 3, y = ty + i / 3;
      if (y < 0) continue;
      for (int oy = -1; oy <= 1; oy++) for (int ox = -1; ox <= 1; ox++) {
        int xx = x + ox, yy = y + oy;
        if (xx >= 0 && yy >= 0 && xx < PN && yy < PN && Aof(b[yy * PN + xx]) == 0) Set(xx, yy, WithA(alpha, Ink));
      }
      Set(x, y, WithA(alpha, PopYellow));
    }
}

// ---------------------------------------------------------------- chiptune sounds (square-wave sweep, fast decay)
static int16_t *s_PopWav, *s_AppearWav; static size_t s_PopN, s_AppearN;
static int16_t *Synth(double seconds, double f0, double f1, bool click, size_t *outN) {
  const int rate = AUDIO_RATE;                                                 // AirBubble: 22050; same sweep and envelope
  int n = (int)(rate * seconds);
  int16_t *w = (int16_t *)ps_malloc(n * 2); *outN = n;
  NetRandom rng(3); double phase = 0;
  for (int i = 0; i < n; i++) {
    double t = (double)i / n, f = f0 * pow(f1 / f0, t);
    phase += f / rate;
    double s = fmod(phase, 1) < 0.5 ? 1 : -1, env = exp(-t * 4.5) * fmin(1, i / 40.0);
    if (click && i < rate * 0.006) s = s * 0.4 + (rng.Sample() * 2 - 1) * 0.9;
    w[i] = (int16_t)(s * env * 0.22 * 32767);
  }
  return w;
}
static volatile int s_sound;                                                   // 1 pop, 2 appear: played by the sound task
static void soundTask(void *) {
  for (;;) {
    int s = s_sound;
    if (s) { s_sound = 0; audio::playBegin(); if (s == 1) audio::play(s_PopWav, s_PopN, false); else audio::play(s_AppearWav, s_AppearN, false); audio::playEnd(); }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ---------------------------------------------------------------- behaviour (Bubble.cs Update / Hover)
enum State { Hidden, Appearing, Floating, Popping };
static volatile State m_State = Hidden;
static double m_T, m_StateT, m_NextBlink = 2, m_BlinkUntil, m_NextTarget;
static double Yaw, Pitch, Dist = 1.1, m_VYaw, m_VPitch, m_TYaw, m_TPitch, m_TDist = 1.1, m_Tilt;
static int m_PupilX, m_PupilY;
static bool Hovered, m_Summon;
static double m_HomeYaw, m_HomePitch, m_LastCurYaw, m_LastCurPitch, m_LastPushT = -10;
static bool m_HaveCursor, m_HaveHome;
static const double Size = 0.10, PopTime = 0.42;
static const double PushMax = 7, PushGain = 0.45, PushRim = 0.6;

// Screen mapping. AirBubble's spot for him: 0.7 x the main screen's distance (1.13 m in AirBubble's settings) = 0.79 m.
// At that distance his 0.1 m sprite should be 224 px (7 px per sprite pixel, about the size one sprite pixel is in the glasses).
static const double NEAR = 0.79;
static const double PPD = 224.0 / (2 * atan(Size / 2 / NEAR) / Deg);          // screen px per degree
static const int HX = LCD_W / 2, HY = 190;                                     // his home on the screen
static const double LEASH = 3.0;                                               // deg: pushed further, his spot floats back

// cursor (the touch point)
static volatile int16_t s_curX, s_curY; static volatile bool s_curDown, s_haveCur; static volatile uint32_t s_curMs;
static double CurYaw() { return -(s_curX - HX) / PPD; }
static double CurPitch() { return -(s_curY - HY) / PPD; }

static double Clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static double Bob() { return sin(m_T * 2.1) * 0.7; }
static double Scale() {
  if (m_State == Appearing) { double k = m_StateT / 0.5; return k < 0.7 ? k / 0.7 * 1.15 : 1.15 - (k - 0.7) / 0.3 * 0.15; }
  return 1;
}

static void Hover(double dt) {
  if (!m_HaveHome || m_State == Appearing) { m_HomeYaw = Yaw; m_HomePitch = Pitch; m_HaveHome = true; }
  bool live = s_curDown;
  if (live && dt > 0) {                                                        // cursor bump: only from movement toward him
    double curYaw = CurYaw(), curPitch = CurPitch(), cosP = cos(Pitch * Deg);
    double cvx = m_HaveCursor ? (curYaw - m_LastCurYaw) * cosP / dt : 0, cvy = m_HaveCursor ? (curPitch - m_LastCurPitch) / dt : 0;
    if (fabs(cvx) * dt > 20 || fabs(cvy) * dt > 20) cvx = cvy = 0;
    double nx = (Yaw - curYaw) * cosP, ny = Pitch - curPitch, d = sqrt(nx * nx + ny * ny);
    double rad = atan(Size * Scale() * 0.5 / Dist) / Deg, contact = rad + 0.5;
    if (d < contact && d > rad * PushRim) {
      nx /= d; ny /= d;
      double toward = cvx * nx + cvy * ny;
      if (toward > 0) {
        double want = fmin(toward * PushGain, PushMax);
        double vn = m_VYaw * cosP * nx + m_VPitch * ny;
        if (vn < want) { double add = (want - vn) * fmin(1, dt * 25); m_VYaw += add * nx / cosP; m_VPitch += add * ny; m_LastPushT = m_T; }
      }
    }
    m_LastCurYaw = curYaw; m_LastCurPitch = curPitch; m_HaveCursor = true;
  } else m_HaveCursor = false;

  bool gliding = m_T - m_LastPushT < 0.3 || sqrt(m_VYaw * m_VYaw + m_VPitch * m_VPitch) > 1.5;
  if (gliding) {
    double drag = exp(-3.0 * dt);
    m_VYaw *= drag; m_VPitch *= drag;
    m_HomeYaw = Yaw; m_HomePitch = Pitch;
    m_TYaw = Yaw; m_TPitch = Pitch; m_NextTarget = m_T + 1 + Rnd() * 2;
  } else {
    bool returning = false;                                                   // pushed too far: his spot floats back
    double ty = Clamp(m_HomeYaw, -LEASH, LEASH), tp = Clamp(m_HomePitch, -LEASH, LEASH), k = fmin(1, dt * 0.5);
    if (ty != m_HomeYaw || tp != m_HomePitch) { m_HomeYaw += (ty - m_HomeYaw) * k; m_HomePitch += (tp - m_HomePitch) * k; m_TYaw = m_HomeYaw; m_TPitch = m_HomePitch; m_NextTarget = m_T + 1; returning = true; }
    if (m_T >= m_NextTarget) {                                                // idle: a lazy little drift around home
      m_TYaw = m_HomeYaw + (Rnd() * 2 - 1) * 2.5;
      m_TPitch = m_HomePitch + (Rnd() * 2 - 1) * 1.5;
      m_NextTarget = m_T + 3 + Rnd() * 4;
    }
    double ay = (m_TYaw - Yaw) * 0.3 - m_VYaw * 1.3, ap = (m_TPitch - Pitch) * 0.3 - m_VPitch * 1.3;
    m_VYaw += ay * dt; m_VPitch += ap * dt;
    double sp = sqrt(m_VYaw * m_VYaw + m_VPitch * m_VPitch), max = returning ? 5 : 1.2;
    if (sp > max) { m_VYaw *= max / sp; m_VPitch *= max / sp; }
  }
  Yaw += m_VYaw * dt; Pitch = Clamp(Pitch + m_VPitch * dt, -45, 50);
  Dist += (m_TDist - Dist) * fmin(1, dt * 0.4);
  m_Tilt += (Clamp(-m_VYaw * 1.2, -14, 14) - m_Tilt) * fmin(1, dt * 3);
}

static void Update(double dt) {
  m_T += dt; m_StateT += dt;
  switch (m_State) {
    case Hidden:
      if (!m_Summon) return;
      m_Summon = false;
      // AirBubble picks a spot around the screens; here his spot is home, the middle of the screen
      Yaw = m_TYaw = 0; Pitch = m_TPitch = 0; m_TDist = NEAR * (0.85 + Rnd() * 0.3); Dist = m_TDist; m_VYaw = m_VPitch = 0;
      m_TDist = NEAR * (0.85 + Rnd() * 0.3); m_NextTarget = m_T + 4 + Rnd() * 5;
      m_State = Appearing; m_StateT = 0;
      s_sound = 2;
      break;
    case Appearing: if (m_StateT >= 0.5) { m_State = Floating; m_StateT = 0; } break;
    case Popping: if (m_StateT >= PopTime) { m_State = Hidden; m_StateT = 0; } return;
    default: break;
  }
  Hover(dt);
  if (m_T >= m_NextBlink) { m_BlinkUntil = m_T + 0.13; m_NextBlink = m_T + 2.2 + Rnd() * 3.5; }
  if (s_haveCur && millis() - s_curMs < 6000) {                               // eyes follow the cursor (whole pixels, max 1 each way)
    double dy = CurYaw() - Yaw, dp = CurPitch() - Pitch;
    m_PupilX = dy < -2 ? 1 : dy > 2 ? -1 : 0;
    m_PupilY = dp > 2 ? -1 : dp < -2 ? 1 : 0;
  } else m_PupilX = m_PupilY = 0;
  double rad = atan(Size * Scale() * 0.5 / Dist) / Deg;                        // Hovered: the cursor is on him
  double hx = (Yaw - CurYaw()) * cos(Pitch * Deg), hy = Pitch + Bob() - CurPitch();
  Hovered = s_curDown && sqrt(hx * hx + hy * hy) < rad * 1.1;
}

// ---------------------------------------------------------------- the card state (CrewAgent fields)
static SemaphoreHandle_t s_mx;
static String s_Card; static uint32_t s_CardUntil, s_CardSince; static bool s_CardSet;
static String s_Doing; static uint32_t s_DoingUntil;
static volatile bool s_Listening, s_Thinking, s_Speaking;
static const uint8_t TR = 140, TG = 196, TB = 255;                            // s_TintColor[0]: Bubble's blue

// ---------------------------------------------------------------- drawing into a PSRAM frame buffer
static Arduino_DataBus *s_bus; static Arduino_CO5300 *s_panel;
static uint16_t *s_fb; static int s_bright = 80;

static argb s_pop[6][PN * PN];

// While s_img is set, Blend composites into that ARGB image instead (the card is drawn once into one, then blitted).
static int s_bx0, s_bx1;                                                       // this frame's drawn columns
static argb *s_img; static int s_imgX, s_imgY, s_imgW, s_imgH;
static void ImgBlend(int x, int y, uint8_t r, uint8_t g, uint8_t b, int a) {
  x -= s_imgX; y -= s_imgY; if (x < 0 || y < 0 || x >= s_imgW || y >= s_imgH) return;
  argb &d = s_img[y * s_imgW + x];
  float sa = a / 255.0f, da = Aof(d) / 255.0f, oa = sa + da * (1 - sa); if (oa <= 0) return;
  auto ch = [&](int sc, int dc) { return (int)((sc * sa + dc * da * (1 - sa)) / oa + 0.5f); };
  d = C((int)(oa * 255 + 0.5f), ch(r, (d >> 16) & 255), ch(g, (d >> 8) & 255), ch(b, d & 255));
}
static inline void Blend(int x, int y, uint8_t r, uint8_t g, uint8_t b, int a) {
  if (s_img) { ImgBlend(x, y, r, g, b, a); return; }
  if (x < 0 || y < 0 || x >= LCD_W || y >= LCD_H || a <= 5) return;          // alpha test > 0.02
  uint16_t &d = s_fb[y * LCD_W + x];
  int dr = (d >> 8) & 0xF8, dg = (d >> 3) & 0xFC, db = (d << 3) & 0xF8;
  int k = a + (a >> 7);                                                       // a/255 as /256
  dr += ((r - dr) * k) >> 8; dg += ((g - dg) * k) >> 8; db += ((b - db) * k) >> 8;
  d = (uint16_t)(((dr & 0xF8) << 8) | ((dg & 0xFC) << 3) | (db >> 3));
}

// A textured quad: centre (cx, cy) px, half sizes, rotation (deg, counter-clockwise as in GL), nearest texels.
// Texture coordinates are affine in x, so each row starts once and steps per pixel (single-precision floats: the
// S3's FPU has no doubles).
static void Quad(const argb *tex, int tn, double cxd, double cyd, double hwd, double hhd, double rotDeg, int *y0, int *y1) {
  float cx = cxd, cy = cyd, hw = hwd, hh = hhd;
  float cs = cosf(rotDeg * Deg), sn = sinf(rotDeg * Deg), R = sqrtf(hw * hw + hh * hh) + 1;
  int xa = max(0, (int)(cx - R)), xb = min(LCD_W - 1, (int)(cx + R)), ya = max(0, (int)(cy - R)), yb = min(LCD_H - 1, (int)(cy + R));
  *y0 = min(*y0, ya); *y1 = max(*y1, yb); s_bx0 = min(s_bx0, xa); s_bx1 = max(s_bx1, xb);
  float iu = tn / (2 * hw), iv = tn / (2 * hh);                               // texels per local px
  float du = cs * iu, dv = sn * iv;                                            // per +1 screen x
  for (int y = ya; y <= yb; y++) {
    float dyUp = -(y + 0.5f - cy), dx = xa + 0.5f - cx;
    float tu = (dx * cs + dyUp * sn + hw) * iu, tv = (hh - (-dx * sn + dyUp * cs)) * iv;
    // the columns of this row that fall inside the texture: 0 <= tu, tv < tn, both linear in x
    float lo = 0, hi = xb - xa + 1;
    auto clip = [&](float t0, float d) {
      if (fabsf(d) < 1e-6f) { if (t0 < 0 || t0 >= tn) hi = -1; return; }
      float a = (0 - t0) / d, b = (tn - t0) / d; if (a > b) { float q = a; a = b; b = q; }
      lo = fmaxf(lo, a); hi = fminf(hi, b);
    };
    clip(tu, du); clip(tv, dv);
    if (hi <= lo) continue;
    int s0 = (int)floorf(lo), s1 = (int)ceilf(hi);
    tu += du * s0; tv += dv * s0;
    uint16_t *row = s_fb + y * LCD_W;
    for (int x = xa + s0; x <= min(xb, xa + s1); x++, tu += du, tv += dv) {
      if (tu < 0 || tv < 0 || tu >= tn || tv >= tn) continue;
      argb t = tex[(int)tv * tn + (int)tu];
      int a = Aof(t); if (a <= 5) continue;
      Blend(x, y, (t >> 16) & 255, (t >> 8) & 255, t & 255, a);
    }
    (void)row;
  }
}

static void RingAt(double cxd, double cyd, double r, int a, int *y0, int *y1) {
  float cx = cxd, cy = cyd, ro = r + 1.5f, ri = r - 1.5f;                      // LineWidth(3)
  int ya = max(0, (int)(cy - ro)), yb = min(LCD_H - 1, (int)(cy + ro) + 1);
  *y0 = min(*y0, ya); *y1 = max(*y1, yb); s_bx0 = min(s_bx0, max(0, (int)(cx - ro) - 1)); s_bx1 = max(s_bx1, min(LCD_W - 1, (int)(cx + ro) + 1));
  for (int y = ya; y <= yb; y++) {
    float dy = y + 0.5f - cy, oo = ro * ro - dy * dy; if (oo < 0) continue;
    float xo = sqrtf(oo), ii = ri * ri - dy * dy, xi = ii > 0 ? sqrtf(ii) : 0;
    for (int side = -1; side <= 1; side += 2) {
      int xA = (int)floorf(cx + (side < 0 ? -xo : xi) - 0.5f), xB = (int)ceilf(cx + (side < 0 ? -xi : xo) - 0.5f);
      for (int x = max(0, xA); x <= min(LCD_W - 1, xB); x++) {
        float dx = x + 0.5f - cx, d = sqrtf(dx * dx + dy * dy);
        if (fabsf(d - (float)r) <= 1.5f) Blend(x, y, TR, TG, TB, a);
      }
    }
  }
}

// --- card text (Segoe UI Semibold 21 px, as AirBubble)
static uint32_t NextCp(const String &s, int &i) {
  uint8_t c = s[i++]; if (c < 0x80) return c;
  int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; uint32_t cp = c & (0x3F >> n);
  while (n-- && i < (int)s.length()) cp = (cp << 6) | (s[i++] & 0x3F);
  return cp;
}
static const CardGlyph *Glyph(uint32_t cp) {
  for (int i = 0; i < card_font_count; i++) if (card_font_glyphs[i].code == cp) return &card_font_glyphs[i];
  return Glyph('?');
}
static int TextW(const String &s) { int w = 0, i = 0; while (i < (int)s.length()) w += Glyph(NextCp(s, i))->adv; return w; }
static void DrawText(const String &s, int x, int y) {
  int i = 0;
  while (i < (int)s.length()) {
    const CardGlyph *g = Glyph(NextCp(s, i));
    for (int yy = 0; yy < g->h; yy++)
      for (int xx = 0; xx < g->w; xx++) {
        int k = yy * g->w + xx; uint8_t byte = card_font_bits[g->off + k / 2]; int v = (k & 1) ? (byte & 15) : (byte >> 4);
        if (v) Blend(x + g->x + xx, y + g->y + yy, 240, 244, 255, v * 17);
      }
    x += g->adv;
  }
}
static int Wrap(const String &text, int maxW, String *lines, int maxLines) {
  int n = 0; int start = 0;
  while (start <= (int)text.length() && n < maxLines) {
    int nl = text.indexOf('\n', start); if (nl < 0) nl = text.length();
    String para = text.substring(start, nl), cur;
    int i = 0;
    while (i < (int)para.length() && n < maxLines) {
      int sp = para.indexOf(' ', i); if (sp < 0) sp = para.length();
      String w = para.substring(i, sp); i = sp + 1;
      String t = cur.length() ? cur + " " + w : w;
      if (TextW(t) > maxW && cur.length()) { lines[n++] = cur; cur = w; } else cur = t;
    }
    if (n < maxLines) lines[n++] = cur;
    start = nl + 1;
  }
  return n;
}
// Signed distance to a rounded rectangle (negative inside).
static double RRDist(double x, double y, double l, double t, double r, double b, double rad) {
  double cx = fmax(l + rad, fmin(x, r - rad)), cy = fmax(t + rad, fmin(y, b - rad));
  double dx = x - cx, dy = y - cy;
  if (x >= l + rad && x <= r - rad) return fmax(t - y, y - b);
  if (y >= t + rad && y <= b - rad) return fmax(l - x, x - r);
  return sqrt(dx * dx + dy * dy) - rad;
}
// AirBubble's card: rounded 12, 3 px border in Bubble's blue, dark fill (232 alpha), pad 14. Under him on this screen,
// tail pointing up at him (in the glasses it sits to his right with the tail pointing left).
static void Card(const String &text, uint32_t since, int *y0, int *y1) {
  const int pad = 14, tailLen = 14, maxW = 300, maxLines = 3, LH = CARD_FONT_LINE_H;
  String all[24]; int n = Wrap(text, maxW - 2 * pad, all, 24);
  int page = 0, pages = (n + maxLines - 1) / maxLines;
  if (pages > 1) {                                                             // longer than fits: pages, at reading pace
    uint32_t t = millis() - since, acc = 0;
    for (int p = 0; p < pages; p++) { int chars = 0; for (int k = p * maxLines; k < min(n, (p + 1) * maxLines); k++) chars += all[k].length(); acc += max(1500, chars * 55); if (t < acc) { page = p; break; } page = p; }
  }
  int first = page * maxLines, cnt = min(maxLines, n - first), tw = 0;
  for (int k = 0; k < cnt; k++) tw = max(tw, TextW(all[first + k]));
  int W = tw + 2 * pad, H = cnt * LH + 2 * pad - 4;
  int bottom = 412, top = bottom - H, left = LCD_W / 2 - W / 2, right = left + W;
  *y0 = min(*y0, top - tailLen - 2); *y1 = max(*y1, bottom + 2); s_bx0 = min(s_bx0, left - 3); s_bx1 = max(s_bx1, right + 3);
  static argb *img; static int iw, ih, ix, iy; static String key;
  String cardKey = String(page) + "|" + text;
  if (img && cardKey == key) {                                                       // unchanged: blit the cached image
    for (int y = 0; y < ih; y++) for (int x = 0; x < iw; x++) { argb t = img[y * iw + x]; int a = Aof(t); if (a > 5) Blend(ix + x, iy + y, (t >> 16) & 255, (t >> 8) & 255, t & 255, a); }
    return;
  }
  free(img); ix = left - 3; iy = top - tailLen - 2; iw = W + 6; ih = bottom + 3 - iy;
  img = (argb *)ps_calloc(iw * ih, 4); key = cardKey;
  if (!img) return;
  s_img = img; s_imgX = ix; s_imgY = iy; s_imgW = iw; s_imgH = ih;
  for (int y = top - 2; y <= bottom + 1; y++)
    for (int x = left - 2; x <= right + 1; x++) {
      double d = RRDist(x + 0.5, y + 0.5, left, top, right, bottom, 12);
      double fill = Clamp(0.5 - d, 0, 1), pen = Clamp(2.0 - fabs(d), 0, 1);  // 3 px pen centred on the path, anti-aliased
      if (fill > 0) Blend(x, y, 18, 22, 38, (int)(232 * fill));
      if (pen > 0) Blend(x, y, TR, TG, TB, (int)(255 * pen));
    }
  int cx = LCD_W / 2;                                                          // tail: filled, two pen sides
  for (int y = top - tailLen + 1; y <= top + 1; y++) {
    double k = (double)(y - (top - tailLen + 1)) / (tailLen); int half = (int)(k * 9);
    for (int x = cx - half; x <= cx + half; x++) Blend(x, y, 18, 22, 38, 232);
    for (int s = -1; s <= 1; s += 2) for (int w = -1; w <= 1; w++) Blend(cx + s * half + w, y, TR, TG, TB, 255);
  }
  for (int k = 0; k < cnt; k++) DrawText(all[first + k], left + pad, top + pad - 2 + k * LH);
  s_img = nullptr;
  for (int y = 0; y < ih; y++) for (int x = 0; x < iw; x++) { argb t = img[y * iw + x]; int a = Aof(t); if (a > 5) Blend(ix + x, iy + y, (t >> 16) & 255, (t >> 8) & 255, t & 255, a); }
}

static volatile float s_pushUs;
static void Frame(double dt) {
  static int lastY0 = 0, lastY1 = LCD_H - 1, lastX0 = 0, lastX1 = LCD_W - 1;
  Update(dt);
  int y0 = LCD_H, y1 = -1; s_bx0 = LCD_W; s_bx1 = -1;
  // clear what was drawn last frame, then draw this frame
  if (lastY1 >= lastY0) for (int y = lastY0; y <= lastY1; y++) memset(s_fb + y * LCD_W + lastX0, 0, (lastX1 - lastX0 + 1) * 2);
  State st = m_State;
  double cx = HX - Yaw * PPD, cy = HY - (Pitch + Bob()) * PPD;
  auto px = [&](double metres) { return atan(metres / Dist) / Deg * PPD; };   // half-size in metres -> px
  if (st == Popping) {
    int f = min(5, (int)(m_StateT / PopTime * 6));
    double h = px(Size * PN / N / 2);
    Quad(s_pop[f], PN, cx, cy, h, h, m_Tilt, &y0, &y1);
  } else if (st != Hidden) {
    bool blink = m_T < m_BlinkUntil;
    bool talking = s_Speaking; float mouthV = audio::mouth();
    int mouth = talking ? (mouthV < 0.18f ? 0 : mouthV < 0.5f ? 1 : 2) : 2;
    // AirBubble keeps one texture per (mouth, blink, pupil) too: build each variant once
    static argb *cache[3][2][3][3];
    argb *&tex = cache[mouth][blink][m_PupilX + 1][m_PupilY + 1];
    if (!tex) { tex = (argb *)ps_malloc(N * N * 4); Face(tex, blink, m_PupilX, m_PupilY, mouth); }
    const argb *s_tex = tex;
    double w = sin(m_T * 3.3) * 0.045, sx = 1 + w, sy = 1 - w;                // gentle wobble (squash and stretch)
    double shake = Hovered ? sin(m_T * 40) * 0.12 : 0;                         // nervous when you aim at him
    double size = Size * Scale();
    Quad(s_tex, N, cx - shake * PPD, cy, px(size / 2 * sx), px(size / 2 * sy), m_Tilt, &y0, &y1);
  }
  if (st == Appearing || st == Floating) {
    uint32_t now = millis();
    if (s_Listening) { double pulse = 0.5 + 0.5 * sin(now / 160.0); RingAt(cx, cy, px(0.062 + 0.006 * pulse), (int)(255 * (0.5 + 0.5 * pulse)), &y0, &y1); }
    String text; bool have = false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_Listening && s_CardSet && s_Card != "Listening\xE2\x80\xA6") { text = s_Card + "\n(listening\xE2\x80\xA6)"; have = true; }
    else if (s_Listening) { text = "Listening\xE2\x80\xA6"; have = true; }
    else if (s_Doing.length() && now < s_DoingUntil && !s_Speaking) { text = s_Doing + "\xE2\x80\xA6"; have = true; }
    else if (s_Thinking && !s_Speaking) { for (int i = 0; i < 1 + (int)(now / 350 % 3); i++) text += "\xE2\x80\xA2"; have = true; }
    else if (s_CardSet && (s_CardUntil == 0 || (int32_t)(now - s_CardUntil) < 0)) { text = s_Card; have = true; }
    uint32_t since = s_CardSince;
    xSemaphoreGive(s_mx);
    if (have && text.length()) Card(text, since, &y0, &y1);
  }
  uint32_t tDraw = micros();
  // push the rectangle that changed (this frame's and last frame's), even/odd aligned for the CO5300
  int a = min(y0, lastY0), b = max(y1, lastY1), l = min(s_bx0, lastX0), r = max(s_bx1, lastX1);
  if (b >= a && r >= l) {
    a = max(0, a) & ~1; b = min(LCD_H - 1, b | 1); l = max(0, l) & ~1; r = min(LCD_W - 1, r | 1);
    int w = r - l + 1;
    s_panel->startWrite();
    s_panel->writeAddrWindow(l, a, w, b - a + 1);
    for (int y = a; y <= b; y++) s_bus->writePixels(s_fb + y * LCD_W + l, w);
    s_panel->endWrite();
  }
  s_pushUs = s_pushUs * 0.9f + (micros() - tDraw) * 0.1f;
  if (y1 >= y0) { lastY0 = max(0, y0); lastY1 = min(LCD_H - 1, y1); lastX0 = max(0, s_bx0); lastX1 = min(LCD_W - 1, s_bx1); }
  else { lastY0 = 0; lastY1 = -1; lastX0 = 0; lastX1 = -1; }
}

static volatile float s_frameMs;
float face::frameMs() { return s_frameMs; }
float face::pushMs() { return s_pushUs / 1000.0f; }
static void faceTask(void *) {
  uint32_t last = millis();
  for (;;) {
    uint32_t t = millis(); double dt = (t - last) / 1000.0; last = t;
    Frame(fmin(dt, 0.1));
    s_frameMs = s_frameMs * 0.9f + (millis() - t) * 0.1f;
    int d = 33 - (int)(millis() - t);
    vTaskDelay(pdMS_TO_TICKS(max(2, d)));
  }
}

// ---------------------------------------------------------------- API
bool face::begin() {
  s_mx = xSemaphoreCreateMutex();
  s_fb = (uint16_t *)heap_caps_calloc(LCD_W * LCD_H, 2, MALLOC_CAP_SPIRAM);
  if (!s_fb) return false;
  s_bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_D0, LCD_D1, LCD_D2, LCD_D3);
  s_panel = new Arduino_CO5300(s_bus, LCD_RST, 0, LCD_W, LCD_H, 6, 0, 0, 0);
  if (!s_panel->begin(80000000)) return false;                                // 80 MHz QSPI (write-only)
  s_panel->fillScreen(0);
  setBrightness(s_bright);
  for (int i = 0; i < 6; i++) PopFrame(s_pop[i], i, 6);
  s_PopWav = Synth(0.11, 1100, 180, true, &s_PopN);
  s_AppearWav = Synth(0.14, 300, 700, false, &s_AppearN);
  // the frame loop runs on core 0 at low priority, so the network and audio on core 1 keep their CPU
  xTaskCreatePinnedToCore(faceTask, "face", 12288, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(soundTask, "fx", 4096, NULL, 2, NULL, 1);
  return true;
}
void face::setBrightness(int pct) { s_bright = constrain(pct, 0, 100); s_panel->setBrightness((uint8_t)(s_bright * 255 / 100)); }
int  face::brightness() { return s_bright; }

void face::summon() { if (m_State == Hidden) m_Summon = true; }
bool face::pop() {
  if (!(m_State == Appearing || m_State == Floating)) return false;
  m_State = Popping; m_StateT = 0; Hovered = false; s_sound = 1;
  return true;
}
bool face::visible() { return m_State == Appearing || m_State == Floating; }
bool face::hidden() { return m_State == Hidden && !m_Summon; }
bool face::hit(int16_t x, int16_t y) {
  if (!visible()) return false;
  double cx = HX - Yaw * PPD, cy = HY - (Pitch + Bob()) * PPD;
  double r = atan(Size * Scale() * 0.5 / Dist) / Deg * 1.1 * PPD;             // a little generous
  return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}
void face::cursor(int16_t x, int16_t y, bool down) { s_curX = x; s_curY = y; s_curDown = down; s_haveCur = true; s_curMs = millis(); }

void face::setListening(bool on, uint32_t forMs, bool keepCard) {
  xSemaphoreTake(s_mx, portMAX_DELAY);
  s_Listening = on;
  if (on) { s_CardUntil = millis() + forMs; if (!keepCard || !s_CardSet) { s_Card = "Listening\xE2\x80\xA6"; s_CardSet = true; s_CardSince = millis(); } }
  xSemaphoreGive(s_mx);
}
void face::setThinking(bool on) {
  xSemaphoreTake(s_mx, portMAX_DELAY);
  s_Thinking = on; if (on) { s_Card = "\xE2\x80\xA6"; s_CardSet = true; s_CardUntil = 0; s_CardSince = millis(); }
  xSemaphoreGive(s_mx);
}
void face::setSpeaking(bool on) { s_Speaking = on; }
void face::setCard(const String &t, uint32_t forMs) {
  xSemaphoreTake(s_mx, portMAX_DELAY);
  s_Card = t; s_CardSet = t.length() > 0; s_CardUntil = forMs ? millis() + forMs : 0; s_CardSince = millis();
  xSemaphoreGive(s_mx);
}
void face::setDoing(const String &t) { xSemaphoreTake(s_mx, portMAX_DELAY); s_Doing = t; s_DoingUntil = millis() + 2500; xSemaphoreGive(s_mx); }
void face::endSpeech(const String &t, bool stopped) {
  xSemaphoreTake(s_mx, portMAX_DELAY);
  s_CardUntil = millis() + (stopped ? 1500 : 1500 + t.length() * 55); if (!s_CardUntil) s_CardUntil = 1;
  xSemaphoreGive(s_mx);
  s_Speaking = false;
}
