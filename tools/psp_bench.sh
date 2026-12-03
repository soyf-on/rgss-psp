#!/bin/sh
# Dev helper: runs the PSP build in PPSSPP through the autoplay (local/bs1enc)
# and prints the average script/draw time per frame on the first outdoor map
# (frames 4200+). Relative numbers only: the emulator isn't a real PSP.
# Usage: tools/psp_bench.sh [label]
cd "$(dirname "$0")/.."
cp build/psp/EBOOT.PBP local/bs1enc/
rm -f local/bs1enc/rgss_log.txt local/bs1enc/rgss_trace.txt
PSP_MEMLIMIT_KB=14336 tools/ppsspp_shot.sh local/bs1enc 330 99999 >/dev/null 2>&1
python3 - "$1" <<'PY'
import re, sys
rows = [l for l in open("local/bs1enc/rgss_log.txt") if l.startswith("[perf]")]
vals = [tuple(float(x) for x in re.findall(r"(script|draw) ([\d.]+) ms", l) and
              [m[1] for m in re.findall(r"(script|draw) ([\d.]+) ms", l)]) for l in rows]
tail = vals[14:]  # frames 4200+ (reports every 300 frames)
if not tail:
    print(sys.argv[1], "not enough frames:", len(vals), "reports"); sys.exit()
s = sum(v[0] for v in tail) / len(tail); d = sum(v[1] for v in tail) / len(tail)
print(f"{sys.argv[1]}: script {s:.2f} ms, draw {d:.2f} ms per frame on the map ({len(tail)} reports)")
PY
