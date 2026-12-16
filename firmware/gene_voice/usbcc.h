// Gene as a physical Claude Code: over the USB-C cable Gene is a keyboard + mouse to whatever computer it's plugged
// into, presents a tiny read-only USB drive carrying its own screen agent (agent/gene_agent.py, no install), and
// pulls screenshots back from that agent over the same cable so Claude can see the screen and decide what to do.
//
// Needs the TinyUSB build (USBMode=default). Keyboard/mouse work on any computer with no software; the screenshot
// loop needs the agent running on the target (Gene can launch it itself with launchAgent()).
#pragma once
#include <Arduino.h>

namespace usbcc {
  void begin();                       // register HID (keyboard, absolute mouse, consumer) + the MSC drive, start USB
  bool hostConnected();               // a computer is enumerating us
  String status();

  // input injection (coordinates are 0-100 % of the screen, origin top-left)
  String type(const String &text);
  String keys(const String &combo);                 // "ctrl+alt+del", "gui+r", "enter", "ctrl+s", "f5"
  String mouse(float xPct, float yPct, bool move, const String &button, bool dbl, int scroll);
  String payload(const String &script);             // Ducky-style macro text
  String launchAgent();                             // type the command that starts the screen agent as the user

  // screen: ask the agent for a PNG. On success allocates *png in PSRAM (caller frees) with *len bytes + w/h.
  bool screenshot(int maxWidth, uint8_t **png, size_t *len, int *w, int *h, String *err);
  bool agentConnected();

  // called from the serial command handler for the agent's @@HELLO handshake (returns true if it consumed the line)
  bool handleAgentLine(const String &line);

  // for Lua
  void tap(uint8_t keycode);
}
