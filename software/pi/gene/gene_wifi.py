"""Switching Wi-Fi networks by voice (2026-12-14, asked by voice: "upgrade yourself to switch Wi-Fi networks and then ask
me for the password and I'll tell you").

"Switch Wi-Fi networks" / "connect to the MapleHouse Wi-Fi" / "change your Wi-Fi to my hotspot" / "switch to a different
network" -> Gene asks WHICH network (naming the strongest ones nearby) unless one was named, matches the spoken name
against the networks in range and the ones NetworkManager already knows, then:
  - a known network (saved password) or an open one: he switches straight away;
  - otherwise he asks for the PASSWORD. The answer is never logged, kept in the chat history or remembered (gene_client
    checks `wants_password()` before it logs what it heard). Spoken passwords are turned into text (`candidates`):
    letter by letter if it sounds spelled out, else as heard and without spaces ("capital P a s s one two three") - each one tried in turn.
If it doesn't work he goes back to the network he was on (`nmcli con up`), deletes the profile he made, tells what he
heard spelled out and asks again (up to TRIES times). "Cancel" / "never mind" stops it; each question waits ASK_FOR s.
All switching runs through `sudo -n nmcli` (polkit refuses Gene's service, like udisks). The web panel's address
changes with the network - he says the new one.
"""
import difflib, re, subprocess, time

ASK_FOR = 90.0          # s to answer a question
TRIES = 3               # passwords asked for before giving up
WAIT = 30               # s nmcli waits for a connection

WIFI = r"(?:wi-?\s?fi|wifi|wireless|network|networks|hotspot|internet)"
WANT = re.compile(r"\b(?:switch|change|swap|move|connect|join|hop|get)\b(?:\W+\w+){0,4}?\W+" + WIFI + r"\b|"
                  r"\b(?:switch|change|swap)\s+(?:over\s+)?(?:wi-?\s?fi|wifi|networks?)\b|"
                  r"\b(?:connect|join)\s+(?:you\s+)?(?:to\s+)?(?:the\s+|my\s+|a\s+)?[\w' -]{1,40}?\s+" + WIFI + r"\b|"
                  r"\b(?:switch|connect|go)\s+(?:back\s+)?to\s+(?:the\s+|my\s+)?(?:home|phone|hotspot)\b", re.I)
NOT = re.compile(r"\b(?:what|which)\s+(?:wi-?\s?fi|wifi|network)\s+are\s+you\b|\bhow\s+(?:do|can|would)\s+(?:i|we)\b|"
                 r"\bturn\s+(?:on|off)\b|\b(?:mic|microphone|screens?|eyes?|monitors?|music|song|volume|pin)\b", re.I)
CANCEL = re.compile(r"^\W*(?:(?:gene|okay|ok|no|oh)\W+)*(?:cancel|never\s*mind|stop|forget\s+it|don'?t|no|nope|"
                    r"stay(?:\s+on\s+this\s+one)?|leave\s+it)\b", re.I)
# "the MapleHouse one" / "connect to MapleHouse" -> "MapleHouse"
FILLER = re.compile(r"\b(?:gene|please|okay|ok|um+|uh+|so|can\s+you|could\s+you|switch|change|swap|connect|join|hop|move|"
                    r"get|go|back|over|yourself|you|your|me|us|onto|on|to|the|a|an|my|our|it'?s|its|it|called|named|"
                    r"one|wi-?\s?fi|wifi|wireless|networks?|internet|different|another|other|new|instead|now|"
                    r"i\s+want|let'?s|use|try|ssid|is|that)\b", re.I)

_state = None           # {"step": "name"|"password", "until", "ssid", "saved", "tries", "back"}


def _nm(*args, timeout=WAIT + 10, sudo=True):
    r = subprocess.run((["sudo", "-n"] if sudo else []) + ["nmcli", *args], capture_output=True, text=True,
                       timeout=timeout)
    return r.returncode, (r.stdout + r.stderr).strip()


def _fields(line):
    return [f.replace("\\:", ":") for f in re.split(r"(?<!\\):", line)]


def nearby():
    """[(ssid, signal %, security)] in range, strongest first, one per name."""
    _, out = _nm("-t", "-f", "SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", "auto", sudo=False, timeout=20)
    seen = {}
    for line in out.splitlines():
        f = _fields(line)
        if len(f) >= 3 and f[0] and f[1].isdigit() and int(f[1]) > seen.get(f[0], (-1,))[0]:
            seen[f[0]] = (int(f[1]), f[2])
    return sorted(((s, v[0], v[1]) for s, v in seen.items()), key=lambda x: -x[1])


