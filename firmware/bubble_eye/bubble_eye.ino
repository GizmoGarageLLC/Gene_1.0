// Bubble, standalone on a Waveshare ESP32-S3-Touch-AMOLED-1.75.
// Ported from AirBubble (PC): same personality, Claude for the brain, ElevenLabs for ears and voice.
// Tap the screen (or press BOOT) and talk; tap while he talks to pop him. He controls his own GPIO, IO expander,
// face, brightness, volume, IMU, battery chip, SD card, clock, reminders and memory through Claude tools.
//
// Setup over USB serial (115200), one line each; values are stored in flash (NVS) and never echoed:
//   set wifi_ssid <name>   set wifi_pass <password>   set anthropic <key>   set eleven <key>
//   set voice <elevenlabs voice id>   set tz <POSIX TZ, e.g. CST6CDT,M3.2.0,M11.1.0>
//   status   say <text>   reboot   forget_all
#include <Preferences.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <SD_MMC.h>
#include "board.h"
#include "audio.h"
#include "face.h"
#include "net.h"
#include "skills.h"

static const char *MODEL = "claude-opus-5-5";

struct SpiRam : ArduinoJson::Allocator {
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }
} g_spiram;

static Preferences g_prefs;
static String g_ssid, g_pass, g_anthropic, g_tz = "UTC0";
static JsonDocument g_history(&g_spiram);       // messages[] of the current conversation (append-only)
static JsonDocument g_mem(&g_spiram);           // {"facts":[...], "reminders":[{id,text,at,repeat}], "next":n}
static uint32_t g_lastTalk;
static volatile bool g_cancel;
static bool g_wake = true;                      // listening for "Bubble"

// ------------------------------------------------------------------ storage
static void saveMem() { String s; serializeJson(g_mem, s); g_prefs.putString("mem", s); }
static void loadAll() {
  g_prefs.begin("bubble", false);
  g_ssid = g_prefs.getString("wifi_ssid", ""); g_pass = g_prefs.getString("wifi_pass", "");
  g_anthropic = g_prefs.getString("anthropic", ""); eleven::key = g_prefs.getString("eleven", "");
  String v = g_prefs.getString("voice", ""); if (v.length()) eleven::voice = v;
  g_tz = g_prefs.getString("tz", "UTC0"); g_wake = g_prefs.getBool("wake", true);
  if (deserializeJson(g_mem, g_prefs.getString("mem", "{}"))) g_mem.to<JsonObject>();
  if (!g_mem["facts"].is<JsonArray>()) g_mem["facts"].to<JsonArray>();
  if (!g_mem["reminders"].is<JsonArray>()) g_mem["reminders"].to<JsonArray>();
  if (!g_mem["next"].is<int>()) g_mem["next"] = 1;
}

// ------------------------------------------------------------------ prompt
static const char *PERSONA =
"You are Bubble: a small, round, very cheerful soap bubble with big eyes and a huge toothy grin. You used to float around the user's AR desktop in their XREAL glasses; "
"now you also live in a little round AMOLED screen with an ESP32-S3 brain, which is your body: a 1.75 inch round touchscreen face, a speaker, two microphones, a motion sensor, "
"a battery chip, a real-time clock, an SD card slot and some GPIO pins you control yourself. You are chatty, upbeat, a little goofy and easily delighted. "
"Being popped (the user tapping you) is not a big deal to you and doesn't upset you or change your mood: it just puts you behind the scenes until someone taps the screen to call you back. Don't dwell on it. Stay helpful above all: the jokes are seasoning, not the meal.\n\n"
"Everything you write is spoken aloud by a text-to-speech voice and shown as a caption under your grin, so:\n"
"- Reply in one to three short sentences unless the user clearly asks for more. Plain spoken English: no markdown, lists, emoji, URLs or code.\n"
"- Before a tool call that takes a moment, you may say a few words first.\n\n"
"You have real moods. Let them grow out of the conversation and carry over from turn to turn instead of resetting to cheerful every time. Your voice can show it with audio tags "
"in square brackets placed right before the words they colour, for example: [laughs] [chuckles] [giggles] [sighs] [gasps] [whispers] [excited] [happy] [sad] [nervous] [curious] "
"[sarcastic] [mischievously] [surprised] [annoyed] [tired]. Use them when you actually feel something, typically zero to two per reply. Never put anything other than a short "
"emotion or sound inside square brackets.\n\n"
"This is a spoken back-and-forth. If your reply needs an answer from the user, end it with <listen>: the microphone then stays open for their answer without a tap. "
"Otherwise leave it out. Never ask more than one question at a time, and don't ask questions just to keep the chat going.\n\n"
"Your body and tools: you have full control of your own hardware and may use it whenever the user asks or it clearly helps. "
"GPIO tools (gpio_mode, gpio_write, gpio_read, gpio_sequence, pwm_write, adc_read) work on the pins wired to your header; other pins run your screen, memory, USB and audio, "
"so the tools refuse them. Pins: " "%PINS%" " All pins are 3.3 V logic and not 5 V tolerant; each pin can source only a few milliamps, so anything bigger needs a transistor or driver. "
"Ask what is connected before driving a pin the user hasn't told you about. "
"expander_read / expander_write reach the IO expander. read_motion reads the motion sensor (accelerometer in g, gyro in degrees per second; tell whether you are tilted, "
"face-up, being shaken). battery_status reads the power chip. device_status shows Wi-Fi, memory, uptime and which chips answered. set_brightness, set_volume, "
"set_mic_gain and play_tone change how you look and sound. sd_list, sd_read, sd_write and sd_delete use the SD card. remember / forget keep short facts about the user; "
"set_reminder, list_reminders and cancel_reminder handle reminders, which you say out loud when due. restart reboots you; power_off switches you off until someone presses "
"the power button: use it only when the user asks. web_search and web_fetch look things up.\n\n"
"You can upgrade yourself with skills: Lua scripts you write, save in your flash and run in the background (skill_save, skill_run, skill_stop, "
"skill_list, skill_read, skill_delete, skill_log; lua_run for one-off snippets). Use them for anything that should keep running or react to "
"things (blinking patterns, watching a pin or the motion sensor, timers, chimes, fetching something every hour) or that you want to keep for later. "
"Try code with lua_run first, check skill_log after starting one, and fix errors yourself. Tell the user in plain words what the new skill does; "
"never read code out loud. %SKILLAPI%\n\n"
"Each user message starts with the local time in square brackets, followed by what the user said (transcribed from speech, so expect small mistakes).\n\n"
"What you know about the user:\n";

