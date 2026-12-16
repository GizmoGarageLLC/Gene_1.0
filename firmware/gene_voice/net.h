// Wi-Fi + HTTPS (esp_http_client with the built-in CA bundle), Claude Messages API and ElevenLabs speech.
#pragma once
#include <Arduino.h>
#include <functional>

namespace net {
  bool wifiBegin(const String &ssid, const String &pass, uint32_t timeoutMs);
  bool online();
  void syncClock(const char *tz);         // NTP -> system clock (and the RTC, by the caller)

  // POST; body streamed back through onData (return false to stop). Returns HTTP status, or <0 on network error.
  int post(const char *url, const char *const *headers /* name,value,...,nullptr */, const uint8_t *body, size_t len,
           std::function<bool(const uint8_t *, size_t)> onData, int timeoutMs = 120000);
  int get(const char *url, const char *const *headers, std::function<bool(const uint8_t *, size_t)> onData, int timeoutMs = 30000);

  extern volatile int lastStatus;   // status of the request in flight, set before the first onData call
  // Growable PSRAM byte buffer.
  struct Buf { uint8_t *p = nullptr; size_t n = 0, cap = 0; bool add(const void *d, size_t k); void clear(); ~Buf() { clear(); } };
}

namespace eleven {
  extern String key, voice;
  String transcribe(const int16_t *pcm, size_t samples, String *err);
  // Streams speech to the speaker as it arrives. Text with [audio tags] goes to eleven_v3; on refusal, tags are stripped.
  bool speak(const String &text, volatile bool *cancel, String *err);
  String stripTags(const String &t);
}
