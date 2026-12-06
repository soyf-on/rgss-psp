#!/usr/bin/env python3
"""Copies a VX Ace game folder (unpacked: Data/, Graphics/, Fonts/, ...) and
the engine to a PSP game folder, e.g. on the memory stick:

  tools/psp_install.py GAME_DIR /run/media/USER/disk/PSP/GAME/rgss-psp

File names with non-ASCII characters (e.g. Japanese) are stored with those
bytes written as %XX, which the engine also looks for; the PSP's file API
can't open such names directly. Unchanged files (same size) are skipped, and
files from earlier installs that the game no longer has are left alone.
First piece of the converter."""
import os
import shutil
import sys

FOLDERS = ["Data", "Graphics", "Fonts", "Audio", "Movies", "System"]
TOP_FILES = ["Graphics.rgp"]  # all pre-decoded images in one file (tools/rgipak.py)
SKIP_EXT = {".dll", ".exe", ".src"}


def encode(name: str) -> str:
    out = []
    for b in name.encode("utf-8"):
        out.append(f"%{b:02X}" if b >= 0x80 else chr(b))
    return "".join(out)


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    game, dest = sys.argv[1], sys.argv[2]
    here = os.path.dirname(os.path.abspath(__file__))
    eboot = os.path.join(here, "..", "build", "psp", "EBOOT.PBP")
    os.makedirs(dest, exist_ok=True)
    copied = skipped = renamed = 0
    jobs = [(eboot, os.path.join(dest, "EBOOT.PBP"))]
    for f in TOP_FILES: # (single files next to the folders)
        if os.path.isfile(os.path.join(game, f)):
            jobs.append((os.path.join(game, f), os.path.join(dest, f)))
    for top in FOLDERS:
        src_top = os.path.join(game, top)
        if not os.path.isdir(src_top):
            continue
        for root, _dirs, files in os.walk(src_top, followlinks=True):
            rel = os.path.relpath(root, game)
            for f in files:
                if os.path.splitext(f)[1].lower() in SKIP_EXT:
                    continue
                enc = encode(f)
                renamed += enc != f
                jobs.append((os.path.join(root, f), os.path.join(dest, encode(rel), enc)))
    for src, dst in jobs:
        if os.path.exists(dst) and os.path.getsize(dst) == os.path.getsize(src):
            skipped += 1
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        copied += 1
    print(f"copied {copied}, unchanged {skipped}, {renamed} names encoded -> {dest}")


if __name__ == "__main__":
    main()