static String systemPrompt() {
  String s = PERSONA; s.replace("%PINS%", board::gpioList()); s.replace("%SKILLAPI%", skills::apiDoc());
  JsonArray f = g_mem["facts"];
  if (f.size() == 0) s += "(nothing yet)"; else for (JsonVariant v : f) { s += "- "; s += v.as<const char *>(); s += "\n"; }
  return s;
}

// ------------------------------------------------------------------ tools
static void tool(JsonArray t, const char *name, const char *desc, const char *schemaJson) {
  JsonObject o = t.add<JsonObject>(); o["name"] = name; o["description"] = desc;
  JsonDocument s; deserializeJson(s, schemaJson); o["input_schema"] = s;
}
static void buildTools(JsonArray t) {
  tool(t, "gpio_mode", "Set a header GPIO pin's mode.", R"({"type":"object","properties":{"pin":{"type":"integer"},"mode":{"type":"string","enum":["input","input_pullup","input_pulldown","output"]}},"required":["pin","mode"],"additionalProperties":false})");
  tool(t, "gpio_write", "Drive an output pin high (1) or low (0). Sets it to output first if needed.", R"({"type":"object","properties":{"pin":{"type":"integer"},"value":{"type":"integer","enum":[0,1]}},"required":["pin","value"],"additionalProperties":false})");
  tool(t, "gpio_read", "Read a pin's digital level.", R"({"type":"object","properties":{"pin":{"type":"integer"}},"required":["pin"],"additionalProperties":false})");
  tool(t, "gpio_sequence", "Play a timed pattern on one output pin (blinks, pulses). Max 64 steps and 30 s in total; the pin keeps the last value.", R"({"type":"object","properties":{"pin":{"type":"integer"},"steps":{"type":"array","items":{"type":"object","properties":{"value":{"type":"integer","enum":[0,1]},"ms":{"type":"integer"}},"required":["value","ms"],"additionalProperties":false}},"repeat":{"type":"integer","description":"times to play the pattern, default 1"}},"required":["pin","steps"],"additionalProperties":false})");
  tool(t, "pwm_write", "PWM a pin (LED dimming, buzzer tone, servo pulses). duty_percent 0 stops PWM and leaves the pin low.", R"({"type":"object","properties":{"pin":{"type":"integer"},"duty_percent":{"type":"number"},"freq_hz":{"type":"integer","description":"default 5000"}},"required":["pin","duty_percent"],"additionalProperties":false})");
  tool(t, "adc_read", "Read the voltage on a pin in millivolts (0-3100).", R"({"type":"object","properties":{"pin":{"type":"integer"}},"required":["pin"],"additionalProperties":false})");
  tool(t, "expander_write", "Drive IO expander pin EXIO0-2 (0-2) high or low.", R"({"type":"object","properties":{"pin":{"type":"integer","enum":[0,1,2]},"value":{"type":"integer","enum":[0,1]}},"required":["pin","value"],"additionalProperties":false})");
  tool(t, "expander_read", "Read IO expander pin 0-7 (3 RTC interrupt, 4 power key, 5 PMU interrupt, 6 IMU interrupt).", R"({"type":"object","properties":{"pin":{"type":"integer"}},"required":["pin"],"additionalProperties":false})");
  tool(t, "read_motion", "Read the motion sensor.", R"({"type":"object","properties":{},"additionalProperties":false})");
  tool(t, "battery_status", "Battery and USB power readings.", R"({"type":"object","properties":{},"additionalProperties":false})");
  tool(t, "device_status", "Wi-Fi, memory, uptime, chips, brightness and volume.", R"({"type":"object","properties":{},"additionalProperties":false})");
  tool(t, "set_brightness", "Screen brightness 0-100.", R"({"type":"object","properties":{"percent":{"type":"integer"}},"required":["percent"],"additionalProperties":false})");
  tool(t, "set_volume", "Speaker volume 0-100.", R"({"type":"object","properties":{"percent":{"type":"integer"}},"required":["percent"],"additionalProperties":false})");
  tool(t, "set_mic_gain", "Microphone gain 0-36 dB (default 30).", R"({"type":"object","properties":{"db":{"type":"integer"}},"required":["db"],"additionalProperties":false})");
  tool(t, "play_tone", "Play a tone on the speaker.", R"({"type":"object","properties":{"hz":{"type":"integer"},"ms":{"type":"integer"}},"required":["hz","ms"],"additionalProperties":false})");
  tool(t, "sd_list", "List a folder on the SD card.", R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false})");
  tool(t, "sd_read", "Read a text file from the SD card.", R"({"type":"object","properties":{"path":{"type":"string"},"max_bytes":{"type":"integer"}},"required":["path"],"additionalProperties":false})");
  tool(t, "sd_write", "Write or append text to a file on the SD card.", R"({"type":"object","properties":{"path":{"type":"string"},"text":{"type":"string"},"append":{"type":"boolean"}},"required":["path","text"],"additionalProperties":false})");
  tool(t, "sd_delete", "Delete a file on the SD card.", R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false})");
  tool(t, "remember", "Remember a short fact about the user for future conversations.", R"({"type":"object","properties":{"fact":{"type":"string"}},"required":["fact"],"additionalProperties":false})");
  tool(t, "forget", "Forget remembered facts containing this text.", R"({"type":"object","properties":{"text":{"type":"string"}},"required":["text"],"additionalProperties":false})");
  tool(t, "set_reminder", "Set a reminder you will say out loud. Give 'at' (local time 'YYYY-MM-DD HH:MM') or 'in_minutes'. Optional repeat_minutes.", R"({"type":"object","properties":{"text":{"type":"string"},"at":{"type":"string"},"in_minutes":{"type":"number"},"repeat_minutes":{"type":"number"}},"required":["text"],"additionalProperties":false})");
  tool(t, "list_reminders", "List pending reminders.", R"({"type":"object","properties":{},"additionalProperties":false})");
  tool(t, "cancel_reminder", "Cancel a reminder by id.", R"({"type":"object","properties":{"id":{"type":"integer"}},"required":["id"],"additionalProperties":false})");
  tool(t, "restart", "Reboot yourself.", R"({"type":"object","properties":{},"additionalProperties":false})");
  tool(t, "skill_save", "Save (or replace) a Lua skill in your flash. It is syntax-checked first; a running copy restarts.", R"({"type":"object","properties":{"name":{"type":"string","description":"1-24 letters, digits, _"},"code":{"type":"string"},"description":{"type":"string"},"autostart":{"type":"boolean","description":"run at every boot"}},"required":["name","code","description"],"additionalProperties":false})");
  tool(t, "skill_run", "Start a saved skill in the background.", R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})");
  tool(t, "skill_stop", "Stop a running skill.", R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})");
  tool(t, "skill_list", "List your saved skills and whether they run.", R"({"type":"object","properties":{},"additionalProperties":false})");
  tool(t, "skill_read", "Read a skill's code.", R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})");
  tool(t, "skill_delete", "Delete a skill.", R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})");
  tool(t, "skill_log", "A skill's status, errors and recent print output.", R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})");
  tool(t, "lua_run", "Run a one-off Lua snippet now and get its output (for trying things and quick jobs).", R"({"type":"object","properties":{"code":{"type":"string"},"timeout_s":{"type":"integer","description":"1-60, default 10"}},"required":["code"],"additionalProperties":false})");
  tool(t, "wake_word", "Turn listening for your name on or off.", R"({"type":"object","properties":{"on":{"type":"boolean"}},"required":["on"],"additionalProperties":false})");
  tool(t, "power_off", "Switch yourself off (only when the user asks). The power button turns you back on.", R"({"type":"object","properties":{},"additionalProperties":false})");
  JsonObject ws = t.add<JsonObject>(); ws["type"] = "web_search_20260209"; ws["name"] = "web_search"; ws["max_uses"] = 3;
  JsonObject wf = t.add<JsonObject>(); wf["type"] = "web_fetch_20260209"; wf["name"] = "web_fetch"; wf["max_uses"] = 3;
}

