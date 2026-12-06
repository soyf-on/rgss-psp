#!/usr/bin/env python3
"""Packs a game copy's pre-decoded images (Graphics/**/*.rgi, made by
tools/imgpack.c) into one file, GAME/Graphics.rgp, that the engine opens
once: opening each image's own file was a large part of loading them on the
PSP (a memory stick folder with hundreds of files is slow to search).

  tools/rgipak.py GAME_DIR          (a copy of the game, never the Steam folder)

File: "RGP1", u32 entries, u32 index bytes, then the index -- per entry
u32 offset, u32 size, u16 name length, name (the path relative to GAME_DIR,
UTF-8, lower case, '/' separated, e.g. "graphics/characters/actor1.rgi") --
then the .rgi files' bytes. Little-endian."""
import os
import struct
import sys

def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    game = os.path.realpath(sys.argv[1])
    if "/steamapps/" in game + "/":
        raise SystemExit(f"refusing: {game} is inside a Steam library")
    entries = []
    for root, dirs, files in os.walk(os.path.join(game, "Graphics")):  # (doesn't follow symlinks)
        for f in files:
            if f.lower().endswith(".rgi"):
                p = os.path.join(root, f)
                name = os.path.relpath(p, game).replace(os.sep, "/").lower().encode("utf-8")
                entries.append((name, p))
    entries.sort()
    index_size = sum(10 + len(n) for n, _ in entries)
    offset = 12 + index_size
    index = bytearray()
    sizes = []
    for name, p in entries:
        size = os.path.getsize(p)
        index += struct.pack("<IIH", offset, size, len(name)) + name
        sizes.append(size)
        offset += size
    out = os.path.join(game, "Graphics.rgp")
    tmp = out + ".tmp"
    with open(tmp, "wb") as o:
        o.write(b"RGP1" + struct.pack("<II", len(entries), index_size))
        o.write(index)
        for (name, p), size in zip(entries, sizes):
            with open(p, "rb") as i:
                data = i.read()
            assert len(data) == size
            o.write(data)
    os.replace(tmp, out)
    print(f"{len(entries)} images, {offset / 1e6:.1f} MB -> {out}")

if __name__ == "__main__":
    main()
