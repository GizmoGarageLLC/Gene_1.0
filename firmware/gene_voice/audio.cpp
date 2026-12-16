#include "audio.h"
#include "board.h"
#include <Wire.h>
#include <driver/i2s_std.h>
extern "C" {
#include "es8311.h"
}

static i2s_chan_handle_t s_tx, s_rx;
static es8311_handle_t s_es8311;
static int s_vol = 75;
static volatile float s_level;
static SemaphoreHandle_t s_out;                 // one writer on the speaker at a time
// mouth envelope: values per 1/30 s, stamped with when they will be heard (DMA queue ~120 ms behind the write)
static const int ENV_N = 64; static float s_env[ENV_N]; static uint32_t s_envAt[ENV_N]; static volatile int s_envHead;
static double s_envSum; static int s_envCount; static float s_envPeak;
static const uint8_t ES7210 = 0x40;

static void es7210w(uint8_t reg, uint8_t v) { Wire.beginTransmission(ES7210); Wire.write(reg); Wire.write(v); Wire.endTransmission(); }

// ES7210 as an I2S slave, 16-bit standard I2S, MIC1 + MIC2 on the left/right slots, MCLK = 256 x 16 kHz.
// Register values follow Espressif's es7210 driver (esp-adf / esp_codec_dev) for that clock.
static void es7210_init(int gainDb) {
  es7210w(0x00, 0xFF); delay(5); es7210w(0x00, 0x41);         // reset
  es7210w(0x01, 0x3F);                                          // clocks off while configuring
  es7210w(0x09, 0x30); es7210w(0x0A, 0x30);                      // power-up timing
  es7210w(0x23, 0x2A); es7210w(0x22, 0x0A); es7210w(0x20, 0x0A); es7210w(0x21, 0x2A);   // high-pass filters
  es7210w(0x08, 0x10);                                          // slave mode, LRCK not inverted
  es7210w(0x40, 0x43);                                          // analog power, VMID
  es7210w(0x41, 0x70); es7210w(0x42, 0x70);                      // mic bias 2.87 V
  es7210w(0x07, 0x20);                                          // OSR
  es7210w(0x02, 0xC1);                                          // MCLK 4.096 MHz -> 16 kHz: adc_div 1, doubler, DLL
  es7210w(0x04, 0x01); es7210w(0x05, 0x00);                      // LRCK divider 256
  es7210w(0x11, 0x60);                                          // 16-bit, I2S format
  es7210w(0x12, 0x00);                                          // normal I2S (MIC1 left, MIC2 right), not TDM
  uint8_t g = (uint8_t)constrain(gainDb / 3, 0, 12);
  es7210w(0x43, 0x10 | g); es7210w(0x44, 0x10 | g);              // MIC1/2 selected + gain
  es7210w(0x45, 0x00); es7210w(0x46, 0x00);                      // MIC3/4 off
  es7210w(0x47, 0x08); es7210w(0x48, 0x08); es7210w(0x49, 0xFF); es7210w(0x4A, 0xFF);   // MIC1/2 powered, 3/4 down
  es7210w(0x4B, 0x00); es7210w(0x4C, 0xFF);                      // ADC1/2 on, ADC3/4 off
  es7210w(0x06, 0x00);                                          // power on
  es7210w(0x01, 0x34);                                          // clocks on for ADC1/2 (0x3F minus 0x0B), ADC3/4 gated
  es7210w(0x00, 0x71); es7210w(0x00, 0x41);                      // start
}

bool audio::begin() {
  pinMode(PA_EN, OUTPUT); digitalWrite(PA_EN, LOW);
  s_out = xSemaphoreCreateRecursiveMutex();
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  cc.auto_clear = true; cc.dma_frame_num = 320;
  if (i2s_new_channel(&cc, &s_tx, &s_rx) != ESP_OK) return false;
  i2s_std_config_t sc = {
    .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = { .mclk = (gpio_num_t)I2S_MCLK, .bclk = (gpio_num_t)I2S_BCLK, .ws = (gpio_num_t)I2S_WS,
                  .dout = (gpio_num_t)I2S_DOUT, .din = (gpio_num_t)I2S_DIN, .invert_flags = {} },
  };
  sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  if (i2s_channel_init_std_mode(s_tx, &sc) != ESP_OK || i2s_channel_init_std_mode(s_rx, &sc) != ESP_OK) return false;
  i2s_channel_enable(s_tx); i2s_channel_enable(s_rx);
  delay(10);                                                     // MCLK running before the codecs are set up

  s_es8311 = es8311_create(0, ES8311_ADDRRES_0);
  const es8311_clock_config_t clk = { .mclk_inverted = false, .sclk_inverted = false, .mclk_from_mclk_pin = true,
                                      .mclk_frequency = AUDIO_RATE * 256, .sample_frequency = AUDIO_RATE };
  if (!s_es8311 || es8311_init(s_es8311, &clk, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16) != ESP_OK) return false;
  es8311_sample_frequency_config(s_es8311, clk.mclk_frequency, clk.sample_frequency);
  es8311_voice_volume_set(s_es8311, s_vol, NULL);
  es7210_init(30);
  return true;
}

