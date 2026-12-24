"""Gene's tools (2026-12-19, asked by Joshua: "Gene should be able to call tools based on conversation, his AI makes the
tool choices"). Claude's chat model gets these as real Anthropic tools (gene_brain._claude_stream runs the loop): it
decides from the conversation when to change his volume, play music, set a timer, search the web, move his eyes...

Each tool reuses the code the old keyword routes in gene_client used (gene_volume.act, gene_music.find, timers.command,
...). Several take a short plain-English `command` and hand it to that module's own parser (wants()), so the meaning
and the exact spoken results stay the same as before. The keyword routes are still there for when Claude can't be
reached (the Jetson has no tools), and a few always run first: the Wi-Fi password step, yes/no to "turn off the Pi?",
mute/unmute and "say that again".

Things that must happen after Gene has spoken (start a song, play a sound bite) go in Toolbox.after; gene_client runs
them once the reply has been said. One Toolbox per question.
"""
import threading, time

import gene_volume, gene_music, gene_sounds, gene_files, gene_usb, gene_gpio, gene_web, gene_eyes
import gene_halloween, gene_riddles, gene_power, gene_wifi, gene_self


def _cmd(desc, example):
    return {"type": "object", "properties": {"command": {"type": "string", "description": f"{desc} e.g. {example}"}},
            "required": ["command"], "additionalProperties": False}


