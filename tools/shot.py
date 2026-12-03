#!/usr/bin/env python3
"""Dev helper: runs the desktop build for a few seconds, screenshots its
window (Hyprland + grim), then quits it and prints the log.
Usage: tools/shot.py OUT.png [seconds] [game_dir]"""
import json, subprocess, sys, time

out = sys.argv[1]
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 2.5
game = sys.argv[3:4]  # optional game folder (default: next to the executable)
p = subprocess.Popen(["build/desktop/rgss_psp"] + game, stdout=subprocess.PIPE,
                     stderr=subprocess.STDOUT, text=True)
time.sleep(secs)
clients = json.loads(subprocess.run(["hyprctl", "clients", "-j"],
                                    capture_output=True, text=True).stdout)
win = [c for c in clients if c.get("title") == "rgss-psp"]
if win:
    (x, y), (w, h) = win[0]["at"], win[0]["size"]
    subprocess.run(["grim", "-g", f"{x},{y} {w}x{h}", out])
else:
    print("!! no window found")
p.terminate()
log, _ = p.communicate(timeout=5)
print(f"exit {p.returncode}\n{log}", end="")
