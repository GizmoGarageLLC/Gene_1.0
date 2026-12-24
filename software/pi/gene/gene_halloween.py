"""Halloween mode (2026-10-13, asked in the web panel: "a halloween mode where you give the scary eyes and do a lion growl
and roar when someone walks by").

"Turn on Halloween mode" / "Halloween mode off" / "is Halloween mode on?" by voice, or the web panel's button. While it is
on, gene_client's halloween_watch looks at what the eye cameras' YOLO sees (gene_cameras.Seer, every LOOK_EVERY s then): when a
person turns up after nobody was there for AWAY seconds, Gene's eyes go scary and he growls then roars (a lion clip from
myinstants.com, cached in state/sounds/halloween/, loud). Not again for COOLDOWN seconds. The mode is kept in
state/halloween.json, so it survives a restart.
Since 2026-10-13 (asked in the web panel: "keep it in halloween mode unless told otherwise and every 5 seconds check if
someone is looking at it or walking by") the mode is ON unless it was turned off (no state file = on), and the cameras look
every LOOK_EVERY (5) s while it is on. Anyone in view counts - standing there looking at Gene or walking past (YOLO only
sees "person", not where they look). Stdlib only: gene_teleop (system python) imports it too.
Since 2026-10-13 (asked in the web panel: "every 2 seconds instead of 5 now and also make it a lot more punchy and spook the
person full vol") the cameras look every 2 s, the scare is a jump scare (no lead-in silence, a short snarl straight into the
roar at its peak, compressed and limited hot) and it plays at full volume (gene_volume style "max"), whatever his regular level.
"""
import json, os, re, subprocess, threading, time, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
STATE = os.path.join(HERE, "state", "halloween.json")
CACHE = os.path.join(HERE, "state", "sounds", "halloween")
SCARE = os.path.join(CACHE, "jump-scare.wav")     # was growl-roar.wav (slow 0.65 s silent lead-in)
# picked by ear-free checks (length, where the sound is): a ~2 s growl, then a short, loud roar
CLIPS = ["https://www.myinstants.com/media/sounds/lion-growls.mp3",
         "https://www.myinstants.com/media/sounds/lion-roaring-sound.mp3"]
UA = "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36"
LOOK_EVERY = 2.0    # s between camera looks while the mode is on (5 -> 2, asked 2026-10-13)
AWAY = 6.0          # s with nobody seen before a person counts as someone new (> 2 looks, so one missed look isn't "away")
COOLDOWN = 20.0     # s between scares
SCARY_FOR = 8.0     # s the scary eyes stay

HALLOWEEN = r"(?:hall?ow[e']*en|hallow\s*e'?en|holloween|halloweem)"
MODE = re.compile(HALLOWEEN + r"\s+mode", re.I)
OFF = re.compile(r"\b(?:off|stop|end|disable|deactivate|quit|exit|leave|cancel|no\s+more|out\s+of|over|enough)\b", re.I)
QUESTION = re.compile(r"^\W*(?:(?:gene|hey|so|and)\W+)*(?:is|are|what'?s|what|how|do|does|did|have|has|why|when)\b|\?\s*$", re.I)
REQUEST = re.compile(r"\b(?:can|could|would|will)\s+you\b|\bplease\b|\b(?:turn|switch|put|go|get|start|enable|activate|"
                     r"begin|enter|into|on)\b", re.I)


def wants(heard):
    """"on" / "off" / "ask" if `heard` is about Halloween mode, else None.
    "Can you turn on Halloween mode?" is a request; "what is Halloween mode?" / "is Halloween mode on?" a question."""
    if not MODE.search(heard):
        return None
    if QUESTION.search(heard) and not re.search(r"\b(?:can|could|would|will)\s+you\b", heard, re.I):
        return "ask"
    if OFF.search(heard):
        return "off"
    return "on" if REQUEST.search(heard) or MODE.fullmatch(heard.strip(" .!")) else "ask"


def on():
    """On unless told otherwise: no (readable) state file means on."""
    try:
        with open(STATE) as f:
            return bool(json.load(f).get("on", True))
    except (OSError, ValueError):
        return True


def set_on(want):
    os.makedirs(os.path.dirname(STATE), exist_ok=True)
    tmp = f"{STATE}.{os.getpid()}.{threading.get_ident()}.tmp"
    with open(tmp, "w") as f:
        json.dump({"on": bool(want), "t": time.time()}, f)
    os.replace(tmp, STATE)


def scare_clip():
    """The growl-then-roar wav (made once from the myinstants clips); None if it can't be had."""
    if os.path.exists(SCARE):
        return SCARE
    os.makedirs(CACHE, exist_ok=True)
    parts = []
    for url in CLIPS:
        path = os.path.join(CACHE, os.path.basename(url))
        if not os.path.exists(path):
            data = urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": UA}), timeout=20).read()
            tmp = f"{path}.{os.getpid()}.{threading.get_ident()}.tmp"
            with open(tmp, "wb") as f:
                f.write(data)
            os.replace(tmp, path)
        parts.append(path)
    # a jump scare: the growl's loudest 0.7 s (its first 0.65 s are silence) slammed straight into the roar from its peak
    # (its 0.4 s build-up cut), bass pushed, squashed with a fast compressor and limited hot so it hits all at once
    tmp = f"{SCARE}.{os.getpid()}.{threading.get_ident()}.tmp.wav"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", parts[0], "-i", parts[1], "-filter_complex",
                    "[0]atrim=0.68:1.4,asetpts=N/SR/TB,afade=t=out:st=0.62:d=0.08,aresample=48000,"
                    "aformat=channel_layouts=stereo[g];"
                    "[1]atrim=0.38,asetpts=N/SR/TB,afade=t=out:st=2.3:d=0.4,aresample=48000,aformat=channel_layouts=stereo[r];"
                    "[g][r]concat=n=2:v=0:a=1,bass=g=6:f=110,acompressor=threshold=-24dB:ratio=8:attack=2:release=120:makeup=4,"
                    "loudnorm=I=-8:TP=-0.3:LRA=4,alimiter=limit=0.97:attack=1:release=50", tmp], check=True, timeout=60)
    os.replace(tmp, SCARE)
    return SCARE


def answer(what):
    """What Gene says for a Halloween mode command (said exactly)."""
    if what == "ask":
        return ("Halloween mode is on: when someone walks past, I give them scary eyes and a lion roar." if on() else
                "Halloween mode is off. Say turn on Halloween mode, and I'll growl and roar at anyone who walks past.")
    set_on(what == "on")
    if what == "on":
        return "Halloween mode is on. Anyone who walks past is getting scary eyes and a lion roar."
    return "Okay, Halloween mode is off. No more scaring people."


class Spotter:
    """Decides, from what the cameras see each look, when someone new has walked up."""

    def __init__(self):
        self.last_seen = 0.0        # when a person was last in view
        self.last_scare = 0.0
        self.armed = False          # set after the first look, so whoever is there when it starts isn't roared at

    def update(self, person, now=None):
        """person: is someone in view now. Returns True when Gene should scare them."""
        now = time.time() if now is None else now
        if not self.armed:
            self.armed = True
            self.last_seen = now if person else 0.0
            return False
        if not person:
            return False
        new = now - self.last_seen > AWAY
        self.last_seen = now
        if new and now - self.last_scare > COOLDOWN:
            self.last_scare = now
            return True
        return False


if __name__ == "__main__":
    print(scare_clip())
