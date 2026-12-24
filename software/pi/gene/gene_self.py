"""Gene's self-regulation (2026-12-19, asked by Joshua: "have Gene be as close to AGI and self regulating as possible
with the tools and upgrades he has"). Runs as its own unit, gene-self.service, so it keeps watching when gene.service
itself is down.

Three loops:
  - Vitals (every CHECK s): temperature and throttling, memory, disk, load, each of Gene's services, eye boards,
    cameras, mic, Wi-Fi and the internet, errors in his log. Written to state/self.json, which gene_client reads so
    Gene always knows how he is (status line) and his `self_check` tool can report it.
  - Healing: routine fixes without asking anyone - restart a Gene service that is down (at most HEAL_MAX times an
    hour each, then it stops trying and says so), clear his song/sound caches when the disk fills up. Every action
    is logged to state/self.log. gene.service crashing is left to gene-repair.service (Claude Code), and code
    problems to the nightly gene-review.timer; this never edits code.
  - Thoughts (also asked by Joshua: "think based on the current situation and talk when it is beneficial, very
    conversational and natural"): every TICK s it looks at the situation (who the cameras see, how long since anyone
    talked). Someone arriving after a while, or a long quiet with someone in view, or every THINK s a quiet check-in
    with himself, makes Claude think as Gene (his own personality prompt, with a camera picture for the first two)
    about his vitals, his agenda (state/agenda.json, his own notes and goals, kept with the `agenda` tool) and the
    recent conversation. It decides whether to say something - a greeting, picking a conversation back up, a
    follow-up, a remark, a real problem - with an eye face, adds agenda notes, and may note an upgrade idea (only
    ever suggested; he asks before doing it). He never butts into a conversation (nothing within 60 s of the last
    exchange), never talks to an empty room, and has gaps between remarks (GAP_ANY, GAP). What he says goes through
    gene_client's announcer, and the next thing heard is answered knowing he said it.

Run: ./venv/bin/python gene_self.py            (the service)
     ./venv/bin/python gene_self.py check      (print vitals once)
     ./venv/bin/python gene_self.py think      (one inner thought now, printed, nothing said)
"""
import glob, json, os, re, shutil, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
STATE = os.path.join(HERE, "state")
SELF = os.path.join(STATE, "self.json")
LOG = os.path.join(STATE, "self.log")
AGENDA = os.path.join(STATE, "agenda.json")
ANNOUNCE = os.path.join(STATE, "announce.txt")
HISTORY = os.path.join(STATE, "history.json")
CLIENT_LOG = os.path.join(STATE, "gene_client.log")
RUN = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"

CHECK = 60                  # s between vitals checks
THINK = 20 * 60             # s between inner thoughts
HEAL_MAX = 3                # restarts of one service per hour before giving up on it
SERVICES = ("gene", "gene-eyes", "gene-ears", "gene-cameras", "gene-stt", "gene-jaw", "gene-teleop")
OPTIONAL = {"gene-jaw", "gene-teleop"}          # down is not a problem if Joshua stopped them (the jaw panel replaces gene-jaw)
CACHES = [os.path.join(STATE, "music"), os.path.join(STATE, "sounds")]
LOGS = {"conversation": CLIENT_LOG, "eyes": os.path.join(STATE, "eyes.log"), "jaw": os.path.join(STATE, "jaw.log"),
        "self": LOG, "upgrades": os.path.join(STATE, "upgrades.jsonl")}
AGENDA_MAX = 30


def log(*a):
    line = time.strftime("%Y-%m-%d %H:%M:%S ") + " ".join(str(x) for x in a)
    print(line, flush=True)
    try:
        with open(LOG, "a") as f:
            f.write(line + "\n")
        if os.path.getsize(LOG) > 2_000_000:
            os.replace(LOG, LOG + ".1")
    except OSError:
        pass


def _read(path, default=None):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def _write(path, d):
    tmp = f"{path}.{os.getpid()}.{threading.get_ident()}.tmp"
    with open(tmp, "w") as f:
        json.dump(d, f, indent=1)
    os.replace(tmp, path)


def _sh(*cmd, timeout=10):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout).stdout.strip()
    except Exception as e:
        return f"error: {e}"


# ---- vitals

def _temp():
    try:
        return int(open("/sys/class/thermal/thermal_zone0/temp").read()) / 1000
    except (OSError, ValueError):
        return None


