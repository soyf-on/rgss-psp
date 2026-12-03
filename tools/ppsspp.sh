#!/bin/sh
# Dev helper: runs build/psp/EBOOT.PBP in PPSSPP (Flatpak) for N seconds,
# screenshots the window, and prints what the PSP program wrote to stdout/stderr.
# Usage: tools/ppsspp.sh OUT.png [seconds] [EBOOT.PBP]
out="$1"; secs="${2:-8}"; eboot="$(realpath "${3:-build/psp/EBOOT.PBP}")"
log="$(dirname "$out")/ppsspp.log"
rm -f "$log"
flatpak run --filesystem="$(dirname "$out")" org.ppsspp.PPSSPP -d --log="$log" \
  "$eboot" >/dev/null 2>&1 &
python3 - "$out" "$secs" <<'PY'
import json, subprocess, sys, time
time.sleep(float(sys.argv[2]))
cl = json.loads(subprocess.run(["hyprctl", "clients", "-j"], capture_output=True, text=True).stdout)
w = [c for c in cl if "ppsspp" in c.get("class", "").lower()]
if w:
    (x, y), (ww, hh) = w[0]["at"], w[0]["size"]
    subprocess.run(["grim", "-g", f"{x},{y} {ww}x{hh}", sys.argv[1]])
else:
    print("!! no PPSSPP window found")
PY
flatpak kill org.ppsspp.PPSSPP 2>/dev/null
wait 2>/dev/null
grep -E 'PRINTF\]' "$log" | sed 's/.*sceIo.cpp:[0-9]* //'
