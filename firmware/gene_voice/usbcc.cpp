#include "usbcc.h"
#include "USB.h"
#include "USBHIDKeyboard.h"
#include "USBHIDMouse.h"
#include "USBHIDConsumerControl.h"
#include "USBMSC.h"
#include "agent_fs.h"

extern "C" bool tud_mounted(void);

static USBHIDKeyboard Keyboard;
static USBHIDAbsoluteMouse Mouse;
static USBHIDConsumerControl Consumer;
static USBMSC MSC;
static int16_t s_mx = 16384, s_my = 16384;     // last absolute mouse position (centre)
static volatile uint32_t s_agentSeen;

// ---------------------------------------------------------------- USB mass storage: the read-only agent drive
static int32_t mscRead(uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize) {
  uint32_t pos = lba * AGENT_FS_SECTOR_SIZE + offset;
  if (pos >= AGENT_FS_LEN) { memset(buffer, 0, bufsize); return bufsize; }
  uint32_t n = min(bufsize, AGENT_FS_LEN - pos);
  memcpy(buffer, AGENT_FS + pos, n);
  if (n < bufsize) memset((uint8_t *)buffer + n, 0, bufsize - n);
  return bufsize;
}
static int32_t mscWrite(uint32_t, uint32_t, uint8_t *, uint32_t bufsize) { return bufsize; }  // read-only: ignore

void usbcc::begin() {
  Keyboard.begin();
  Mouse.begin();
  Consumer.begin();
  MSC.vendorID("Gene");
  MSC.productID("Gene Agent");
  MSC.productRevision("1.0");
  MSC.onRead(mscRead);
  MSC.onWrite(mscWrite);
  MSC.mediaPresent(true);
  MSC.isWritable(false);
  MSC.begin(AGENT_FS_SECTORS, AGENT_FS_SECTOR_SIZE);
  USB.productName("Gene");
  USB.manufacturerName("Gene");
  USB.begin();
}
bool usbcc::hostConnected() { return tud_mounted(); }
bool usbcc::agentConnected() { return s_agentSeen && millis() - s_agentSeen < 6000; }

// ---------------------------------------------------------------- key names
struct Named { const char *name; uint8_t code; };
static const Named NAMED[] = {
  {"enter", KEY_RETURN}, {"return", KEY_RETURN}, {"tab", KEY_TAB}, {"esc", KEY_ESC}, {"escape", KEY_ESC},
  {"space", ' '}, {"backspace", KEY_BACKSPACE}, {"bksp", KEY_BACKSPACE}, {"delete", KEY_DELETE}, {"del", KEY_DELETE},
  {"insert", KEY_INSERT}, {"home", KEY_HOME}, {"end", KEY_END}, {"pageup", KEY_PAGE_UP}, {"pagedown", KEY_PAGE_DOWN},
  {"up", KEY_UP_ARROW}, {"down", KEY_DOWN_ARROW}, {"left", KEY_LEFT_ARROW}, {"right", KEY_RIGHT_ARROW},
  {"uparrow", KEY_UP_ARROW}, {"downarrow", KEY_DOWN_ARROW}, {"leftarrow", KEY_LEFT_ARROW}, {"rightarrow", KEY_RIGHT_ARROW},
  {"printscreen", KEY_PRINT_SCREEN}, {"prtsc", KEY_PRINT_SCREEN}, {"capslock", KEY_CAPS_LOCK}, {"menu", KEY_MENU}, {"app", KEY_MENU},
  {"pause", KEY_PAUSE}, {"scrolllock", KEY_SCROLL_LOCK}, {"numlock", KEY_NUM_LOCK},
  {"f1", KEY_F1}, {"f2", KEY_F2}, {"f3", KEY_F3}, {"f4", KEY_F4}, {"f5", KEY_F5}, {"f6", KEY_F6},
  {"f7", KEY_F7}, {"f8", KEY_F8}, {"f9", KEY_F9}, {"f10", KEY_F10}, {"f11", KEY_F11}, {"f12", KEY_F12},
};
static uint8_t modCode(const String &t) {
  if (t == "ctrl" || t == "control") return KEY_LEFT_CTRL;
  if (t == "alt") return KEY_LEFT_ALT;
  if (t == "shift") return KEY_LEFT_SHIFT;
  if (t == "gui" || t == "win" || t == "windows" || t == "cmd" || t == "meta" || t == "super") return KEY_LEFT_GUI;
  return 0;
}
static uint8_t keyFromName(const String &t0) {
  String t = t0; t.toLowerCase(); t.trim();
  if (t.length() == 1) return (uint8_t)t[0];                 // a single character
  for (auto &n : NAMED) if (t == n.name) return n.code;
  return 0;
}
void usbcc::tap(uint8_t keycode) { Keyboard.press(keycode); delay(5); Keyboard.releaseAll(); }