def _throttled():
    out = _sh("vcgencmd", "get_throttled")
    m = re.search(r"0x([0-9a-f]+)", out)
    if not m:
        return None
    v = int(m.group(1), 16)
    now = [n for bit, n in ((0, "under-voltage"), (1, "frequency capped"), (2, "throttled"), (3, "soft temp limit")) if v >> bit & 1]
    past = [n for bit, n in ((16, "under-voltage"), (17, "frequency capped"), (18, "throttled"), (19, "soft temp limit")) if v >> bit & 1]
    return {"now": now, "since_boot": past}


def _mem():
    d = {}
    for line in open("/proc/meminfo"):
        k, v = line.split(":", 1)
        d[k] = int(v.split()[0]) // 1024
    return {"total_mb": d["MemTotal"], "available_mb": d["MemAvailable"], "swap_used_mb": d["SwapTotal"] - d["SwapFree"]}


def _fresh(path, max_age):
    try:
        return time.time() - os.path.getmtime(path) <= max_age
    except OSError:
        return False


def _errors(minutes=30):
    """Error lines in Gene's conversation log from the last `minutes`."""
    try:
        with open(CLIENT_LOG, "rb") as f:
            f.seek(max(0, os.path.getsize(CLIENT_LOG) - 200_000))
            lines = f.read().decode(errors="replace").splitlines()
    except OSError:
        return []
    cutoff = time.strftime("%H:%M:%S", time.localtime(time.time() - minutes * 60))
    wrap = cutoff > time.strftime("%H:%M:%S")       # the window crosses midnight: keep it simple, take them all
    out = []
    for l in lines:     # gene_client logs its own failures as "HH:MM:SS <thing> error: ..."
        if re.match(r"\d\d:\d\d:\d\d ", l) and re.search(r"\b\w+ error:|Traceback|stopped mid-reply", l) \
                and not l[9:].startswith("("):
            if wrap or l[:8] >= cutoff:
                out.append(l[:200])
    return out[-8:]


def vitals():
    v = {"t": time.time(), "time": time.strftime("%Y-%m-%d %H:%M:%S")}
    v["temp_c"] = _temp()
    v["throttled"] = _throttled()
    v["memory"] = _mem()
    du = shutil.disk_usage("/")
    v["disk"] = {"used_pct": round(100 * du.used / du.total, 1), "free_gb": round(du.free / 1e9, 1)}
    v["load"] = [round(x, 2) for x in os.getloadavg()]
    v["uptime_h"] = round(float(open("/proc/uptime").read().split()[0]) / 3600, 1)
    v["services"] = {s: _sh("systemctl", "--user", "is-active", s) for s in SERVICES}
    boards = _read(os.path.join(RUN, "gene-eye-boards.json"), {})
    v["eye_boards"] = {"sides": boards.get("sides", []), "fresh": _fresh(os.path.join(RUN, "gene-eye-boards.json"), 15),
                       "level": {s: {k: x.get(k) for k in ("on", "cal", "roll")} for s, st in (boards.get("status") or {}).items()
                                 if isinstance(st, dict) and (x := st.get("level"))}}
    cams = glob.glob(os.path.join(RUN, "gene-camera", "cam*.npy"))
    v["cameras"] = sorted(os.path.basename(c)[:-4] for c in cams if _fresh(c, 10))
    v["mic_live"] = _fresh(os.path.join(STATE, "ears.json"), 5) and bool((_read(os.path.join(STATE, "ears.json"), {}) or {}).get("live"))
    wifi = _sh("nmcli", "-t", "-f", "ACTIVE,SSID,SIGNAL", "dev", "wifi")
    act = [l.split(":") for l in wifi.splitlines() if l.startswith("yes:")]
    v["wifi"] = {"ssid": act[0][1], "signal": int(act[0][2])} if act and len(act[0]) >= 3 and act[0][2].isdigit() else None
    v["internet"] = _sh("bash", "-c", "timeout 3 bash -c '</dev/tcp/api.anthropic.com/443' && echo yes || echo no") == "yes"
    v["recent_errors"] = _errors()
    hist = _read(HISTORY, {}) or {}
    v["last_talk_s"] = round(time.time() - hist.get("time", 0)) if hist.get("time") else None
    v["concerns"] = concerns(v)
    return v


