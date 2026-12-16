#include "skills.h"
#include "board.h"
#include "audio.h"
#include "face.h"
#include "net.h"
#include <FFat.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "src/lua/lua.hpp"

static const char *DIR = "/skills";
static const size_t MEM_LIMIT = 1024 * 1024;          // per script
static const int MAX_RUNNING = 4;

struct Skill {
  String name, code;
  volatile bool stop = false, running = false, used = false;
  String status = "never run", out, result;
  size_t mem = 0;
  TaskHandle_t task = nullptr;
  SemaphoreHandle_t done = nullptr;
};
static Skill s_slots[MAX_RUNNING + 1];                // the last slot is for lua_run one-offs
static SemaphoreHandle_t s_mx;
static Preferences s_kv;
static bool s_fsOk;

static QueueHandle_t s_sayQ;
bool skills::nextSay(String *t) {
  char *p; if (!s_sayQ || xQueueReceive(s_sayQ, &p, 0) != pdTRUE) return false;
  *t = p; free(p); return true;
}

// ---------------------------------------------------------------- Lua plumbing
static Skill *self(lua_State *L) { return *(Skill **)lua_getextraspace(L); }
static void *alloc(void *ud, void *ptr, size_t osize, size_t nsize) {
  Skill *s = (Skill *)ud; if (!ptr) osize = 0;
  if (nsize == 0) { heap_caps_free(ptr); s->mem -= osize; return nullptr; }
  if (s->mem - osize + nsize > MEM_LIMIT) return nullptr;
  void *q = heap_caps_realloc(ptr, nsize, MALLOC_CAP_SPIRAM);
  if (q) s->mem = s->mem - osize + nsize;
  return q;
}
static void hook(lua_State *L, lua_Debug *) { if (self(L)->stop) luaL_error(L, "stopped"); }
static void addOut(Skill *s, const String &t) {
  xSemaphoreTake(s_mx, portMAX_DELAY);
  s->out += t; if (s->out.length() > 3000) s->out = s->out.substring(s->out.length() - 2000);
  xSemaphoreGive(s_mx);
  Serial.print("[" + s->name + "] " + t);
}
static void check(lua_State *L, const String &err) { if (err.length()) luaL_error(L, "%s", err.c_str()); }

