"""Gene's jaw: twin DYNAMIXEL XL330-M288-T on a U2D2, driven from what Gene is saying.

Follows state/mouth.json (written by gene_client's Mouth for every clip: start time, length, visemes, loudness
envelope, yelled spans) with the head sim's mouth model (sim/head_sim.html targetAt/shapeAt), ported as is:
VIS_OPEN viseme openings, smoothstep from one sound's centre to the next, x GAIN (0.53, tuned in the sim with the
servo model), x 1.6 in sentences ending in "!", shaped by the voice's real loudness every 10 ms, capped at 30 deg,
sent 40 ms early to cover the servos' travel.
When Gene isn't talking it follows state/jaw.json (the panel's jaw slider, {"deg", "t"}) while that is fresh,
else it rests closed.

Servos (set up 2026-12-12): ID 1 = Drive Mode reverse, ID 2 = normal, both 57600 baud, so the SAME goal moves the
mirrored pair together; one Sync Write sends both. Current-based position mode with a current cap, so a jam or a
finger only meets a soft push. Torque goes off when this stops.

Settings (environment, all optional):
  GENE_JAW_PORT     /dev/dynamixel (udev link), else /dev/ttyUSB0
  GENE_JAW_ZERO     2048      servo position for a closed jaw (raw 0-4095)
  GENE_JAW_SIGN     1         +1 or -1: which way is "open"
  GENE_JAW_GAIN     0.53      talking opening as a share of the full viseme table (as the panel)
  GENE_JAW_SCALE    1.0       extra multiplier on the talking opening
  GENE_JAW_MAX      30        deg, speaking range; never more than HARD_MAX (33)
  GENE_JAW_LEAD_MS  40        start each mouth shape this much early (servo lag vs. audio start)
  GENE_JAW_CURRENT  1200      mA current cap (stall ~1300 mA at our 4.4 V; at/above it the motor sits
                              at 100% output and trips Overload)
  GENE_JAW_P        1200      position P gain (servo default 250 let the jaw sag ~15 deg at ~200 mA)
  GENE_JAW_I        0         position I gain (0 = never pushes harder against a steady load;
                              too high winds up against a stop/hand -> Overload)
  GENE_JAW_D        1500      position D gain
  GENE_JAW_TALK_MIN 2.0       deg the mouth stays open while talking, so its swing never passes closed (the eyes!)

Run:  python3 gene_jaw.py            (the user unit gene-jaw.service does this)
      python3 gene_jaw.py --test     (open/close a few times and exit)
"""
import json, os, signal, sys, time

import serial

HERE = os.path.dirname(os.path.abspath(__file__))
STATE = os.path.join(HERE, "state")
MOUTH = os.path.join(STATE, "mouth.json")
JAW = os.path.join(STATE, "jaw.json")
STATUS = os.path.join(STATE, "jaw_status.json")

VIS_OPEN = [0, 18, 22, 19, 14, 10, 9, 7, 15, 21, 16, 20, 12, 8, 10, 5, 6, 6, 3, 7, 9, 0]   # teleop/index.html
HARD_MAX = 33.0
SHOUT = 1.6         # head sim: yelled sentences open 1.6x wider
IDS = (1, 2)
BAUD = 57600
TICKS_PER_DEG = 4096 / 360.0
HZ = 100


def env(name, default, cast=float):
    try:
        return cast(os.environ.get(name, default))
    except ValueError:
        return cast(default)


