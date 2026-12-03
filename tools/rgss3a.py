#!/usr/bin/env python3
"""Reads RPG Maker VX Ace archives (Game.rgss3a). Never modifies the archive.

Usage:
  tools/rgss3a.py list    GAME.rgss3a
  tools/rgss3a.py extract GAME.rgss3a OUT_DIR [PREFIX]   (e.g. PREFIX "Data/")

Format (RGSSAD v3): "RGSSAD\\0" + version byte 3, then a u32 seed; the header
key is seed*9+3. Entries follow, each four u32s XORed with the key (offset,
size, file key, name length) and the name XORed byte-wise with the key's
bytes. An offset of 0 ends the list. File data is XORed per 4-byte block
with the file key, which advances as key = key*7+3 after each block.
"""
import os
import struct
import sys


def read_entries(f):
    if f.read(8) != b"RGSSAD\0\x03":
        raise SystemExit("not an RGSS3 archive")
    key = (struct.unpack("<I", f.read(4))[0] * 9 + 3) & 0xFFFFFFFF
    entries = []
    while True:
        raw = f.read(16)
        if len(raw) < 16:
            break
        offset, size, fkey, nlen = (v ^ key for v in struct.unpack("<4I", raw))
        if offset == 0:
            break
        name = bytes(b ^ ((key >> (8 * (i % 4))) & 0xFF) for i, b in enumerate(f.read(nlen)))
        entries.append((name.decode("utf-8").replace("\\", "/"), offset, size, fkey))
    return entries


def decrypt(data, key):
    out = bytearray(data)
    n = len(out)
    pad = (-n) % 4
    out += b"\0" * pad
    words = list(struct.unpack(f"<{len(out) // 4}I", out))
    for i in range(len(words)):
        words[i] ^= key
        key = (key * 7 + 3) & 0xFFFFFFFF
    return struct.pack(f"<{len(words)}I", *words)[:n]


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ("list", "extract"):
        raise SystemExit(__doc__)
    with open(sys.argv[2], "rb") as f:
        entries = read_entries(f)
        if sys.argv[1] == "list":
            for name, _, size, _ in entries:
                print(f"{size:>10}  {name}")
            print(f"{len(entries)} files, {sum(e[2] for e in entries)} bytes")
            return
        out_dir = sys.argv[3]
        prefix = sys.argv[4] if len(sys.argv) > 4 else ""
        count = 0
        for name, offset, size, fkey in entries:
            if not name.startswith(prefix):
                continue
            f.seek(offset)
            path = os.path.join(out_dir, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as o:
                o.write(decrypt(f.read(size), fkey))
            count += 1
        print(f"extracted {count} files to {out_dir}")


if __name__ == "__main__":
    main()