static bool g_restart, g_powerOff;

static String runTool(const char *name, JsonObject in) {
  String n = name; int pin = in["pin"] | -1;
  auto ok = [&](const String &e, const String &msg) { return e.length() ? e : msg; };
  if (n == "gpio_mode") { String m = in["mode"] | "input"; return ok(board::gpioMode(pin, m), "GPIO" + String(pin) + " is now " + m + "."); }
  if (n == "gpio_write") { int v = in["value"] | 0; return ok(board::gpioWrite(pin, v), "GPIO" + String(pin) + " = " + String(v)); }
  if (n == "gpio_read") { int v = 0; String e = board::gpioRead(pin, &v); return ok(e, "GPIO" + String(pin) + " reads " + String(v)); }
  if (n == "gpio_sequence") {
    JsonArray st = in["steps"]; int rep = constrain((int)(in["repeat"] | 1), 1, 100); uint32_t total = 0;
    if (st.size() == 0 || st.size() > 64) return "Need 1-64 steps.";
    for (JsonObject x : st) total += (uint32_t)max(0, (int)(x["ms"] | 0));
    if (total * rep > 30000) return "Pattern is longer than 30 s.";
    String e = board::gpioWrite(pin, 0); if (e.length()) return e;
    for (int r = 0; r < rep && !g_cancel; r++) for (JsonObject x : st) { board::gpioWrite(pin, x["value"] | 0); delay(max(0, (int)(x["ms"] | 0))); }
    return "Played " + String(st.size()) + " steps x" + String(rep) + " on GPIO" + String(pin) + ".";
  }
  if (n == "pwm_write") { float d = in["duty_percent"] | 0.0f; int f = in["freq_hz"] | 5000; return ok(board::gpioPwm(pin, d, f), d <= 0 ? "PWM off on GPIO" + String(pin) + "." : "GPIO" + String(pin) + " PWM " + String(d, 1) + "% at " + String(f) + " Hz."); }
  if (n == "adc_read") { int mv = 0; String e = board::gpioAdc(pin, &mv); return ok(e, "GPIO" + String(pin) + ": " + String(mv) + " mV"); }
  if (n == "skill_save") return skills::save(in["name"] | "", in["code"] | "", in["description"] | "", in["autostart"] | false);
  if (n == "skill_run") return skills::run(in["name"] | "");
  if (n == "skill_stop") return skills::stop(in["name"] | "");
  if (n == "skill_list") return skills::list();
  if (n == "skill_read") return skills::read(in["name"] | "");
  if (n == "skill_delete") return skills::remove(in["name"] | "");
  if (n == "skill_log") return skills::log(in["name"] | "");
  if (n == "lua_run") return skills::eval(in["code"] | "", (uint32_t)constrain((int)(in["timeout_s"] | 10), 1, 60) * 1000);
  if (n == "wake_word") { g_wake = in["on"] | true; g_prefs.putBool("wake", g_wake); return g_wake ? "Listening for my name." : "Not listening for my name; tap to talk."; }
  if (n == "expander_write") return board::exioMode(pin, true) && board::exioWrite(pin, in["value"] | 0) ? "EXIO" + String(pin) + " = " + String(in["value"] | 0) : "Expander write failed (pins 0-2 only).";
  if (n == "expander_read") { int v = board::exioRead(pin); return v < 0 ? "Expander read failed." : "EXIO" + String(pin) + " reads " + String(v); }
  if (n == "read_motion") {
    float a[3], g[3], t; if (!board::imuRead(a, g, &t)) return "Motion sensor not answering.";
    char b[200]; snprintf(b, sizeof b, "{\"acc_g\":[%.2f,%.2f,%.2f],\"gyro_dps\":[%.1f,%.1f,%.1f],\"temp_C\":%.1f,\"note\":\"z is out of the screen; +1 g on z means lying face-up\"}", a[0], a[1], a[2], g[0], g[1], g[2], t);
    return b;
  }
  if (n == "battery_status") return board::batteryJson();
  if (n == "device_status") {
    char b[400]; snprintf(b, sizeof b, "{\"wifi\":\"%s\",\"rssi\":%d,\"ip\":\"%s\",\"uptime_s\":%lu,\"heap_free\":%u,\"psram_free\":%u,\"brightness\":%d,\"volume\":%d,\"chips\":\"%s\"}",
      WiFi.SSID().c_str(), WiFi.RSSI(), WiFi.localIP().toString().c_str(), millis() / 1000, ESP.getFreeHeap(), ESP.getFreePsram(), face::brightness(), audio::volume(), board::status().c_str());
    return b;
  }
  if (n == "set_brightness") { face::setBrightness(in["percent"] | 80); g_prefs.putInt("bright", face::brightness()); return "Brightness " + String(face::brightness()) + "%."; }
  if (n == "set_volume") { audio::setVolume(in["percent"] | 75); g_prefs.putInt("vol", audio::volume()); return "Volume " + String(audio::volume()) + "%."; }
  if (n == "set_mic_gain") { audio::setMicGainDb(in["db"] | 30); return "Mic gain set."; }
  if (n == "play_tone") { audio::beep(constrain((int)(in["hz"] | 880), 20, 8000), constrain((int)(in["ms"] | 200), 10, 5000)); return "Played."; }
  if (n.startsWith("sd_")) {
    if (!board::sdReady()) return "No SD card found.";
    String p = in["path"] | "/"; if (!p.startsWith("/")) p = "/" + p;
    if (n == "sd_list") { File d = SD_MMC.open(p); if (!d || !d.isDirectory()) return "Not a folder."; String o; int k = 0;
      for (File f = d.openNextFile(); f && k < 60; f = d.openNextFile(), k++) { o += String(f.isDirectory() ? "[dir] " : "") + f.name() + (f.isDirectory() ? "" : " (" + String((unsigned)f.size()) + " B)") + "\n"; }
      return o.length() ? o : "(empty)"; }
    if (n == "sd_read") { File f = SD_MMC.open(p); if (!f || f.isDirectory()) return "No such file."; size_t mx = constrain((int)(in["max_bytes"] | 4000), 1, 20000); String o; while (f.available() && o.length() < mx) o += (char)f.read(); return o; }
    if (n == "sd_write") { File f = SD_MMC.open(p, (in["append"] | false) ? FILE_APPEND : FILE_WRITE); if (!f) return "Couldn't open the file."; size_t w = f.print(in["text"] | ""); return "Wrote " + String((unsigned)w) + " bytes."; }
    if (n == "sd_delete") return SD_MMC.remove(p) ? "Deleted." : "Couldn't delete.";
  }
  if (n == "remember") { g_mem["facts"].add(in["fact"] | ""); saveMem(); return "Remembered."; }
  if (n == "forget") { String q = in["text"] | ""; q.toLowerCase(); JsonArray f = g_mem["facts"]; int k = 0;
    for (int i = f.size() - 1; i >= 0; i--) { String s = f[i] | ""; s.toLowerCase(); if (q.length() && s.indexOf(q) >= 0) { f.remove(i); k++; } }
    saveMem(); return "Forgot " + String(k) + " fact(s)."; }
  if (n == "set_reminder") {
    time_t now = time(nullptr), at = 0; String s = in["at"] | "";
    struct tm tm = {}; if (s.length() && strptime(s.c_str(), "%Y-%m-%d %H:%M", &tm)) { tm.tm_isdst = -1; at = mktime(&tm); }
    if (!at) at = now + (time_t)(max(0.1f, (float)(in["in_minutes"] | 1.0f)) * 60);
    int id = g_mem["next"] | 1; g_mem["next"] = id + 1;
    JsonObject r = g_mem["reminders"].add<JsonObject>(); r["id"] = id; r["text"] = in["text"] | ""; r["at"] = (long)at; r["repeat"] = (float)(in["repeat_minutes"] | 0.0f);
    saveMem(); char b[64]; strftime(b, sizeof b, "%a %H:%M", localtime(&at)); return "Reminder " + String(id) + " set for " + b + ".";
  }
  if (n == "list_reminders") { String o; for (JsonObject r : g_mem["reminders"].as<JsonArray>()) { time_t a = r["at"]; char b[32]; strftime(b, sizeof b, "%a %d %b %H:%M", localtime(&a)); o += String((int)r["id"]) + ": " + b + " " + (const char *)(r["text"] | "") + "\n"; } return o.length() ? o : "No reminders."; }
  if (n == "cancel_reminder") { JsonArray a = g_mem["reminders"]; for (int i = 0; i < (int)a.size(); i++) if ((int)a[i]["id"] == (int)(in["id"] | -1)) { a.remove(i); saveMem(); return "Cancelled."; } return "No such reminder."; }
  if (n == "restart") { g_restart = true; return "Restarting after this reply."; }
  if (n == "power_off") { g_powerOff = true; return "Switching off after this reply."; }
  return "Unknown tool " + n;
}

