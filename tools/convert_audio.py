#!/usr/bin/env python3
"""Converts a VX Ace game's Audio folder(s) for the PSP build (needs ffmpeg).

  tools/convert_audio.py OUT_GAME_DIR SRC [SRC...]

Each SRC is an Audio folder (with BGM/BGS/ME/SE inside), or a folder of files
named like "Audio\\BGM\\x.ogg" (what 7-Zip makes of some patch archives).
Later sources replace earlier files of the same name. Writes:

  OUT/Audio/BGM/<name>.mp3   44.1 kHz stereo, 128 kbps  (PSP Media Engine)
  OUT/Audio/BGS/<name>.mp3   44.1 kHz stereo, 96 kbps
  OUT/Audio/ME/<name>.wav    44.1 kHz stereo 16-bit PCM (streamed)
  OUT/Audio/SE/<name>.wav    22.05 kHz mono 16-bit PCM  (kept in memory)
  <name>.loop next to it     "start end" in output samples, from the
                             LOOPSTART/LOOPLENGTH tags RPG Maker reads

MP3s have no Xing/ID3 header frames, so the decoder's output starts with the
encoder delay (1105 samples, measured), which the loop points include.
Unchanged inputs are skipped (by size/mtime noted in the output's .src file).
"""
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

KINDS = {
    "BGM": ("mp3", ["-c:a", "libmp3lame", "-b:a", "128k", "-ar", "44100", "-ac", "2", "-write_xing", "0", "-id3v2_version", "0"], 44100),
    "BGS": ("mp3", ["-c:a", "libmp3lame", "-b:a", "96k", "-ar", "44100", "-ac", "2", "-write_xing", "0", "-id3v2_version", "0"], 44100),
    "ME": ("wav", ["-c:a", "pcm_s16le", "-ar", "44100", "-ac", "2"], 44100),
    "SE": ("wav", ["-c:a", "pcm_s16le", "-ar", "22050", "-ac", "1"], 22050),
}
MP3_DELAY = 1105
EXT_PRIORITY = {".ogg": 3, ".mp3": 2, ".wav": 1, ".m4a": 0, ".wma": 0}


def collect(srcs):
    found = {}  # (kind, base) -> (priority, path)
    for src in srcs:
        entries = []
        for root, _, files in os.walk(src):
            for f in files:
                entries.append(os.path.join(root, f))
        for path in entries:
            rel = os.path.relpath(path, src).replace("\\", "/")
            parts = rel.split("/")
            if parts[0] == "Audio":
                parts = parts[1:]
            if len(parts) != 2 or parts[0] not in KINDS:
                continue
            base, ext = os.path.splitext(parts[1])
            if ext.lower() not in EXT_PRIORITY:
                continue
            key = (parts[0], base)
            prio = EXT_PRIORITY[ext.lower()]
            old = found.get(key)
            # a later source always wins; within one source, the preferred extension
            if old is None or old[2] != src or prio > old[0]:
                found[key] = (prio, path, src)
    return {k: v[1] for k, v in found.items()}


def loop_tags(path):
    try:
        out = subprocess.run(["ffprobe", "-v", "error", "-show_entries",
                              "stream=sample_rate:stream_tags=LOOPSTART,LOOPLENGTH", "-of", "json", path],
                             capture_output=True, text=True, check=True).stdout
        st = json.loads(out)["streams"][0]
        tags = {k.upper(): v for k, v in st.get("tags", {}).items()}
        if "LOOPSTART" not in tags:
            return None
        rate = int(st["sample_rate"])
        start = int(tags["LOOPSTART"])
        length = int(tags["LOOPLENGTH"]) if "LOOPLENGTH" in tags else None
        return rate, start, length
    except Exception:
        return None


def convert(job):
    kind, base, src, out_dir = job
    ext, args, rate = KINDS[kind]
    out = os.path.join(out_dir, kind, base + "." + ext)
    stamp = out + ".src"
    st = os.stat(src)
    sig = f"{src}|{st.st_size}|{int(st.st_mtime)}|v1"
    if os.path.exists(out) and os.path.exists(stamp) and open(stamp).read() == sig:
        return "skip"
    os.makedirs(os.path.dirname(out), exist_ok=True)
    r = subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", src, "-vn", "-map_metadata", "-1"] + args + [out],
                       capture_output=True, text=True)
    if r.returncode != 0:
        return f"FAILED {kind}/{base}: {r.stderr.strip()[:200]}"
    loop = loop_tags(src)
    loop_file = os.path.join(out_dir, kind, base + ".loop")
    if loop:
        src_rate, start, length = loop
        k = rate / src_rate
        delay = MP3_DELAY if ext == "mp3" else 0
        s = round(start * k) + delay
        e = round((start + length) * k) + delay if length else -1
        with open(loop_file, "w") as f:
            f.write(f"{s} {e}\n")
    elif os.path.exists(loop_file):
        os.remove(loop_file)
    with open(stamp, "w") as f:
        f.write(sig)
    return "ok"


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    out_dir = os.path.join(sys.argv[1], "Audio")
    # Never write into a source (or a Steam install): the output overwriting
    # the files it reads from destroys them. Paths are resolved, so a
    # symlinked output folder pointing into a source is caught too.
    real_out = os.path.realpath(out_dir)
    for src in sys.argv[2:]:
        real_src = os.path.realpath(src)
        if real_out == real_src or real_out.startswith(real_src + os.sep) or real_src.startswith(real_out + os.sep):
            raise SystemExit(f"refusing: output {real_out} overlaps source {real_src}")
    if "/steamapps/" in real_out:
        raise SystemExit(f"refusing: output {real_out} is inside a Steam library")
    files = collect(sys.argv[2:])
    jobs = [(kind, base, path, out_dir) for (kind, base), path in sorted(files.items())]
    print(f"{len(jobs)} files")
    results = {}
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        for job, res in zip(jobs, ex.map(convert, jobs)):
            results[res] = results.get(res, 0) + 1
            if res.startswith("FAILED"):
                print(res)
    print(", ".join(f"{k}: {v}" for k, v in results.items() if not k.startswith("FAILED")))


if __name__ == "__main__":
    main()
