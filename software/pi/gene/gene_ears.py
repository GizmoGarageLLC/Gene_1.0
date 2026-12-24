"""Gene's ears. Both eye boards stream their two front mics here (gene_eyes_amoled.py forwards each {"a":..} frame
over a Unix datagram socket). This process does two jobs:

  1. DIRECTION  - from the level difference between the left-eye and right-eye mics, which way a sound is (so Gene can
                  look toward whoever's talking). Written to state/sound_dir.json.
  2. HEARING    - mixes the eyes down to one 16 kHz mono stream and serves it on a Unix stream socket (state/ears.sock)
                  for gene_client to record, exactly like a microphone. If the eyes go quiet/absent it falls back to a
                  real USB mic (PipeWire default source) if one is plugged in. Liveness in state/ears.json.

gene_client reads ears.sock through gene_mic_source.py when state/ears.json says a source is live, so with the eyes
plugged in Gene needs no USB mic at all; unplug the eyes and he uses the USB mic; stop this process and he falls all
the way back to recording the PipeWire default himself. Run with -v for a live L|R direction meter.

Run:  ~/gene/venv/bin/python gene_ears.py [-v]
"""
import base64, json, os, socket, subprocess, sys, threading, time
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
STATE = os.path.join(HERE, "state")
DIR_OUT = os.path.join(STATE, "sound_dir.json")
LIVE = os.path.join(STATE, "ears.json")                 # {"live":bool,"source":"eyes|usb|none","t":..}
IN_SOCK = f"{os.environ.get('XDG_RUNTIME_DIR', '/run/user/%d' % os.getuid())}/gene_ears.sock"  # datagram from eyes
PCM_SOCK = os.path.join(STATE, "ears.sock")             # stream to gene_client
VERBOSE = "-v" in sys.argv

SR = 16000
FRESH = 0.25           # s: a side counts as "present" if a frame arrived this recently
EYES_GONE = 1.0        # s with no eye audio before falling back to USB
ALPHA = 0.35           # DOA level smoothing
GATE = 120.0           # RMS above the floor to call it "sound"
NOISE_A = 0.02

clients = set()
pending = {}                 # client -> unsent rest of a partly sent chunk
clients_lock = threading.Lock()


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def broadcast(pcm_bytes):
    """Send one mono-16k s16 chunk to every connected recorder without ever blocking. gene_client stops reading while
    Gene thinks and talks (his mic is muted then); a blocking send stalled this whole loop once the buffers filled
    (~4 s), ears.json went stale and Gene announced his mic was gone, then found again (fixed 2026-12-13). Now a
    recorder that isn't reading just misses those chunks. A partly sent chunk keeps its rest in `pending`, sent
    first next time, so the s16 samples never go out of alignment."""
    with clients_lock:
        dead = []
        for c in clients:
            buf = pending.get(c, b"")
            try:
                if buf:
                    buf = buf[c.send(buf):]
                if not buf:
                    buf = pcm_bytes[c.send(pcm_bytes):]
            except BlockingIOError:
                pass                      # not reading right now: drop this chunk for it
            except (BrokenPipeError, ConnectionResetError, OSError):
                dead.append(c); continue
            pending[c] = buf
        for c in dead:
            clients.discard(c); pending.pop(c, None)
            try:
                c.close()
            except OSError:
                pass


def serve_pcm():
    """Accept recorders on the stream socket (gene_client via gene_mic_source.py)."""
    if os.path.exists(PCM_SOCK):
        os.unlink(PCM_SOCK)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(PCM_SOCK)
    os.chmod(PCM_SOCK, 0o666)
    srv.listen(4)
    log(f"serving Gene's mic on {PCM_SOCK}")
    while True:
        try:
            c, _ = srv.accept()
        except OSError:
            continue
        c.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 65536)
        c.setblocking(False)            # broadcast() must never wait on a recorder
        with clients_lock:
            clients.add(c)
        log(f"recorder connected ({len(clients)} now)")


def usb_source_id():
    """PipeWire default source node id if it's a real input (an actual USB/analog mic), else None."""
    try:
        out = subprocess.run(["wpctl", "inspect", "@DEFAULT_AUDIO_SOURCE@"],
                             capture_output=True, text=True, timeout=4).stdout
    except Exception:
        return None
    return '@DEFAULT_AUDIO_SOURCE@' if 'media.class = "Audio/Source"' in out else None


