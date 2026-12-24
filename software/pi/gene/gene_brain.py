"""Gene's brain: Claude through the Anthropic API first, the Jetson's Ollama model `gene` (Llama 3.2 3B) as the fallback.

Since 2026-10-06 (asked by Joshua): Claude is the primary brain, so the head works on its own - Pi + a phone hotspot,
no Jetson. When Claude can't be reached (no internet, key revoked, API down) the Jetson answers, if it is on the network.

  - Claude: `claude-opus-5-5`, streamed, effort "low" (adaptive thinking is always on for this model; low keeps the
    first sentence at ~1.7-2 s), Gene's personality from `brain/gene.Modelfile` as the system prompt (cached), server-side
    refusal fallbacks on. The key is in ~/.config/gene/anthropic.env (chmod 600, NOT in git): ANTHROPIC_API_KEY=...
  - Jetson: Ollama http://<GENE_BRAIN>:11434/api/chat, model `gene` (its Modelfile holds the same prompt, so no system
    message is sent for the conversation).
  - A brain that just failed is skipped for a while (CLAUDE_RETRY / JETSON_RETRY), so a missing one costs one short
    timeout, not one per phrase. Callers see the same text either way; `last` says which brain answered.
  - Images (camera frames) only go to Claude; the Jetson path gets Moondream's description instead (gene_client).
  - Structured output: Ollama's `format` schema maps to Claude's output_config json_schema (additionalProperties false
    added, as Claude requires).

Test:  ./venv/bin/python gene_brain.py "hey gene, what's up?"
"""
import copy, json, os, re, socket, sys, threading, time, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
KEY_FILE = os.path.expanduser("~/.config/gene/anthropic.env")
MODEL = os.environ.get("GENE_CLAUDE_MODEL", "claude-opus-5-5")
EFFORT = os.environ.get("GENE_CLAUDE_EFFORT", "low")
# Two tiers (2026-12-13): the conversation runs on a fast model with thinking off (~0.3 s to the first word, measured
# on Gene's real prompt: Sonnet 5.5 0.30-0.42 s, Haiku 5.5 ~0.40 s, Opus 5.5 fast mode 0.52-0.73 s, Opus 5.5 low
# 1-1.6 s). A question that needs real thought gets a short line + [think] from it, then MODEL answers in depth at
# DEEP_EFFORT. GENE_CLAUDE_FAST="" puts the whole conversation back on MODEL/EFFORT. Background work (memory,
# graph: complete()) stays on MODEL/EFFORT.
FAST_MODEL = os.environ.get("GENE_CLAUDE_FAST", "claude-sonnet-5-5")
DEEP_EFFORT = os.environ.get("GENE_CLAUDE_DEEP_EFFORT", "high")
DEEP_TOKENS = 16000     # thinking counts against max_tokens
DEEP_READ_TIMEOUT = 120.0   # s: high-effort thinking can stream nothing for a while
THINK_LINE = (
    "\n\nThinking it over: you answer fast. When a question really needs careful thought - a hard why or how "
    "question, advice, a plan, a tricky decision, maths beyond a simple sum, comparing options, or when Joshua asks "
    "you to think about it - say just one short natural line that buys a moment (like \"Ooh, good one, let me think "
    "about that.\") and end your reply with the tag [think]. Your deeper self then gives the full answer right after. "
    "Don't use [think] for chit-chat, greetings, quick facts, jokes, or anything you can answer well in a sentence "
    "or two, and never together with [look].")
DEEP_LINE = (
    "\n\nYou are Gene's deeper thinking: you have taken a moment to really think this question through. Give your "
    "considered answer out loud, in Gene's voice - spoken and natural, no lists, headings or markdown, at most about "
    "five sentences. Start with an eye tag. Don't repeat the line you already said, don't say you were thinking, "
    "and never use [think] or [look].")
