// Gene's eye on a Waveshare ESP32-S3-Touch-AMOLED-1.75 (one board per eye; this one is set up as his RIGHT eye).
// The drawing is gene_eyes.py's, ported (eye.cpp). The Pi (software/pi/gene/gene_eyes_amoled.py) tells it what to
// show over USB serial, one JSON object per line; with no Pi talking it shows a living neutral eye on its own.
//
// Pi -> eye (any subset of keys in one line):
//   {"emote":"happy"}            face: neutral happy sad angry surprised sleepy love wink loading flashlight scary
//   {"closed":true}              lid shut (voice / the wink face), slides shut like gene_eyes
//   {"pct":42}  {"pct":-1}       loading ring filled to that percent / sweeping
//   {"tilt":-8.0}                this eye's turn, deg clockwise as seen from the front
//   {"level":10}                 show the level line + notch for this many seconds
//   {"as":"right"}               draw as Gene's right/left eye (a screen swap by voice draws the other one)
//   {"t":1234.5}                 the Pi's animation clock (keeps both eyes' rings turning together)
//   {"blink":1}  {"gaze":[x,y]}  start a blink / glance (the Pi sends the same to both eyes so they move together)
//   {"hide":120}                 black for that many s (0 = show again)
//   {"bright":80}                panel brightness %, saved
//   {"side":"left"}  {"rot":-90} this board's side and mounting turn (deg clockwise), saved
//   {"hello":1}                  -> {"hello":"gene-eye","side":...}
// eye -> Pi:
//   {"hello":"gene-eye","side":"right","fw":..,"rot":..}   at boot and on request
//   {"poke":{"taps":1,"center":false}}                     1-2 taps on the glass (gene_eyes' poke)
//   {"hide":120}                                           3 quick taps: the eyes hide (the Pi hides the other one too)
//   {"status":{...}}                                       every 5 s
#include <Wire.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "TouchDrvCSTXXX.hpp"
#include "eye.h"

static const char *FW = "gene-eye 1.0";
#define PIN_SDA 15
#define PIN_SCL 14
#define TP_RST 40
static const float TAP_GAP = 0.5f;      // s: taps closer together than this are one gesture
static const uint32_t HIDE_FOR = 120;   // s

static Preferences g_prefs;
static String g_side = "right";
static int g_rot = 90, g_bright = 100;
static TouchDrvCST92xx g_touch; static bool g_touchOk;
static uint32_t g_hiddenUntil; static bool g_hidden;
static uint32_t g_lastPi;
static uint32_t g_worstGap, g_lastFrameAt;   // longest time between two frames since boot (ms)

static void hello() {
  Serial.printf("{\"hello\":\"gene-eye\",\"side\":\"%s\",\"fw\":\"%s\",\"rot\":%d,\"touch\":%s,\"worst_gap_ms\":%u}\n",
                g_side.c_str(), FW, g_rot, g_touchOk ? "true" : "false", (unsigned)g_worstGap);
}
static void hide(uint32_t sec) {
  if (sec) { g_hidden = true; g_hiddenUntil = millis() + sec * 1000; eye::blank(); }
  else g_hidden = false;
}

static void handle(const String &line) {
  JsonDocument d;
  if (deserializeJson(d, line)) {
    if (line == "hello" || line == "status") hello();
    return;
  }
  g_lastPi = millis();
  if (d["hello"].is<JsonVariant>()) hello();
  if (d["emote"].is<const char *>()) eye::setEmote(d["emote"]);
  if (d["closed"].is<bool>()) eye::setClosed(d["closed"]);
  if (d["pct"].is<float>()) eye::setPercent(d["pct"]);
  if (d["tilt"].is<float>()) eye::setTilt(d["tilt"]);
  if (d["level"].is<float>()) eye::showLevel(d["level"]);
  if (d["as"].is<const char *>()) eye::setInner(strcmp(d["as"], "left") ? 1 : -1);
  if (d["t"].is<double>()) eye::setClock(d["t"]);
  if (d["blink"].is<JsonVariant>()) eye::blink();
  if (d["gaze"].is<JsonArray>()) eye::gaze(d["gaze"][0] | 0.0f, d["gaze"][1] | 0.0f);
  if (d["hide"].is<int>()) hide(d["hide"]);
  if (d["bright"].is<int>()) { g_bright = constrain((int)d["bright"], 0, 100); eye::setBrightness(g_bright); g_prefs.putInt("bright", g_bright); }
  if (d["side"].is<const char *>()) {
    String s = d["side"]; if (s == "left" || s == "right") { g_side = s; g_prefs.putString("side", s); eye::setInner(s == "left" ? -1 : 1); hello(); }
  }
  if (d["snap"].is<JsonObject>()) {
    JsonObject o = d["snap"];
    eye::snapshot(o["emote"] | "neutral", o["t"] | 0.0, o["gx"] | 0.0f, o["gy"] | 0.0f, o["blink"] | 0.0f, o["closed"] | 0.0f,
                  o["pulse"] | 0.0f, o["pct"] | -1.0f, o["rot"] | 0, o["turn"] | 0.0f, o["inner"] | 1, o["hub"] | 0.41f, o["raw"] | false);
  }
  if (d["rot"].is<int>()) { g_rot = d["rot"]; g_prefs.putInt("rot", g_rot); eye::setBaseRotation(g_rot); }
}

