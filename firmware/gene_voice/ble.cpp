#include "ble.h"
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEClient.h>
#include <BLEServer.h>
#include <BLEHIDDevice.h>
#include <BLESecurity.h>
#include <Preferences.h>
#include <map>
#include <deque>
#include <algorithm>

static SemaphoreHandle_t s_mx;
struct Lock { Lock() { xSemaphoreTakeRecursive(s_mx, portMAX_DELAY); } ~Lock() { xSemaphoreGiveRecursive(s_mx); } };
// the queues filled from the BLE host task get their own short lock: the host task must never wait on s_mx, which
// the caller of a read/write holds while it waits for that same host task
static portMUX_TYPE s_qmux = portMUX_INITIALIZER_UNLOCKED;
struct QLock { QLock() { portENTER_CRITICAL(&s_qmux); } ~QLock() { portEXIT_CRITICAL(&s_qmux); } };
static Preferences s_prefs;                       // "geneble": remembered devices ("n:<name>" -> "addr,type"), phone flag

static std::map<String, BLEAdvertisedDevice> s_seen;   // by lower-case address, from the last scans
static std::map<String, BLEClient *> s_clients;        // by address
static std::deque<ble::Note> s_notes; static uint32_t s_seq;
static std::deque<String> s_phoneIn;

// ---------------------------------------------------------------- helpers
static String lower(String s) { s.toLowerCase(); s.trim(); return s; }
static bool looksLikeAddr(const String &s) { return s.length() == 17 && s[2] == ':' && s[5] == ':'; }
static String hexOf(const uint8_t *d, size_t n) { String h; char b[4]; for (size_t i = 0; i < n; i++) { snprintf(b, sizeof b, "%02x", d[i]); h += b; if (i + 1 < n) h += ' '; } return h; }
static String show(const String &v) {                 // hex, plus the text if it is printable
  String h = hexOf((const uint8_t *)v.c_str(), v.length()); bool txt = v.length() > 0;
  for (size_t i = 0; i < v.length(); i++) { uint8_t c = v[i]; if (c < 32 && c != '\n' && c != '\r' && c != '\t') { txt = false; break; } }
  return txt ? "\"" + v + "\" (hex " + h + ")" : (v.length() ? "hex " + h : "(empty)");
}
static bool parseHex(const String &s, std::vector<uint8_t> &out) {
  String h; for (char c : s) if (isxdigit((unsigned char)c)) h += c; else if (c != ' ' && c != ':' && c != '-' && c != ',') return false;
  if (h.length() % 2) return false;
  for (size_t i = 0; i < h.length(); i += 2) out.push_back((uint8_t)strtol(h.substring(i, i + 2).c_str(), nullptr, 16));
  return true;
}
static String props(BLERemoteCharacteristic *c) {
  String p; if (c->canRead()) p += "read "; if (c->canWrite()) p += "write "; if (c->canWriteNoResponse()) p += "write-no-response ";
  if (c->canNotify()) p += "notify "; if (c->canIndicate()) p += "indicate "; p.trim(); return p;
}

static void ensure() {
  if (BLEDevice::getInitialized()) return;
  BLEDevice::init("Gene");
  BLEDevice::setMTU(185);
  BLESecurity *sec = new BLESecurity();
  sec->setAuthenticationMode(true, false, true);      // bonding, no passkey (Just Works), secure connections
  sec->setCapability(ESP_IO_CAP_NONE);
  sec->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
  sec->setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
}

