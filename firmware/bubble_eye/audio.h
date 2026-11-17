// Speaker (ES8311 + NS4150B) and the two front mics (ES7210), one I2S port, 16 kHz 16-bit.
#pragma once
#include <Arduino.h>

#define AUDIO_RATE 16000

namespace audio {
  bool begin();
  // Records until ~0.9 s of silence after speech, or maxMs. Returns samples (mono) in a PSRAM buffer the caller frees with free().
  // waitForSpeechMs: give up if nobody starts talking within this time (returns 0 samples).
  size_t record(int16_t **out, uint32_t maxMs, uint32_t waitForSpeechMs, volatile bool *cancel);
  void playBegin();
  void play(const int16_t *pcm, size_t samples, bool voice = true);   // blocking, mono at AUDIO_RATE; voice feeds the mouth envelope
  void playEnd();
  void beep(int hz, int ms);
  void setVolume(int pct);   // 0..100
  int  volume();
  void setMicGainDb(int db); // 0..37
  float level();             // 0..1, last recorded block
  float mouth();             // AirBubble's mouth envelope (RMS per 1/30 s / (peak x 0.6)), timed to what is audible now
}
