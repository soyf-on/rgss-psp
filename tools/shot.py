#!/usr/bin/env python3
"""Dev helper: runs the desktop build in a hidden window (nothing appears on
your screen) and as fast as possible, saves frame N as a PNG and prints the log. For several frames use
"a,b,c" and put %d in OUT (e.g. out_%d.png).
Usage: tools/shot.py OUT.png [frame[,frame...]] [game_dir]"""
import os
import subprocess
import sys

out = os.path.abspath(sys.argv[1])
frame = sys.argv[2] if len(sys.argv) > 2 else "120"
game = sys.argv[3:4]  # optional game folder (default: next to the executable)
env = dict(os.environ, RGSS_SHOT=out, RGSS_SHOT_FRAME=frame)  # hidden window, GPU rendering
if "%d" not in out and os.path.exists(out):
    os.remove(out)
try:
    p = subprocess.run(["build/desktop/rgss_psp"] + game, env=env, capture_output=True,
                       text=True, timeout=600)
    log, code = p.stdout + p.stderr, p.returncode
except subprocess.TimeoutExpired as e:
    log, code = (e.stdout or b"").decode() + (e.stderr or b"").decode() + "\n!! timed out", "timeout"
missing = "%d" not in out and not os.path.exists(out)
print(f"exit {code}{' (no screenshot)' if missing else ''}\n{log}", end="")