static int l_print(lua_State *L) {
  String t; int n = lua_gettop(L);
  for (int i = 1; i <= n; i++) { if (i > 1) t += "\t"; t += luaL_tolstring(L, i, nullptr); lua_pop(L, 1); }
  addOut(self(L), t + "\n"); return 0;
}
static int l_pin_mode(lua_State *L) { check(L, board::gpioMode(luaL_checkinteger(L, 1), luaL_checkstring(L, 2))); return 0; }
static int l_write(lua_State *L) { check(L, board::gpioWrite(luaL_checkinteger(L, 1), lua_toboolean(L, 2) || (lua_isinteger(L, 2) && lua_tointeger(L, 2)))); return 0; }
static int l_read(lua_State *L) { int v; check(L, board::gpioRead(luaL_checkinteger(L, 1), &v)); lua_pushinteger(L, v); return 1; }
static int l_pwm(lua_State *L) { check(L, board::gpioPwm(luaL_checkinteger(L, 1), luaL_checknumber(L, 2), luaL_optinteger(L, 3, 5000))); return 0; }
static int l_adc(lua_State *L) { int v; check(L, board::gpioAdc(luaL_checkinteger(L, 1), &v)); lua_pushinteger(L, v); return 1; }
static int l_exio_write(lua_State *L) { int p = luaL_checkinteger(L, 1); if (!board::exioMode(p, true) || !board::exioWrite(p, lua_toboolean(L, 2) || (lua_isinteger(L, 2) && lua_tointeger(L, 2)))) luaL_error(L, "EXIO%d: pins 0-2 only", p); return 0; }
static int l_exio_read(lua_State *L) { int v = board::exioRead(luaL_checkinteger(L, 1)); if (v < 0) luaL_error(L, "expander read failed"); lua_pushinteger(L, v); return 1; }
static int l_sleep(lua_State *L) {
  int64_t ms = luaL_checkinteger(L, 1); Skill *s = self(L);
  while (ms > 0) { if (s->stop) luaL_error(L, "stopped"); int d = ms > 20 ? 20 : (int)ms; vTaskDelay(pdMS_TO_TICKS(max(1, d))); ms -= d; }
  return 0;
}
static int l_millis(lua_State *L) { lua_pushinteger(L, millis()); return 1; }
static int l_running(lua_State *L) { lua_pushboolean(L, !self(L)->stop); return 1; }
static int l_time(lua_State *L) {
  time_t now = time(nullptr); char b[32]; strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", localtime(&now));
  lua_pushinteger(L, (lua_Integer)now); lua_pushstring(L, b); return 2;
}
static int l_motion(lua_State *L) {
  float a[3], g[3], t; if (!board::imuRead(a, g, &t)) luaL_error(L, "motion sensor not answering");
  lua_createtable(L, 0, 7);
  const char *k[] = {"ax", "ay", "az", "gx", "gy", "gz"}; float v[] = {a[0], a[1], a[2], g[0], g[1], g[2]};
  for (int i = 0; i < 6; i++) { lua_pushnumber(L, v[i]); lua_setfield(L, -2, k[i]); }
  lua_pushnumber(L, t); lua_setfield(L, -2, "temp"); return 1;
}
static int l_battery(lua_State *L) {
  JsonDocument d; deserializeJson(d, board::batteryJson()); lua_newtable(L);
  for (JsonPair p : d.as<JsonObject>()) {
    if (p.value().is<bool>()) lua_pushboolean(L, p.value().as<bool>());
    else if (p.value().is<float>()) lua_pushnumber(L, p.value().as<float>());
    else lua_pushstring(L, p.value().as<const char *>());
    lua_setfield(L, -2, p.key().c_str());
  }
  return 1;
}
static int l_touch(lua_State *L) { int16_t x = 0, y = 0; bool t = board::touched(&x, &y); lua_pushboolean(L, t); lua_pushinteger(L, x); lua_pushinteger(L, y); return 3; }
static int l_say(lua_State *L) { const char *t = luaL_checkstring(L, 1); char *p = strdup(t); if (xQueueSend(s_sayQ, &p, 0) != pdTRUE) free(p); return 0; }
static int l_card(lua_State *L) { face::setCard(luaL_checkstring(L, 1), luaL_optinteger(L, 2, 4000)); return 0; }
static int l_tone(lua_State *L) { audio::beep(constrain((int)luaL_checkinteger(L, 1), 20, 8000), constrain((int)luaL_checkinteger(L, 2), 10, 5000)); return 0; }
static int l_brightness(lua_State *L) { face::setBrightness(luaL_checkinteger(L, 1)); return 0; }
static int l_volume(lua_State *L) { audio::setVolume(luaL_checkinteger(L, 1)); return 0; }
static int l_store_get(lua_State *L) { String v = s_kv.getString(luaL_checkstring(L, 1), ""); if (!s_kv.isKey(luaL_checkstring(L, 1))) lua_pushnil(L); else lua_pushstring(L, v.c_str()); return 1; }
static int l_store_set(lua_State *L) { const char *k = luaL_checkstring(L, 1); if (strlen(k) > 15) luaL_error(L, "key longer than 15 characters"); if (lua_isnil(L, 2)) s_kv.remove(k); else s_kv.putString(k, luaL_tolstring(L, 2, nullptr)); return 0; }
static int l_http_get(lua_State *L) {
  String url = luaL_checkstring(L, 1); net::Buf b;
  if (!net::online()) luaL_error(L, "no Wi-Fi");
  int st = net::get(url.c_str(), nullptr, [&](const uint8_t *d, size_t k) { return b.n < 16384 && b.add(d, min(k, 16384 - b.n)); }, 15000);
  lua_pushinteger(L, st); lua_pushlstring(L, b.p ? (const char *)b.p : "", b.n); return 2;
}

static const luaL_Reg s_api[] = {
  {"pin_mode", l_pin_mode}, {"write", l_write}, {"read", l_read}, {"pwm", l_pwm}, {"adc", l_adc},
  {"exio_write", l_exio_write}, {"exio_read", l_exio_read}, {"sleep", l_sleep}, {"millis", l_millis}, {"running", l_running},
  {"time", l_time}, {"motion", l_motion}, {"battery", l_battery}, {"touch", l_touch}, {"say", l_say}, {"card", l_card},
  {"tone", l_tone}, {"brightness", l_brightness}, {"volume", l_volume}, {"store_get", l_store_get}, {"store_set", l_store_set},
  {"http_get", l_http_get}, {nullptr, nullptr}};

