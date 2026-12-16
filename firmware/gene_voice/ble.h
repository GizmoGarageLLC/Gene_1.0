// Gene's Bluetooth: Bluetooth Low Energy only (the ESP32-S3 has no Classic Bluetooth radio, so no A2DP/HFP audio to
// speakers, headphones or headset mics). Two roles:
//  - central: scan, connect / pair, explore any device's GATT services, read, write and subscribe to characteristics,
//    and remember devices by name. Exposed to Claude as tools and to Lua skills, so Gene can write his own drivers.
//  - phone link (peripheral): advertises as "Gene"; a paired phone sees a media remote (play/pause, next, previous,
//    volume, mute) and a Nordic-UART text link (any BLE terminal app) whose lines Gene answers like speech.
// The stack starts only when first used (it costs internal RAM that Wi-Fi/TLS also need); power(false) frees it.
#pragma once
#include <Arduino.h>
#include <vector>

namespace ble {
  void begin();                                       // restores phone pairing if it was left on
  bool isOn();
  String power(bool on);

  String scan(int seconds);
  String connect(const String &who, bool pair);       // who: address (aa:bb:..) or a remembered name
  String disconnect(const String &who);
  String services(const String &who);
  String read(const String &who, const String &svc, const String &chr);
  String write(const String &who, const String &svc, const String &chr, const String &data, bool hex, bool response);
  String subscribe(const String &who, const String &svc, const String &chr, bool on);
  String notifications(const String &who, int max);
  String remember(const String &name, const String &addr);
  String forget(const String &name);
  String devices();                                   // remembered + connected

  String phonePairing(bool on);
  String mediaKey(const String &key);                 // play_pause next previous stop mute volume_up volume_down
  String phoneSend(const String &text);
  bool phoneConnected();
  bool nextPhoneText(String *text);                   // a line the phone app sent, for the main loop

  // for Lua (binary-safe)
  struct Note { uint32_t seq; String addr, chr, data; };
  bool readRaw(const String &who, const String &svc, const String &chr, String *out, String *err);
  bool writeRaw(const String &who, const String &svc, const String &chr, const uint8_t *d, size_t n, bool response, String *err);
  std::vector<Note> notesSince(uint32_t seq);
  std::vector<std::pair<String, String>> scanList(int seconds);   // (address, "name rssi")
}
