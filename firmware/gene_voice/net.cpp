#include "net.h"
#include "audio.h"
#include <WiFi.h>
#include <ArduinoJson.h>
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <esp_sntp.h>

volatile int net::lastStatus;

bool net::Buf::add(const void *d, size_t k) {
  if (n + k + 1 > cap) {
    size_t nc = max(cap * 2, n + k + 1 + 4096);
    uint8_t *q = (uint8_t *)ps_realloc(p, nc); if (!q) return false; p = q; cap = nc;
  }
  memcpy(p + n, d, k); n += k; p[n] = 0; return true;
}
void net::Buf::clear() { free(p); p = nullptr; n = cap = 0; }

bool net::wifiBegin(const String &ssid, const String &pass, uint32_t timeoutMs) {
  static bool hooked;
  if (!hooked) {                                   // say why the router dropped us (15 = wrong password, 201 = network not found)
    hooked = true;
    WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
      static uint8_t last; uint8_t r = info.wifi_sta_disconnected.reason;
      if (r != last) { last = r; Serial.printf("[wifi] disconnected, reason %u\n", r); }
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  }
  WiFi.mode(WIFI_STA); WiFi.setSleep(false);
  WiFi.setAutoReconnect(false);                    // the main loop retries with a back-off instead of hammering the AP
  WiFi.disconnect(false, false); delay(200);       // stop a connect still in progress, or begin() is refused
  WiFi.begin(ssid.c_str(), pass.c_str());
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < timeoutMs) delay(200);
  return WiFi.status() == WL_CONNECTED;
}
bool net::online() { return WiFi.status() == WL_CONNECTED; }
void net::syncClock(const char *tz) {
  configTzTime(tz, "pool.ntp.org", "time.google.com");
  for (int i = 0; i < 50 && time(nullptr) < 1700000000; i++) delay(100);
}

