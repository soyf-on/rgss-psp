#!/bin/sh
# Dev helper: runs a game folder's EBOOT.PBP in PPSSPP off-screen (nothing on
# your screen), saving the listed frames as rgss_shot_<frame>.png in that
# folder (via rgss_shot.txt), then prints what the program logged.
# Needs the software renderer so the emulated VRAM really holds each frame:
# put a per-game file PSP/SYSTEM/<game id>_ppsspp.ini in PPSSPP's config
# with "[Graphics]" / "SoftwareRenderer = True" (game id from ppsspp.log).
# Set PSP_MEMLIMIT_KB to make the emulator's 52 MB act like a real PSP's
# ~38 MB (e.g. 14336), via rgss_memlimit.txt.
# Usage: tools/ppsspp_shot.sh GAME_DIR SECONDS FRAME...
dir="$(realpath "$1")"; secs="$2"; shift 2
log="$dir/ppsspp.log"
rm -f "$dir"/rgss_shot_*.png "$log"
echo "$@" > "$dir/rgss_shot.txt"
if [ -n "$PSP_MEMLIMIT_KB" ]; then echo "$PSP_MEMLIMIT_KB" > "$dir/rgss_memlimit.txt"; else rm -f "$dir/rgss_memlimit.txt"; fi
timeout -s KILL "$secs" flatpak run --env=SDL_VIDEODRIVER=offscreen --env=SDL_AUDIODRIVER=dummy --filesystem="$dir" \
  org.ppsspp.PPSSPP --graphics=software --loglevel=${PSP_DEBUGLOG:+5}${PSP_DEBUGLOG:-4} --log="$log" "$dir/EBOOT.PBP" >/dev/null 2>&1
flatpak kill org.ppsspp.PPSSPP 2>/dev/null
rm -f "$dir/rgss_shot.txt" "$dir/rgss_memlimit.txt"
grep -E 'PRINTF\]' "$log" | sed 's/.*sceIo.cpp:[0-9]* //'
ls "$dir"/rgss_shot_*.png 2>/dev/null