// taps: gene_eyes' tap()/poked(): taps < TAP_GAP apart are one gesture; 3 hide the eyes, 1-2 are a poke
static void touch() {
  static bool was; static int taps; static uint32_t last; static bool center;
  if (!g_touchOk) return;
  int16_t x[2], y[2]; bool down = g_touch.getPoint(x, y, 1) > 0;
  uint32_t now = millis();
  if (down && !was && !g_hidden) {
    if (now - last > TAP_GAP * 1000) taps = 0;
    float r = hypotf(x[0] - 233.0f, y[0] - 233.0f) / 233.0f;
    taps++; last = now; center = r < 0.45f;
    if (taps >= 3) { taps = 0; hide(HIDE_FOR); Serial.printf("{\"hide\":%u}\n", HIDE_FOR); }
  }
  was = down;
  if (taps && now - last > TAP_GAP * 1000) {
    Serial.printf("{\"poke\":{\"taps\":%d,\"center\":%s}}\n", taps, center ? "true" : "false");
    taps = 0;
  }
}

void setup() {
  Serial.begin(115200);
  // never wait on USB: with no program reading the port, a write used to block for seconds and the eye froze mid-blink
  Serial.setTxTimeoutMs(0);
  g_prefs.begin("geneeye", false);
  g_side = g_prefs.getString("side", "right");
  g_rot = g_prefs.getInt("rot", 90);            // a quarter turn clockwise: how the board sits in the head (checked 2026-11-16)
  g_bright = g_prefs.getInt("bright", 100);
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  pinMode(TP_RST, OUTPUT); digitalWrite(TP_RST, LOW); delay(20); digitalWrite(TP_RST, HIGH); delay(60);
  g_touchOk = g_touch.begin(Wire, 0x5A, PIN_SDA, PIN_SCL);
  if (g_touchOk) { g_touch.setMaxCoordinates(466, 466); g_touch.setMirrorXY(true, true); }
  if (!eye::begin(g_bright)) { for (;;) { Serial.println("{\"error\":\"display\"}"); delay(2000); } }
  eye::setInner(g_side == "left" ? -1 : 1);
  eye::setBaseRotation(g_rot);
  hello();
}

void loop() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') { line.trim(); if (line.length()) handle(line); line = ""; }
    else if (line.length() < 512) line += c;
  }
  // the Pi gone quiet for a while: back to a plain open eye (its face would have settled to neutral by now)
  if (g_lastPi && millis() - g_lastPi > 15000) {
    g_lastPi = 0; eye::setEmote("neutral"); eye::setClosed(false); eye::setPercent(-1); eye::setInner(g_side == "left" ? -1 : 1);
  }
  touch();
  if (g_hidden && (int32_t)(millis() - g_hiddenUntil) >= 0) g_hidden = false;
  if (g_hidden) { delay(20); return; }
  uint32_t now = millis();
  if (g_lastFrameAt && now - g_lastFrameAt > g_worstGap) g_worstGap = now - g_lastFrameAt;
  g_lastFrameAt = now;
  eye::frame();
  static uint32_t lastStatus;
  if (millis() - lastStatus > 5000) {
    lastStatus = millis();
    Serial.printf("{\"status\":{\"emote\":\"%s\",\"frame_ms\":%u,\"heap\":%u,\"psram\":%u}}\n", eye::emote(), eye::frameMs(),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)ESP.getFreePsram());
    extern uint32_t g_prof[6]; static uint32_t frames0; uint32_t fr = eye::frames() - frames0; frames0 = eye::frames();
    if (fr) Serial.printf("{\"prof_us\":{\"base\":%u,\"items\":%u,\"convert\":%u,\"buswait\":%u,\"push\":%u,\"build\":%u,\"edges\":%d}}\n",
      g_prof[0] / fr, g_prof[1] / fr, g_prof[2] / fr, g_prof[3] / fr, g_prof[4] / fr, g_prof[5] / fr, eye::edges());
    memset(g_prof, 0, sizeof g_prof);
  }
}