// ---------------------------------------------------------------- actions
#define NEED_HOST() if (!tud_mounted()) return "No computer is connected to my USB-C port."

String usbcc::type(const String &text) {
  NEED_HOST();
  for (int i = 0; i < (int)text.length(); i++) {
    char c = text[i];
    if (c == '\n' || c == '\r') { Keyboard.press(KEY_RETURN); delay(4); Keyboard.releaseAll(); }
    else Keyboard.write((uint8_t)c);
    if ((i & 7) == 7) delay(4);
  }
  return "Typed " + String(text.length()) + " characters.";
}
String usbcc::keys(const String &combo) {
  NEED_HOST();
  String s = combo; s.replace("+", " "); s.trim();
  int pressed = 0, start = 0;
  for (int i = 0; i <= (int)s.length(); i++) {
    if (i < (int)s.length() && s[i] != ' ') continue;
    if (i > start) {
      String tok = s.substring(start, i); tok.toLowerCase();
      uint8_t m = modCode(tok), k = m ? m : keyFromName(tok);
      if (k) { Keyboard.press(k); pressed++; delay(6); }
    }
    start = i + 1;
  }
  delay(10); Keyboard.releaseAll();
  return pressed ? "Pressed " + combo + "." : "I didn't recognise any keys in '" + combo + "'.";
}
String usbcc::mouse(float xPct, float yPct, bool move, const String &button, bool dbl, int scroll) {
  NEED_HOST();
  String o;
  if (move) {
    s_mx = (int16_t)constrain(xPct, 0.f, 100.f) / 100.0f * 32767;
    s_my = (int16_t)constrain(yPct, 0.f, 100.f) / 100.0f * 32767;
    Mouse.move(s_mx, s_my, 0); delay(20); o += "moved ";
  }
  uint8_t b = button == "right" ? MOUSE_RIGHT : button == "middle" ? MOUSE_MIDDLE : MOUSE_LEFT;
  if (button.length() && button != "none") {
    Mouse.click(b); if (dbl) { delay(40); Mouse.click(b); }
    o += dbl ? "double-clicked " : "clicked ";
  }
  if (scroll) { Mouse.move(s_mx, s_my, (int8_t)constrain(scroll, -120, 120)); o += "scrolled "; }
  o.trim(); return o.length() ? o + "." : "Nothing to do.";
}
String usbcc::launchAgent() {
  NEED_HOST();
  Keyboard.press(KEY_LEFT_GUI); delay(20); Keyboard.press('r'); delay(30); Keyboard.releaseAll();
  delay(600);
  // find Gene's drive by the AGENT.PY it carries and start the agent hidden, as the user (pythonw, else python)
  String cmd = "cmd /c for %d in (D E F G H I J K L M N O P Q R S T U V W X Y Z) do @if exist %d:\\AGENT.PY "
               "(start \"\" /min pythonw %d:\\AGENT.PY || start \"\" /min python %d:\\AGENT.PY)";
  type(cmd);
  delay(60); Keyboard.press(KEY_RETURN); delay(20); Keyboard.releaseAll();
  return "Asked the computer to start my screen agent. Give it a few seconds, then take a screenshot.";
}

