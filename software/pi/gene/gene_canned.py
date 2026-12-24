"""Gene's semi-canned lines (asked 2026-12-13: "semi-canned responses made by claude for different scenarios ... update
them from time to time if stale ... very smooth conversationally ... a quick acknowledgement even if short").

  - A bank of short lines per scenario (state/canned.json), written by Claude in Gene's voice and rewritten in the
    background when older than REFRESH_DAYS (avoiding the lines he has been using), so they don't go stale.
  - Every line is synthesised ahead of time (state/canned_audio/), so it plays with no TTS wait, jaw included.
  - gene_client uses them for: a quick acknowledgement when the real reply is slow to start (ack_*), "Huh?" when
    there was clear voice but no words (huh), and instant replies to a bare greeting / thanks / goodbye.
"""
import hashlib, json, os, random, re, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
STATE = os.path.join(HERE, "state")
BANK = os.path.join(STATE, "canned.json")
AUDIO = os.path.join(STATE, "canned_audio")
REFRESH_DAYS = 3
CHECK_EVERY = 6 * 3600
RECENT = 4          # don't reuse one of the last few lines of a scenario

SCENARIOS = {
    "ack_question": ("a very short thinking noise Gene makes the instant he's asked a question, before his real "
                     "answer follows straight on (1-3 words, ends with a comma or ellipsis)",
                     ["Hmm,", "Ooh,", "Let's see,", "Oh, um,", "Good question,"]),
    "ack_statement": ("a very short listening noise when someone tells Gene something, before his real reply "
                      "follows straight on (1-3 words)",
                      ["Mm-hm.", "Yeah.", "Oh, okay.", "Gotcha.", "Huh, okay."]),
    "ack_exclaim": ("a very short surprised reaction to something exciting or shocking, before his real reply "
                    "follows straight on (1-3 words)",
                    ["Oh!", "Whoa.", "No way.", "Oh wow.", "Wait, what?"]),
    "huh": ("Gene heard someone talk but didn't catch any of it: a short natural way to ask them to say it again "
            "(1-5 words, a question)",
            ["Huh?", "Sorry, what?", "Say that again?", "Hmm? Didn't catch that.", "Come again?"]),
    "greeting": ("Gene's reply when someone just says hi to him: friendly and short (one sentence, a few words, "
                 "may ask how they are)",
                 ["Hey! What's up?", "Oh, hey there!", "Hi! Good to see you.", "Hey hey. How's it going?"]),
    "thanks": ("Gene's reply when someone just says thanks: short and warm (one sentence, a few words)",
               ["Anytime!", "No problem.", "You got it.", "Happy to help."]),
    "goodbye": ("Gene's reply when someone says bye or goodnight: short and warm (one sentence, a few words)",
                ["See you later!", "Bye! Talk soon.", "Catch you later.", "Night! Sleep well."]),
}

_lock = threading.Lock()
_recent = {}


def log(*a):
    print(time.strftime("%H:%M:%S"), "canned:", *a, flush=True)


def _load():
    try:
        with open(BANK) as f:
            d = json.load(f)
        if isinstance(d.get("lines"), dict):
            return d
    except (OSError, ValueError):
        pass
    return {"updated": 0, "lines": {k: v[1] for k, v in SCENARIOS.items()}, "source": "defaults"}


def _save(d):
    tmp = f"{BANK}.{os.getpid()}.{threading.get_ident()}.tmp"
    with open(tmp, "w") as f:
        json.dump(d, f, indent=1)
    os.replace(tmp, BANK)


def _audio_path(text):
    return os.path.join(AUDIO, hashlib.sha1(text.encode()).hexdigest()[:16])


def _render(text):
    """Synthesise one line once (wav + its ms and visemes); cached by its text."""
    base = _audio_path(text)
    if os.path.exists(base + ".json") and os.path.exists(base + ".wav"):
        return True
    try:
        import gene_tts
        r = gene_tts.speak(text)
        os.makedirs(AUDIO, exist_ok=True)
        with open(base + ".wav", "wb") as f:
            f.write(r["audio"])
        with open(base + ".json", "w") as f:
            json.dump({"text": text, "ms": r["ms"], "visemes": r["visemes"]}, f)
        return True
    except Exception as e:
        log("render failed:", text, e)
        return False


def render_all(d=None):
    d = d or _load()
    keep = set()
    for lines in d["lines"].values():
        for t in lines:
            if _render(t):
                keep.add(os.path.basename(_audio_path(t)))
    try:        # drop audio for lines no longer in the bank
        for name in os.listdir(AUDIO):
            if os.path.splitext(name)[0] not in keep:
                os.unlink(os.path.join(AUDIO, name))
    except OSError:
        pass