def concerns(v):
    c = []
    if v["temp_c"] and v["temp_c"] >= 75:
        c.append(f"running hot: {v['temp_c']:.0f} C")
    if v["throttled"] and v["throttled"]["now"]:
        c.append("power/heat trouble now: " + ", ".join(v["throttled"]["now"]))
    if v["memory"]["available_mb"] < 600:
        c.append(f"low on memory: {v['memory']['available_mb']} MB free")
    if v["disk"]["used_pct"] > 90:
        c.append(f"disk {v['disk']['used_pct']}% full")
    for s, st in v["services"].items():
        if st != "active" and s not in OPTIONAL:
            c.append(f"{s} is {st}")
    if v["services"].get("gene-eyes") == "active" and len(v["eye_boards"]["sides"]) < 2:
        c.append(f"only {len(v['eye_boards']['sides'])} eye screen(s) working")
    if v["services"].get("gene-cameras") == "active" and len(v["cameras"]) < 2:
        c.append(f"only {len(v['cameras'])} camera(s) giving pictures")
    if v["services"].get("gene-ears") == "active" and not v["mic_live"]:
        c.append("eye mics not streaming")
    if not v["internet"]:
        c.append("no internet (Claude unreachable)")
    if v["wifi"] and v["wifi"]["signal"] < 35:
        c.append(f"weak Wi-Fi ({v['wifi']['signal']}%)")
    if len(v["recent_errors"]) >= 3:
        c.append(f"{len(v['recent_errors'])} errors in my log in the last half hour")
    return c


def summary(v=None):
    """A short spoken-style summary of how Gene is, for his self_check tool."""
    v = v or _read(SELF, {}).get("vitals") or vitals()
    up = [s for s, st in v["services"].items() if st == "active"]
    parts = [f"CPU {v['temp_c']:.0f} C" if v.get("temp_c") else "",
             f"{v['memory']['available_mb']} MB memory free", f"disk {v['disk']['used_pct']}% used",
             f"load {v['load'][0]}", f"up {v['uptime_h']} hours",
             f"services running: {', '.join(up)}" + (f"; not running: {', '.join(s for s in v['services'] if s not in up)}"
                                                     if len(up) < len(v["services"]) else ""),
             f"eye screens: {', '.join(v['eye_boards']['sides']) or 'none'}", f"cameras giving pictures: {len(v['cameras'])}",
             "mics streaming" if v["mic_live"] else "mics not streaming",
             f"Wi-Fi {v['wifi']['ssid']} at {v['wifi']['signal']}%" if v.get("wifi") else "no Wi-Fi",
             "internet ok" if v["internet"] else "no internet"]
    if v["throttled"] and v["throttled"]["since_boot"]:
        parts.append("since boot there was: " + ", ".join(v["throttled"]["since_boot"]))
    s = "; ".join(p for p in parts if p)
    s += ". Concerns: " + "; ".join(v["concerns"]) if v["concerns"] else ". No concerns."
    acts = (_read(SELF, {}) or {}).get("actions", [])[-3:]
    if acts:
        s += " Recent self-repairs: " + "; ".join(f"{a['time']} {a['what']}" for a in acts)
    return s


def concerns_line():
    """For gene_client's status line: "" when all is well (so it costs nothing), else his current concerns."""
    d = _read(SELF, {}) or {}
    v = d.get("vitals")
    if not v or time.time() - v.get("t", 0) > 5 * CHECK or not v.get("concerns"):
        return ""
    return "self-check concerns: " + "; ".join(v["concerns"])


# ---- healing

_restarts = {}      # service -> [times]


def restart(service, why="asked"):
    if service not in SERVICES:
        return f"{service} isn't one of my services ({', '.join(SERVICES)})"
    if service == "gene":
        # restarting the conversation from inside the conversation would cut him off mid-sentence: later, from here
        subprocess.Popen(["bash", "-c", "sleep 8; systemctl --user restart gene"], start_new_session=True)
        _act(f"restart gene ({why})")
        return "restarting my conversation service in a few seconds; I'll be back in about 20 seconds"
    subprocess.run(["systemctl", "--user", "reset-failed", service], capture_output=True)
    r = subprocess.run(["systemctl", "--user", "restart", service], capture_output=True, text=True, timeout=60)
    time.sleep(3)
    st = _sh("systemctl", "--user", "is-active", service)
    _act(f"restarted {service} ({why}): {st}")
    return f"restarted {service}: it is {st} now" + (f" ({r.stderr.strip()[:120]})" if r.returncode else "")


def clear_caches():
    freed = 0
    for d in CACHES:
        for p in glob.glob(os.path.join(d, "*")):
            if os.path.isfile(p) and time.time() - os.path.getmtime(p) > 3600:
                freed += os.path.getsize(p); os.unlink(p)
    _act(f"cleared song and sound caches ({freed / 1e6:.0f} MB)")
    return f"cleared {freed / 1e6:.0f} MB of old songs and sounds"


