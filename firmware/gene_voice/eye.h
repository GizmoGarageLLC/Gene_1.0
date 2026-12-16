// One of Gene's eyes on the 1.75" AMOLED: the drawing of software/pi/gene/gene_eyes.py (Eye.render) and its
// animation (tick), ported to the ESP32-S3. What to show comes from the Pi over USB serial (see gene_eye.ino).
#pragma once
#include <Arduino.h>

namespace eye {
  bool begin(int brightnessPct);
  void setBrightness(int pct);
  void blank();                         // all black (hidden)

  // what the Pi asks for
  bool setEmote(const char *name);      // false if unknown
  const char *emote();
  void setClosed(bool closed);          // lid shut (closed by voice, or the wink face on Gene's left eye)
  void setPercent(float pct);           // loading ring; < 0 = no real progress (sweeps)
  void setTilt(float degCw);            // voice-set turn, clockwise as seen from the front
  void showLevel(float seconds);        // level line + notch for this long (fades in the last 2 s)
  void setInner(int s);                 // +1 Gene's right eye (inboard side is screen right), -1 his left
  void setBaseRotation(int deg);        // how the board is mounted (deg clockwise added to the drawing)
  void setClock(double t);              // Pi's animation clock, so both eyes' rings turn together

  // animation events (sent by the Pi so both eyes move together; made locally when no Pi is talking)
  void blink();
  void gaze(float tx, float ty);
  void pulse(float p);                  // 0..1: the pupil throbs (voice envelope while speaking)

  void snapshot(const char *emote, double t, float gx, float gy, float blink, float closed, float pulse, float pct,
                int rot, float turn, int inner, float hub, bool raw565 = false);
  void frame();                         // advance the animation and draw one frame
  uint32_t frameMs();                   // last frame's time
  double now();
  uint32_t frames(); int edges();                         // animation clock, s
}