static int request(esp_http_client_method_t m, const char *url, const char *const *hdr, const uint8_t *body, size_t len,
                   std::function<bool(const uint8_t *, size_t)> onData, int timeoutMs) {
  esp_http_client_config_t cfg = {};
  cfg.url = url; cfg.method = m; cfg.timeout_ms = timeoutMs;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.buffer_size = 8192; cfg.buffer_size_tx = 4096;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return -1;
  for (int i = 0; hdr && hdr[i]; i += 2) esp_http_client_set_header(c, hdr[i], hdr[i + 1]);
  int status = -2;
  esp_err_t oe = esp_http_client_open(c, (int)len);
  if (oe != ESP_OK) {                              // say exactly why the connection never opened
    int tlsCode = 0, certFlags = 0;
    esp_err_t te = esp_http_client_get_and_clear_last_tls_error(c, &tlsCode, &certFlags);
    String host = url; int s = host.indexOf("://"); if (s >= 0) host = host.substring(s + 3);
    int e = host.indexOf('/'); if (e >= 0) host = host.substring(0, e);
    IPAddress ip; bool dns = WiFi.hostByName(host.c_str(), ip);
    Serial.printf("[net] open %s failed: %s | tls %s, mbedtls -0x%04x, cert flags 0x%x | dns %s %s | time %ld | internal free %u, largest %u\n",
                  host.c_str(), esp_err_to_name(oe), esp_err_to_name(te), (unsigned)-tlsCode, certFlags,
                  dns ? "ok" : "FAILED", dns ? ip.toString().c_str() : "", (long)time(nullptr),
                  heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  }
  if (oe == ESP_OK) {
    size_t off = 0; bool ok = true;
    while (off < len) { int w = esp_http_client_write(c, (const char *)body + off, min((size_t)4096, len - off)); if (w <= 0) { ok = false; break; } off += w; }
    if (ok && esp_http_client_fetch_headers(c) >= 0) {
      status = esp_http_client_get_status_code(c); net::lastStatus = status;
      static uint8_t *chunk = nullptr; if (!chunk) chunk = (uint8_t *)malloc(4096);
      for (;;) {
        int r = esp_http_client_read(c, (char *)chunk, 4096);
        if (r <= 0) break;
        if (!onData(chunk, r)) break;
      }
    } else status = -3;
  }
  esp_http_client_close(c); esp_http_client_cleanup(c);
  return status;
}
int net::post(const char *url, const char *const *h, const uint8_t *b, size_t n, std::function<bool(const uint8_t *, size_t)> f, int to) { return request(HTTP_METHOD_POST, url, h, b, n, f, to); }
int net::get(const char *url, const char *const *h, std::function<bool(const uint8_t *, size_t)> f, int to) { return request(HTTP_METHOD_GET, url, h, nullptr, 0, f, to); }

// ------------------------------------------------------------------ ElevenLabs
String eleven::key, eleven::voice = "17emZEdpFxzVxRKIMpMN";

String eleven::stripTags(const String &t) {
  String o; o.reserve(t.length()); int i = 0;
  while (i < (int)t.length()) {
    if (t[i] == '[') { int j = t.indexOf(']', i); if (j > i && j - i <= 32) { i = j + 1; while (i < (int)t.length() && t[i] == ' ') i++; continue; } }
    o += t[i++];
  }
  o.trim(); return o;
}
static bool hasTags(const String &t) { int i = t.indexOf('['); return i >= 0 && t.indexOf(']', i) > i && t.indexOf(']', i) - i <= 32; }

String eleven::transcribe(const int16_t *pcm, size_t n, String *err) {
  const char *B = "----bubbleeye7f3a";
  net::Buf body; char h[160];
  int len = snprintf(h, sizeof h, "--%s\r\nContent-Disposition: form-data; name=\"model_id\"\r\n\r\nscribe_v2\r\n", B); body.add(h, len);
  len = snprintf(h, sizeof h, "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n", B); body.add(h, len);
  uint32_t dataLen = n * 2, rate = AUDIO_RATE, br = AUDIO_RATE * 2, riff = 36 + dataLen;
  uint8_t wav[44] = {'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,1,0,0,0,0,0,0,0,0,0,2,0,16,0,'d','a','t','a',0,0,0,0};
  memcpy(wav + 4, &riff, 4); memcpy(wav + 24, &rate, 4); memcpy(wav + 28, &br, 4); memcpy(wav + 40, &dataLen, 4);
  body.add(wav, 44); body.add(pcm, dataLen);
  len = snprintf(h, sizeof h, "\r\n--%s--\r\n", B); body.add(h, len);
  String ct = String("multipart/form-data; boundary=") + B;
  const char *hdr[] = {"xi-api-key", key.c_str(), "Content-Type", ct.c_str(), nullptr};
  net::Buf resp;
  int st = net::post("https://api.elevenlabs.io/v1/speech-to-text", hdr, body.p, body.n, [&](const uint8_t *d, size_t k) { return resp.add(d, k); }, 60000);
  if (st != 200) { if (err) *err = "ElevenLabs transcription " + String(st) + ": " + String(resp.p ? (const char *)resp.p : "").substring(0, 200); return ""; }
  JsonDocument doc; if (deserializeJson(doc, (const char *)resp.p)) return "";
  String t = doc["text"] | ""; t.trim(); return t;
}

static bool speakWith(const String &text, const char *model, volatile bool *cancel, String *err, int *status) {
  JsonDocument d; d["text"] = text; d["model_id"] = model;
  String body; serializeJson(d, body);
  String url = "https://api.elevenlabs.io/v1/text-to-speech/" + eleven::voice + "/stream?output_format=pcm_16000";
  const char *hdr[] = {"xi-api-key", eleven::key.c_str(), "Content-Type", "application/json", nullptr};
  net::Buf pre; bool started = false; uint8_t carry = 0; bool hasCarry = false; String errBody;
  const size_t PRE = AUDIO_RATE * 2 * 3 / 10;          // 300 ms before the speaker starts
  int st = net::post(url.c_str(), hdr, (const uint8_t *)body.c_str(), body.length(), [&](const uint8_t *p, size_t k) -> bool {
    if (cancel && *cancel) return false;
    if (net::lastStatus != 200) { if (errBody.length() < 400) errBody += String((const char *)p, min(k, (size_t)200)); return true; }
    // keep 16-bit alignment across chunks
    static uint8_t tmp[4098]; size_t m = 0;
    if (hasCarry) { tmp[m++] = carry; hasCarry = false; }
    memcpy(tmp + m, p, k); m += k;
    if (m & 1) { carry = tmp[m - 1]; hasCarry = true; m--; }
    if (!started) {
      pre.add(tmp, m);
      if (pre.n >= PRE) { started = true; audio::playBegin(); audio::play((int16_t *)pre.p, pre.n / 2); pre.clear(); }
    } else audio::play((int16_t *)tmp, m / 2);
    return true;
  }, 60000);
  *status = st;
  if (st == 200) {
    if (!started && pre.n) { audio::playBegin(); audio::play((int16_t *)pre.p, pre.n / 2); started = true; }
    if (started) audio::playEnd();
    return true;
  }
  if (started) audio::playEnd();
  if (err) *err = "ElevenLabs speech " + String(st) + " " + errBody.substring(0, 200);
  return false;
}

bool eleven::speak(const String &text, volatile bool *cancel, String *err) {
  static bool noV3 = false; int st;
  if (hasTags(text) && !noV3) {
    if (speakWith(text, "eleven_v3", cancel, err, &st)) return true;
    if (st == 400 || st == 403 || st == 422) noV3 = true; else return false;
  }
  String plain = hasTags(text) ? stripTags(text) : text;
  if (speakWith(plain, "eleven_flash_v2_5", cancel, err, &st)) return true;
  if (st == 400 || st == 422) return speakWith(plain, "eleven_multilingual_v2", cancel, err, &st);
  return false;
}
