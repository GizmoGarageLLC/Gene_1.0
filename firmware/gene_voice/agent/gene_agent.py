#!/usr/bin/env python3
r"""Gene's screen agent (Windows) - Gene's eyes on the computer it's plugged into.

Gene carries this file on the little read-only USB drive it presents, and launches it as you with:
    pythonw "<drive>:\gene_agent.py"
It needs nothing installed - only the Python standard library. It captures the screen with the built-in
Windows GDI (through ctypes) and talks to Gene over Gene's own USB serial port (the same cable). Keyboard and
mouse are driven by Gene directly over USB HID, so this agent only has to send screenshots.

It is deliberately simple and does only this: find Gene's serial port, answer @@SHOT with one PNG, answer @@PING.
Nothing is saved to disk, nothing is sent anywhere except back to Gene over the cable. Close it any time.

Protocol (Gene <-> agent, newline-delimited text + one binary block):
    agent -> @@HELLO            (on each candidate port, to find Gene)
    Gene  -> @@GENE <maxw>      (Gene identifies itself)
    Gene  -> @@SHOT <maxw>      -> agent replies @@IMG <len> <w> <h>\n<len bytes PNG>
    Gene  -> @@PING             -> agent replies @@PONG <w>x<h>
"""
import ctypes, ctypes.wintypes as wt, zlib, struct, sys, time, winreg

g32, u32, k32 = ctypes.windll.gdi32, ctypes.windll.user32, ctypes.windll.kernel32
try: u32.SetProcessDPIAware()
except Exception: pass
# 64-bit-safe prototypes: without these, ctypes truncates the HANDLE to 32 bits and every read/write fails
LPDW = ctypes.POINTER(wt.DWORD)
k32.CreateFileW.restype = wt.HANDLE
k32.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
k32.ReadFile.argtypes = [wt.HANDLE, wt.LPVOID, wt.DWORD, LPDW, wt.LPVOID]
k32.WriteFile.argtypes = [wt.HANDLE, wt.LPCVOID, wt.DWORD, LPDW, wt.LPVOID]
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.SetCommTimeouts.argtypes = [wt.HANDLE, wt.LPVOID]
k32.EscapeCommFunction.argtypes = [wt.HANDLE, wt.DWORD]
INVALID_HANDLE = ctypes.cast(-1, wt.HANDLE).value
SRCCOPY, HALFTONE, BI_RGB = 0x00CC0020, 4, 0

# ---------------------------------------------------------------- screen capture (GDI, no dependencies)
class BMI(ctypes.Structure):
    _fields_ = [("size", wt.DWORD), ("w", wt.LONG), ("h", wt.LONG), ("planes", wt.WORD), ("bpp", wt.WORD),
                ("comp", wt.DWORD), ("imgsize", wt.DWORD), ("xppm", wt.LONG), ("yppm", wt.LONG),
                ("clrused", wt.DWORD), ("clrimp", wt.DWORD), ("c0", wt.DWORD), ("c1", wt.DWORD), ("c2", wt.DWORD)]

def capture(maxw=1024):
    sw, sh = u32.GetSystemMetrics(0), u32.GetSystemMetrics(1)
    scale = min(1.0, maxw / sw) if sw else 1.0
    tw, th = max(1, int(sw * scale)), max(1, int(sh * scale))
    screen = u32.GetDC(0); mem = g32.CreateCompatibleDC(screen)
    bmp = g32.CreateCompatibleBitmap(screen, tw, th); g32.SelectObject(mem, bmp)
    g32.SetStretchBltMode(mem, HALFTONE)
    g32.StretchBlt(mem, 0, 0, tw, th, screen, 0, 0, sw, sh, SRCCOPY)
    bmi = BMI(); bmi.size = 40; bmi.w = tw; bmi.h = -th; bmi.planes = 1; bmi.bpp = 32; bmi.comp = BI_RGB
    buf = (ctypes.c_char * (tw * th * 4))()
    g32.GetDIBits(mem, bmp, 0, th, buf, ctypes.byref(bmi), 0)
    g32.DeleteObject(bmp); g32.DeleteDC(mem); u32.ReleaseDC(0, screen)
    return bytes(buf), tw, th