def saved():
    """{ssid: profile name} of the Wi-Fi networks NetworkManager has a password for."""
    _, out = _nm("-t", "-f", "NAME,TYPE", "con", "show", sudo=False, timeout=10)
    got = {}
    for line in out.splitlines():
        f = _fields(line)
        if len(f) >= 2 and f[1] == "802-11-wireless":
            _, ssid = _nm("-g", "802-11-wireless.ssid", "con", "show", f[0], sudo=False, timeout=10)
            if ssid:
                got.setdefault(ssid, f[0])
    return got


def active():
    """(profile, ssid) of the Wi-Fi connection in use, or None."""
    _, out = _nm("-t", "-f", "NAME,TYPE", "con", "show", "--active", sudo=False, timeout=10)
    for line in out.splitlines():
        f = _fields(line)
        if len(f) >= 2 and f[1] == "802-11-wireless":
            _, ssid = _nm("-g", "802-11-wireless.ssid", "con", "show", f[0], sudo=False, timeout=10)
            return f[0], ssid
    return None


def _norm(s):
    s = re.sub(r"wi-?\s?fi", "wifi", s.lower())
    return re.sub(r"[^a-z0-9]", "", s)


def match(spoken, names):
    """The name in `names` that `spoken` most likely means, or None."""
    s = _norm(FILLER.sub(" ", spoken)) or _norm(spoken)
    if not s:
        return None
    if re.search(r"\b(?:hotspot|phone)\b", spoken, re.I):
        for n in names:
            if re.search(r"galaxy|iphone|phone|hotspot|android|pixel", n, re.I):
                return n
    best, score = None, 0.0
    for n in names:
        k = _norm(n)
        if not k:
            continue
        r = 1.0 if s == k else 0.9 if (s in k or k in s) and min(len(s), len(k)) >= 4 else \
            difflib.SequenceMatcher(None, s, k).ratio()
        if r > score or (r == score and best and len(n) < len(best)):
            best, score = n, r
    return best if score >= 0.6 else None


def wants(heard):
    return bool(WANT.search(heard)) and not NOT.search(heard)


def wants_password():
    return bool(_state and _state["step"] == "password" and time.time() < _state["until"])


def pending():
    if _state and time.time() > _state["until"]:
        _clear()
    return _state is not None


def _clear():
    global _state
    _state = None


def _list(names):
    names = list(names)
    return names[0] if len(names) == 1 else ", ".join(names[:-1]) + ", and " + names[-1]


def start(heard):
    """'switch Wi-Fi networks ...': returns (what to say, ssid to switch to now or None)."""
    global _state
    _state = None
    near = nearby()
    known = saved()
    cur = active()
    names = [n for n, _, _ in near] + [n for n in known if n not in {x[0] for x in near}]
    if re.search(r"\bback\b", heard, re.I) and re.search(r"\bhome\b", heard, re.I):
        name = next((n for n in names if n in known and "hotspot" not in known[n].lower()
                     and not re.search(r"galaxy|iphone|phone", n, re.I)), None)
    else:
        name = match(heard, names) if re.search(r"\b(?:to|onto)\b", heard, re.I) else None
    if not name:
        others = [n for n, _, _ in near if not cur or n != cur[1]][:4]
        _state = {"step": "name", "until": time.time() + ASK_FOR, "back": cur}
        if not others:
            return "Which Wi-Fi network do you want me on? I can't see any others nearby right now.", None
        return f"Sure. Which network? Nearby I can see {_list(others)}.", None
    return _pick(name, near, known, cur)


def _pick(name, near, known, cur):
    global _state
    if cur and name == cur[1]:
        _state = None
        return f"I'm already on {name}.", None
    sec = next((s for n, _, s in near if n == name), None)
    if name in known:
        if sec is None:
            _state = None
            return f"I know the password for {name}, but I can't see it nearby right now.", None
        _state = {"step": "go", "ssid": name, "saved": known[name], "tries": 0, "back": cur, "until": time.time() + ASK_FOR}
        return f"I already know the password for {name}. Switching now, I might go quiet for a few seconds.", name
    if sec is None:
        _state = None
        return f"I can't see a network called {name} nearby.", None
    if sec.strip() in ("", "--"):
        _state = {"step": "go", "ssid": name, "saved": None, "tries": 0, "back": cur, "until": time.time() + ASK_FOR}
        return f"{name} is an open network, no password needed. Switching now.", name
    if "802.1X" in sec:
        _state = None
        return f"{name} needs a username and a password, like a work network, so I can't join it by voice.", None
    _state = {"step": "password", "ssid": name, "saved": None, "tries": 0, "back": cur, "until": time.time() + ASK_FOR}
    return (f"Okay, {name}. What's the password? Say it slowly, or spell it out one letter at a time, "
            "and say capital before any capital letters."), None


