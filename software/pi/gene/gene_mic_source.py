"""Gene's microphone source for gene_client: streams raw s16 mono 16 kHz PCM to stdout.

Connects to gene_ears.py's socket (the eye mics, mixed) and copies it out. If that socket isn't there or drops,
it execs pw-cat on the PipeWire default source instead, so Gene keeps hearing through a USB mic. gene_client runs
this exactly where it used to run pw-cat, so nothing downstream changes.
"""
import os, socket, sys

SR = 16000
PCM_SOCK = os.path.join(os.path.dirname(os.path.abspath(__file__)), "state", "ears.sock")


def pw_cat_fallback():
    os.execvp("pw-cat", ["pw-cat", "--record", "--raw", "--rate", str(SR), "--channels", "1",
                         "--format", "s16", "--target", "@DEFAULT_AUDIO_SOURCE@", "-"])


def main():
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(PCM_SOCK)
    except OSError:
        pw_cat_fallback()
        return
    out = sys.stdout.buffer
    try:
        while True:
            b = s.recv(8192)
            if not b:
                break                   # ears bridge went away mid-stream
            out.write(b)
            out.flush()
    except (OSError, BrokenPipeError):
        pass
    # the socket closed (bridge stopped). Fall back so a reconnect finds the USB mic.
    pw_cat_fallback()


if __name__ == "__main__":
    main()
