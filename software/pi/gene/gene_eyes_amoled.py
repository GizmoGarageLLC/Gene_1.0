"""Gene's eyes on the 1.75" AMOLED boards (Waveshare ESP32-S3-Touch-AMOLED-1.75, firmware in firmware/gene_eye/).

Each board draws its own eye (gene_eyes.Eye.render, ported); this process tells them what to show over USB serial,
one JSON object per line, from the same state files gene_eyes.py reads (eyes.json, lids.json, eye_swap.json,
eye_tilt.json, upgrade_progress.json). The blink and glance timing of gene_eyes' tick() runs HERE, once, and the same
event goes to both boards, so the two eyes blink and look around together. Pokes on the glass come back and are
written to state/poke.json exactly as gene_eyes.py does; 3 quick taps hide both eyes for 2 minutes.

Boards are told apart by the side saved on each board ({"side": "right"} / "left", set once over serial), not by
ttyACM order, and found by their USB name (/dev/serial/by-id/*Espressif*). They can be plugged in and out while it runs.

Run:  /usr/bin/python3 ~/gene/gene_eyes.py --amoled     (or GENE_EYES=amoled; gene_eyes.py hands over to this)
      python3 gene_eyes_amoled.py [--port /dev/ttyACM0 ...]
      python3 gene_eyes_amoled.py --set-side right --port /dev/ttyACM0      (once per board)
"""
import glob, json, os, random, socket, sys, time

import gene_eyes as ge

FPS = 25
RESEND = 2.0            # s: everything is sent again this often (a board that reset picks it all up)
SCAN = 3.0              # s between looks for boards plugged in or out
NO_BLINK = ("sleepy", "wink", "scary", "flashlight")
VERBOSE = "-v" in sys.argv
EARS = os.environ.get("GENE_EARS", "1") != "0"   # forward mic audio to gene_ears.py (DOA + virtual mic)
EARS_SOCK = f"{os.environ.get('XDG_RUNTIME_DIR', '/run/user/%d' % os.getuid())}/gene_ears.sock"
_ears_sock = None


def ears_send(side, line):
    """Forward one {"a":...} frame (raw bytes) to gene_ears.py, tagged with the eye side. Cheap and lossy:
    a Unix datagram, dropped if the ears process isn't up - never blocks or breaks the eye loop."""
    global _ears_sock
    if not EARS:
        return
    try:
        if _ears_sock is None:
            _ears_sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        _ears_sock.sendto((side[:1] or "?").encode() + line, EARS_SOCK)
    except OSError:
        pass


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


class Port:
    """A board's USB serial port: pyserial if it's there, else raw termios (Linux)."""
    def __init__(self, path):
        self.path, self.buf = path, b""
        try:
            import serial
            self.s = serial.Serial(path, 115200, timeout=0, write_timeout=0.5)
            self.fd = None
        except ImportError:
            import termios, tty
            self.s = None
            self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
            tty.setraw(self.fd)
            attrs = termios.tcgetattr(self.fd); attrs[4] = attrs[5] = termios.B115200
            termios.tcsetattr(self.fd, termios.TCSANOW, attrs)

    def send(self, d):
        data = (json.dumps(d, separators=(",", ":")) + "\n").encode()
        if self.s:
            self.s.write(data)
        else:
            os.write(self.fd, data)

    def lines(self):
        try:
            chunk = self.s.read(65536) if self.s else os.read(self.fd, 65536)
        except BlockingIOError:
            chunk = b""
        self.buf += chunk or b""
        *done, self.buf = self.buf.split(b"\n")
        if len(self.buf) > 65536:          # a snapshot or junk with no newline
            self.buf = b""
        return [l.strip() for l in done if l.strip()]

    def close(self):
        try:
            self.s.close() if self.s else os.close(self.fd)
        except OSError:
            pass


