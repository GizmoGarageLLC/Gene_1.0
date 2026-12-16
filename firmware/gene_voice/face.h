// Gene's face for the voice firmware: the same calls bubble_eye's backend makes on Bubble's sprite, played on
// Gene's eye (eye.cpp, from gene_eye). The whole round screen is the eye, so there is no on-screen text:
// captions and "doing" notes go to USB serial instead.
//
//   asleep (popped)  lid shut, then the panel goes black
//   listening        wide "surprised" eye, pupil throbbing with the mic level
//   thinking         "loading" eye with the sweeping ring
//   speaking         the face Gene picked for the reply, pupil throbbing with his voice
//   idle             back to neutral a while after he last spoke
#pragma once
#include <Arduino.h>

namespace face {
  bool begin(int brightnessPct, int rotationDeg, bool leftEye);
  void setBrightness(int pct);           // 0..100
  int  brightness();
  float frameMs();                       // average time to draw and send one frame
  float pushMs();                        // (kept for the status line; the eye sends as it draws)

  bool setEmote(const char *name);       // the face for what he says next; false if unknown
  const char *emote();
  void setClosed(bool closed);
  void look(float x, float y);           // glance, -1..1 each
  void setRotation(int deg);             // how the board is mounted
  void setSide(bool leftEye);

  void summon();                         // wake up: lid opens
  bool pop();                            // go to sleep: lid shuts, screen off. false if already asleep
  bool visible();
  bool hidden();
  bool hit(int16_t x, int16_t y);        // always false: a tap on Gene means "talk" (or "stop" while busy)
  void cursor(int16_t x, int16_t y, bool down);   // the eye looks at a finger on the glass

  void setListening(bool on, uint32_t forMs, bool keepCard);
  void setThinking(bool on);
  void setSpeaking(bool on);
  void setCard(const String &text, uint32_t forMs);
  void setDoing(const String &text);
  void endSpeech(const String &text, bool stopped);
}
