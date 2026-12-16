# Gene as a physical Claude Code (USB computer control)

Plugged into a computer's USB-C port, Gene is that computer's **keyboard and mouse**, presents a tiny **read-only USB
drive** carrying its own screen helper, and pulls **screenshots** back so Claude can see the screen and decide what to
do — then types, clicks, and runs keystroke macros to carry it out.

## The pieces
- **Firmware** (`usbcc.cpp`): over USB-C Gene is a composite device — serial console + HID keyboard + absolute mouse +
  a 192 KB read-only FAT drive (`agent_fs.h`, baked from this folder by `build_agentfs.py`). Keyboard/mouse need no
  software on the target.
- **`gene_agent.py`**: the screen helper, **standard library only** (no pip installs). It captures the screen with
  built-in Windows GDI through `ctypes` and talks to Gene over Gene's own USB serial port. It only sends screenshots;
  nothing is saved to disk, nothing leaves over the network. Close its window to stop it.

## How a task runs
1. Gene calls `computer_launch_agent` once per session — it types `Win+R` and a one-line command that finds Gene's
   drive and starts `AGENT.PY` with `pythonw` as the current user (no admin, hidden window).
2. Gene calls `screenshot` → the agent sends one PNG back over the cable → Claude *sees* the screen.
3. Claude decides and Gene acts: `computer_mouse` (x,y are **percent of the screen**, 0–100, top-left origin),
   `computer_type`, `computer_key` (`ctrl+s`, `gui+r`, `alt+tab`, …), or `computer_payload` (Ducky-style macro).
4. Repeat: screenshot → act → screenshot to check.

## Requirements / notes
- **Windows + Python** on the target (Python is what runs the agent; it must be on PATH as `python`/`pythonw`).
  Mac/Linux would need a different capture command — not built yet.
- **Antivirus:** a PowerShell version of this agent was blocked by Defender (screen-grab + serial looks like spyware);
  the Python agent isn't AMSI-scanned the same way and went through in testing. No AV bypass is used.
- **Bluetooth and Claude can't both be live** on this chip (not enough internal RAM for NimBLE + TLS at once), so keep
  Bluetooth off (`bluetooth_power off`) during computer-control sessions — it's off by default.
- Keyboard/mouse control works on any computer with nothing installed; only *seeing the screen* needs the agent.

## Rebuilding the drive
Edit `gene_agent.py`, then `python build_agentfs.py` to regenerate `../agent_fs.h`, then rebuild the firmware.