// a remembered name or an address -> (address, address type); false if unknown
static bool resolve(const String &who0, String *addr, uint8_t *type) {
  String who = lower(who0);
  if (looksLikeAddr(who)) {
    *addr = who; *type = 0xFF;
    auto it = s_seen.find(who); if (it != s_seen.end()) *type = it->second.getAddressType();
    else { String v = s_prefs.getString(("a:" + who).c_str(), ""); if (v.length()) *type = (uint8_t)v.toInt(); }
    return true;
  }
  String v = s_prefs.getString(("n:" + who).substring(0, 15).c_str(), "");
  if (v.length()) { int c = v.indexOf(','); *addr = v.substring(0, c); *type = c > 0 ? (uint8_t)v.substring(c + 1).toInt() : 0xFF; return true; }
  for (auto &kv : s_seen) {                                  // a name seen in the last scan
    String n = kv.second.getName(); n.toLowerCase();
    if (n.length() && n.indexOf(who) >= 0) { *addr = kv.first; *type = kv.second.getAddressType(); return true; }
  }
  return false;
}
static BLEClient *client(const String &who, String *err) {
  String a; uint8_t t;
  if (!resolve(who, &a, &t)) { *err = "I don't know a device called '" + who + "'. Scan first, or use its address."; return nullptr; }
  auto it = s_clients.find(a);
  if (it == s_clients.end() || !it->second->isConnected()) { *err = "Not connected to " + a + ". Connect first."; return nullptr; }
  return it->second;
}
static BLERemoteCharacteristic *chrOf(BLEClient *c, const String &svc, const String &chr, String *err) {
  if (svc.length()) {
    BLERemoteService *s = c->getService(BLEUUID(svc.c_str()));
    if (!s) { *err = "No service " + svc + " on that device."; return nullptr; }
    BLERemoteCharacteristic *ch = s->getCharacteristic(BLEUUID(chr.c_str()));
    if (!ch) *err = "No characteristic " + chr + " in service " + svc + ".";
    return ch;
  }
  for (auto &kv : *c->getServices()) {                      // no service given: search them all
    BLERemoteCharacteristic *ch = kv.second->getCharacteristic(BLEUUID(chr.c_str()));
    if (ch) return ch;
  }
  *err = "No characteristic " + chr + " on that device."; return nullptr;
}

// ---------------------------------------------------------------- phone link (peripheral)
static BLEServer *s_server; static BLEHIDDevice *s_hid; static BLECharacteristic *s_keys, *s_tx;
static volatile bool s_phoneOn, s_phoneConn;
static const char *NUS = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E", *NUS_RX = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E", *NUS_TX = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";
// consumer-control report (ID 1): 16 one-bit media keys
static const uint8_t REPORT_MAP[] = {
  0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x01, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10,
  0x09, 0xB5, 0x09, 0xB6, 0x09, 0xB7, 0x09, 0xCD, 0x09, 0xE2, 0x09, 0xE9, 0x09, 0xEA, 0x0A, 0x23, 0x02,
  0x0A, 0x94, 0x01, 0x0A, 0x92, 0x01, 0x0A, 0x2A, 0x02, 0x0A, 0x21, 0x02, 0x0A, 0x26, 0x02, 0x0A, 0x24, 0x02,
  0x0A, 0x83, 0x01, 0x0A, 0x8A, 0x01, 0x81, 0x02, 0xC0};