TOOL_ROUNDS = 4         # tool calls in a row before the model must just answer
TOOLS_LINE = (
    "\n\nYour tools: you have tools for your own body and abilities (volume, music, sound bites, timers and reminders, "
    "remembering and forgetting, web search, your eye screens and their self-leveling, your files, USB stick, GPIO pins, "
    "Wi-Fi, power, Halloween and riddle modes, upgrading yourself). When the person asks you to DO something one of them "
    "does, or a question one of them answers (a fact you'd need the web for, your Wi-Fi, what your screens are doing), "
    "call it - never pretend you did something you didn't call a tool for, and never claim a result a tool didn't give "
    "you. Don't call tools for chit-chat or things you can just answer. For a slow tool (music, web search, sound bites, "
    "upgrades) say one short line first (like \"Ooh, let me find that.\"), then call it. After a tool, tell them the "
    "result in one or two short spoken sentences, keeping its numbers, names and times exactly. Use [look] and [think] "
    "as before; they aren't tools.")
FALLBACK_BETA = "server-side-fallback-2026-07-01"
JETSON = os.environ.get("GENE_BRAIN", "gene-brain.local")
JETSON_URL = f"http://{JETSON}:11434/api/chat"
ORDER = [b for b in os.environ.get("GENE_BRAIN_ORDER", "claude,jetson").split(",") if b in ("claude", "jetson")]
CLAUDE_RETRY = 30       # s a failed Claude is skipped (network); a bad key is skipped for KEY_RETRY
KEY_RETRY = 600
JETSON_RETRY = 60
CONNECT_TIMEOUT = 0.6   # s to decide the Jetson isn't there (ping is ~6 ms; fast when it's off so the brain decision never stalls)
REPLY_TOKENS = 1024     # thinking counts against max_tokens; Gene stops after 3 sentences anyway
VOICE = ("\n\nYou are speaking out loud through a small speaker, in a live voice conversation: begin your visible answer "
         "immediately, keep it to 1-3 short spoken sentences, and never use lists, markdown, emoji or stage directions. "
         "What people say reaches you through speech-to-text, which sometimes mishears a word or cuts a phrase short: if "
         "what you were told looks garbled, answer what they most likely meant, or ask them to say it again - never "
         "answer the garbled words literally. Read it in the light of your own world (your Pi, Claude Code, your eyes, jaw, "
         "upgrades): a sound-alike word there is the likely meaning, and \"can you see X\" about a program or a part of "
         "you means \"can you reach/detect it\", not a camera look. If you still can't tell, ask.")

last = None             # "claude" or "jetson": which brain gave the last answer
_down = {}              # brain -> time until which it is skipped
_lock = threading.Lock()
_client = None


def log(*a):
    print(time.strftime("%H:%M:%S"), "brain:", *a, flush=True)


def _key():
    if os.environ.get("ANTHROPIC_API_KEY"):
        return os.environ["ANTHROPIC_API_KEY"]
    try:
        for line in open(KEY_FILE):
            if line.strip().startswith("ANTHROPIC_API_KEY="):
                return line.split("=", 1)[1].strip().strip('"\'')
    except OSError:
        pass
    return None


def _claude():
    global _client
    with _lock:
        if _client is None:
            import anthropic
            if not (k := _key()):
                raise RuntimeError(f"no Anthropic key ({KEY_FILE})")
            _client = anthropic.Anthropic(api_key=k, max_retries=1,
                                          timeout=anthropic.Timeout(30.0, connect=2.0))
        return _client


def _gene_prompt():
    """Gene's personality: the SYSTEM block of his Ollama Modelfile, so both brains are the same Gene."""
    try:
        m = re.search(r'SYSTEM\s+"""(.*?)"""', open(os.path.join(HERE, "brain", "gene.Modelfile")).read(), re.S)
        return m.group(1).strip() if m else ""
    except OSError:
        return ""


GENE = _gene_prompt()


def up(brain):
    return time.time() >= _down.get(brain, 0)


def _fail(brain, why, wait):
    _down[brain] = time.time() + wait
    log(f"{brain} unavailable for {wait} s: {why}")


_jetson_seen = 0        # last time the Jetson answered a TCP connect; a short positive cache so the brain
                        # decision is free on back-to-back turns (a drop still shows within CACHE s)
JETSON_CACHE = 3