def find_ports():
    return sorted(set(os.path.realpath(p) for p in glob.glob("/dev/serial/by-id/*Espressif*")))


class Board:
    def __init__(self, path):
        self.path, self.port = path, Port(path)
        self.side = None            # physical side, from its hello
        self.sent = {}              # last value of each key sent
        self.sent_t = 0.0
        self.status = None          # the board's last {"status": ...} report, if it sends any

    def ask(self):
        self.port.send({"hello": 1})


def main(fixed=None):
    mood = ge.Mood()
    t0 = time.monotonic()
    boards = {}                     # path -> Board
    anim = dict(next_blink=2.5, blinking_until=0.0, next_gaze=0.0, emote=None, hidden_until=0.0, tilt_t=None, last_blink=0.0)
    last_scan = -SCAN
    level_t = (ge._read(ge.SELFLEVEL) or {}).get("t", 0)      # gene_eyes.selflevel(): switch / recalibrate by voice
    level_cal = (ge._read(ge.SELFLEVEL) or {}).get("cal", 0)

    def present():
        return [b for b in boards.values() if b.side]

    def broadcast(d):
        for b in present():
            try:
                b.port.send(d)
            except OSError as e:
                log(f"{b.path}: {e}")

    log("AMOLED eyes: looking for boards" + (f" on {', '.join(fixed)}" if fixed else ""))
    while True:
        now = time.monotonic(); t = now - t0
        # ---- boards in and out
        if now - last_scan >= SCAN:
            last_scan = now
            found = fixed or find_ports()
            for p in found:
                if p not in boards:
                    try:
                        boards[p] = Board(p); boards[p].ask(); log(f"board on {p}")
                    except OSError as e:
                        log(f"{p}: {e}")
            for p in [p for p in boards if p not in found or not os.path.exists(p) and not p.upper().startswith("COM")]:
                log(f"board on {p} gone"); boards.pop(p).port.close()
            # a board that missed the first hello (still booting when we opened it, e.g. right after a Pi reboot) would
            # never be told anything and would blink on its own clock: keep asking until it says which eye it is
            for b in boards.values():
                if not b.side:
                    try:
                        b.ask()
                    except OSError as e:
                        log(f"{b.path}: {e}")
            # tell gene_client which eye screens are working (gene_eyes.eye_boards; tmpfs, not the SD card)
            try:
                tmp = ge.BOARDS + ".tmp"
                with open(tmp, "w") as f:
                    json.dump({"t": time.time(), "sides": [b.side for b in present()],
                               # what each board was last told to draw, so Gene can say what his screens are doing
                               "showing": {b.side: dict(b.sent) for b in present()},
                               "hidden": max(0, round(anim["hidden_until"] - now)),
                               "blink": round(time.time() - (now - anim["last_blink"]), 1) if anim["last_blink"] else 0,
                               "status": {b.side: b.status for b in present() if b.status}}, f)
                os.replace(tmp, ge.BOARDS)
            except OSError:
                pass
            sl = ge._read(ge.SELFLEVEL) or {}
            if sl.get("t", 0) != level_t:
                level_t = sl.get("t", 0)
                if "on" in sl:
                    broadcast({"selflevel": bool(sl["on"])}); log("self-leveling", "on" if sl["on"] else "off")
                if sl.get("cal", 0) != level_cal:
                    level_cal = sl.get("cal", 0); broadcast({"levelcal": 1}); log("self-leveling: head is upright now")
        # ---- what the boards say
        for b in list(boards.values()):
            try:
                lines = b.port.lines()
            except OSError as e:
                log(f"{b.path}: {e}"); boards.pop(b.path).port.close(); continue
            for line in lines:
                if line[:5] == b'{"a":':
                    ears_send(b.side or "?", line)
                    continue
                try:
                    msg = json.loads(line)
                except ValueError:
                    continue
                if msg.get("hello") == "gene-eye":
                    if b.side != msg.get("side"):
                        log(f"{b.path} is Gene's {msg.get('side')} eye ({msg.get('fw')})")
                    b.side, b.sent = msg.get("side"), {}          # (re)booted: send it everything
                    if EARS and b.side:
                        try:
                            b.port.send({"mic": True})             # start streaming its mics to gene_ears.py
                        except OSError:
                            pass
                elif "poke" in msg:
                    n = len(present()); p = msg["poke"]
                    eye = (b.sent.get("as") or b.side) if n >= 2 else None
                    log(f"poked {eye + ' ' if eye else ''}eye x{p.get('taps')}{' in the lens' if p.get('center') else ''}")
                    ge._write(ge.POKE, {"t": time.time(), "eye": eye, "taps": p.get("taps", 1), "center": bool(p.get("center"))})
                elif "status" in msg:
                    b.status = msg["status"]
                    if VERBOSE:
                        log(f"{b.side or b.path}: {msg['status']}")
                elif "hide" in msg:
                    log(f"hidden for {ge.HIDE_FOR} s")
                    anim["hidden_until"] = now + ge.HIDE_FOR
                    for o in present():
                        if o is not b:
                            o.port.send({"hide": ge.HIDE_FOR})
        # ---- the face (gene_eyes' tick)
        mood.update(now)
        eyes = present(); n = len(eyes)
        if mood.emote != anim["emote"]:
            anim["emote"] = mood.emote
            if mood.emote == "surprised":
                anim["next_blink"] = t + 1.5
        if mood.emote not in NO_BLINK and t > anim["next_blink"]:
            broadcast({"blink": 1})
            anim["last_blink"] = now
            anim["next_blink"] = t + 0.32 + 2.2 + random.random() * 3.5
        if mood.emote != "loading" and t > anim["next_gaze"]:
            broadcast({"gaze": [round(random.uniform(-1, 1), 3), round(random.uniform(-0.7, 0.7), 3)]})
            anim["next_gaze"] = t + 0.9 + random.random() * 1.8
        level = None
        if mood.tilt_t != anim["tilt_t"]:
            if anim["tilt_t"] is not None:
                left = ge.LEVEL_SHOW - (time.time() - mood.tilt_t)
                if 0 < left <= ge.LEVEL_SHOW and n >= 2:
                    level = round(left, 2)
            anim["tilt_t"] = mood.tilt_t
        for b in eyes:
            # monitors became boards: each shows the eye of its own side, or the other one while swapped by voice
            shown = b.side if not (mood.swapped and n >= 2) else ("left" if b.side == "right" else "right")
            closed = (mood.emote == "wink" and (shown == "left" or n == 1)
                      or mood.shut == "both" or mood.shut == shown or bool(mood.shut and n == 1))
            want = {"emote": mood.emote, "closed": bool(closed), "as": shown,
                    "pct": round(mood.percent, 1) if mood.percent is not None else -1,
                    "tilt": mood.tilt[b.side] if n >= 2 else 0.0}
            full = now - b.sent_t >= RESEND
            out = {k: v for k, v in want.items() if full or b.sent.get(k) != v}
            if full:
                out["t"] = round(t, 3); b.sent_t = now
            if level is not None:
                out["level"] = level
            if out:
                try:
                    b.port.send(out); b.sent.update(want)
                except OSError as e:
                    log(f"{b.path}: {e}")
        time.sleep(1 / FPS)


def set_side(side, ports):
    for p in ports:
        port = Port(p); port.send({"side": side}); time.sleep(0.5)
        print(p, [l.decode(errors="replace") for l in port.lines()]); port.close()


if __name__ == "__main__":
    args = sys.argv[1:]
    ports = [args[i + 1] for i, a in enumerate(args) if a == "--port" and i + 1 < len(args)]
    if "--set-side" in args:
        set_side(args[args.index("--set-side") + 1], ports or find_ports())
    else:
        main(ports or None)