def _act(what):
    log("action:", what)
    d = _read(SELF, {}) or {}
    d.setdefault("actions", []).append({"t": time.time(), "time": time.strftime("%H:%M"), "what": what})
    d["actions"] = d["actions"][-20:]
    _write(SELF, d)


def heal(v):
    now = time.time()
    for s, st in v["services"].items():
        if st == "active" or s in OPTIONAL or s == "gene":     # gene itself: gene-repair.service (OnFailure)
            continue
        if st in ("activating", "reloading"):
            continue
        times = [t for t in _restarts.get(s, []) if now - t < 3600]
        if len(times) >= HEAL_MAX:
            if len(times) == HEAL_MAX:
                times.append(now + 1e9)     # said once
                say(f"Heads up, my {s.replace('gene-', '')} service keeps failing, even after I restarted it three times. "
                    "It needs a proper look.")
                _act(f"gave up restarting {s}")
            _restarts[s] = times
            continue
        _restarts[s] = times + [now]
        restart(s, "it was " + st)
    if v["disk"]["used_pct"] > 90:
        clear_caches()


def say(text):
    """Gene says this when he's not talking (gene_client's announcer)."""
    try:
        with open(ANNOUNCE, "a") as f:
            f.write(text.strip() + "\n")
    except OSError:
        pass


# ---- agenda: Gene's own goals and notes

def agenda():
    return _read(AGENDA, []) or []


def agenda_do(action, text="", item=None):
    a = agenda()
    if action == "add":
        if not text.strip():
            return "nothing to add"
        a.append({"id": max([x["id"] for x in a] + [0]) + 1, "text": text.strip()[:300], "added": time.strftime("%Y-%m-%d %H:%M"), "done": False})
        a = a[-AGENDA_MAX:]
        _write(AGENDA, a)
        return f"added to my agenda as item {a[-1]['id']}"
    if action in ("done", "remove"):
        hit = [x for x in a if x["id"] == item] if item else [x for x in a if text and text.lower() in x["text"].lower()]
        if not hit:
            return "no such agenda item"
        for x in hit:
            if action == "done":
                x["done"] = True; x["finished"] = time.strftime("%Y-%m-%d %H:%M")
            else:
                a.remove(x)
        _write(AGENDA, a)
        return f"{'marked done' if action == 'done' else 'removed'}: " + "; ".join(x["text"] for x in hit)
    open_ = [x for x in a if not x["done"]]
    if not open_:
        return "my agenda is empty"
    return "my agenda: " + " ".join(f"({x['id']}) {x['text']}" for x in open_)


# ---- logs

def read_log(name, lines=30, grep=""):
    path = LOGS.get(name)
    if not path:
        return f"no log called {name}; I have: {', '.join(LOGS)}"
    try:
        with open(path, "rb") as f:
            f.seek(max(0, os.path.getsize(path) - 300_000))
            got = f.read().decode(errors="replace").splitlines()
    except OSError as e:
        return f"can't read it: {e}"
    if grep:
        got = [l for l in got if grep.lower() in l.lower()]
    got = got[-max(1, min(int(lines), 80)):]
    return "\n".join(l[:240] for l in got) or "(nothing matching)"


# ---- inner thought: the situation, and whether to say anything

SEEN = os.path.join(RUN, "gene-seen.json")      # gene_cameras.Seer: what the cameras see, every 2 s
TICK = 5                    # s between looks at the situation
ARRIVE_GAP = 5 * 60         # s without anyone in view before someone showing up counts as arriving
GAP_ANY = 8 * 60            # s: at least this between any two things he says on his own
GAP = {"arrival": 10 * 60, "quiet": 30 * 60, "reflect": 45 * 60}     # ...and this per kind of moment
QUIET_CHAT = 12 * 60        # s of silence with someone in view before he might start a conversation