DEFS = [
    {"name": "volume", "description": "Change or read Gene's speaker volume.",
     "input_schema": _cmd("A plain volume command.", "'turn your volume up', 'turn your volume down a lot', "
                          "'set your volume to 60 percent', 'what is your volume'")},
    {"name": "music", "description": "Play songs from YouTube through Gene's speaker, or control the song playing. "
                                     "Searching and downloading takes a few seconds. The song starts after Gene finishes talking.",
     "input_schema": {"type": "object", "properties": {
         "action": {"type": "string", "enum": ["play", "stop", "next", "what_is_playing", "play_again"]},
         "query": {"type": "string", "description": "For play: song and/or artist, or empty for any good song."}},
         "required": ["action"], "additionalProperties": False}},
    {"name": "sound_bite", "description": "Play a short sound effect or meme clip from myinstants.com (a fart, an air horn, "
                                          "a laugh track, 'bruh'...). It plays after Gene finishes talking.",
     "input_schema": {"type": "object", "properties": {"name": {"type": "string", "description": "What sound; empty = the last one again."}},
                      "required": ["name"], "additionalProperties": False}},
    {"name": "timer", "description": "Set, list or cancel timers and reminders. Gene announces them out loud when they go off.",
     "input_schema": _cmd("A plain timer/reminder command.", "'set a timer for 5 minutes', 'remind me in 20 minutes to check "
                          "the oven', 'remind me at 6 pm to call mom', 'how long is left on my timer', 'cancel my timers'")},
    {"name": "memory", "description": "Remember or forget a fact about the person for good (Gene's long-term memory). "
                                      "Use it when they ask you to remember or forget something.",
     "input_schema": _cmd("A plain memory command.", "'remember that my dog is called Rex', 'forget that I like cats', "
                          "'forget everything about me'")},
    {"name": "web_search", "description": "Search the web for current or factual information you don't know or that may "
                                          "have changed (news, scores, weather, prices, opening times, recent events).",
     "input_schema": {"type": "object", "properties": {"query": {"type": "string"}}, "required": ["query"], "additionalProperties": False}},
    {"name": "eyes", "description": "Gene's two round eye screens (each a small ESP32 board with its own gyro). close/open/wink "
                                    "lids, swap which screen is left/right, turn (tilt) an eye on its screen, say what the "
                                    "screens are showing or whether they're connected, and the gyro self-leveling that keeps "
                                    "the eyes level when the head tilts: on, off, calibrate (the head is level right now), status.",
     "input_schema": {"type": "object", "properties": {
         "action": {"type": "string", "enum": ["close", "open", "wink", "swap_screens", "tilt", "what_showing",
                                               "screens_connected", "self_level_on", "self_level_off",
                                               "self_level_calibrate", "self_level_status"]},
         "side": {"type": "string", "enum": ["left", "right", "both"], "description": "Gene's own left/right (close, open, wink)."},
         "tilt_command": {"type": "string", "description": "For tilt: a plain command, e.g. 'rotate your left eye 5 degrees "
                                                           "clockwise', 'tilt your eyes 3 degrees outwards', 'reset your eye tilt'."}},
         "required": ["action"], "additionalProperties": False}},
    {"name": "files", "description": "List Gene's folders, or describe / read out one of his files on the Pi.",
     "input_schema": _cmd("A plain files command.", "'what files are in your home folder', 'what's in your gene folder', "
                          "'read me your CLAUDE.md file', 'read more'")},
    {"name": "usb", "description": "A USB stick plugged into Gene: list what's on it, copy a file to it, write a note to it, eject it.",
     "input_schema": _cmd("A plain USB command.", "'what's on the USB stick', 'copy your gene log to the USB stick', "
                          "'write a note on the USB stick saying hello', 'eject the USB stick'")},
    {"name": "gpio", "description": "Gene's Raspberry Pi GPIO header pins: turn pins on/off, read them, play a tune on a buzzer pin.",
     "input_schema": _cmd("A plain GPIO command.", "'turn on GPIO 17' (BCM number), 'turn on physical pin 11', 'read GPIO 22', 'play a tune on GPIO 18'")},
    {"name": "wifi", "description": "Gene's Wi-Fi: which network he's on and how strong it is, his SSH address, or start "
                                    "switching to another network (he then asks which one and the password).",
     "input_schema": {"type": "object", "properties": {
         "action": {"type": "string", "enum": ["info", "ssh_address", "switch"]},
         "network": {"type": "string", "description": "For switch: the network name if they said it, else empty."}},
         "required": ["action"], "additionalProperties": False}},
    {"name": "power", "description": "Turn Gene's Raspberry Pi off or restart it. This only ASKS them to confirm; their yes "
                                     "next turn does it. Only when they clearly asked.",
     "input_schema": {"type": "object", "properties": {"action": {"type": "string", "enum": ["off", "reboot"]}},
                      "required": ["action"], "additionalProperties": False}},
    {"name": "mode", "description": "Halloween mode (scary eyes and a lion roar at anyone walking past) or riddle mode "
                                    "(Gene asks riddles every turn until told to stop): turn on, off, or ask if it's on.",
     "input_schema": {"type": "object", "properties": {
         "mode": {"type": "string", "enum": ["halloween", "riddles"]},
         "action": {"type": "string", "enum": ["on", "off", "ask"]}},
         "required": ["mode", "action"], "additionalProperties": False}},
    {"name": "self_check", "description": "How Gene's own body and systems are right now: CPU temperature, power, memory, "
                                          "disk, which of his services run, eye screens, cameras, mics, Wi-Fi, internet, "
                                          "concerns and the self-repairs he did. Use it when asked how he is (really), "
                                          "when something about him seems off, or before saying what's wrong with him.",
     "input_schema": {"type": "object", "properties": {}, "additionalProperties": False}},
    {"name": "self_repair", "description": "Fix himself: restart one of his own services (gene = his conversation, gene-eyes, "
                                           "gene-ears = mics, gene-cameras, gene-stt = speech-to-text, gene-jaw, gene-teleop "
                                           "= web panel), or clear his song and sound caches. Use when one is broken or "
                                           "when asked.",
     "input_schema": {"type": "object", "properties": {
         "action": {"type": "string", "enum": ["restart", "clear_caches"]},
         "service": {"type": "string", "enum": list(gene_self.SERVICES)}},
         "required": ["action"], "additionalProperties": False}},
    {"name": "read_log", "description": "Read the end of one of Gene's own logs, to find out what happened or what went "
                                        "wrong: conversation (what he heard and said, errors), eyes, jaw, self (his "
                                        "self-repairs and inner thoughts), upgrades.",
     "input_schema": {"type": "object", "properties": {
         "log": {"type": "string", "enum": list(gene_self.LOGS)},
         "lines": {"type": "integer", "description": "How many lines (default 30, max 80)."},
         "contains": {"type": "string", "description": "Only lines containing this text."}},
         "required": ["log"], "additionalProperties": False}},
    {"name": "agenda", "description": "Gene's own agenda: his goals, follow-ups and notes to himself, which his inner "
                                      "thoughts also read and add to. List it, add an item (a promise to follow up, "
                                      "something to do or ask later, a goal), or mark one done / remove it.",
     "input_schema": {"type": "object", "properties": {
         "action": {"type": "string", "enum": ["list", "add", "done", "remove"]},
         "text": {"type": "string", "description": "For add: the item. For done/remove: words from it (or give id)."},
         "id": {"type": "integer"}},
         "required": ["action"], "additionalProperties": False}},
    {"name": "upgrade_self", "description": "Gene reprograms himself with Claude Code on his Pi (a few minutes; he announces "
                                            "when done). ONLY when the person explicitly asks Gene to upgrade, fix, change "
                                            "or add something to his own code or abilities.",
     "input_schema": {"type": "object", "properties": {"request": {"type": "string", "description": "What to change, in their words."}},
                      "required": ["request"], "additionalProperties": False}},
]