const char *skills::apiDoc() {
  return "Lua 5.4 with base, string, table, math, utf8 and coroutine (no io, os, require or file loading). print(...) writes to the skill's log. "
         "The bubble table: pin_mode(pin, 'input'|'input_pullup'|'input_pulldown'|'output'); write(pin, 0|1); read(pin) -> 0|1; "
         "pwm(pin, duty_percent, freq_hz=5000) (duty 0 = off); adc(pin) -> millivolts; exio_write(0-2, 0|1); exio_read(0-7) -> 0|1; "
         "sleep(ms); millis(); running() -> false once the skill is asked to stop; time() -> epoch, 'YYYY-MM-DD HH:MM:SS' local; "
         "motion() -> {ax,ay,az (g), gx,gy,gz (deg/s), temp}; battery() -> {percent, battery_mV, charging, usb_power, ...}; "
         "touch() -> touched, x, y (screen 0-465); say(text) (queued; spoken in your voice with audio tags, when you're free); "
         "card(text, ms=4000) (your speech card); tone(hz, ms); brightness(0-100); volume(0-100); store_get(key) / store_set(key, value) "
         "(persistent strings, keys up to 15 chars, nil deletes); http_get(url) -> status, body (first 16 KB). "
         "Pin functions raise an error with the reason if a pin isn't allowed. A long-running skill must loop like "
         "`while bubble.running() do ... bubble.sleep(50) end` and always sleep at least 10 ms per loop. Each script gets 1 MB of memory; "
         "up to 4 skills run at once.";
}

static void openLibs(lua_State *L) {
  const luaL_Reg libs[] = {{LUA_GNAME, luaopen_base}, {LUA_COLIBNAME, luaopen_coroutine}, {LUA_TABLIBNAME, luaopen_table},
                           {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}};
  for (auto &l : libs) { luaL_requiref(L, l.name, l.func, 1); lua_pop(L, 1); }
  lua_pushnil(L); lua_setglobal(L, "dofile"); lua_pushnil(L); lua_setglobal(L, "loadfile");
  lua_register(L, "print", l_print);
  luaL_newlib(L, s_api); lua_setglobal(L, "bubble");
}

static void taskFn(void *p) {
  Skill *s = (Skill *)p;
  lua_State *L = lua_newstate(alloc, s);
  if (!L) { s->status = "error: out of memory"; s->running = false; xSemaphoreGive(s->done); vTaskDelete(nullptr); }
  *(Skill **)lua_getextraspace(L) = s;
  openLibs(L);
  lua_sethook(L, hook, LUA_MASKCOUNT, 1000);
  int top = lua_gettop(L);
  int r = luaL_loadbufferx(L, s->code.c_str(), s->code.length(), ("=" + s->name).c_str(), "t");
  if (r == LUA_OK) r = lua_pcall(L, 0, LUA_MULTRET, 0);
  String res;
  if (r != LUA_OK) { const char *m = lua_tostring(L, -1); res = m ? m : "error"; s->status = s->stop && res.endsWith("stopped") ? "stopped" : "error: " + res; res = ""; }
  else {
    for (int i = top + 1; i <= lua_gettop(L); i++) { if (res.length()) res += ", "; res += luaL_tolstring(L, i, nullptr); lua_pop(L, 1); }
    s->status = "finished";
  }
  s->result = res;
  lua_close(L);
  s->running = false; s->task = nullptr;
  xSemaphoreGive(s->done);
  vTaskDelete(nullptr);
}

static bool validName(const String &n) {
  if (n.length() < 1 || n.length() > 24) return false;
  for (char c : n) if (!(isalnum(c) || c == '_')) return false;
  return true;
}
static Skill *find(const String &n) { for (auto &s : s_slots) if (s.used && s.name == n) return &s; return nullptr; }

static String start(const String &name, const String &code, int slot = -1) {
  Skill *s = find(name);
  if (s && s->running) return name + " is already running.";
  if (!s) {
    for (int i = 0; i < MAX_RUNNING && slot < 0; i++) if (!s_slots[i].used || !s_slots[i].running) slot = i;
    if (slot < 0) return "Already running " + String(MAX_RUNNING) + " skills: stop one first.";
    s = &s_slots[slot];
  }
  if (!s->done) s->done = xSemaphoreCreateBinary();
  xSemaphoreTake(s->done, 0);
  s->used = true; s->name = name; s->code = code; s->stop = false; s->running = true; s->status = "running"; s->out = ""; s->result = ""; s->mem = 0;
  if (xTaskCreatePinnedToCore(taskFn, ("lua_" + name).c_str(), 20480, s, 1, &s->task, 1) != pdPASS) { s->running = false; s->status = "error: no memory for a task"; return "Couldn't start " + name + " (out of memory)."; }
  return "";
}

static String path(const String &n, const char *ext) { return String(DIR) + "/" + n + ext; }

void skills::begin() {
  s_mx = xSemaphoreCreateMutex();
  s_sayQ = xQueueCreate(8, sizeof(char *));
  s_kv.begin("skillkv", false);
  s_fsOk = FFat.begin(true);
  if (!s_fsOk) { Serial.println("skills: flash file system failed"); return; }
  if (!FFat.exists(DIR)) FFat.mkdir(DIR);
  File d = FFat.open(DIR);
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    String n = f.name(); if (!n.endsWith(".meta")) continue;
    n = n.substring(n.lastIndexOf('/') + 1); n = n.substring(0, n.length() - 5);
    String meta = f.readString();
    if (meta.startsWith("1")) { String r = run(n); Serial.println("skills: autostart " + n + (r.startsWith("Started") ? "" : ": " + r)); }
  }
}