struct ServerCb : BLEServerCallbacks {
  void onConnect(BLEServer *) override { s_phoneConn = true; Serial.println("[ble] phone connected"); }
  void onDisconnect(BLEServer *) override { s_phoneConn = false; Serial.println("[ble] phone disconnected"); if (s_phoneOn) BLEDevice::startAdvertising(); }
};
struct RxCb : BLECharacteristicCallbacks {
  String line;
  void onWrite(BLECharacteristic *c) override {
    String v = c->getValue();
    for (char ch : v) {
      if (ch == '\n' || ch == '\r') { line.trim(); if (line.length()) push(line); line = ""; }
      else if (line.length() < 500) line += ch;
    }
    if (line.length() && v.indexOf('\n') < 0 && v.length() < 20) { line.trim(); push(line); line = ""; }   // apps that send without a newline
  }
  static void push(const String &t) {
    QLock q; s_phoneIn.push_back(t); if (s_phoneIn.size() > 8) s_phoneIn.pop_front();
  }
};
static void startPhone() {
  ensure();
  if (!s_server) {
    s_server = BLEDevice::createServer(); s_server->setCallbacks(new ServerCb());
    s_hid = new BLEHIDDevice(s_server);
    s_keys = s_hid->inputReport(1);
    s_hid->manufacturer("Gene");
    s_hid->pnp(0x02, 0x303A, 0x4001, 0x0100);
    s_hid->hidInfo(0x00, 0x01);
    s_hid->reportMap((uint8_t *)REPORT_MAP, sizeof REPORT_MAP);
    s_hid->startServices();
    s_hid->setBatteryLevel(100);
    BLEService *nus = s_server->createService(NUS);
    s_tx = nus->createCharacteristic(NUS_TX, BLECharacteristic::PROPERTY_NOTIFY);
    BLECharacteristic *rx = nus->createCharacteristic(NUS_RX, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    rx->setCallbacks(new RxCb());
    nus->start();
    BLEAdvertising *adv = BLEDevice::getAdvertising();
    adv->setAppearance(HID_KEYBOARD);
    adv->addServiceUUID(s_hid->hidService()->getUUID());
    adv->setScanResponse(true);
  }
  s_phoneOn = true;
  BLEDevice::startAdvertising();
}

// ---------------------------------------------------------------- API
void ble::begin() {
  s_mx = xSemaphoreCreateRecursiveMutex();
  s_prefs.begin("geneble", false);
  if (s_prefs.getBool("phone", false)) { Lock l; startPhone(); }
}
bool ble::isOn() { return BLEDevice::getInitialized(); }
String ble::power(bool on) {
  Lock l;
  if (on) { ensure(); return "Bluetooth is on."; }
  if (!isOn()) return "Bluetooth is already off.";
  for (auto &kv : s_clients) if (kv.second->isConnected()) kv.second->disconnect();
  s_clients.clear(); s_seen.clear(); s_server = nullptr; s_hid = nullptr; s_keys = s_tx = nullptr; s_phoneOn = s_phoneConn = false;
  s_prefs.putBool("phone", false);
  BLEDevice::deinit(true);
  return "Bluetooth is off and its memory is freed. Note: after a full power-off it can only come back on after a restart.";
}

std::vector<std::pair<String, String>> ble::scanList(int seconds) {
  Lock l; ensure();
  BLEScan *sc = BLEDevice::getScan();
  sc->setActiveScan(true); sc->setInterval(100); sc->setWindow(99);
  BLEScanResults *r = sc->start(constrain(seconds, 1, 20), false);
  std::vector<std::pair<String, String>> out;
  for (int i = 0; r && i < r->getCount(); i++) {
    BLEAdvertisedDevice d = r->getDevice(i);
    String a = lower(d.getAddress().toString());
    s_seen.erase(a); s_seen.emplace(a, d);
    String desc = (d.haveName() ? d.getName() : String("(no name)")) + ", " + String(d.getRSSI()) + " dBm";
    if (!d.isConnectable()) desc += ", not connectable";
    if (d.haveServiceUUID()) { desc += ", services:"; for (int k = 0; k < d.getServiceUUIDCount() && k < 4; k++) desc += " " + String(d.getServiceUUID(k).toString().c_str()); }
    if (d.haveManufacturerData()) { String m = d.getManufacturerData(); if (m.length() >= 2) { char b[16]; snprintf(b, sizeof b, ", maker 0x%02X%02X", (uint8_t)m[1], (uint8_t)m[0]); desc += b; } }
    out.push_back({a, desc});
  }
  sc->clearResults();
  std::sort(out.begin(), out.end(), [](const std::pair<String, String> &x, const std::pair<String, String> &y) {   // named devices first
    bool xn = x.second.startsWith("(no name)"), yn = y.second.startsWith("(no name)");
    return xn != yn ? !xn : x.second < y.second; });
  return out;
}
String ble::scan(int seconds) {
  auto list = scanList(seconds);
  if (list.empty()) return "Nothing found. Make sure the device is on and in pairing mode, then scan again.";
  String o = String(list.size()) + " devices:\n"; int k = 0;
  for (auto &d : list) { if (++k > 40) { o += "(more not shown)\n"; break; } o += d.first + "  " + d.second + "\n"; }
  return o;
}

String ble::connect(const String &who, bool pair) {
  Lock l; ensure();
  String a; uint8_t t;
  if (!resolve(who, &a, &t)) return "I don't know a device called '" + who + "'. Scan first, or give its address.";
  BLEClient *c; auto it = s_clients.find(a);
  if (it != s_clients.end()) c = it->second; else { if (s_clients.size() >= 3) return "I'm already connected to 3 devices (the most I can hold). Disconnect one first."; c = BLEDevice::createClient(); s_clients[a] = c; }
  if (!c->isConnected()) {
    bool ok;
    auto sit = s_seen.find(a);
    if (sit != s_seen.end()) ok = c->connectTimeout(&sit->second, 8000);
    else ok = c->connect(BLEAddress(a.c_str()), t, 8000);
    if (!ok) { s_clients.erase(a); return "Couldn't connect to " + a + ". Is it on, close by, and not connected to something else?"; }
  }
  String r = "Connected to " + a + ".";
  if (pair) r += c->secureConnection() ? " Paired (bonded) too." : " Pairing failed (the device may want a passkey I can't type, or it doesn't support pairing).";
  if (t != 0xFF) s_prefs.putString(("a:" + a).c_str(), String(t));
  return r;
}
String ble::disconnect(const String &who) {
  Lock l; String err; BLEClient *c = client(who, &err); if (!c) return err;
  c->disconnect(); return "Disconnected.";
}
String ble::services(const String &who) {
  Lock l; String err; BLEClient *c = client(who, &err); if (!c) return err;
  String o;
  for (auto &kv : *c->getServices()) {
    o += "service " + String(kv.second->getUUID().toString().c_str()) + "\n";
    for (auto &ck : *kv.second->getCharacteristics()) o += "  char " + String(ck.second->getUUID().toString().c_str()) + " [" + props(ck.second) + "]\n";
    if (o.length() > 6000) { o += "(more not shown)\n"; break; }
  }
  return o.length() ? o : "No services found.";
}
bool ble::readRaw(const String &who, const String &svc, const String &chr, String *out, String *err) {
  Lock l; BLEClient *c = client(who, err); if (!c) return false;
  BLERemoteCharacteristic *ch = chrOf(c, svc, chr, err); if (!ch) return false;
  if (!ch->canRead()) { *err = "That characteristic can't be read."; return false; }
  *out = ch->readValue(); return true;
}
String ble::read(const String &who, const String &svc, const String &chr) {
  String v, err; return readRaw(who, svc, chr, &v, &err) ? show(v) : err;
}
bool ble::writeRaw(const String &who, const String &svc, const String &chr, const uint8_t *d, size_t n, bool response, String *err) {
  Lock l; BLEClient *c = client(who, err); if (!c) return false;
  BLERemoteCharacteristic *ch = chrOf(c, svc, chr, err); if (!ch) return false;
  if (!ch->canWrite() && !ch->canWriteNoResponse()) { *err = "That characteristic can't be written."; return false; }
  if (!ch->writeValue((uint8_t *)d, n, response && ch->canWrite())) { *err = "The write failed."; return false; }
  return true;
}
String ble::write(const String &who, const String &svc, const String &chr, const String &data, bool hex, bool response) {
  std::vector<uint8_t> b;
  if (hex) { if (!parseHex(data, b)) return "That isn't valid hex."; } else b.assign(data.begin(), data.end());
  String err; return writeRaw(who, svc, chr, b.data(), b.size(), response, &err) ? "Wrote " + String(b.size()) + " bytes." : err;
}
String ble::subscribe(const String &who, const String &svc, const String &chr, bool on) {
  Lock l; String err; BLEClient *c = client(who, &err); if (!c) return err;
  BLERemoteCharacteristic *ch = chrOf(c, svc, chr, &err); if (!ch) return err;
  if (!on) return ch->unsubscribe() ? "Stopped listening." : "Couldn't unsubscribe.";
  if (!ch->canNotify() && !ch->canIndicate()) return "That characteristic doesn't send updates.";
  String addr = lower(c->getPeerAddress().toString()), uuid = ch->getUUID().toString().c_str();
  bool ok = ch->subscribe(ch->canNotify(), [addr, uuid](BLERemoteCharacteristic *, uint8_t *d, size_t n, bool) {
    String v((const char *)d, n);
    QLock q; s_notes.push_back({++s_seq, addr, uuid, v});
    if (s_notes.size() > 64) s_notes.pop_front();
  });
  return ok ? "Listening for updates from " + uuid + "; read them with bluetooth_notifications." : "Couldn't subscribe.";
}
std::vector<ble::Note> ble::notesSince(uint32_t seq) { QLock q; std::vector<Note> v; for (auto &n : s_notes) if (n.seq > seq) v.push_back(n); return v; }
String ble::notifications(const String &who, int max) {
  String a; uint8_t t; bool filter; { Lock l; filter = who.length() && resolve(who, &a, &t); }
  std::deque<Note> notes; { QLock q; notes = s_notes; }
  String o; int k = 0;
  for (auto it = notes.rbegin(); it != notes.rend() && k < max; ++it) {
    if (filter && it->addr != a) continue;
    o = it->addr + " " + it->chr + ": " + show(it->data) + "\n" + o; k++;
  }
  return o.length() ? o : "No updates yet.";
}
String ble::remember(const String &name, const String &addr0) {
  Lock l; String n = lower(name), addr = lower(addr0);
  if (!looksLikeAddr(addr)) return "That isn't a Bluetooth address (aa:bb:cc:dd:ee:ff).";
  if (n.length() > 13) n = n.substring(0, 13);
  uint8_t t = 0xFF; auto it = s_seen.find(addr); if (it != s_seen.end()) t = it->second.getAddressType();
  s_prefs.putString(("n:" + n).c_str(), addr + "," + String(t));
  String list = s_prefs.getString("names", ""); if (("," + list + ",").indexOf("," + n + ",") < 0) s_prefs.putString("names", list.length() ? list + "," + n : n);
  return "I'll remember " + addr + " as '" + n + "'.";
}
String ble::forget(const String &name) {
  Lock l; String n = lower(name); if (n.length() > 13) n = n.substring(0, 13);
  s_prefs.remove(("n:" + n).c_str());
  String list = "," + s_prefs.getString("names", "") + ","; list.replace("," + n + ",", ","); list.replace(",,", ",");
  if (list.startsWith(",")) list.remove(0, 1); if (list.endsWith(",")) list.remove(list.length() - 1);
  s_prefs.putString("names", list); return "Forgot '" + n + "'.";
}
String ble::devices() {
  Lock l; String o = String("Bluetooth ") + (isOn() ? "on" : "off") + ". Phone link " + (s_phoneOn ? (s_phoneConn ? "connected" : "waiting for a phone") : "off") + ".\n";
  String list = s_prefs.getString("names", "");
  if (list.length()) {
    o += "Remembered:\n"; int i = 0;
    while (i < (int)list.length()) { int j = list.indexOf(',', i); if (j < 0) j = list.length(); String n = list.substring(i, j); o += "  " + n + " = " + s_prefs.getString(("n:" + n).c_str(), "?") + "\n"; i = j + 1; }
  }
  for (auto &kv : s_clients) o += "Connection: " + kv.first + (kv.second->isConnected() ? " (connected)\n" : " (dropped)\n");
  return o;
}

String ble::phonePairing(bool on) {
  Lock l;
  s_prefs.putBool("phone", on);
  if (on) { startPhone(); return "I'm discoverable as 'Gene'. On the phone, open Bluetooth settings and pair with Gene: I show up as a media remote, and a BLE terminal app (like nRF Connect or Serial Bluetooth Terminal) can text me."; }
  s_phoneOn = false; if (isOn()) BLEDevice::stopAdvertising();
  return "I've stopped advertising to phones.";
}
String ble::mediaKey(const String &key0) {
  Lock l; if (!s_phoneConn || !s_keys) return "No phone is connected to me. Turn on phone pairing and pair from the phone first.";
  String k = lower(key0); int bit = -1;
  const char *names[] = {"next", "previous", "stop", "play_pause", "mute", "volume_up", "volume_down"};
  for (int i = 0; i < 7; i++) if (k == names[i]) bit = i;
  if (bit < 0) return "Unknown key. Use play_pause, next, previous, stop, mute, volume_up or volume_down.";
  uint8_t r[2] = {(uint8_t)(1 << bit & 0xFF), (uint8_t)((1 << bit) >> 8)}, z[2] = {0, 0};
  s_keys->setValue(r, 2); s_keys->notify(); delay(40);
  s_keys->setValue(z, 2); s_keys->notify();
  return "Sent " + k + " to the phone.";
}
String ble::phoneSend(const String &text) {
  Lock l; if (!s_phoneConn || !s_tx) return "No phone is connected.";
  String t = text + "\n";
  for (size_t i = 0; i < t.length(); i += 160) { String part = t.substring(i, min(t.length(), i + 160)); s_tx->setValue(part); s_tx->notify(); delay(15); }
  return "Sent.";
}
bool ble::phoneConnected() { return s_phoneConn; }
bool ble::nextPhoneText(String *t) { QLock q; if (s_phoneIn.empty()) return false; *t = s_phoneIn.front(); s_phoneIn.pop_front(); return true; }
