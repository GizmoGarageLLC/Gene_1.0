// Bubble's sprite, pop, listening ring and speech card: a port of AirBubble's Bubble.cs + ArBubbles.cs.
// Same 32x32 pixel art, palette, blink, pupils, wobble, bob, tilt, hover drift, grow-in, pop frames, chiptune
// sounds, ring and card. The angles AirBubble works in are mapped to screen pixels at a fixed scale.
#pragma once
#include <Arduino.h>

namespace face {
  bool begin();
  void setBrightness(int pct);           // 0..100 (CO5300 brightness)
  int  brightness();
  float frameMs();                       // average time to draw and send one frame
  float pushMs();                        // of which: sending to the panel

  // Bubble.cs behaviour
  void summon();                         // Hidden -> Appearing (with the appear sound). No-op if he's already out.
  bool pop();                            // Visible -> Popping (with the pop sound). false if he wasn't visible.
  bool visible();                        // Appearing or Floating
  bool hidden();
  bool hit(int16_t x, int16_t y);        // the point is on him (AirBubble's hit radius, 10% generous)
  void cursor(int16_t x, int16_t y, bool down);   // the touch point plays the AR cursor: eyes follow it, he shakes when it's on him

  // CrewAgent fields that ArBubbles.cs reads to pick the card
  void setListening(bool on, uint32_t forMs, bool keepCard);
  void setThinking(bool on);             // Card "…" until spoken, dots on the card while thinking and not speaking
  void setSpeaking(bool on);             // mouth follows the voice envelope while on
  void setCard(const String &text, uint32_t forMs);   // forMs 0 = until changed
  void setDoing(const String &text);     // shown for 2.5 s while not speaking
  void endSpeech(const String &text, bool stopped);   // card stays 1.5 s + 55 ms per char (1.5 s if cut off)
}
