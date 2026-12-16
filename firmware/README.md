# Firmware for the Waveshare ESP32-S3-Touch-AMOLED-1.75

Two sketches for the same board. Each one replaces whatever is on the board.

| Sketch | What it is |
|---|---|
| [`gene_eye/`](gene_eye/) | One of Gene's eyes: the drawing of `software/pi/gene/gene_eyes.py`, ported. The Pi (`gene_eyes_amoled.py`) sends it what to show over USB serial. |
| [`bubble_eye/`](bubble_eye/) | Bubble, the AirBubble buddy, running on his own (Claude brain, ElevenLabs voice, wake word, Lua skills). |
| [`gene_voice/`](gene_voice/) | Gene on his own: gene_eye's eye as the face, bubble_eye's backend (Claude brain, ElevenLabs ears and Gene's ElevenLabs voice, wake word "Gene", every on-board chip and the header GPIO as tools, Lua skills). Keys: `setup_gene.ps1`. |

## Build and flash

The build uses arduino-cli with the esp32 core 3.3.x, plus these libraries: GFX Library for Arduino 1.6.4 (Waveshare's bundled copy), SensorLib and ArduinoJson 7. `bubble_eye` also needs XPowersLib.

```
FQBN=esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc
arduino-cli compile --fqbn $FQBN firmware/gene_eye
arduino-cli upload  --fqbn $FQBN -p <port> firmware/gene_eye
```

## gene_eye

- **Which eye it is:** a new board starts as Gene's **right** eye. To make one the left eye, run this once:
  `python3 gene_eyes_amoled.py --set-side left --port /dev/ttyACM0`, or send `{"side":"left"}` over serial. The side is saved on the board.
- **Mounting turn:** `rot` is saved on the board and defaults to 90, meaning the drawing is turned 90° clockwise. That is how it looked right on the right eye on 2026-11-16 (the -90 that the README suggested was upside down). Change it with `{"rot":...}` if needed.
- **Speed and accuracy:** about 20 fps, from banded rendering on both cores with exact-area anti-aliasing. `{"snap":{...}}` returns one exact frame as raw RGB, which is how it was checked against cairo. The mean difference was under 1.3 levels out of 255, with only edge pixels differing.
- **Serial protocol:** listed at the top of `gene_eye.ino`.
- **With no Pi talking:** the board shows a neutral eye that blinks and looks around on its own.