void audio::setVolume(int pct) { s_vol = constrain(pct, 0, 100); if (s_es8311) es8311_voice_volume_set(s_es8311, s_vol, NULL); }
int  audio::volume() { return s_vol; }
void audio::setMicGainDb(int db) { uint8_t g = (uint8_t)constrain(db / 3, 0, 12); es7210w(0x43, 0x10 | g); es7210w(0x44, 0x10 | g); }
float audio::level() { return s_level; }

void audio::playBegin() {
  if (!s_out) s_out = xSemaphoreCreateRecursiveMutex();
  xSemaphoreTakeRecursive(s_out, portMAX_DELAY);
  digitalWrite(PA_EN, HIGH);
  // 1 s of silence first: the amp and codec take a moment to wake, and the first part of speech was getting cut
  static int16_t z[640] = {0}; size_t w;
  for (int i = 0; i < AUDIO_RATE * 2 / (int)sizeof z; i++) i2s_channel_write(s_tx, z, sizeof z, &w, 200);
  s_envSum = 0; s_envCount = 0; s_envPeak = 0;
}
void audio::playEnd() {
  static int16_t z[640] = {0}; size_t w;
  for (int i = 0; i < 4; i++) i2s_channel_write(s_tx, z, sizeof z, &w, 100);   // flush DMA with silence
  digitalWrite(PA_EN, LOW); s_level = 0;
  for (int i = 0; i < ENV_N; i++) s_env[i] = 0;
  xSemaphoreGiveRecursive(s_out);
}
float audio::mouth() {
  uint32_t now = millis(); float v = 0; int h = s_envHead;
  for (int i = 0; i < ENV_N; i++) { int k = (h - 1 - i + ENV_N) % ENV_N; if ((int32_t)(now - s_envAt[k]) >= 0) { v = (int32_t)(now - s_envAt[k]) < 100 ? s_env[k] : 0; break; } }
  return v;
}
void audio::play(const int16_t *pcm, size_t n, bool voice) {
  static int16_t st[512];                                         // mono -> stereo
  const int SEG = AUDIO_RATE / 30;                                // AirBubble: one envelope value per 1/30 s
  while (n) {
    size_t k = min(n, (size_t)256);
    for (size_t i = 0; i < k; i++) {
      st[2 * i] = st[2 * i + 1] = pcm[i];
      if (voice) {
        double s = pcm[i] / 32768.0; s_envSum += s * s;
        if (++s_envCount == SEG) {
          float rms = sqrtf(s_envSum / SEG); if (rms > s_envPeak) s_envPeak = rms;
          // AirBubble normalises by the whole clip's peak; streaming, the peak so far stands in for it
          float e = s_envPeak > 0 ? fminf(1, rms / (s_envPeak * 0.6f)) : 0;
          int h = s_envHead; s_env[h] = e; s_envAt[h] = millis() + 120; s_envHead = (h + 1) % ENV_N;
          s_envSum = 0; s_envCount = 0;
        }
      }
    }
    size_t w; i2s_channel_write(s_tx, st, k * 4, &w, portMAX_DELAY);
    pcm += k; n -= k;
  }
}
void audio::beep(int hz, int ms) {
  size_t n = AUDIO_RATE * ms / 1000; int16_t *b = (int16_t *)ps_malloc(n * 2); if (!b) return;
  for (size_t i = 0; i < n; i++) { float env = min(1.0f, min(i, n - i) / 200.0f); b[i] = (int16_t)(5000 * env * sinf(2 * PI * hz * i / AUDIO_RATE)); }
  playBegin(); play(b, n); playEnd(); free(b);
}

size_t audio::record(int16_t **out, uint32_t maxMs, uint32_t waitMs, volatile bool *cancel) {
  size_t cap = AUDIO_RATE * maxMs / 1000, n = 0;
  int16_t *buf = (int16_t *)ps_malloc(cap * 2); *out = buf; if (!buf) return 0;
  static int16_t st[640];                                         // 20 ms stereo
  size_t r; for (int i = 0; i < 5; i++) i2s_channel_read(s_rx, st, sizeof st, &r, 100);   // drop stale DMA
  static float noise = 300;                                       // the noise floor carries over between calls
  bool speaking = false; uint32_t quietMs = 0, t = 0, heardMs = 0;
  while (n + 320 <= cap) {
    if (cancel && *cancel) break;
    if (i2s_channel_read(s_rx, st, sizeof st, &r, 200) != ESP_OK) continue;
    size_t frames = r / 4; float acc = 0;
    for (size_t i = 0; i < frames; i++) { int v = ((int)st[2 * i] + (int)st[2 * i + 1]) / 2; buf[n++] = (int16_t)v; acc += abs(v); }
    float e = frames ? acc / frames : 0; t += 20;
    s_level = min(1.0f, e / 3000.0f);
    if (!speaking) {
      noise = noise * 0.95f + e * 0.05f;
      if (e > max(500.0f, noise * 3.0f)) { speaking = true; heardMs = 0; }
      else if (t > waitMs) { n = 0; break; }
      else if (n > AUDIO_RATE / 2) { memmove(buf, buf + n - AUDIO_RATE / 4, AUDIO_RATE / 2); n = AUDIO_RATE / 4; }  // keep 250 ms of lead-in
    } else {
      heardMs += 20;
      if (e < max(400.0f, noise * 2.0f)) quietMs += 20; else quietMs = 0;
      if (quietMs > 900 && heardMs > 400) break;
    }
  }
  s_level = 0;
  return n;
}