ZERO = env("GENE_JAW_ZERO", 2048, int)
SIGN = 1 if env("GENE_JAW_SIGN", 1, int) >= 0 else -1
GAIN = env("GENE_JAW_GAIN", 0.53)
SCALE = env("GENE_JAW_SCALE", 1.0)
MAX_DEG = min(HARD_MAX, env("GENE_JAW_MAX", 30.0))
LEAD = env("GENE_JAW_LEAD_MS", 40.0) / 1000
CURRENT = int(env("GENE_JAW_CURRENT", 1200, int))
POS_P = int(env("GENE_JAW_P", 1200, int))
POS_I = int(env("GENE_JAW_I", 0, int))
POS_D = int(env("GENE_JAW_D", 1500, int))
# 2026-12-24: the jaw hit the eyes while talking. It swung 3-5 deg past closed (P1500/I150/D600); with the gains above
# and a slower close that is at most ~1.5 deg, so while talking it never aims closer than TALK_MIN to closed.
TALK_MIN = env("GENE_JAW_TALK_MIN", 2.0)        # deg
CLOSE_RATE = env("GENE_JAW_CLOSE_RATE", 120.0)  # deg/s, fastest closing while talking
REST_RATE = env("GENE_JAW_REST_RATE", 20.0)     # deg/s, easing shut the rest of the way after talking


def set_gains(bus, i):
    """Position PID gains (RAM: lost at power-off, so set on every start)."""
    bus.write(i, 80, POS_D, 2)
    bus.write(i, 82, POS_I, 2)
    bus.write(i, 84, POS_P, 2)


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


# ---- DYNAMIXEL Protocol 2.0 (just what the jaw needs) ----
def _crc_table():
    t = []
    for i in range(256):
        c = i << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x8005) if c & 0x8000 else c << 1
        t.append(c & 0xFFFF)
    return t


_T = _crc_table()


def crc(data):
    r = 0
    for b in data:
        r = ((r << 8) ^ _T[((r >> 8) ^ b) & 0xFF]) & 0xFFFF
    return r


def packet(dxl_id, ins, params=b""):
    n = len(params) + 3
    p = bytes([0xFF, 0xFF, 0xFD, 0x00, dxl_id, n & 0xFF, n >> 8, ins]) + params
    c = crc(p)
    return p + bytes([c & 0xFF, c >> 8])


class Bus:
    def __init__(self, port):
        self.s = serial.Serial(port, BAUD, timeout=0.03, write_timeout=0.2)
        self.port = port

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass

    def _status(self, timeout=0.08):
        t, buf = time.time(), b""
        while time.time() - t < timeout:
            buf += self.s.read(64)
            j = buf.find(b"\xff\xff\xfd\x00")
            if j >= 0 and len(buf) >= j + 7:
                n = int.from_bytes(buf[j + 5:j + 7], "little")
                if len(buf) >= j + 7 + n:
                    p = buf[j:j + 7 + n]
                    if crc(p[:-2]) == int.from_bytes(p[-2:], "little") and p[7] == 0x55:
                        return p[8], p[9:-2]
                    return None
        return None

    def ping(self, i):
        self.s.reset_input_buffer(); self.s.write(packet(i, 0x01))
        return self._status() is not None

    def read(self, i, addr, n):
        self.s.reset_input_buffer(); self.s.write(packet(i, 0x02, addr.to_bytes(2, "little") + n.to_bytes(2, "little")))
        r = self._status()
        return None if r is None else int.from_bytes(r[1], "little", signed=(n == 4))

    def write(self, i, addr, val, n):
        self.s.reset_input_buffer()
        self.s.write(packet(i, 0x03, addr.to_bytes(2, "little") + int(val).to_bytes(n, "little", signed=val < 0)))
        r = self._status()
        return None if r is None else r[0]

    def sync_goal(self, ticks):
        """One Sync Write of Goal Position (116, 4 bytes) to both servos; no reply comes back."""
        body = (116).to_bytes(2, "little") + (4).to_bytes(2, "little")
        for i in IDS:
            body += bytes([i]) + int(ticks).to_bytes(4, "little", signed=True)
        self.s.write(packet(0xFE, 0x83, body))


# ---- what the jaw should do now ----
def read_json(path):
    try:
        with open(path) as f:
            return json.load(f)
    except Exception:
        return None


