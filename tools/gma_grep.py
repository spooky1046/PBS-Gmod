"""Search the Lua of every workshop addon for a pattern, without extracting anything to disk.

  python tools/gma_grep.py <workshop content dir> <regex> [context lines]

Prints addon id, title, file and line for every match (read-only; .gma and LZMA .bin).
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(__file__))
from gma import Stream, header, addon_file  # noqa: E402

root, pattern = sys.argv[1], re.compile(sys.argv[2])
context = int(sys.argv[3]) if len(sys.argv) > 3 else 0

for d in sorted(os.listdir(root)):
    folder = os.path.join(root, d)
    path = addon_file(folder) if os.path.isdir(folder) else None
    if not path:
        continue
    try:
        s = Stream(path)
        title, _, _, files = header(s)
        for name, size in files:
            if not name.endswith(".lua"):
                s.skip(size)
                continue
            text = s.read(size).decode("utf-8", "replace").splitlines()
            for i, line in enumerate(text):
                if pattern.search(line):
                    print(f"{d} [{title}] {name}:{i + 1}")
                    for j in range(max(0, i - context), min(len(text), i + context + 1)):
                        print(("  > " if j == i else "    ") + text[j].rstrip()[:200])
    except Exception as e:
        print(f"{d}: error {e}")
