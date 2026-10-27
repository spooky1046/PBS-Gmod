"""Read Garry's Mod workshop addons (.gma, and the LZMA-packed _legacy .bin) without the game.

  python tools/gma.py index <workshop content dir> <out.jsonl>
      one line per addon: id, title, description, author, files [[name, size], ...]
  python tools/gma.py extract <addon file> <out dir> [substring ...]
      writes the addon's files (only those whose path contains a substring, if given)

Read-only: the addons are never changed. Format: GMAD header (version, steam id, time, required
content, title, description, author, addon version), then the file table (number, name, size,
crc) up to number 0, then the files' contents in table order.
"""
import json
import lzma
import os
import struct
import sys


class Stream:
    """Bytes of an addon, from a plain .gma or an LZMA-packed .bin, read in order."""

    def __init__(self, path):
        self.f = open(path, "rb")
        self.lz = None
        self.buf = b""
        self.pos = 0
        self.total = 0
        if not path.lower().endswith(".gma"):
            head = self.f.read(4)
            self.f.seek(0)
            if head != b"GMAD":
                self.lz = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)

    def _fill(self, n):
        while len(self.buf) - self.pos < n:
            chunk = self.f.read(1 << 20)
            if not chunk:
                break
            if self.lz:
                chunk = self.lz.decompress(chunk)
            self.buf = self.buf[self.pos:] + chunk
            self.total += self.pos
            self.pos = 0

    def read(self, n):
        self._fill(n)
        out = self.buf[self.pos:self.pos + n]
        self.pos += len(out)
        return out

    def skip(self, n):
        while n > 0:
            take = min(n, 1 << 22)
            got = self.read(take)
            if not got:
                break
            n -= len(got)

    def cstr(self):
        out = bytearray()
        while True:
            self._fill(1)
            if self.pos >= len(self.buf):
                break
            i = self.buf.find(b"\0", self.pos)
            if i < 0:
                out += self.buf[self.pos:]
                self.pos = len(self.buf)
                continue
            out += self.buf[self.pos:i]
            self.pos = i + 1
            break
        return out.decode("utf-8", "replace")


def header(s):
    if s.read(4) != b"GMAD":
        raise ValueError("not a GMA")
    version = s.read(1)[0]
    s.read(16)  # steam id, timestamp
    if version > 1:
        while s.cstr():
            pass  # required content
    title, desc, author = s.cstr(), s.cstr(), s.cstr()
    s.read(4)  # addon version
    files = []
    while True:
        (num,) = struct.unpack("<I", s.read(4))
        if num == 0:
            break
        name = s.cstr()
        (size,) = struct.unpack("<q", s.read(8))
        s.read(4)  # crc
        files.append([name, size])
    return title, desc, author, files


def addon_file(folder):
    for n in sorted(os.listdir(folder)):
        if n.lower().endswith((".gma", ".bin")):
            return os.path.join(folder, n)
    return None


def index(root, out_path):
    with open(out_path, "w", encoding="utf-8") as out:
        for d in sorted(os.listdir(root)):
            folder = os.path.join(root, d)
            if not os.path.isdir(folder):
                continue
            path = addon_file(folder)
            if not path:
                continue
            try:
                title, desc, author, files = header(Stream(path))
                out.write(json.dumps({"id": d, "file": os.path.basename(path), "title": title, "description": desc[:400],
                                      "author": author, "files": files}) + "\n")
            except Exception as e:  # a damaged or unusual addon: listed with the error
                out.write(json.dumps({"id": d, "file": os.path.basename(path), "error": str(e)}) + "\n")


def extract(path, out_dir, wanted):
    s = Stream(path)
    _, _, _, files = header(s)
    for name, size in files:
        if wanted and not any(w.lower() in name.lower() for w in wanted):
            s.skip(size)
            continue
        target = os.path.join(out_dir, *name.split("/"))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, "wb") as f:
            left = size
            while left > 0:
                chunk = s.read(min(left, 1 << 22))
                if not chunk:
                    break
                f.write(chunk)
                left -= len(chunk)


if __name__ == "__main__":
    if sys.argv[1] == "index":
        index(sys.argv[2], sys.argv[3])
    elif sys.argv[1] == "extract":
        extract(sys.argv[2], sys.argv[3], sys.argv[4:])