def pick(scenario):
    """A line for this scenario, not one of the last few used: {"text", "wav" (or None), "ms", "visemes"}."""
    with _lock:
        lines = _load()["lines"].get(scenario) or SCENARIOS[scenario][1]
        recent = _recent.setdefault(scenario, [])
        fresh = [t for t in lines if t not in recent] or lines
        text = random.choice(fresh)
        recent.append(text); del recent[:-min(RECENT, max(1, len(lines) - 1))]
    base = _audio_path(text)
    try:
        with open(base + ".json") as f:
            meta = json.load(f)
        return {"text": text, "wav": base + ".wav", "ms": meta["ms"], "visemes": meta["visemes"]}
    except (OSError, ValueError, KeyError):
        return {"text": text, "wav": None, "ms": 0, "visemes": None}


# ---- choosing a scenario ----
_Q = re.compile(r"\?\s*$|^\W*(?:gene\W+)?(?:what|why|how|when|where|who|which|whose|can|could|would|will|do|does|did|is|"
                r"are|was|were|should|have|has|tell me|guess|any idea)\b", re.I)
_EX = re.compile(r"!\s*$|\b(?:wow|whoa|omg|oh my god|no way|guess what|holy|awesome|amazing|insane|crazy)\b", re.I)


def ack_for(heard):
    if _EX.search(heard):
        return "ack_exclaim"
    if _Q.search(heard):
        return "ack_question"
    return "ack_statement"


_NAME = r"(?:\s*,?\s*(?:gene|buddy|man|dude|there|again))*"
_GREET = re.compile(r"^\W*(?:hi|hey|hello|hiya|yo|howdy|good (?:morning|afternoon|evening))" + _NAME + r"\W*$", re.I)
_THANKS = re.compile(r"^\W*(?:thanks|thank you|thank you so much|thanks a lot|cheers|appreciate it)" + _NAME + r"\W*$", re.I)
_BYE = re.compile(r"^\W*(?:bye|goodbye|bye bye|see you|see ya|see you later|later|good ?night|night)" + _NAME + r"\W*$", re.I)


def quick_scenario(heard):
    """A whole utterance that is only a greeting / thanks / goodbye gets an instant canned reply."""
    h = heard.strip()
    for name, rx in (("greeting", _GREET), ("thanks", _THANKS), ("goodbye", _BYE)):
        if rx.match(h):
            return name
    return None


# ---- keeping the bank fresh ----
def refresh(force=False):
    """Claude rewrites the bank in Gene's voice when it's older than REFRESH_DAYS (or missing)."""
    d = _load()
    if not force and time.time() - d.get("updated", 0) < REFRESH_DAYS * 86400:
        render_all(d)
        return False
    import gene_brain
    desc = "\n".join(f"- {k}: {v[0]}. Lines in use now: {json.dumps(d['lines'].get(k, []))}" for k, v in SCENARIOS.items())
    schema = {"type": "object", "properties": {k: {"type": "array", "items": {"type": "string"}} for k in SCENARIOS},
              "required": list(SCENARIOS)}
    prompt = ("Write fresh lines Gene can say instantly, pre-recorded, in his own voice and personality. For each "
              "scenario give 6 to 8 lines: varied, natural, casual spoken English, no emoji, no eye tags, no names "
              "(anyone might be talking). Keep the best of the lines in use now if they're good, and replace any that "
              "sound stale or repetitive. Acknowledgements must be tiny, because his real answer follows straight "
              "on.\n\nScenarios:\n" + desc)
    try:
        text = gene_brain.complete([{"role": "system", "content": gene_brain.GENE},
                                    {"role": "user", "content": prompt}], schema=schema, max_tokens=4000,
                                   order=("claude",))
        new = json.loads(text)
        lines = {}
        for k in SCENARIOS:
            got = [re.sub(r"\s+", " ", str(t)).strip() for t in new.get(k, [])]
            got = [t for t in got if 0 < len(t) <= 60 and not re.search(r"[\[\]*]", t)]
            lines[k] = got[:8] if len(got) >= 3 else d["lines"].get(k) or SCENARIOS[k][1]
        d = {"updated": time.time(), "lines": lines, "source": "claude"}
        render_all(d)           # audio first, so a line is never picked before it can play
        with _lock:
            _save(d)
        log("bank refreshed:", {k: len(v) for k, v in lines.items()})
        return True
    except Exception as e:
        log("refresh failed (keeping the old lines):", e)
        render_all(d)
        return False


def keep_fresh():
    """Background thread: render what's there now, then check for staleness every CHECK_EVERY seconds."""
    def loop():
        while True:
            try:
                refresh()
            except Exception as e:
                log("error:", e)
            time.sleep(CHECK_EVERY)
    threading.Thread(target=loop, daemon=True).start()


if __name__ == "__main__":
    import sys
    refresh(force="--force" in sys.argv)
    for k in SCENARIOS:
        print(k, _load()["lines"][k])