class Source:
    """Caches mouth.json / jaw.json by mtime so the 50 Hz loop doesn't re-parse them."""
    def __init__(self):
        self.cache = {}

    def get(self, path):
        try:
            m = os.stat(path).st_mtime_ns
        except OSError:
            return None
        c = self.cache.get(path)
        if not c or c[0] != m:
            c = (m, read_json(path))
            self.cache[path] = c
        return c[1]

    def timeline(self, m):
        """mouth.json -> the head sim's viseme timeline (visemeTimeline), built once per clip."""
        key = (m.get("t"), m.get("ms"))
        if getattr(self, "_tl_key", None) == key:
            return self._tl
        v = m["visemes"]
        v = [x for i, x in enumerate(v) if not (i + 1 < len(v) and v[i + 1][0] == x[0])]   # same start: later wins
        segs = []
        for i, x in enumerate(v):
            d = max(20, v[i + 1][0] - x[0]) if i + 1 < len(v) else x[1]
            segs.append((x[0], d, VIS_OPEN[x[2]] if 0 <= x[2] < len(VIS_OPEN) else 0))
        segs.append((m["ms"], 300, 0))
        self._tl_key, self._tl = key, {"segs": segs, "env": m.get("env"), "shout": m.get("shout") or []}
        return self._tl

    @staticmethod
    def shape_at(segs, t):
        """Opening at t ms: smoothstep from one sound's centre to the next (the sim's shapeAt)."""
        lo, hi = 0, len(segs) - 1
        while lo < hi:
            mid = (lo + hi + 1) >> 1
            if segs[mid][0] + segs[mid][1] / 2 <= t:
                lo = mid
            else:
                hi = mid - 1
        a, b = segs[lo], segs[min(len(segs) - 1, lo + 1)]
        ca, cb = a[0] + a[1] / 2, b[0] + b[1] / 2
        if t <= ca or cb <= ca:
            return min(30, a[2])
        u = min(1.0, (t - ca) / (cb - ca)); u = u * u * (3 - 2 * u)
        return min(30, a[2] + (b[2] - a[2]) * u)

    def target(self, now):
        m = self.get(MOUTH)
        if m and m.get("visemes") and m.get("t"):
            t = (now - m["t"] + LEAD) * 1000                   # ms into the clip, LEAD early (servo travel time)
            if 0 <= t <= m.get("ms", 0) + 300:
                tl = self.timeline(m)
                a = self.shape_at(tl["segs"], t) * GAIN * SCALE
                if any(s0 <= t < s1 for s0, s1 in tl["shout"]):
                    a *= SHOUT                                 # a sentence ending in "!" is yelled: wider
                env = tl["env"]
                if env:                                        # follow how loud the voice really is
                    e = (env[max(0, min(len(env) - 1, int(t // 10)))] or 0) / 255
                    a *= e / 0.04 * 0.55 if e < 0.04 else min(1.15, 0.55 + 0.6 * e)
                return min(30.0, a), "talking"
        j = self.get(JAW)
        if j and now - j.get("t", 0) < 2:
            return float(j.get("deg") or 0), "slider"
        return 0.0, "rest"


class Closer:
    """Keeps the closing side gentle, so the jaw never swings past closed (into the eyes). Opening is untouched."""
    def __init__(self):
        self.deg, self.t = 0.0, None

    def step(self, deg, why, now):
        if why == "talking":
            deg = max(TALK_MIN, deg)
        dt = 0.0 if self.t is None else max(0.0, min(0.1, now - self.t))
        rate = REST_RATE if why != "talking" and self.deg <= TALK_MIN + 0.5 else CLOSE_RATE
        self.deg, self.t = max(deg, self.deg - rate * dt), now
        return self.deg


def to_ticks(deg):
    deg = max(0.0, min(MAX_DEG, deg))
    return int(round(ZERO + SIGN * deg * TICKS_PER_DEG))


def write_status(d):
    try:
        tmp = STATUS + ".tmp"
        with open(tmp, "w") as f:
            json.dump(d, f)
        os.replace(tmp, STATUS)
    except Exception:
        pass


def find_port():
    p = os.environ.get("GENE_JAW_PORT")
    if p:
        return p
    for p in ("/dev/dynamixel", "/dev/ttyUSB0"):
        if os.path.exists(p):
            return p
    return None


def setup(bus):
    """Both servos present -> soft position mode, full speed, torque on. Returns the IDs that answered."""
    found = [i for i in IDS if bus.ping(i) or bus.ping(i)]
    for i in found:
        bus.write(i, 64, 0, 1)          # torque off (EEPROM/mode writes need it)
        bus.write(i, 11, 5, 1)          # current-based position control
        bus.write(i, 102, CURRENT, 2)   # current cap, mA
        bus.write(i, 108, 0, 4)         # profile acceleration: none
        bus.write(i, 112, 0, 4)         # profile velocity: none (full speed; the jaw needs to keep up with speech)
        set_gains(bus, i)
        bus.write(i, 64, 1, 1)          # torque on
    return found


def torque_off(bus):
    for i in IDS:
        try:
            bus.write(i, 64, 0, 1)
        except Exception:
            pass


def run(test=False):
    stop = {"now": False}
    signal.signal(signal.SIGTERM, lambda *_: stop.update(now=True))
    signal.signal(signal.SIGINT, lambda *_: stop.update(now=True))
    closer = Closer()
    src, bus, found, last_ticks, last_check, mode = Source(), None, [], None, 0.0, None
    log(f"jaw: zero {ZERO}, sign {SIGN:+d}, gain {GAIN} x {SCALE}, max {MAX_DEG} deg, lead {LEAD * 1000:.0f} ms, "
        f"current {CURRENT} mA")
    while not stop["now"]:
        if bus is None:
            port = find_port()
            if not port:
                write_status({"ok": False, "why": "no U2D2", "t": time.time()})
                time.sleep(3)
                continue
            try:
                bus = Bus(port)
                found = setup(bus)
            except Exception as e:
                log("jaw: port error:", e)
                bus and bus.close(); bus = None
                time.sleep(3)
                continue
            if not found:
                log(f"jaw: no servos answer on {port}")
                write_status({"ok": False, "why": "no servos", "t": time.time()})
                bus.close(); bus = None
                time.sleep(5)
                continue
            log(f"jaw: servos {found} on {port}" + ("" if len(found) == 2 else "  (ONE MISSING)"))
            last_ticks = None
            if test:
                for k in range(3):
                    for deg in (MAX_DEG * 0.6, 0):
                        bus.sync_goal(to_ticks(deg)); time.sleep(0.5)
                pos = {i: bus.read(i, 132, 4) for i in found}
                log("jaw test done, positions", pos, "closed target", to_ticks(0))
                torque_off(bus); bus.close()
                return
        now = time.time()
        deg, why = src.target(now)
        deg = closer.step(deg, why, now)
        ticks = to_ticks(deg)
        try:
            if last_ticks is None or abs(ticks - last_ticks) >= 2:
                bus.sync_goal(ticks)
                last_ticks = ticks
            if why != mode:
                mode = why
            if now - last_check > 5:              # health: still there, no hardware alarm
                last_check = now
                errs = {i: bus.read(i, 70, 1) for i in found}
                volts = {i: bus.read(i, 144, 2) for i in found}
                if any(v is None for v in errs.values()):
                    raise IOError(f"servo stopped answering {errs}")
                bad = {i: e for i, e in errs.items() if e}
                if bad:
                    log("jaw: hardware alarm", bad, "volts x0.1", volts, "- rebooting servos")
                    for i in bad:
                        bus.s.write(packet(i, 0x08)); time.sleep(0.5)
                    found = setup(bus); last_ticks = None
                write_status({"ok": True, "servos": found, "deg": round(deg, 1), "mode": why,
                              "volts": {i: (v or 0) / 10 for i, v in volts.items()}, "t": now})
        except Exception as e:
            log("jaw: lost the servos:", e)
            torque_off(bus); bus.close(); bus = None
            time.sleep(2)
            continue
        time.sleep(1 / HZ)
    if bus:
        torque_off(bus); bus.close()
    write_status({"ok": False, "why": "stopped", "t": time.time()})
    log("jaw: stopped, torque off")


if __name__ == "__main__":
    run(test="--test" in sys.argv)