EXACT = " (Say this result exactly as it is, in Gene's voice; keep every number, name and side.)"


class Toolbox:
    """One question's tools. ctx: what gene_client hands over - mouth, timers, memory, heard, said (Gene's last reply),
    start_upgrade(text), wifi_answer(), ssh_answer(), log."""
    defs = DEFS

    def __init__(self, **ctx):
        self.c = ctx
        self.after = []         # callables to run once Gene has finished speaking
        self.used = []          # (name, result) of the tools called, for the history
        self.sound = None       # the sound bite played: (title,)

    def run(self, name, a):
        out = getattr(self, "t_" + name)(**a)
        self.used.append((name, out))
        return out

    # ---- the tools
    def t_volume(self, command):
        want = gene_volume.wants(command)
        if not want:
            return "not understood: say it like 'set your volume to 60 percent' or 'turn your volume up'"
        return gene_volume.act(want) + EXACT

    def t_music(self, action, query=""):
        p = gene_music.player
        if action == "stop":
            p.stop(); p.paused = True
            return "music stopped"
        if action == "what_is_playing":
            return (f"playing now: {p.title}, from YouTube" if p.playing() else
                    f"nothing playing; the last song was {p.title}" if p.title else "nothing is playing")
        p.stop()
        try:
            if action == "play_again":
                got = (gene_music.download(p.played[-1]), p.title) if p.played else gene_music.find("")
            elif action == "next":
                got = gene_music.find_next()
            else:
                got = gene_music.find(query or "")
        except Exception as e:
            return f"error: couldn't get music from YouTube right now ({e})"
        if not got:
            return f"couldn't find {query or 'a song'} on YouTube"
        path, title = got
        self.after.append(lambda: p.play(path, title))
        return f"found {title}; it starts playing as soon as you finish talking. Tell them what it is in a few words."

    def t_sound_bite(self, name=""):
        try:
            got = gene_sounds.get(name)
        except Exception as e:
            return f"error: couldn't get that sound right now ({e})"
        if not got:
            return f"couldn't find a sound bite for {name}"
        title, wav, secs = got
        mouth = self.c["mouth"]
        self.sound = title
        self.after.append(lambda: (gene_eyes.show("happy"), mouth.play(wav, secs), mouth.wait(), gene_eyes.settle()))
        return f"found '{title}' from myinstants.com; it plays right after you finish talking. Say at most a few words before it."

    def t_timer(self, command):
        said = self.c["timers"].command(command)
        return said + EXACT if said else "not understood: say it like 'set a timer for 5 minutes' or 'remind me at 6 pm to call mom'"

    def t_memory(self, command):
        said = self.c["memory"].command(command)
        return said + EXACT if said else "not understood: say it like 'remember that ...' or 'forget that ...'"

    def t_web_search(self, query):
        found = gene_web.search(query, heard=self.c.get("heard"), said=self.c.get("said"))
        return ("search results: " + found) if found else "the search found nothing - say you couldn't find it online, don't guess"

    def t_eyes(self, action, side="both", tilt_command=""):
        if action == "close":
            shut = gene_eyes.close_eyes(side)
            return f"closed: {shut}. They open again when told to open their eyes."
        if action == "open":
            gene_eyes.open_eyes(side); still = gene_eyes.lids_shut()
            return f"opened {side}" + (f"; the {still} eye is still closed" if still else "")
        if action == "wink":
            gene_eyes.close_eyes("right" if side == "both" else side, gene_eyes.WINK_FOR)
            return f"winked the {'right' if side == 'both' else side} eye"
        if action == "swap_screens":
            now = gene_eyes.swap_screens()
            return "screens switched over, left to right" if now else "screens are back the usual way round"
        if action == "tilt":
            req = gene_eyes.tilt_wanted(tilt_command)
            if not req:
                return "not understood: say it like 'rotate your left eye 5 degrees clockwise' or 'reset your eye tilt'"
            return gene_eyes.tilt(req) + EXACT
        if action == "what_showing":
            return gene_eyes.doing_answer() + EXACT
        if action == "screens_connected":
            return gene_eyes.screens_answer() + EXACT
        if action in ("self_level_on", "self_level_off"):
            return gene_eyes.selflevel(on=action == "self_level_on") + EXACT
        if action == "self_level_calibrate":
            return gene_eyes.selflevel(calibrate=True) + EXACT
        st = gene_eyes.level_status()
        if not st:
            return "no gyro eye boards are reporting right now"
        return "; ".join(f"{s} eye: self-leveling {'on' if v.get('on') else 'off'}, head roll {v.get('roll', 0):.0f} degrees, "
                         f"eye turned {v.get('corr', 0):.0f} degrees to stay level" for s, v in st.items())

    def t_files(self, command):
        req = gene_files.wants(command)
        return gene_files.answer(req) + EXACT if req else "not understood: say it like 'what files are in your home folder' or 'read me your X file'"

    def t_usb(self, command):
        req = gene_usb.wants(command)
        return gene_usb.act(req) + EXACT if req else "not understood: say it like 'what's on the USB stick' or 'eject the USB stick'"

    def t_gpio(self, command):
        req = gene_gpio.wants(command)
        return gene_gpio.act(req) + EXACT if req else "not understood: say it like 'turn on GPIO pin 17' or 'read pin 22'"

    def t_wifi(self, action, network=""):
        if action == "info":
            return self.c["wifi_answer"]() + EXACT
        if action == "ssh_address":
            return self.c["ssh_answer"]() + EXACT
        said, ssid = gene_wifi.start(f"switch wifi networks to {network}" if network else "switch wifi networks")
        if ssid:        # a saved network: switch after he has said so
            self.after.append(lambda: self.c["log"]("wifi switch:", "ok" if gene_wifi.connect(ssid)[0] else "failed"))
        return said + EXACT

    def t_power(self, action):
        return gene_power.ask(action) + " (Say this exactly; their yes next turn does it.)"

    def t_mode(self, mode, action):
        if mode == "halloween":
            said = gene_halloween.answer(action)
            if action == "on":
                threading.Thread(target=gene_halloween.scare_clip, daemon=True).start()
                gene_eyes.show("scary")
            return said + EXACT
        said = gene_riddles.answer(action)
        return gene_riddles.START if action == "on" else said + EXACT

    def t_self_check(self):
        return gene_self.summary(gene_self.vitals())

    def t_self_repair(self, action, service=""):
        if action == "clear_caches":
            return gene_self.clear_caches()
        if not service:
            return "which service? one of " + ", ".join(gene_self.SERVICES)
        return gene_self.restart(service, "Gene decided to")

    def t_read_log(self, log, lines=30, contains=""):
        return gene_self.read_log(log, lines, contains)

    def t_agenda(self, action, text="", id=None):
        return gene_self.agenda_do(action, text, id)

    def t_upgrade_self(self, request):
        self.c["start_upgrade"](request)
        return "upgrade started; it takes a few minutes and you'll announce when it's done. Tell them that in one short sentence."