def _jetson_there():
    global _jetson_seen
    if time.time() - _jetson_seen < JETSON_CACHE:
        return True
    try:
        socket.create_connection((JETSON, 11434), timeout=CONNECT_TIMEOUT).close()
        _jetson_seen = time.time()
        return True
    except OSError:
        return False


# ---- Claude ----

def _split(messages):
    """Ollama-style messages -> (system text, Claude messages). Leading system messages become the system prompt
    (memory and graph send their own); with none, it's Gene's personality."""
    system = [m["content"] for m in messages if m["role"] == "system"]
    msgs = [{"role": m["role"], "content": m["content"]} for m in messages if m["role"] in ("user", "assistant")]
    while msgs and msgs[0]["role"] != "user":
        msgs.pop(0)
    return ("\n\n".join(system) if system else GENE + VOICE), msgs


def _with_images(msgs, images):
    """Attaches PNG frames to the last user message."""
    if not images:
        return msgs
    import base64
    msgs = list(msgs)
    blocks = [{"type": "image", "source": {"type": "base64", "media_type": "image/png",
                                           "data": base64.standard_b64encode(png).decode()}} for png in images]
    msgs[-1] = {"role": "user", "content": blocks + [{"type": "text", "text": msgs[-1]["content"]}]}
    return msgs


def _strict(schema):
    """Claude's json_schema needs additionalProperties: false on every object."""
    s = copy.deepcopy(schema)

    def walk(n):
        if isinstance(n, dict):
            if n.get("type") == "object":
                n.setdefault("additionalProperties", False)
                n.setdefault("required", list(n.get("properties", {})))
            for v in n.values():
                walk(v)
        elif isinstance(n, list):
            for v in n:
                walk(v)
    walk(s)
    return s


def _claude_args(messages, images=None, schema=None, max_tokens=REPLY_TOKENS, mode="background", tools=None):
    """mode: "chat" (the fast tier, every turn), "deep" (the [think] answer) or "background" (memory, graph)."""
    system, msgs = _split(messages)
    model, out, extra, tail = MODEL, {"effort": EFFORT}, {}, ""
    if mode == "chat" and FAST_MODEL:
        model, extra, tail = FAST_MODEL, {"thinking": {"type": "between_tools"}}, THINK_LINE   # Sonnet 5.5: thinking off
        out = {"effort": "low"}
    elif mode == "deep":
        out, tail, max_tokens = {"effort": DEEP_EFFORT}, DEEP_LINE, max(max_tokens, DEEP_TOKENS)
    elif mode == "chat":
        tail = ""
    if schema:
        out["format"] = {"type": "json_schema", "schema": _strict(schema)}
    cache = {"type": "ephemeral", "ttl": "1h"}      # 1 h: Gene is often quiet for 5+ min, and a cold prompt made replies wait 2-6 s
    blocks = [{"type": "text", "text": system, "cache_control": cache}]
    if tools:
        tail += TOOLS_LINE
    if tail:
        blocks.append({"type": "text", "text": tail.strip(), "cache_control": cache})
    if tools:
        defs = copy.deepcopy(tools.defs)
        defs[-1]["cache_control"] = cache
        extra["tools"] = defs
    return dict(model=model, max_tokens=max_tokens, output_config=out, messages=_with_images(msgs, images),
                system=blocks, betas=[FALLBACK_BETA], fallbacks="default", **extra)


def _claude_error(e):
    import anthropic
    if isinstance(e, (anthropic.AuthenticationError, anthropic.PermissionDeniedError)):
        _fail("claude", f"key rejected ({e.status_code})", KEY_RETRY)
    elif isinstance(e, RuntimeError) and "no Anthropic key" in str(e):
        _fail("claude", str(e), KEY_RETRY)
    else:
        if not up("claude"):    # another thread already reported this outage (two lines per drop before)
            return
        _fail("claude", f"{type(e).__name__}: {e}", CLAUDE_RETRY)
        if isinstance(e, anthropic.APIConnectionError):     # network (timeouts are a subclass): back the moment it is
            _watch_net()


