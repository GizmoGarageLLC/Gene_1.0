// Gene's face: bubble_eye's face:: calls played on gene_eye's eye. See face.h.
#include "face.h"
#include "eye.h"
#include "audio.h"

static SemaphoreHandle_t s_mx;
static int s_bright = 80;
static volatile float s_frameMs;

// what the backend asked for
static volatile bool s_listening, s_thinking, s_speaking;
static char s_reply[16] = "neutral";           // the face Gene picked for his reply
static uint32_t s_replyUntil;                  // after this, idle -> neutral
static volatile bool s_asleep, s_wantSleep, s_wantWake;
static uint32_t s_sleepAt;                      // when the lid finished shutting
static volatile bool s_haveCur; static volatile int16_t s_curX, s_curY; static int s_rot = 90;

static void say(const char *what, const String &t) { if (t.length()) Serial.printf("[%s] %s\n", what, t.c_str()); }

// the face the eye should show right now
static const char *wanted() {
  if (s_thinking && !s_speaking) return "loading";
  if (s_listening) return "surprised";
  if (s_speaking || millis() < s_replyUntil) return s_reply;
  return "neutral";
}

static void faceTask(void *) {
  const char *shown = "";
  for (;;) {
    uint32_t t0 = millis();
    if (s_wantWake) { s_wantWake = false; s_wantSleep = false; s_asleep = false; s_sleepAt = 0; eye::setClosed(false); }
    if (s_wantSleep && !s_asleep) {
      eye::setClosed(true);
      if (!s_sleepAt) s_sleepAt = millis() + 450;           // let the lid slide shut first
      else if ((int32_t)(millis() - s_sleepAt) >= 0) { s_asleep = true; s_wantSleep = false; s_sleepAt = 0; eye::blank(); }
    }
    if (s_asleep) { vTaskDelay(pdMS_TO_TICKS(50)); continue; }

    xSemaphoreTake(s_mx, portMAX_DELAY);
    const char *w = wanted();
    if (strcmp(w, shown)) { eye::setEmote(w); shown = w; if (!strcmp(w, "loading")) eye::setPercent(-1); }
    xSemaphoreGive(s_mx);
    if (s_listening) eye::pulse(audio::level() * 3);
    else if (s_speaking) eye::pulse(audio::mouth() * 0.9f);

    if (s_haveCur) {                                         // look at the finger
      float dx = (s_curX - 233) / 233.0f, dy = (s_curY - 233) / 233.0f, a = -s_rot * (float)M_PI / 180;
      eye::gaze(constrain(dx * cosf(a) - dy * sinf(a), -1.0f, 1.0f), constrain(dx * sinf(a) + dy * cosf(a), -1.0f, 1.0f));
      s_haveCur = false;
    }
    eye::frame();
    uint32_t dt = millis() - t0;
    s_frameMs = s_frameMs * 0.9f + dt * 0.1f;
    // at most ~25 fps, and always a few ms off the core so the idle task (and its watchdog) run
    vTaskDelay(pdMS_TO_TICKS(dt < 35 ? 40 - dt : 5));
  }
}

bool face::begin(int bright, int rot, bool leftEye) {
  s_mx = xSemaphoreCreateMutex();
  s_bright = constrain(bright, 0, 100);
  if (!eye::begin(s_bright)) return false;
  setRotation(rot); setSide(leftEye);
  xTaskCreatePinnedToCore(faceTask, "face", 8192, NULL, 1, NULL, 0);
  return true;
}
void face::setBrightness(int pct) { s_bright = constrain(pct, 0, 100); eye::setBrightness(s_bright); }
int  face::brightness() { return s_bright; }
float face::frameMs() { return s_frameMs; }
float face::pushMs() { return 0; }

bool face::setEmote(const char *name) {
  // check it against the eye's list without changing what is on screen
  static const char *known[] = {"neutral", "happy", "sad", "angry", "surprised", "sleepy", "love", "wink", "loading", "flashlight", "scary"};
  for (auto k : known) if (!strcmp(name, k)) {
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(s_reply, k, sizeof s_reply); s_replyUntil = millis() + 20000;
    xSemaphoreGive(s_mx);
    return true;
  }
  return false;
}
const char *face::emote() { return eye::emote(); }
void face::setClosed(bool c) { eye::setClosed(c); }
void face::look(float x, float y) { eye::gaze(constrain(x, -1.0f, 1.0f), constrain(y, -1.0f, 1.0f)); }
void face::setRotation(int deg) { s_rot = deg; eye::setBaseRotation(deg); }
void face::setSide(bool left) { eye::setInner(left ? -1 : 1); }

void face::summon() { if (s_asleep || s_wantSleep) s_wantWake = true; }
bool face::pop() { if (s_asleep) return false; s_wantSleep = true; return true; }
bool face::visible() { return !s_asleep && !s_wantSleep; }
bool face::hidden() { return s_asleep && !s_wantWake; }
bool face::hit(int16_t, int16_t) { return false; }
void face::cursor(int16_t x, int16_t y, bool down) { if (down) { s_curX = x; s_curY = y; s_haveCur = true; } }

void face::setListening(bool on, uint32_t, bool) { s_listening = on; if (on) Serial.println("[listening]"); }
void face::setThinking(bool on) { s_thinking = on; }
void face::setSpeaking(bool on) {
  s_speaking = on;
  if (on) { xSemaphoreTake(s_mx, portMAX_DELAY); s_replyUntil = millis() + 20000; xSemaphoreGive(s_mx); }
}
void face::setCard(const String &t, uint32_t) { say("card", t); }
void face::setDoing(const String &t) { say("doing", t); }
void face::endSpeech(const String &, bool stopped) {
  s_speaking = false;
  xSemaphoreTake(s_mx, portMAX_DELAY); s_replyUntil = millis() + (stopped ? 1500 : 8000); xSemaphoreGive(s_mx);
}
