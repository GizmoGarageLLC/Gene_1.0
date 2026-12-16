// Bubble's skills: Lua 5.4 scripts he writes himself (through Claude), kept in flash (FFat /skills) and run in
// their own tasks. Scripts reach his hardware through the `bubble` table; see skills::apiDoc().
#pragma once
#include <Arduino.h>

namespace skills {
  void begin();                                   // mount the flash file system, start autostart skills
  const char *apiDoc();                           // the Lua API, for Claude's prompt

  String save(const String &name, const String &code, const String &desc, bool autostart);   // restarts it if running
  String run(const String &name);
  String stop(const String &name);
  String list();
  String read(const String &name);
  String remove(const String &name);
  String log(const String &name);                 // status + recent output
  String eval(const String &code, uint32_t timeoutMs);   // one-off script; returns printed output and results

  // say() / card() requests from scripts, delivered by the main loop (speech must not overlap)
  bool nextSay(String *text);
}