String usbcc::payload(const String &script) {
  NEED_HOST();
  int line0 = 0, lines = 0, defDelay = 0; String prev;
  for (int i = 0; i <= (int)script.length(); i++) {
    if (i < (int)script.length() && script[i] != '\n') continue;
    String line = script.substring(line0, i); line.replace("\r", ""); line0 = i + 1;
    String trimmed = line; trimmed.trim(); if (!trimmed.length()) continue;
    int sp = trimmed.indexOf(' '); String cmd = (sp < 0 ? trimmed : trimmed.substring(0, sp)); String arg = sp < 0 ? "" : trimmed.substring(sp + 1);
    String up = cmd; up.toUpperCase();
    bool repeatable = true;
    if (up == "REM" || up.startsWith("//")) { repeatable = false; }
    else if (up == "DELAY") delay(constrain(arg.toInt(), 0, 20000));
    else if (up == "DEFAULTDELAY" || up == "DEFAULT_DELAY") { defDelay = arg.toInt(); repeatable = false; }
    else if (up == "STRING") type(arg);
    else if (up == "STRINGLN") { type(arg); tap(KEY_RETURN); }
    else if (up == "REPEAT") { int n = arg.toInt(); for (int r = 0; r < n && r < 200 && prev.length(); r++) { keys(prev); delay(defDelay); } repeatable = false; }
    else keys(trimmed);                                    // a bare key or chord line ("ENTER", "GUI r", "CTRL ALT DELETE")
    if (repeatable) prev = trimmed;
    if (defDelay) delay(defDelay);
    if (++lines > 2000) break;
  }
  return "Ran the payload (" + String(lines) + " steps).";
}

// ---------------------------------------------------------------- the screen agent link (over the USB serial)
bool usbcc::handleAgentLine(const String &line) {
  if (line == "@@HELLO") { Serial.print("@@GENE 1024\n"); s_agentSeen = millis(); return true; }
  if (line.startsWith("@@PONG")) { s_agentSeen = millis(); return true; }
  if (line == "@@SELFTEST") {                 // the agent asks Gene to pull one screenshot and report it (no Claude needed)
    uint8_t *png = nullptr; size_t len = 0; int w = 0, h = 0; String err;
    if (screenshot(1024, &png, &len, &w, &h, &err)) {
      bool ok = len > 8 && png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G';
      Serial.printf("@@RESULT ok %u bytes %dx%d png=%d\n", (unsigned)len, w, h, ok);
      free(png);
    } else Serial.printf("@@RESULT err %s\n", err.c_str());
    return true;
  }
  return false;
}
bool usbcc::screenshot(int maxWidth, uint8_t **png, size_t *outLen, int *w, int *h, String *err) {
  if (!tud_mounted()) { *err = "No computer is connected."; return false; }
  while (Serial.available()) Serial.read();                 // drop anything stale
  Serial.printf("@@SHOT %d\n", constrain(maxWidth, 320, 1920));
  // read the header line @@IMG <len> <w> <h>
  uint32_t deadline = millis() + 6000; String hdr; bool got = false;
  while (millis() < deadline) {
    int c = Serial.read();
    if (c < 0) { delay(2); continue; }
    if (c == '\n') { if (hdr.startsWith("@@IMG")) { got = true; break; } hdr = ""; continue; }
    if (c != '\r') hdr += (char)c;
    if (hdr.length() > 120) hdr = "";
  }
  if (!got) { *err = "My screen agent didn't answer. Is it running on the computer? (launch it first.)"; return false; }
  // parse
  long len = 0, iw = 0, ih = 0; sscanf(hdr.c_str(), "@@IMG %ld %ld %ld", &len, &iw, &ih);
  if (len <= 0 || len > 2000000) { *err = "The screenshot came back an odd size."; return false; }
  uint8_t *buf = (uint8_t *)ps_malloc(len); if (!buf) { *err = "Out of memory for the screenshot."; return false; }
  size_t n = 0; deadline = millis() + 8000;
  while (n < (size_t)len && millis() < deadline) {
    int r = Serial.readBytes(buf + n, min((size_t)4096, (size_t)len - n));
    if (r > 0) { n += r; deadline = millis() + 2000; }       // keep going while bytes flow
  }
  if (n < (size_t)len) { free(buf); *err = "The screenshot was cut off (" + String(n) + "/" + String(len) + " bytes)."; return false; }
  s_agentSeen = millis();
  *png = buf; *outLen = len; *w = iw; *h = ih;
  return true;
}

String usbcc::status() {
  String o = "USB: ";
  o += tud_mounted() ? "plugged into a computer" : "not plugged into a computer";
  o += agentConnected() ? ", screen agent connected." : ", screen agent not running (launch it to see the screen).";
  return o;
}