class UsbReader:
    """Reads the PipeWire default source (a plugged-in USB mic) and broadcasts it, only while the eyes are gone."""
    def __init__(self):
        self.p = None

    def running(self):
        return self.p is not None

    def start(self):
        if self.p:
            return
        self.p = subprocess.Popen(
            ["pw-cat", "--record", "--raw", "--rate", str(SR), "--channels", "1", "--format", "s16",
             "--target", "@DEFAULT_AUDIO_SOURCE@", "-"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        threading.Thread(target=self._pump, args=(self.p,), daemon=True).start()
        log("USB mic fallback: streaming the default source")

    def _pump(self, p):
        n = SR * 2 * 20 // 1000          # 20 ms of s16 mono
        while p.poll() is None and self.p is p:
            b = p.stdout.read(n)
            if not b:
                break
            broadcast(b)

    def stop(self):
        if self.p:
            self.p.kill()
            self.p = None
            log("USB mic fallback: stopped (eyes are back)")


def main():
    if os.path.exists(IN_SOCK):
        os.unlink(IN_SOCK)
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    s.bind(IN_SOCK)
    os.chmod(IN_SOCK, 0o666)
    s.settimeout(0.2)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
    log(f"listening for eye audio on {IN_SOCK}")
    threading.Thread(target=serve_pcm, daemon=True).start()

    eL = eR = 0.0
    nL = nR = 50.0
    last = {"l": None, "r": None}          # most recent mono frame per eye (np int16)
    seen = {"l": 0.0, "r": 0.0}
    usb = UsbReader()
    last_live = last_meter = 0.0
    src = "none"

    while True:
        try:
            data = s.recv(1 << 16)
        except socket.timeout:
            data = None
        now = time.time()

        if data and len(data) > 1:
            side = chr(data[0])
            if side in ("l", "r"):
                try:
                    d = json.loads(data[1:])
                    pcm = np.frombuffer(base64.b64decode(d["a"]), dtype="<i2")
                except Exception:
                    pcm = None
                if pcm is not None and pcm.size >= 2:
                    mono = ((pcm[0::2].astype(np.int32) + pcm[1::2].astype(np.int32)) // 2).astype(np.int16)
                    last[side] = mono
                    seen[side] = now
                    rms = float(np.sqrt(np.mean(mono.astype(np.float32) ** 2)) if mono.size else 0.0)
                    if side == "l":
                        eL = (1 - ALPHA) * eL + ALPHA * rms
                        nL = nL + NOISE_A * (rms - nL) if rms < nL * 1.8 else nL
                    else:
                        eR = (1 - ALPHA) * eR + ALPHA * rms
                        nR = nR + NOISE_A * (rms - nR) if rms < nR * 1.8 else nR
                    # HEARING: clock the mono stream on the left eye (or the right if left is absent),
                    # mixing in the other eye when it's fresh. One emit per clock frame keeps it at 16 kHz.
                    lfresh = now - seen["l"] < FRESH
                    is_clock = (side == "l") or (not lfresh)
                    if is_clock and not usb.running():
                        other = last["r" if side == "l" else "l"]
                        o_fresh = now - seen["r" if side == "l" else "l"] < FRESH
                        if other is not None and o_fresh and other.size == mono.size:
                            mix = ((mono.astype(np.int32) + other.astype(np.int32)) // 2).astype("<i2")
                        else:
                            mix = mono.astype("<i2")
                        broadcast(mix.tobytes())

        have_l = now - seen["l"] < FRESH
        have_r = now - seen["r"] < FRESH
        eyes = have_l or have_r

        # ---- USB fallback: only when the eyes have been gone a while
        if eyes:
            if usb.running():
                usb.stop()
            src = "eyes"
        elif now - max(seen["l"], seen["r"]) > EYES_GONE:
            if usb_source_id():
                usb.start(); src = "usb"
            else:
                if usb.running():
                    usb.stop()
                src = "none"

        # ---- direction (hold the last direction through quiet gaps)
        loud = max(eL - nL, eR - nR)
        speaking = loud > GATE and eyes
        tot = eL + eR
        az = (eR - eL) / tot if (tot > 1 and have_l and have_r) else 0.0
        az = max(-1.0, min(1.0, az))
        direction = "right" if az > 0.2 else "left" if az < -0.2 else "center"

        if now - last_live > 0.2:
            last_live = now
            for path, obj in ((DIR_OUT, {"t": round(now, 3), "speaking": bool(speaking),
                                         "az": round(az, 3), "dir": direction if speaking else None,
                                         "left_rms": round(eL, 1), "right_rms": round(eR, 1),
                                         "eyes": {"left": have_l, "right": have_r}}),
                              (LIVE, {"t": round(now, 3), "live": src != "none", "source": src})):
                try:
                    with open(path + ".tmp", "w") as f:
                        json.dump(obj, f)
                    os.replace(path + ".tmp", path)
                except OSError:
                    pass

        if VERBOSE and now - last_meter > 0.15:
            last_meter = now
            def bar(v, n=20):
                k = int(min(1.0, v / 4000.0) * n)
                return "#" * k + "-" * (n - k)
            flags = ("L" if have_l else ".") + ("R" if have_r else ".")
            print(f"[{flags}|{src:4}] L {eL:6.0f} |{bar(eL)}  R {eR:6.0f} |{bar(eR)}  "
                  f"{'<<' if direction=='left' else '>>' if direction=='right' else '--'} {direction:6} "
                  f"{'SPEAKING' if speaking else ''}", flush=True)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
