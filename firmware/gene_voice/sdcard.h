// Gene's SD card: hot-plug (a card is mounted when it appears and let go when it is pulled), and full access for
// Claude's tools and Lua skills: list, search, read and write any file (text or base64 for binary, in chunks by
// offset), make folders, move, copy and delete. It never formats a card. Paths are from the card's root ("/notes.txt").
#pragma once
#include <Arduino.h>
#include <functional>

namespace sd {
  void begin();                      // quiets the SD driver's "no card" errors, first mount attempt
  int  poll();                       // call every few seconds: +1 card just inserted, -1 just removed, 0 no change
  bool ready();
  const char *state();               // "ok", "none" or "unreadable" (a card is in but isn't FAT32)                      // a card is mounted (tries to mount one if not, at most every 1.5 s)

  // For Claude: each returns text for the tool result (an error says why).
  String info();
  String list(const String &path, bool recursive, int maxEntries = 200);
  String find(const String &path, const String &needle, int maxHits = 100);
  String read(const String &path, uint32_t offset, uint32_t maxBytes, bool base64);
  String write(const String &path, const String &data, bool base64, bool append);
  String mkdir(const String &path);
  String remove(const String &path, bool recursive);
  String move(const String &from, const String &to);
  String copy(const String &from, const String &to);

  // For Lua (binary-safe). false + *err on failure.
  bool readBytes(const String &path, uint32_t offset, uint32_t len, String *out, String *err);
  bool writeBytes(const String &path, const uint8_t *d, size_t n, bool append, String *err);
  bool listNames(const String &path, std::function<void(const char *name, bool dir, uint32_t size)> each, String *err);
  bool exists(const String &path);
  int64_t size(const String &path);   // -1 if missing
}