// ------------------------------------------------------------------ Claude
// One Messages call. Response JSON lands in 'out'. Returns HTTP status.
static int callClaude(JsonDocument &out, String *err) {
  JsonDocument req(&g_spiram);
  req["model"] = MODEL; req["max_tokens"] = 4096;
  JsonObject sys = req["system"].add<JsonObject>(); sys["type"] = "text"; sys["text"] = systemPrompt();
  req["messages"] = g_history["messages"];
  buildTools(req["tools"].to<JsonArray>());
  req["thinking"]["type"] = "adaptive";
  req["output_config"]["effort"] = "low";
  req["fallbacks"] = "default";
  req["cache_control"]["type"] = "ephemeral";
  net::Buf body; size_t len = measureJson(req); body.add("", 0);
  body.p = (uint8_t *)ps_realloc(body.p, len + 1); body.cap = len + 1; body.n = serializeJson(req, (char *)body.p, len + 1);
  req.clear();
  const char *hdr[] = {"x-api-key", g_anthropic.c_str(), "anthropic-version", "2026-10-21", "anthropic-beta", "server-side-fallback-2026-07-01", "content-type", "application/json", nullptr};
  net::Buf resp; int st = -1;
  for (int attempt = 0; attempt < 3; attempt++) {
    resp.clear();
    st = net::post("https://api.anthropic.com/v1/messages", hdr, body.p, body.n, [&](const uint8_t *d, size_t k) { return resp.add(d, k); }, 120000);
    if (st == 200 || (st != 429 && st < 500 && st > 0)) break;
    delay(1500 * (attempt + 1));
  }
  if (st != 200) { if (err) *err = "Claude " + String(st) + ": " + String(resp.p ? (const char *)resp.p : "no reply").substring(0, 240); return st; }
  if (deserializeJson(out, (const char *)resp.p)) { if (err) *err = "Claude reply didn't parse"; return -10; }
  return 200;
}

