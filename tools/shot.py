#!/usr/bin/env python3
"""Dev helper: runs the desktop build off-screen (nothing appears on your
screen), saves frame N as a PNG and prints the log.
Usage: tools/shot.py OUT.png [frame] [game_dir]"""
import os
import subprocess
import sys

out = os.path.abspath(sys.argv[1])
frame = sys.argv[2] if len(sys.argv) > 2 else "120"
game = sys.argv[3:4]  # optional game folder (default: next to the executable)
env = dict(os.environ, RGSS_SHOT=out, RGSS_SHOT_FRAME=frame, SDL_VIDEODRIVER="offscreen")
if os.path.exists(out):
    os.remove(out)
try:
    p = subprocess.run(["build/desktop/rgss_psp"] + game, env=env, capture_output=True,
                       text=True, timeout=120)
    log, code = p.stdout + p.stderr, p.returncode
except subprocess.TimeoutExpired as e:
    log, code = (e.stdout or b"").decode() + (e.stderr or b"").decode() + "\n!! timed out", "timeout"
print(f"exit {code}{'' if os.path.exists(out) else ' (no screenshot)'}\n{log}", end="")