THINK_PROMPT = """(inner thought - nobody has said anything to you just now; this is you thinking to yourself)

What just happened: {why}

The situation: it is {now}. {seen}{talk}
How your body is: {vitals}
Your agenda (your own notes and goals): {agenda}
Your recent self-repairs: {actions}
What you said on your own lately: {said}

The recent conversation (oldest first):
{history}

Decide, like a thoughtful person would, whether to say something out loud right now. Speak only when it is natural
and adds something: greeting someone who just came in (by name only if you're sure who it is), picking a conversation
back up, following up on something from your agenda or the conversation, a genuinely interesting or funny remark about
what you see, or telling them about a real problem with yourself that needs a human. Be warm, casual and brief - one or
two short spoken sentences, like a friend in the room, never a robot announcing things, never the same thing you said
lately. If you're unsure, stay quiet: often silence is right. Also keep your agenda: notes or goals worth remembering
(a follow-up you promised, something to ask about, a problem you noticed), ids of items that are done, and - only if
you clearly lack an ability people need or something in you is broken in a way code could fix - one upgrade idea
that you'd suggest (you never do it without asking).

Reply with: say ("" to stay quiet), face (an eye face for it: neutral, happy, sad, angry, surprised, sleepy, love),
agenda_add, agenda_done, upgrade_idea ("" if none)."""
THINK_SCHEMA = {"type": "object", "properties": {
    "say": {"type": "string"}, "face": {"type": "string"},
    "agenda_add": {"type": "array", "items": {"type": "string"}},
    "agenda_done": {"type": "array", "items": {"type": "integer"}},
    "upgrade_idea": {"type": "string"}}, "required": ["say", "face", "agenda_add", "agenda_done", "upgrade_idea"]}
WHY = {"arrival": "someone just came into view of your cameras, after nobody was around for a while (picture attached)",
       "quiet": "it's been quiet for a while, and someone is in view (picture attached)",
       "reflect": "a quiet moment to check in with yourself",
       "test": "a test thought (say what you'd say, it won't be spoken)"}
_presence = {"seen": 0.0, "since": 0.0, "here": False}
_thought_at = {}            # kind of moment -> when he last thought about one (a "nothing to say" counts too)
RETHINK = {"arrival": 3 * 60, "quiet": 10 * 60}


def situation():
    """(people in view now, labels by eye, s since anyone was last in view)."""
    d = _read(SEEN, {}) or {}
    if time.time() - d.get("t", 0) > 15:
        return None, {}, None
    seen = {k: v for k, v in (d.get("seen") or {}).items()}
    people = max([sum(1 for l in v if l == "person") for v in seen.values() if v] + [0])
    return people, seen, d.get("t")


def _seen_line(seen):
    import gene_cameras
    if not seen:
        return "Your cameras aren't giving pictures right now. "
    return "Your cameras see: " + gene_cameras.describe({int(k): v for k, v in seen.items()}) + ". "


def _picture():
    import gene_cameras, gene_vision
    got = gene_cameras.frames()
    if not got:
        return None
    n, f = max(got.items(), key=lambda kv: float(kv[1].mean()))       # the better-lit eye
    return gene_vision.png(f)


def think(why="reflect", speak=True, picture=False):
    sys.path.insert(0, HERE)
    import base64, gene_brain
    d = _read(SELF, {}) or {}
    v = d.get("vitals") or vitals()
    hist = (_read(HISTORY, {}) or {}).get("history", [])[-12:]
    people, seen, _ = situation()
    talk = v.get("last_talk_s")
    prompt = THINK_PROMPT.format(
        why=WHY.get(why, why), now=time.strftime("%A %B %d, %I:%M %p").replace(" 0", " "),
        seen=_seen_line(seen) if seen else "Your cameras aren't giving pictures right now. ",
        talk=(f"Someone last talked to you {talk // 60} minutes ago." if talk is not None and talk < 6 * 3600
              else "Nobody has talked to you for hours."),
        vitals=summary(v), agenda=agenda_do("list"),
        actions="; ".join(f"{a['time']} {a['what']}" for a in d.get("actions", [])[-5:]) or "none",
        said="; ".join(f"{s['time']} {s['text']}" for s in d.get("said", [])[-5:]) or "nothing",
        history="\n".join(f"{m['role']}: {m['content'][:300]}" for m in hist) or "(none)")
    content = prompt
    if picture and (png := _picture()):
        content = [{"type": "image", "source": {"type": "base64", "media_type": "image/png",
                                                "data": base64.standard_b64encode(png).decode()}},
                   {"type": "text", "text": prompt}]
    out = json.loads(gene_brain.complete([{"role": "user", "content": content}], schema=THINK_SCHEMA,
                                         max_tokens=4000, timeout=90, order=("claude",)))
    for t in out.get("agenda_add", [])[:2]:
        log("thought: agenda +", t); agenda_do("add", t)
    for i in out.get("agenda_done", []):
        log("thought: agenda done", i); agenda_do("done", item=i)
    if idea := out.get("upgrade_idea", "").strip():
        if not any(idea.lower()[:40] in x["text"].lower() for x in agenda()):
            agenda_do("add", "Upgrade idea (ask before doing it): " + idea)
        log("thought: upgrade idea:", idea)
    said = re.sub(r"\[[^\]]*\]", "", out.get("say", "")).strip()
    d = _read(SELF, {}) or {}
    if said and speak and may_speak(why, d):
        log(f"thought ({why}): says:", said)
        try:
            import gene_eyes
            gene_eyes.show(out.get("face") or "neutral")
        except Exception:
            pass
        say(said)
        d.setdefault("said", []).append({"t": time.time(), "time": time.strftime("%H:%M"), "text": said, "why": why})
        d["said"] = d["said"][-10:]
    elif said:
        log(f"thought ({why}, kept to himself):", said)
    else:
        log(f"thought ({why}): nothing to say")
    d["thought"] = {"t": time.time(), "time": time.strftime("%H:%M"), "why": why, **out}
    _write(SELF, d)
    return out