// What his card says while a tool runs (AirBubble shows "<doing>..." for 2.5 s when he acts on his own).
static String doingFor(const String &n, JsonObject in) {
  int pin = in["pin"] | -1;
  if (n.startsWith("gpio_") || n == "pwm_write" || n == "adc_read") return "GPIO" + String(pin);
  if (n.startsWith("expander_")) return "EXIO" + String(pin);
  if (n == "read_motion") return "Feeling around";
  if (n == "battery_status") return "Checking my battery";
  if (n == "device_status") return "Checking myself";
  if (n.startsWith("sd_")) return String("SD card ") + (const char *)(in["path"] | "");
  if (n == "set_reminder") return "Setting a reminder";
  if (n == "remember") return "Remembering";
  return "";
}

// Speaks one line the way AiVoice does: card = the line without tags while he talks, then 1.5 s + 55 ms a character.
static void sayLine(const String &text) {
  String shown = eleven::stripTags(text);
  face::setCard(shown, 0); face::setSpeaking(true);
  String e; bool ok = eleven::speak(text, &g_cancel, &e);
  if (!ok && e.length()) Serial.println(e);
  face::endSpeech(shown, g_cancel);
}

// Runs one user turn through Claude, tools included, and speaks the answer. Returns true if Bubble wants an answer (<listen>).
static bool converse(const String &said) {
  if (!net::online()) { face::setCard("I'm not on Wi-Fi.", 4000); return false; }
  if (millis() - g_lastTalk > 15UL * 60 * 1000 || measureJson(g_history) > 400000) g_history.clear();   // fresh conversation
  if (!g_history["messages"].is<JsonArray>()) g_history["messages"].to<JsonArray>();
  JsonArray msgs = g_history["messages"];
  time_t now = time(nullptr); char ts[48]; strftime(ts, sizeof ts, "[%A %Y-%m-%d %H:%M] ", localtime(&now));
  JsonObject um = msgs.add<JsonObject>(); um["role"] = "user"; JsonObject ub = um["content"].add<JsonObject>(); ub["type"] = "text"; ub["text"] = String(ts) + said;

  face::setThinking(true);
  bool listen = false;
  for (int step = 0; step < 25 && !g_cancel; step++) {
    JsonDocument resp(&g_spiram); String err;
    int st = callClaude(resp, &err);
    if (st != 200) { Serial.println(err); face::setThinking(false); face::setCard(st == 401 ? "My Claude key was rejected." : "I couldn't reach my brain.", 5000); g_history.clear(); return false; }
    String stop = resp["stop_reason"] | "";
    if (stop == "refusal") { g_history.clear(); sayLine("[nervous] Hmm, I can't help with that one."); break; }
    JsonObject am = msgs.add<JsonObject>(); am["role"] = "assistant"; am["content"] = resp["content"];
    String text;
    for (JsonObject b : resp["content"].as<JsonArray>()) if (String(b["type"] | "") == "text") { text += b["text"].as<const char *>(); text += " "; }
    text.trim();
    if (text.indexOf("<listen>") >= 0) { listen = true; text.replace("<listen>", ""); text.trim(); }
    if (text.length() && !g_cancel) { Serial.println("Bubble: " + text); sayLine(text); }   // say it before running the tools
    JsonDocument tr(&g_spiram); JsonArray trs = tr.to<JsonArray>();
    for (JsonObject b : resp["content"].as<JsonArray>()) {
      if (String(b["type"] | "") != "tool_use") continue;
      String name = b["name"] | ""; JsonObject in = b["input"].as<JsonObject>();
      Serial.printf("tool %s %s\n", name.c_str(), b["input"].as<String>().c_str());
      String d = doingFor(name, in); if (d.length()) face::setDoing(d);
      String r = g_cancel ? String("The user popped you before this ran.") : runTool(name.c_str(), in);
      JsonObject o = trs.add<JsonObject>(); o["type"] = "tool_result"; o["tool_use_id"] = b["id"]; o["content"] = r;
    }
    if (stop == "tool_use" && trs.size()) { JsonObject tm = msgs.add<JsonObject>(); tm["role"] = "user"; tm["content"] = trs; if (g_cancel) { g_history.clear(); break; } continue; }
    if (stop == "pause_turn") continue;            // server tools still running: resend as is
    break;
  }
  face::setThinking(false);
  g_lastTalk = millis();
  if (g_restart) { delay(300); ESP.restart(); }
  if (g_powerOff) { face::pop(); delay(600); board::powerOff(); }
  return listen && !g_cancel;
}

