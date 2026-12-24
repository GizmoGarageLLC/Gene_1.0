"""Turning the Pi off or restarting it by voice (2026-12-13, asked by voice: "upgrade yourself to be able to turn off the Pi").

"Turn off the Pi" / "shut yourself down" / "power off" / "shut down your Raspberry Pi" -> Gene asks first (an accidental
shutdown needs someone to press the Pi's power button), and only a yes within CONFIRM_FOR seconds does it: he says goodbye,
closes his eyes, and runs `sudo -n systemctl poweroff`. "Restart / reboot the Pi" works the same way (`systemctl reboot`).
Anything else said in that time cancels. "How do I turn off the Pi?" is answered, nothing is switched off.
A Pi 5 that is shut down comes back on with its power button (or by replugging the power).
"""
import re, subprocess, time

CONFIRM_FOR = 30.0      # s to say yes

PI = r"(?:the\s+|your\s+|my\s+)?(?:raspberry\s+)?(?:pi|pie|computer|system)"
SELF = r"(?:yourself|your\s?self|you|gene)"
OFF = re.compile(r"\b(?:(?:turn|switch|shut|power)\s+(?:" + PI + r"|" + SELF + r")\s+(?:off|down)\b|"
                 r"(?:turn|switch|shut|power)\s+(?:off|down)\s+(?:" + PI + r"|" + SELF + r")\b|"
                 r"^\W*(?:(?:gene|okay|ok|hey|please)\W+)*(?:shut\s*down|power\s+(?:off|down))\W*(?:(?:gene|please|now)\W*)*$|"
                 r"\bshut\s*down\s+(?:" + PI + r"|" + SELF + r"|now)\b)", re.I)
REBOOT = re.compile(r"\b(?:reboot|restart)\s+(?:" + PI + r"|" + SELF + r")\b|"
                    r"^\W*(?:(?:gene|okay|ok|hey|please)\W+)*reboot\W*(?:(?:gene|please|now)\W*)*$", re.I)
QUESTION = re.compile(r"^\W*(?:(?:gene|hey|so|and)\W+)*(?:how|what|why|when|where|is|are|do|does|did|have|has|should)\b", re.I)
YES = re.compile(r"\W*(?:(?:gene|okay|ok)\W+)*(?:yes|yeah|yep|yup|sure|do\s+it|go\s+ahead|confirm(?:ed)?|i'?m\s+sure|"
                 r"yes,?\s+(?:i'?m\s+sure|do\s+it|please|turn\s+(?:it\s+)?off|shut\s+down)|please|correct|affirmative)"
                 r"(?:[\s,.!]+(?:please|gene|do\s+it|i'?m\s+sure|go\s+ahead|now|"
                 # a goodbye after the yes still means yes ("Yeah, good night." was taken as a no, 2026-12-19)
                 r"good\s*night|night|bye|goodbye|see\s+(?:you|ya)(?:\s+(?:later|tomorrow))?|later|thanks|thank\s+you|"
                 r"bro|man|dude|turn\s+(?:it\s+|yourself\s+)?off|shut\s+(?:it\s+|yourself\s+)?down|power\s+off|reboot|restart))*\W*",
                 re.I)

_pending = None         # (what, deadline)


def wants(heard):
    """"off" / "reboot" / "ask" (how to turn it off) if `heard` is about turning the Pi off or restarting it, else None."""
    what = "reboot" if REBOOT.search(heard) else "off" if OFF.search(heard) else None
    if what and QUESTION.search(heard) and not re.search(r"\b(?:can|could|would|will)\s+you\b", heard, re.I):
        return "ask"
    return what


def ask(what):
    """Remember the request and return the question to say."""
    global _pending
    if what == "ask":
        return ("Just tell me to turn off the Pi, and say yes when I check. To turn me back on, press the little power "
                "button on the Pi, or unplug my power and plug it back in.")
    _pending = (what, time.time() + CONFIRM_FOR)
    if what == "reboot":
        return "Do you want me to restart the Pi? I'll be gone for about a minute. Say yes to restart."
    return ("Do you really want me to turn off the Pi? I'll stay off until someone presses its power button or "
            "replugs my power. Say yes to turn off.")


def confirm(heard):
    """While a shutdown is waiting for a yes: "off" / "reboot" on a yes, "cancel" on anything else. None if nothing waits."""
    global _pending
    if not _pending:
        return None
    what, deadline = _pending
    _pending = None
    if time.time() > deadline:
        return None
    return what if YES.fullmatch(heard.strip()) else "cancel"


def goodbye(what):
    return "Okay, restarting. Back in a minute." if what == "reboot" else "Okay, turning off now. Bye!"


def do(what):
    """Power off / reboot the Pi. Returns an error line if it couldn't."""
    r = subprocess.run(["sudo", "-n", "systemctl", "reboot" if what == "reboot" else "poweroff"],
                       capture_output=True, text=True, timeout=20)
    if r.returncode:
        return "I couldn't do it: " + (r.stderr.strip().splitlines() or ["the system said no"])[-1]
    return None


if __name__ == "__main__":
    for s in ["Gene, turn off the Pi.", "Shut yourself down.", "Turn yourself off", "Power off.", "Shut down your Raspberry Pi",
              "Can you turn off the Pi?", "How do I turn off the Pi?", "Reboot the Pi", "Restart yourself, Gene.", "Reboot.",
              "Turn off the music", "Turn off Halloween mode", "Shut your eyes", "Turn off your mic", "Switch the Pi off",
              "Shut down", "turn off the lights", "Turn the volume down", "what happens if you shut down?",
              "Power down the computer", "the pie is hot"]:
        print(f"{wants(s)!s:7} {s}")
    for s in ["Yes.", "Yeah, do it.", "Yes, I'm sure.", "Go ahead.", "No.", "Wait, no", "Yes please, Gene", "yes and play music",
              "Yeah, good night.", "Yes, bye!", "Yep, turn it off. Good night.", "Yeah, no.", "No, good night", "Yeah, wait"]:
        _pending = ("off", time.time() + 30)
        print(f"{confirm(s)!s:7} {s}")