def answer(heard):
    """The answer to his last question: returns (what to say, password to try or None, ssid or None)."""
    global _state
    st = _state
    if not st:
        return None, None, None
    if CANCEL.search(heard):
        _state = None
        return "Okay, I'll stay on this Wi-Fi.", None, None
    if st["step"] == "name":
        near, known = nearby(), saved()
        names = [n for n, _, _ in near] + [n for n in known if n not in {x[0] for x in near}]
        name = match(heard, names)
        if not name:
            st["until"] = time.time() + ASK_FOR
            return "I didn't catch which one. Say its name again, or say cancel.", None, None
        said, now = _pick(name, near, known, st["back"])
        return said, None, now
    if st["step"] == "password":
        cands = [c for c in candidates(heard) if 8 <= len(c) <= 63]
        if not cands:
            st["until"] = time.time() + ASK_FOR
            return ("That came out too short, Wi-Fi passwords have at least 8 characters. Try spelling it, one letter "
                    "at a time."), None, None
        st["cands"] = cands
        return "Got it, trying that now. I might go quiet for a few seconds.", cands, st["ssid"]
    return None, None, None


NUMS = {"zero": "0", "oh": "0", "one": "1", "two": "2", "to": "2", "too": "2", "three": "3", "four": "4", "for": "4",
        "five": "5", "six": "6", "seven": "7", "eight": "8", "nine": "9"}
SYMBOLS = {"dot": ".", "period": ".", "point": ".", "dash": "-", "hyphen": "-", "minus": "-", "underscore": "_",
           "at sign": "@", "at symbol": "@", "hashtag": "#", "hash": "#", "pound": "#", "number sign": "#",
           "dollar sign": "$", "dollar": "$", "exclamation mark": "!", "exclamation point": "!", "bang": "!",
           "question mark": "?", "star": "*", "asterisk": "*", "ampersand": "&", "and sign": "&", "plus": "+",
           "percent": "%", "equals": "=", "slash": "/", "space": " ", "comma": ","}
LETTERS = {"ay": "a", "bee": "b", "be": "b", "see": "c", "sea": "c", "cee": "c", "dee": "d", "ee": "e", "eff": "f",
           "gee": "g", "aitch": "h", "eye": "i", "jay": "j", "kay": "k", "el": "l", "ell": "l", "em": "m", "en": "n",
           "pee": "p", "cue": "q", "queue": "q", "are": "r", "ar": "r", "es": "s", "ess": "s", "tee": "t", "tea": "t",
           "you": "u", "vee": "v", "double you": "w", "double u": "w", "ex": "x", "why": "y", "zed": "z", "zee": "z"}
LEAD = re.compile(r"^\W*(?:(?:gene|okay|ok|so|um+|uh+|yeah|it'?s|its|the|password|is|it|that|wi-?fi|would\s+be|i\s+think)"
                  r"\W+)*", re.I)


def spelled(text):
    """'capital P a s s one two three' -> 'Pass123' (None if it doesn't sound spelled out)."""
    t = " " + re.sub(r"[,.;]+", " ", text.lower()) + " "
    for k in sorted(SYMBOLS, key=len, reverse=True):
        t = re.sub(r"(?<=\s)" + k + r"(?=\s)", " \x00" + ("\x01" if SYMBOLS[k] == " " else SYMBOLS[k]) + " ", t)
    for k in ("double you", "double u"):
        t = t.replace(" " + k + " ", " w ")
    toks, out, upper, single = t.split(), [], False, 0
    for w in toks:
        if w in ("capital", "uppercase", "upper", "big", "cap", "caps"):
            upper = True; continue
        if w in ("lowercase", "lower", "small", "letter", "number", "the"):
            continue
        if w.startswith("\x00"):
            out.append(" " if w[1:] == "\x01" else w[1:]); single += 1; continue
        w = re.sub(r"[^a-z0-9]", "", w)
        if not w:
            continue
        ch = NUMS.get(w) or LETTERS.get(w) or w
        if len(ch) == 1 or ch.isdigit():
            single += 1
        out.append(ch.upper() if upper and ch.isalpha() else ch)
        upper = False
    return "".join(out) if out and single >= 0.6 * len(out) else None