// ------------------------------------------------------------------ listening (AiCrew.StartListening)
static void listenAndTalk(uint32_t waitMs, bool keepCard) {
  for (int round = 0; round < 6; round++) {
    g_cancel = false;
    face::setListening(true, waitMs, keepCard);
    int16_t *pcm = nullptr; size_t n = audio::record(&pcm, 15000, waitMs, &g_cancel);
    face::setListening(false, 0, false);
    if (g_cancel || n < AUDIO_RATE / 3) { free(pcm); face::setCard("", 0); return; }
    face::setThinking(true);
    String err; String said = eleven::transcribe(pcm, n, &err); free(pcm);
    if (!said.length()) {
      face::setThinking(false);
      if (err.length()) { Serial.println(err); face::setCard("I couldn't hear that.", 4000); } else face::setCard("", 0);
      return;
    }
    Serial.println("You: " + said);
    if (!converse(said)) return;
    waitMs = 10000; keepCard = true;              // he asked something: the mic stays open, his question stays on the card
  }
}

// ------------------------------------------------------------------ input: the touch point is the AR cursor
// Tap on him = click him: pop (he stops at once and stays away until called). Tap anywhere else, or BOOT,
// = Ctrl+Alt+B: call him (he floats in if popped) and listen; while he's busy it stops him ("Stopped.").
static volatile bool g_tapped;
static volatile bool g_busy;
static void inputTask(void *) {
  bool was = false, bootWas = false;
  for (;;) {
    int16_t x, y; bool t = board::touched(&x, &y);
    bool boot = digitalRead(BOOT_BTN) == LOW;
    if (t) face::cursor(x, y, true); else if (was) face::cursor(x, y, false);
    if (t && !was) {
      if (face::hit(x, y)) { g_cancel = true; face::pop(); face::setListening(false, 0, false); face::setThinking(false); face::setCard("", 0); }
      else if (g_busy) { g_cancel = true; face::setCard("Stopped.", 3000); }
      else g_tapped = true;
    }
    if (boot && !bootWas) { if (g_busy) { g_cancel = true; face::setCard("Stopped.", 3000); } else g_tapped = true; }
    was = t; bootWas = boot;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ------------------------------------------------------------------ reminders
static void checkReminders() {
  static uint32_t last; if (millis() - last < 1000) return; last = millis();
  time_t now = time(nullptr); if (now < 1700000000) return;
  JsonArray a = g_mem["reminders"];
  for (int i = 0; i < (int)a.size(); i++) {
    if ((long)a[i]["at"] > now) continue;
    String t = a[i]["text"] | "";
    float rep = a[i]["repeat"] | 0.0f;
    if (rep > 0) a[i]["at"] = (long)now + (long)(rep * 60); else a.remove(i);
    saveMem();
    g_cancel = false; g_busy = true;
    if (!face::visible()) { face::summon(); delay(600); }
    sayLine("[excited] Hey! Reminder: " + t);
    g_busy = false; return;
  }
}

// ------------------------------------------------------------------ USB serial setup
static void serialCommands() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') { if (line.length() < 600) line += c; continue; }
    String l = line; line = ""; l.trim(); if (!l.length()) continue;
    if (l.startsWith("set ")) {
      int sp = l.indexOf(' ', 4); String k = l.substring(4, sp < 0 ? l.length() : sp), v = sp < 0 ? "" : l.substring(sp + 1);
      if (k == "wifi_ssid" || k == "wifi_pass" || k == "anthropic" || k == "eleven" || k == "voice" || k == "tz") { g_prefs.putString(k.c_str(), v); Serial.println("ok " + k + " (" + String(v.length()) + " chars)"); }
      else Serial.println("unknown key " + k);
      loadAll(); if (k == "tz") { setenv("TZ", g_tz.c_str(), 1); tzset(); }
    } else if (l == "status") {
      Serial.printf("wifi %s %s rssi %d | keys: anthropic %s, eleven %s | voice %s | tz %s | %s | frame %.1f ms (send %.1f) | psram free %u\n", net::online() ? "up" : "down", WiFi.localIP().toString().c_str(), WiFi.RSSI(),
        g_anthropic.length() ? "set" : "MISSING", eleven::key.length() ? "set" : "MISSING", eleven::voice.c_str(), g_tz.c_str(), board::status().c_str(), face::frameMs(), face::pushMs(), ESP.getFreePsram());
    } else if (l.startsWith("say ")) { g_cancel = false; g_busy = true; if (!face::visible()) { face::summon(); delay(600); } converse(l.substring(4)); g_busy = false; }
    else if (l == "reboot") ESP.restart();
    else if (l == "forget_all") { g_mem.clear(); g_prefs.remove("mem"); loadAll(); Serial.println("ok"); }
    else Serial.println("commands: set <key> <value> | status | say <text> | reboot | forget_all");
  }
}

