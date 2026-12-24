"""Riddle mode (2026-10-16, asked by voice: "upgrade yourself for riddle mode and I'll tell you when to stop doing riddle mode").

"Riddle mode" / "turn on riddle mode" / "let's do riddles" starts it; "stop riddle mode" / "stop doing riddles" / "no more
riddles" / "riddle mode off" ends it; "are you in riddle mode?" asks. While it is on, every turn gets a `(riddle mode: ...)`
line: the model says whether the last guess was right (or gives the answer if they give up / ask for it), then asks a new
riddle. It stays on until told to stop: kept in state/riddle.json, so it survives a restart (no file = off).
"""
import json, os, re, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
STATE = os.path.join(HERE, "state", "riddle.json")

RIDDLE = r"(?:riddle|ridd?les?|rittle|riddel|ridel)"
MODE = re.compile(r"\b" + RIDDLE + r"s?\s+mode\b", re.I)
# "stop doing riddles" / "no more riddles" / "enough riddles" / "quit the riddles" - without the word "mode"
STOP_RIDDLES = re.compile(r"\b(?:stop|quit|end|enough|no\s+more|done\s+with|finish|cancel)\b(?:\s+\w+){0,3}?\s+" + RIDDLE
                          + r"s?\b", re.I)
START_RIDDLES = re.compile(r"\b(?:let'?s|wanna|want\s+to|start|begin)\b(?:\s+\w+){0,3}?\s+" + RIDDLE + r"s?\b", re.I)
OFF = re.compile(r"\b(?:off|stop|end|disable|deactivate|quit|exit|leave|cancel|no\s+more|out\s+of|over|enough|done)\b", re.I)
QUESTION = re.compile(r"^\W*(?:(?:gene|hey|so|and)\W+)*(?:is|are|what'?s|what|how|do|does|did|have|has|why|when)\b|\?\s*$", re.I)
CAN_YOU = re.compile(r"\b(?:can|could|would|will)\s+you\b", re.I)
REQUEST = re.compile(r"\b(?:can|could|would|will)\s+you\b|\bplease\b|\b(?:turn|switch|put|go|get|start|enable|activate|"
                     r"begin|enter|into|on|do|play|let'?s)\b", re.I)

LINE = ("(riddle mode: you are in riddle mode until told to stop. If they just guessed your last riddle, say if they got it "
        "right (if not, one short hint, or give the answer if they give up or ask for it), then ask one new riddle - a "
        "real, well-known one with a clear answer, short, never one you already asked, and don't give its answer yet)")
START = ("(riddle mode: you were just put in riddle mode until told to stop - say so in a few words and ask your first "
         "riddle - a real, well-known one with a clear answer, short, and don't give its answer yet)")


def wants(heard):
    """"on" / "off" / "ask" if `heard` is about riddle mode, else None."""
    if STOP_RIDDLES.search(heard) and not MODE.search(heard):
        return "off" if on() else None      # "no more riddles" when none are going is just talk
    if not MODE.search(heard):
        return "on" if START_RIDDLES.search(heard) and not QUESTION.search(heard) else None
    if QUESTION.search(heard) and not CAN_YOU.search(heard):
        return "ask"
    if OFF.search(heard):
        return "off"
    return "on" if REQUEST.search(heard) or MODE.fullmatch(heard.strip(" .!")) else "ask"


def on():
    try:
        with open(STATE) as f:
            return bool(json.load(f).get("on", False))
    except (OSError, ValueError):
        return False


def set_on(want):
    os.makedirs(os.path.dirname(STATE), exist_ok=True)
    tmp = f"{STATE}.{os.getpid()}.{threading.get_ident()}.tmp"
    with open(tmp, "w") as f:
        json.dump({"on": bool(want), "t": time.time()}, f)
    os.replace(tmp, STATE)


def answer(what):
    """What Gene says for "ask" / "off" (said exactly); "on" goes to the model with START, so he asks a riddle straight away."""
    if what == "ask":
        return ("Yep, I'm in riddle mode. Say stop riddle mode when you've had enough." if on() else
                "Riddle mode is off. Say riddle mode and I'll throw riddles at you until you tell me to stop.")
    set_on(what == "on")
    return "Okay, riddle mode is off." if what == "off" else ""