# Claude's "Connection error"s (2026-12-24 logs) came right after a boot (Gene starts before Wi-Fi / the hotspot is
# up) and while switching Wi-Fi: the network was simply down. Rather than skip Claude a blind 30 s, a thread checks
# the API host every NET_PROBE s and lets Claude be tried again as soon as it answers a TCP connect.
API_HOST = "api.anthropic.com"
NET_PROBE = 2
_net_watch = None


def _net_ok():
    try:
        socket.create_connection((API_HOST, 443), timeout=1.5).close()
        return True
    except OSError:
        return False


def _watch_net():
    global _net_watch
    def run():
        while not up("claude"):
            time.sleep(NET_PROBE)
            if not up("claude") and _net_ok():
                _down.pop("claude", None)
                log("claude reachable again")
    with _lock:
        if _net_watch is None or not _net_watch.is_alive():
            _net_watch = threading.Thread(target=run, daemon=True)
            _net_watch.start()


def wait_for_net(most=30):
    """Start-up: waits (up to `most` s) until Claude's API host answers, so the first replies after a boot don't fail
    on Wi-Fi that is still connecting. True if it did."""
    if "claude" not in ORDER or not _key():
        return False
    t0 = time.time()
    while time.time() - t0 < most:
        if _net_ok():
            return True
        time.sleep(1)
    return False


def _claude_stream(messages, images=None, deep=False, tools=None):
    """tools (2026-12-19): an object with .defs (Anthropic tool definitions) and .run(name, input) -> result text.
    Gene's model then picks his actions itself: whatever it says before a tool call is spoken right away, the tool
    runs, its result goes back, and the model carries on talking - all one stream of text to the caller."""
    import anthropic
    c = _claude().with_options(timeout=anthropic.Timeout(DEEP_READ_TIMEOUT, connect=2.0)) if deep else _claude()
    args = _claude_args(messages, images, mode="deep" if deep else "chat", tools=tools)
    for rnd in range(TOOL_ROUNDS + 1):
        if rnd == TOOL_ROUNDS:
            args["tool_choice"] = {"type": "none"}        # enough tools: answer now
        with c.beta.messages.stream(**args) as st:
            for text in st.text_stream:
                yield text
            final = st.get_final_message()
        if final.stop_reason == "refusal":
            log("claude declined:", getattr(final.stop_details, "category", None))
        if final.stop_reason != "tool_use" or not tools:
            return
        results = []
        for b in final.content:
            if b.type != "tool_use":
                continue
            t0 = time.time()
            try:
                out = tools.run(b.name, dict(b.input or {}))
            except Exception as e:
                out = f"error: {type(e).__name__}: {e}"
            log(f"tool {b.name}({json.dumps(b.input)[:120]}) -> {str(out)[:160]!r} in {time.time() - t0:.2f}s")
            results.append({"type": "tool_result", "tool_use_id": b.id, "content": str(out) or "done"})
        args["messages"] = args["messages"] + [
            {"role": "assistant", "content": [b.model_dump(exclude_none=True) for b in final.content]},
            {"role": "user", "content": results}]
        yield " "      # whatever came before the tool call is a finished sentence


def _claude_complete(messages, schema=None, max_tokens=REPLY_TOKENS, timeout=60):
    with _claude().with_options(timeout=timeout).beta.messages.stream(
            **_claude_args(messages, schema=schema, max_tokens=max_tokens)) as st:
        final = st.get_final_message()
    if final.stop_reason == "refusal":
        raise RuntimeError("claude declined")
    return "".join(b.text for b in final.content if b.type == "text")


# ---- Jetson (Ollama) ----

def _ollama_messages(messages):
    """The Jetson can't see pictures; list content (text + images) becomes its text."""
    return [{"role": m["role"], "content": m["content"] if isinstance(m["content"], str)
             else " ".join(b.get("text", "") for b in m["content"] if isinstance(b, dict))} for m in messages]