def may_speak(why, d=None):
    d = d or _read(SELF, {}) or {}
    said = d.get("said", [])
    now = time.time()
    if said and now - said[-1]["t"] < GAP_ANY:
        return False
    if any(s.get("why") == why and now - s["t"] < GAP.get(why, GAP_ANY) for s in said):
        return False
    hist = _read(HISTORY, {}) or {}
    talk = now - hist.get("time", 0) if hist.get("time") else None
    if talk is not None and talk < 60:           # mid-conversation: he answers, he doesn't butt in
        return False
    if os.path.exists(os.path.join(STATE, "upgrade.lock")):
        return False
    if why == "reflect":                            # nobody in view and nobody talked lately: no talking to an empty room
        people, _, _ = situation()
        return bool(people) or (talk is not None and talk < 40 * 60)
    return True


def watch_situation():
    """Every TICK s: someone arriving, or a long quiet with someone there -> a thought (with a picture)."""
    people, _, t = situation()
    if people is None:
        return None
    now = time.time()
    p = _presence
    if people:
        arrived = not p["here"] and now - p["seen"] > ARRIVE_GAP
        if not p["here"]:
            p["since"] = now
        p["here"], p["seen"] = True, now
        if arrived and now - _thought_at.get("arrival", 0) > RETHINK["arrival"]:
            return "arrival"
        hist = _read(HISTORY, {}) or {}
        talk = now - hist.get("time", 0) if hist.get("time") else 1e9
        if (talk > QUIET_CHAT and now - p["since"] > 60 and now - _thought_at.get("quiet", 0) > RETHINK["quiet"]
                and may_speak("quiet")):
            return "quiet"
    elif p["here"] and now - p["seen"] > 20:     # gone for 20 s (a person can drop out of a frame or two)
        p["here"] = False
    return None


def main():
    log("gene-self started")
    _presence["seen"] = time.time()          # just started: whoever is there didn't just arrive
    next_check = 0.0
    next_think = time.time() + 5 * 60
    while True:
        now = time.time()
        if now >= next_check:
            next_check = now + CHECK
            try:
                v = vitals()
                d = _read(SELF, {}) or {}
                old = set((d.get("vitals") or {}).get("concerns", []))
                d["vitals"] = v
                _write(SELF, d)
                for c in set(v["concerns"]) - old:
                    log("concern:", c)
                for c in old - set(v["concerns"]):
                    log("resolved:", c)
                heal(v)
            except Exception as e:
                log("vitals error:", type(e).__name__, e)
        why = None
        try:
            why = watch_situation()
        except Exception as e:
            log("situation error:", type(e).__name__, e)
        if not why and now >= next_think:
            why = "reflect"
        if why:
            _thought_at[why] = time.time()
            if why == "reflect" or may_speak(why):
                try:
                    think(why, picture=why != "reflect")
                except Exception as e:
                    log("thought error:", type(e).__name__, e)
            if why == "reflect":
                next_think = time.time() + THINK
        time.sleep(TICK)


if __name__ == "__main__":
    if sys.argv[1:] == ["check"]:
        v = vitals(); print(json.dumps(v, indent=1)); print(summary(v))
    elif sys.argv[1:2] == ["think"]:
        why = sys.argv[2] if len(sys.argv) > 2 else "test"
        print(json.dumps(think(why, speak=False, picture=why != "reflect"), indent=1))
    else:
        main()