def candidates(heard):
    """Passwords `heard` may stand for, most likely first."""
    raw = LEAD.sub("", heard.strip()).strip()
    raw = re.sub(r"[.!?,]+$", "", raw).strip()
    if s := spelled(raw):
        return [s]
    return list(dict.fromkeys(g for g in (raw, raw.replace(" ", "")) if g))     # each wrong try costs ~10-30 s


def connect(ssid, passwords=None):
    """Switch to `ssid` (saved, open or with one of `passwords`). Returns (ok, what to say)."""
    global _state
    st = _state or {"back": active(), "saved": saved().get(ssid), "tries": 0}
    back = st.get("back")
    if st.get("saved") and not passwords:
        rc, out = _nm("--wait", str(WAIT), "con", "up", "id", st["saved"])
        if rc == 0:
            _state = None
            return True, _done(ssid)
        _restore(back)
        _state = {**st, "step": "password", "until": time.time() + ASK_FOR}
        return False, f"That didn't work, my saved password for {ssid} might be old. What's the password?"
    before = set(saved().values())
    for pw in passwords or [None]:
        args = ["--wait", str(WAIT), "dev", "wifi", "connect", ssid] + (["password", pw] if pw else [])
        if st.get("saved") and pw:      # a saved one with a new password: update it rather than make a second profile
            _nm("con", "modify", "id", st["saved"], "wifi-sec.key-mgmt", "wpa-psk", "wifi-sec.psk", pw, timeout=15)
            args = ["--wait", str(WAIT), "con", "up", "id", st["saved"]]
        rc, out = _nm(*args)
        if rc == 0:
            _state = None
            return True, _done(ssid)
        for name in set(saved().values()) - before:     # a failed try leaves a profile behind with the wrong password
            _nm("con", "delete", "id", name, timeout=15)
    _restore(back)
    tries = st.get("tries", 0) + 1
    if not passwords:
        _state = None
        return False, f"I couldn't join {ssid}, so I'm back on " + (back[1] if back else "no Wi-Fi") + "."
    heard = " ".join(_spell_out(passwords[0]))
    if tries >= TRIES:
        _state = None
        return False, (f"That password didn't work for {ssid} either, so I'm staying on "
                       + (back[1] if back else "no Wi-Fi") + f". I heard: {heard}.")
    _state = {**st, "step": "password", "tries": tries, "until": time.time() + ASK_FOR}
    return False, (f"That password didn't work, so I'm back on " + (back[1] if back else "no Wi-Fi")
                   + f". I heard: {heard}. Try again, spelling it one letter at a time, or say cancel.")


def _spell_out(pw):
    names = {v: k for k, v in SYMBOLS.items() if " " in k or k in ("dot", "dash", "underscore", "space", "star")}
    for ch in pw:
        yield ("capital " + ch) if ch.isupper() else names.get(ch, ch)


def _restore(back):
    if back and (now := active()) and now[0] == back[0]:
        return
    if back:
        _nm("--wait", str(WAIT), "con", "up", "id", back[0])


def _done(ssid):
    ips = [a for a in subprocess.run(["hostname", "-I"], capture_output=True, text=True).stdout.split() if "." in a]
    return f"Done, I'm on {ssid} now" + (f", and my address is {ips[0].replace('.', ' dot ')}." if ips else ".")


if __name__ == "__main__":      # switches nothing
    for s in ["Gene, switch Wi-Fi networks.", "Switch your Wi-Fi.", "Connect to the MapleHouse Wi-Fi.",
              "Change your Wi-Fi to my hotspot", "Switch to a different network", "Join the PhoneSpot network",
              "Switch back to the home Wi-Fi", "What Wi-Fi are you on?", "How do I change the Wi-Fi?",
              "Switch your screens", "Change the music", "connect to the internet", "Turn off the Wi-Fi"]:
        print(f"{wants(s)!s:6} {s}")
    names = ["Blue Sky Home", "MapleHouse", "PhoneSpot", "Galaxy Phone 1234", "NeighborNet", "riverfye"]
    for s in ["Connect to the MapleHouse Wi-Fi.", "maple house", "Blue Sky Home.", "the hotspot", "my phone",
              "phone spot", "River fie.", "banana"]:
        print(f"{match(s, names)!s:24} {s}")
    for s in ["The password is hunter22.", "Capital P, A, S, S, one, two, three, four.", "p a s s w o r d 1 2",
              "Sunshine 1234", "It's dog dash house seven seven."]:
        print(candidates(s), s)