def to_png(bgra, tw, th):
    row = tw * 4; out = bytearray()
    for y in range(th):
        out.append(0); line = bgra[y * row:(y + 1) * row]
        rgb = bytearray(tw * 3); rgb[0::3] = line[2::4]; rgb[1::3] = line[1::4]; rgb[2::3] = line[0::4]
        out += rgb
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)
    ihdr = struct.pack(">IIBBBBB", tw, th, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(out), 6)) + chunk(b"IEND", b"")

# ---------------------------------------------------------------- serial over \\.\COMx (ctypes, no pyserial)
GENERIC_RW, OPEN_EXISTING = 0xC0000000, 3
class Serial:
    def __init__(self, com):
        self.h = k32.CreateFileW(r"\\.\%s" % com, GENERIC_RW, 0, None, OPEN_EXISTING, 0, None)
        if not self.h or self.h == INVALID_HANDLE: raise OSError("open %s" % com)
        # timeouts: return quickly on read
        to = (wt.DWORD * 5)(0xFFFFFFFF, 0, 60, 0, 10000)   # read: return what's there; write: 10 s cap (not 60 ms) so images aren't cut off, not infinite
        k32.SetCommTimeouts(self.h, ctypes.byref(to))
        k32.EscapeCommFunction(self.h, 5)   # SETDTR - Gene's USB CDC only transmits once DTR is asserted
        k32.EscapeCommFunction(self.h, 3)   # SETRTS
    def write(self, data):
        data = bytes(data); off = 0; big = len(data) > 8192
        while off < len(data):               # small chunks, paced, so Gene's USB RX ring doesn't overflow on a burst
            chunk = data[off:off + 2048]
            n = wt.DWORD(0)
            ok = k32.WriteFile(self.h, chunk, len(chunk), ctypes.byref(n), None)
            k32.FlushFileBuffers(self.h)
            if not ok or n.value == 0: break
            off += n.value
            if big: time.sleep(0.003)        # let Gene drain (~2 KB per step)
        return off
    def read(self, n):
        buf = (ctypes.c_char * n)(); got = wt.DWORD(0)
        k32.ReadFile(self.h, buf, n, ctypes.byref(got), None); return bytes(buf[:got.value])
    def close(self):
        try: k32.CloseHandle(self.h)
        except Exception: pass

def readline(sp, deadline):
    line = b""
    while time.time() < deadline:
        b = sp.read(1)
        if not b: continue
        if b in (b"\n", b"\r"):
            if line: return line
        else:
            line += b
            if len(line) > 200: line = line[-200:]
    return line

def ports():
    try:
        k = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DEVICEMAP\SERIALCOMM")
    except OSError:
        return []
    out = []
    i = 0
    while True:
        try: _, val, _ = winreg.EnumValue(k, i); out.append(val); i += 1
        except OSError: break
    return out

def find_gene():
    for com in ports():
        try: sp = Serial(com)
        except OSError: continue
        try:
            sp.write(b"@@HELLO\n"); time.sleep(0.05)
            if b"@@GENE" in readline(sp, time.time() + 0.6): return sp
        except Exception: pass
        sp.close()
    return None

def serve(sp):
    while True:
        line = readline(sp, time.time() + 3600)
        if not line.startswith(b"@@"): continue
        t = line[2:].split()
        cmd = (t[0] if t else b"").upper()
        if cmd == b"BYE": return
        if cmd == b"PING":
            sp.write(b"@@PONG %dx%d\n" % (u32.GetSystemMetrics(0), u32.GetSystemMetrics(1))); continue
        if cmd in (b"SHOT", b"HELLO"):
            if cmd == b"HELLO": continue
            maxw = int(t[1]) if len(t) > 1 else 1024
            try:
                bgra, tw, th = capture(maxw); png = to_png(bgra, tw, th)
                sp.write(b"@@IMG %d %d %d\n" % (len(png), tw, th)); sp.write(png)
            except Exception as e:
                sp.write(b"@@ERR %s\n" % str(e).encode()[:120])

def main():
    for _ in range(60):                 # Gene may still be enumerating; keep trying for ~30 s
        sp = find_gene()
        if sp:
            try: serve(sp)
            finally: sp.close()
            return
        time.sleep(0.5)

if __name__ == "__main__":
    main()
