# Making Gene a natural humanoid head and a real assistant

Written 2026-12-12 from what Gene does today (GodPi `~/gene`, its CLAUDE.md, and the day's tests). Each item says
what a natural head needs, what Gene has now, and what to build. ★ = biggest effect for the effort.

Today's baseline, measured: STT on the Jetson ~0.3 s; END_SILENCE 0.5 s; Jetson model first word ~0.1 s but thin
replies; Claude first words ~1.7-2 s; Piper/Kokoro TTS per sentence; mic muted while he talks (+0.6 s); YOLO names
things every 2 s; two AMOLED eyes with one shared blink clock; jaw on twin XL330s driven by visemes + loudness.

---

## 1. Speed: making him feel instant

| # | Need | Now | Build |
|---|---|---|---|
| 1.1 ★ | Start answering before the person has fully finished | Waits for 0.5 s of silence, then STT, then the brain | **Streaming STT** (partial transcripts while they talk) and **end-of-turn prediction** (a small model / punctuation + pitch drop says "they're done" at ~200 ms instead of a fixed 500 ms) |
| 1.2 ★ | Say *something* within ~300 ms | First words wait for the brain (Claude ~2 s) | **Instant acknowledgers** chosen by the type of question ("Hmm,", "Oh nice,", "Good question,"), pre-rendered in his voice, played while the brain thinks. Gene already has fillers for looks; generalise them. |
| 1.3 ★ | Two brains, used for what each is good at | Jetson first, Claude fallback | **Speculative double-start**: the Jetson begins the reply (0.1 s) while Claude runs; if Claude's answer is ready within ~1.2 s use it, else the Jetson keeps going. Or: Jetson for chit-chat, Claude for anything that needs knowledge, tools or eyes (a router like the look check, ~0.15 s). |
| 1.4 | Never re-send the whole prompt | Claude prompt is cached; Jetson model has it baked in | Keep the Jetson's KV cache warm (keep_alive -1 is set); trim the system prompt; keep conversation history short and summarised. |
| 1.5 | TTS that starts on the first words | Renders a whole sentence, then plays it | **Streaming TTS** (render chunk by chunk) and start playing the first chunk while the rest renders. |
| 1.6 | Cut dead time around the mic | Mic muted for clip + 0.6 s | Echo cancellation (below) lets the mic stay open, which also enables barge-in. |

## 2. Turn-taking and conversation flow (the biggest "not transactional" fix)

| # | Need | Now | Build |
|---|---|---|---|
| 2.1 ★ | **Barge-in**: you can interrupt him and he stops | Mic is muted while he talks | **Acoustic echo cancellation** (WebRTC AEC / speexdsp in PipeWire: `module-echo-cancel`) so he hears you over himself; stop TTS + jaw within ~150 ms when your voice starts; keep what he already said in the history. |
| 2.2 ★ | **Backchannels while you talk** ("mm-hm", a nod, a blink) | Silent until you finish | During long user turns: small eye/jaw/neck acknowledgements every few seconds, an occasional quiet "mm-hm" (needs AEC). |
| 2.3 ★ | Stay in a conversation without a wake word each time | Answers anything he hears | A **conversation state**: engaged (someone is facing him / talked in the last ~20 s) vs idle. In engaged mode he answers naturally; idle, he only reacts to his name or being looked at. Fewer random replies to TV/room talk. |
| 2.4 | Ask follow-up questions and remember the thread | 1-3 sentence replies, short history | Allow 1-2 sentences + a natural question back when it fits; carry a short "what we're talking about" topic (gene_web.Topic exists) into every turn. |
| 2.5 | Vary how he speaks | Fixed sentence cap, regular volume | Let length follow the moment (one word, a story when asked); vary openers so he doesn't start every reply the same way. |
| 2.6 | Handle mishears gracefully | VOICE prompt says to ask again | Confidence from STT: low confidence + short utterance -> "Sorry, say that again?" instead of a wrong answer. |
| 2.7 | Silence is OK | — | No reply to "mm", "okay", "yeah" unless a question is open (BACKCHANNEL exists - extend). |

## 3. Eyes, gaze and attention (what makes a head feel alive)

| # | Need | Now | Build |
|---|---|---|---|
| 3.1 ★ | **Look at the person talking** | Random glances; YOLO sees "person" | Use the person's box from YOLO (left/right/up/down in the frame) to set `gaze` on both eyes; follow them as they move. Stereo cameras -> which side. |
| 3.2 ★ | Make eye contact, then look away naturally | Random gaze every 1-3 s | Gaze model: hold eye contact ~2-4 s while listening, glance away while "thinking" (up/side), back to you when he starts talking. |
| 3.3 | Blink with speech | Shared random blink clock | Blink at phrase boundaries and when he starts talking; more blinks when "thinking". |
| 3.4 | Pupils react | — | Pupils dilate slightly with interest / in dim light; react to the flashlight face. |
| 3.5 | Notice movement | YOLO every 2 s | Glance toward sudden motion (frame difference) like RheinPi's vision does. |
| 3.6 | Faces match the words in real time | One face per reply | Allow a face change mid-reply (tag per sentence), micro-expressions (a quick smile at a joke). |
| 3.7 | Idle life | Neutral eye that blinks/looks around | Idle behaviours: slow look around the room, "sleepy" after long quiet, wake up when someone walks in. |

## 4. Mouth and voice

| # | Need | Now | Build |
|---|---|---|---|
| 4.1 | Jaw in sync with audio | Visemes + loudness, 40 ms lead (done today) | Measure real audio latency (pw-play start) and tune the lead; jaw closed position/direction once in the head. |
| 4.2 | Expressive voice | Piper/Kokoro own voice, loud/meek styles | Emotion-conditioned TTS (pitch/rate per face), laughs in his voice (exists), whispers, emphasis on key words. |
| 4.3 | Natural fillers and disfluency | Fillers for looks only | Occasional "um", "let me think", breaths, at natural spots - not every reply. |
| 4.4 | Speak at the right loudness for the room | Fixed volumes per style | Measure room noise with the mic and raise/lower volume; quieter at night (clock). |
| 4.5 | Non-speech sounds | Laughs, vines, halloween sounds | Small "hm?", "oh!" reaction sounds tied to faces. |

## 5. Head and neck movement (hardware still to come)

| # | Need | Now | Build |
|---|---|---|---|
| 5.1 ★ | Turn toward who's talking | Slip-ring neck designed, no neck motors | A pan servo (and later tilt) on the neck; the same gaze target drives eyes first, then the head follows (like people). |
| 5.2 | Nods and head tilts | — | Nod for "yes"/backchannels, tilt for curiosity/confusion, shake for "no". |
| 5.3 | Breathing idle motion | — | A tiny slow motion so he never looks frozen. |
| 5.4 | Sound localisation | One mono mic | Two mics (stereo) to turn toward a voice that's out of camera view. |

## 6. Perception

| # | Need | Now | Build |
|---|---|---|---|
| 6.1 ★ | Know **who** is talking | "Joshua says" default speaker | Face recognition on the Jetson (enrol family/friends), voice ID as backup; greet people by name only when appropriate (his rule today: never names). |
| 6.2 | Know if someone is talking **to him** | Answers anything | Face orientation (looking at Gene) + voice direction + his name. |
| 6.3 | Understand tone | Text only | Emotion from voice (pitch/energy) and face -> his reply and face. |
| 6.4 | See on his own | [look] tag / Jetson check (done today) | Proactive looks when something new appears ("Oh, new mug?"), scene memory ("you moved the lamp"). |
| 6.5 | Read and describe | Claude looks at frames | Higher-res snapshots for reading, two-eye choice by what's in focus (exists). |
| 6.6 | Hear the room | Speech only | Sound events: doorbell, knock, alarm, dog -> react. |

## 7. Memory and personality

| # | Need | Now | Build |
|---|---|---|---|
| 7.1 | Long-term memory of people and facts | 11 facts, 67 conversation summaries | Per-person memory (needs 6.1), automatic fact extraction after each conversation, forgetting old trivia. |
| 7.2 | Continuity across days | Summaries | "How did the job interview go?" - follow up on things you told him (store open threads with dates). |
| 7.3 | Consistent self | Modelfile persona | His own preferences, running jokes, opinions kept in memory so both brains agree. |
| 7.4 | Mood that lasts | Mood streaks on the eyes | A slow internal mood (energy, happiness) that shapes faces, voice and word choice, recovering over time. |

## 8. Being a useful assistant (not just chat)

| # | Need | Now | Build |
|---|---|---|---|
| 8.1 ★ | **Real tools through Claude** | Timers, music, web lookups, files, riddles, GPIO, clock, USB | Move to **Claude tool use** for everything: one tool list (timers, reminders, music, lights, notes, search, camera look, volume, eyes) so he decides and chains actions himself instead of regex triggers. |
| 8.2 | Calendar and reminders | Timers/reminders exist | Calendar read/write (Google Calendar), "what's my day", reminders that speak at the time, recurring ones. |
| 8.3 | Messages and email | — | Read new messages/email summaries aloud; draft replies for you to confirm (never send without a spoken yes). |
| 8.4 | Smart home | GPIO flashlight | Home Assistant integration (lights, plugs, thermostat) with confirmation for anything risky. |
| 8.5 | Notes, lists, shopping list | Files can be read | Add-to-list / read-list tools, synced to your phone. |
| 8.6 | Weather, news, sports, traffic | Web lookups when asked | Direct APIs (fast) instead of search; a short morning brief when you first walk in. |
| 8.7 | Proactive help | — | Timers finishing, calendar in 10 minutes, "you said you'd call Mom", battery low - spoken at a good moment, not mid-sentence. |
| 8.8 | Work with your PC | gene_usb / Claude Code upgrades | Hand off tasks to Claude Code ("Gene, start the build"), read results back. |
| 8.9 | Phone presence | Web panel on the LAN | Through the tunnel (below): panel, camera and talk-to-Gene from your phone anywhere. |
| 8.10 | Confirmation and safety | — | Spoken confirmation for purchases, messages, deleting, unlocking; a "privacy" mode (cameras/mic off, eyes show it). |

## 9. Robustness (so he's always there)

| # | Need | Now | Build |
|---|---|---|---|
| 9.1 ★ | Survive power dips | Two sudden power losses today corrupted files | Separate servo supply (done), proper 5 V buck, `sync` after config writes, read-only root or overlayfs for the OS, a UPS/battery HAT. |
| 9.2 | Work anywhere | Home Wi-Fi + saved hotspot | Tailscale tunnel (started today); Claude works over any internet; Jetson reachable over the tunnel. |
| 9.3 | Work offline | Jetson fallback | When there's no internet, the Jetson + local STT keep him talking; he says what he can't do. |
| 9.4 | Self-check | Manual health check (today) | A startup self-test that he speaks if something's wrong ("My left eye isn't connected"). |
| 9.5 | Logs | Files in state/ (today) | Rotate logs; a "what went wrong" voice command. |

## 10. The model question (Jetson)

Measured on the Jetson today with Gene's real prompt:

| Model | First word | Speed | Quality |
|---|---|---|---|
| gene (Llama 3.2 3B) | 0.1 s | 25 tok/s | Fast but flat, never uses tools/tags well |
| qwen3.5:4b (installed) | 1.6 s | 10 tok/s | Much warmer and more natural; one made-up detail |

The Jetson has ~4.5 GB free for a chat model next to the speech recogniser, so the ceiling is ~4B parameters at
Q4. Candidates worth a test: **Qwen3-4B-Instruct-2507** (non-thinking, made for direct replies), its abliterated
build (fewer refusals), and **Gemma 3 4B**. The best use of the Jetson is probably 1.3: instant chit-chat and the
look/route checks locally, Claude for anything that needs knowledge, tools or eyes.

## Suggested order

1. Barge-in + echo cancellation (2.1) - the single biggest "natural" change.
2. Gaze at the speaker (3.1, 3.2) - cheap, uses cameras that already work.
3. Instant acknowledgers + streaming TTS (1.2, 1.5) - he feels fast.
4. Claude tool use for everything (8.1) - he becomes an assistant, not a set of regexes.
5. Conversation state / engaged mode (2.3) and speaker ID (6.1).
6. Neck pan servo (5.1) when the hardware is ready.
7. Calendar, reminders, smart home, morning brief (8.2-8.7).
