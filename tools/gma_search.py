"""Search the addon index (tools/gma.py index) by title or file name.

  python tools/gma_search.py <index.jsonl> title <word> [word ...]
  python tools/gma_search.py <index.jsonl> file <substring> [substring ...]
  python tools/gma_search.py <index.jsonl> maps            every map, biggest first
"""
import json
import sys

rows = [json.loads(l) for l in open(sys.argv[1], encoding="utf-8")]
mode, words = sys.argv[2], [w.lower() for w in sys.argv[3:]]

if mode == "title":
    for r in rows:
        t = (r.get("title") or "").lower()
        if any(w in t for w in words):
            files = r.get("files", [])
            lua = sum(1 for f, _ in files if f.endswith(".lua"))
            snd = sum(1 for f, _ in files if f.startswith("sound/"))
            print(f'{r["id"]:>12}  {r.get("title")}  ({len(files)} files, {lua} lua, {snd} sounds)')
elif mode == "file":
    for r in rows:
        hits = [f for f, _ in r.get("files", []) if any(w in f.lower() for w in words)]
        if hits:
            print(f'{r["id"]:>12}  {r.get("title")}: ' + ", ".join(hits[:6]) + (" ..." if len(hits) > 6 else ""))
elif mode == "maps":
    maps = [(size, f, r["id"], r.get("title")) for r in rows for f, size in r.get("files", []) if f.lower().endswith(".bsp")]
    for size, f, i, t in sorted(maps, reverse=True):
        print(f"{size / 1048576:8.1f} MB  {f:<50} {i:>12}  {t}")