def _jetson_stream(messages):
    body = {"model": "gene", "stream": True, "messages": _ollama_messages(messages)}
    req = urllib.request.Request(JETSON_URL, json.dumps(body).encode(), {"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as r:
        for line in r:
            d = json.loads(line)
            if t := d.get("message", {}).get("content", ""):
                yield t
            if d.get("done"):
                break


def _jetson_complete(messages, schema=None, max_tokens=None, timeout=60, options=None):
    body = {"model": "gene", "stream": False, "keep_alive": -1, "messages": _ollama_messages(messages),
            "options": dict(options or {})}
    if schema:
        body["format"] = schema
    if max_tokens:
        body["options"].setdefault("num_predict", max_tokens)
    req = urllib.request.Request(JETSON_URL, json.dumps(body).encode(), {"Content-Type": "application/json"})
    return json.load(urllib.request.urlopen(req, timeout=timeout))["message"]["content"]


# ---- what the rest of Gene calls ----

def stream(messages, images=None, deep=False, tools=None):
    """Gene's reply as text chunks, from the first brain that answers. A brain that fails before its first chunk is
    skipped and the next one tried; one that fails mid-reply just ends the reply. Raises if no brain answers."""
    global last
    errors = []
    # a picture needs eyes: the Jetson can't see, so Claude goes first then (else it makes up what it sees)
    for brain in (sorted(ORDER, key=lambda b: b != "claude") if images else ORDER):
        if not up(brain):
            continue
        if brain == "jetson" and not _jetson_there():
            _fail("jetson", "not on the network", JETSON_RETRY); continue
        got, t0 = False, time.time()
        try:
            for chunk in (_claude_stream(messages, images, deep, tools) if brain == "claude" else _jetson_stream(messages)):
                if not got:
                    got, last = True, brain
                    tier = (" deep" if deep else (" fast" if FAST_MODEL else "")) if brain == "claude" else ""
                    log(f"{brain}{tier} first words after {time.time() - t0:.2f}s" + (f" ({len(images)} picture)" if images else ""))
                yield chunk
            if got:
                return
            errors.append(f"{brain}: empty reply")
        except GeneratorExit:
            raise
        except Exception as e:
            if got:
                log(f"{brain} stopped mid-reply: {e}"); return
            errors.append(f"{brain}: {e}")
            _claude_error(e) if brain == "claude" else _fail("jetson", e, JETSON_RETRY)
    raise RuntimeError("no brain answered (" + "; ".join(errors or ["all skipped"]) + ")")


def complete(messages, schema=None, max_tokens=REPLY_TOKENS, timeout=60, options=None, order=None):
    """One whole reply (JSON text when `schema` is given), from the first brain that answers. `options` are Ollama
    sampling options for the Jetson (Claude Opus 5.5 takes none). `order` overrides GENE_BRAIN_ORDER for this one
    call: background work (memory, graph) passes ('claude', 'jetson') so it never evicts the Jetson's warm
    conversation prompt cache (the Jetson then only ever does the live chat, which keeps it ~0.2 s on the draw)."""
    global last
    errors = []
    for brain in [b for b in (order or ORDER) if b in ORDER]:   # a brain left out of GENE_BRAIN_ORDER is never used
        if not up(brain):
            continue
        if brain == "jetson" and not _jetson_there():
            _fail("jetson", "not on the network", JETSON_RETRY); continue
        try:
            if brain == "claude":
                text = _claude_complete(messages, schema, max(max_tokens, 512), timeout)
            else:
                text = _jetson_complete(messages, schema, None if max_tokens == REPLY_TOKENS else max_tokens, timeout, options)
            last = brain
            return text
        except Exception as e:
            errors.append(f"{brain}: {e}")
            _claude_error(e) if brain == "claude" else _fail("jetson", e, JETSON_RETRY)
    raise RuntimeError("no brain answered (" + "; ".join(errors or ["all skipped"]) + ")")


def any_up(order=None):
    """True if some brain in `order` (default ORDER) may be tried now. Background work checks it so it doesn't
    retry (and log a failure) every few seconds while the network is down."""
    return any(up(b) for b in (order or ORDER) if b in ORDER)


def claude_ready():
    """True when Claude should be tried now (key present, not recently failed): pictures then go straight to it."""
    return "claude" in ORDER and up("claude") and bool(_key())


def answering_brain():
    """The brain that will answer next: the first in ORDER that is up ("claude" / "jetson"), else None."""
    for b in ORDER:
        if b == "claude" and claude_ready():
            return "claude"
        if b == "jetson" and up("jetson"):
            return "jetson"
    return None


# Does what was heard need a real look with the cameras? Claude decides that itself with a [look] tag; Gene's 3B model
# on the Jetson never uses the tag (tested 2026-12-12: 0/4), so it gets this separate yes/no question instead: same
# loaded weights, ~0.15 s, no false alarms in tests (7/12 eyes questions caught; gene_vision's phrase list adds more).
LOOK_SYS = ("You decide whether a robot head must look through its camera to answer what a person just said. "
            "Say yes if answering needs seeing something right now: an object shown or held up, how the person or "
            "something looks, colours, reading text, counting things, who or what is in view, or 'check this out'. "
            "Say no for everything else: facts, chat, feelings, jokes, commands, time, music, weather. "
            "Reply with exactly one word: yes or no.")
_LOOK_EX = [("What is this thing?", "yes"), ("Do you like my outfit?", "yes"), ("How many pens are on the desk?", "yes"),
            ("Who is that behind me?", "yes"), ("Read what it says here.", "yes"), ("Does my face look red?", "yes"),
            ("What do you think of this painting I made?", "yes"), ("Which brand of soda is this?", "yes"),
            ("What is the biggest planet?", "no"), ("How was your day?", "no"), ("Set an alarm for seven.", "no"),
            ("Tell me something funny.", "no"), ("I am bored.", "no"), ("What year is it?", "no")]
LOOK_SHOTS = [m for q, a in _LOOK_EX for m in ({"role": "user", "content": q}, {"role": "assistant", "content": a})]


def needs_look(heard, timeout=2.0):
    """True if the Jetson thinks answering `heard` needs the cameras. False on any error or timeout."""
    try:
        body = {"model": "gene", "stream": False, "keep_alive": -1,
                "options": {"temperature": 0, "num_predict": 3},
                "messages": [{"role": "system", "content": LOOK_SYS}] + LOOK_SHOTS + [{"role": "user", "content": heard}]}
        req = urllib.request.Request(JETSON_URL, json.dumps(body).encode(), {"Content-Type": "application/json"})
        return json.load(urllib.request.urlopen(req, timeout=timeout))["message"]["content"].strip().lower().startswith("yes")
    except Exception as e:
        log("look check error:", e)
        return False


def warm():
    """Opens the TLS connection to the API at start, so the first reply doesn't pay for it. After a boot the Wi-Fi may
    still be connecting: wait for it first, else this failed and Claude was skipped for the first 30 s."""
    if not wait_for_net(60):
        log("claude: no internet yet at start-up")
    try:
        _claude().models.retrieve(MODEL)
        return True
    except Exception as e:
        _claude_error(e)
        return False


def warm_jetson(messages):
    """Fill the Jetson's prompt cache with Gene's instructions + this conversation. Cold (after the model reloads or
    the Jetson reboots) that costs several seconds - measured 8.6 s on 2026-12-12 - so it's done here at start-up
    instead of on the first thing someone says. True once it worked."""
    try:
        body = {"model": "gene", "stream": False, "keep_alive": -1, "options": {"num_predict": 1},
                "messages": _ollama_messages(list(messages) + [{"role": "user", "content": "(warm-up, no reply needed)"}])}
        req = urllib.request.Request(JETSON_URL, json.dumps(body).encode(), {"Content-Type": "application/json"})
        t = time.time()
        urllib.request.urlopen(req, timeout=180).read()
        log(f"jetson warmed up in {time.time() - t:.1f}s")
        return True
    except Exception as e:
        log("jetson warm-up:", e)
        return False


if __name__ == "__main__":
    q = " ".join(sys.argv[1:]) or "hey gene, what's up?"
    t = time.time(); first = None; out = ""
    for c in stream([{"role": "user", "content": f"(eyes: start with an eye tag)\nJoshua says: {q}"}]):
        first = first or time.time() - t; out += c
    print(f"[{last}] first chunk {first:.2f}s, total {time.time() - t:.2f}s: {out}")