String skills::save(const String &name, const String &code, const String &desc, bool autostart) {
  if (!s_fsOk) return "No flash file system.";
  if (!validName(name)) return "Name must be 1-24 letters, digits or _.";
  // compile first so a broken skill is never saved
  Skill tmp; lua_State *L = lua_newstate(alloc, &tmp);
  int r = luaL_loadbufferx(L, code.c_str(), code.length(), ("=" + name).c_str(), "t");
  String err = r != LUA_OK ? String(lua_tostring(L, -1)) : "";
  lua_close(L);
  if (err.length()) return "Syntax error, not saved: " + err;
  File f = FFat.open(path(name, ".lua"), FILE_WRITE); if (!f) return "Couldn't write the skill."; f.print(code); f.close();
  File m = FFat.open(path(name, ".meta"), FILE_WRITE); m.print(String(autostart ? "1" : "0") + "\n" + desc); m.close();
  Skill *s = find(name);
  if (s && s->running) { stop(name); return "Saved and restarted: " + run(name); }
  return "Saved " + name + (autostart ? " (starts at boot)." : ".");
}

String skills::run(const String &name) {
  if (!FFat.exists(path(name, ".lua"))) return "No skill called " + name + ".";
  File f = FFat.open(path(name, ".lua")); String code = f.readString(); f.close();
  String e = start(name, code);
  return e.length() ? e : "Started " + name + ".";
}

String skills::stop(const String &name) {
  Skill *s = find(name); if (!s || !s->running) return name + " isn't running.";
  s->stop = true;
  if (xSemaphoreTake(s->done, pdMS_TO_TICKS(3000)) != pdTRUE) return "Asked " + name + " to stop; it hasn't yet.";
  xSemaphoreGive(s->done);
  return "Stopped " + name + ".";
}

String skills::list() {
  if (!s_fsOk) return "No flash file system.";
  String o; File d = FFat.open(DIR);
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    String n = f.name(); if (!n.endsWith(".meta")) continue;
    n = n.substring(n.lastIndexOf('/') + 1); n = n.substring(0, n.length() - 5);
    String meta = f.readString(); Skill *s = find(n);
    o += n + (meta.startsWith("1") ? " [autostart]" : "") + " (" + (s ? s->status : String("not running")) + "): " + meta.substring(meta.indexOf('\n') + 1) + "\n";
  }
  return o.length() ? o : "No skills yet.";
}

String skills::read(const String &name) { if (!FFat.exists(path(name, ".lua"))) return "No skill called " + name + "."; File f = FFat.open(path(name, ".lua")); return f.readString(); }

String skills::remove(const String &name) {
  if (!FFat.exists(path(name, ".lua"))) return "No skill called " + name + ".";
  Skill *s = find(name); if (s && s->running) stop(name);
  FFat.remove(path(name, ".lua")); FFat.remove(path(name, ".meta"));
  if (s && !s->running) s->used = false;
  return "Deleted " + name + ".";
}

String skills::log(const String &name) {
  Skill *s = find(name); if (!s) return name + " hasn't run since boot.";
  xSemaphoreTake(s_mx, portMAX_DELAY); String o = s->out; xSemaphoreGive(s_mx);
  return "status: " + s->status + (s->result.length() ? "\nreturned: " + s->result : "") + "\nmemory: " + String((unsigned)s->mem) + " bytes\noutput:\n" + (o.length() ? o.substring(max(0, (int)o.length() - 1500)) : "(none)");
}

String skills::eval(const String &code, uint32_t timeoutMs) {
  Skill *s = &s_slots[MAX_RUNNING];
  if (s->running) return "A one-off script is still running.";
  String e = start("lua_run", code, MAX_RUNNING); if (e.length()) return e;
  if (xSemaphoreTake(s->done, pdMS_TO_TICKS(timeoutMs)) != pdTRUE) {
    s->stop = true;
    if (xSemaphoreTake(s->done, pdMS_TO_TICKS(2000)) != pdTRUE) return "Timed out and didn't stop.";
  }
  xSemaphoreGive(s->done);
  xSemaphoreTake(s_mx, portMAX_DELAY); String o = s->out; xSemaphoreGive(s_mx);
  return s->status + (s->result.length() ? "\nreturned: " + s->result : "") + (o.length() ? "\noutput:\n" + o.substring(max(0, (int)o.length() - 2000)) : "");
}