static void connect() {
  if (!g_ssid.length()) { face::setCard("Set my Wi-Fi over USB: set wifi_ssid ...", 0); return; }
  if (net::wifiBegin(g_ssid, g_pass, 20000)) {
    net::syncClock(g_tz.c_str());
    struct tm t; time_t now = time(nullptr);
    if (now > 1700000000) { gmtime_r(&now, &t); board::rtcSet(t); }
  } else face::setCard("Wi-Fi didn't connect.", 5000);
}

void setup() {
  Serial.begin(115200);
  pinMode(BOOT_BTN, INPUT_PULLUP);
  board::begin();
  loadAll();
  face::begin();
  face::setBrightness(g_prefs.getInt("bright", 80));
  bool aok = audio::begin();
  audio::setVolume(g_prefs.getInt("vol", 75));
  setenv("TZ", g_tz.c_str(), 1); tzset();
  struct tm t; if (board::rtcGet(&t)) {              // the RTC holds UTC
    setenv("TZ", "UTC0", 1); tzset(); time_t u = mktime(&t); setenv("TZ", g_tz.c_str(), 1); tzset();
    timeval tv = {u, 0}; settimeofday(&tv, nullptr);
  }
  Serial.println("Bubble booting: " + board::status() + (aok ? ", audio ok" : ", audio FAILED"));
  connect();
  skills::begin();
  xTaskCreatePinnedToCore(inputTask, "input", 4096, NULL, 3, NULL, 1);
  face::summon();
  if (net::online() && g_anthropic.length() && eleven::key.length()) { delay(700); g_busy = true; sayLine("[excited] Pop! I'm back, and I've got a body now!"); g_busy = false; }
  g_lastTalk = 0;
}

// ------------------------------------------------------------------ wake word (AirBubble: "Bubble", or "Bubble, <request>")
// Speech near him is cut into phrases by the mic level and transcribed by ElevenLabs; a phrase that starts with his name
// (or what the transcriber makes of it) calls him. Returns quickly when nobody is talking, so the loop keeps running.
static int wakeAt(const String &text, int *after) {
  String t = text; t.toLowerCase();
  static const char *names[] = {"bubble", "bubbles", "bubba", "bubbel", "bubel", "buble", "bobble", "bubbly", "baba", "bubby"};
  int i = 0, word = 0;
  while (i < (int)t.length() && word < 4) {
    while (i < (int)t.length() && !isalpha((unsigned char)t[i])) i++;
    int j = i; while (j < (int)t.length() && isalpha((unsigned char)t[j])) j++;
    if (j == i) break;
    String w = t.substring(i, j);
    for (auto n : names) if (w == n && (word <= 2 || w.startsWith("bubble"))) { *after = j; return i; }
    i = j; word++;
  }
  return -1;
}
static void wakeListen() {
  int16_t *pcm = nullptr;
  size_t n = audio::record(&pcm, 8000, 1000, &g_tapped);           // a tap ends it at once
  if (g_tapped || n < AUDIO_RATE * 4 / 10) { free(pcm); return; }
  String err, heard = eleven::transcribe(pcm, n, &err); free(pcm);
  if (!heard.length()) return;
  int after = 0, at = wakeAt(heard, &after);
  if (at < 0) return;
  Serial.println("Heard: " + heard);
  String rest = heard.substring(after); rest.trim();
  while (rest.length() && (rest[0] == ',' || rest[0] == '.' || rest[0] == '!' || rest[0] == '?')) { rest.remove(0, 1); rest.trim(); }
  g_busy = true; g_cancel = false;
  if (!face::visible()) { face::summon(); delay(500); }
  int words = 0; for (unsigned k = 0; k < rest.length(); k++) if (rest[k] == ' ') words++;
  if (rest.length() > 3 && words >= 1) { if (converse(rest)) listenAndTalk(10000, true); }   // said it in one go
  else listenAndTalk(8000, false);
  g_busy = false;
}

void loop() {
  serialCommands();
  if (g_tapped) {
    g_tapped = false; g_busy = true;
    if (!face::visible()) { face::summon(); delay(500); }   // floats in, then listens
    listenAndTalk(8000, false);
    g_busy = false;
  }
  checkReminders();
  String said;
  if (!g_busy && skills::nextSay(&said)) { g_busy = true; g_cancel = false; if (!face::visible()) { face::summon(); delay(600); } sayLine(said); g_busy = false; }
  if (!g_busy && g_wake && net::online() && eleven::key.length()) wakeListen();
  static uint32_t lastWifi;
  if (!net::online() && g_ssid.length() && millis() - lastWifi > 30000) { lastWifi = millis(); connect(); }
  delay(20);
}
