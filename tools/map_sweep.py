"""Bakes every workshop map offline and notes how each one goes. Read-only for the addons.

  python tools/map_sweep.py <workshop content dir> <scratch dir> <out.jsonl> [level ...]

For each .bsp in each addon: copies it to the scratch folder, runs pbs_soundmap_tests.exe
"ultra <bsp> <level> list" for each level (fast and normal by default), adds one line to
<out.jsonl> per map and level, and deletes the copy. Maps already in <out.jsonl> are skipped, so it
can be stopped and started again. It waits while the game runs, and works at low priority.
PBS_SWEEP_EXE names another build's test program (to compare two builds).
"""
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(__file__))
from gma import Stream, header, addon_file, extract  # noqa: E402

EXE = os.environ.get("PBS_SWEEP_EXE") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "module", "build", "RelWithDebInfo", "pbs_soundmap_tests.exe")
TIMEOUT = 900
LOW = getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0)


def game_running():
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq gmod.exe", "/NH"], capture_output=True, text=True).stdout
    return "gmod.exe" in out


def number(pattern, text, kind=float):
    m = re.search(pattern, text)
    return kind(m.group(1)) if m else None


def bake(bsp, level):
    started = time.time()
    try:
        p = subprocess.run([EXE, "ultra", bsp, level, "list"], capture_output=True, text=True, errors="replace", timeout=TIMEOUT, creationflags=LOW)
        text, code = p.stdout, p.returncode
    except subprocess.TimeoutExpired as e:
        text, code = (e.stdout or b"").decode("utf-8", "replace") if isinstance(e.stdout, bytes) else (e.stdout or ""), "timeout"
    r = {"code": code, "wall": round(time.time() - started, 1)}
    if "RESULT" not in text:
        r["error"] = "\n".join(l for l in text.splitlines() if not l.startswith("  "))[-300:] or "no output"
        r["lastStep"] = (text.strip().splitlines() or [""])[-1].strip()
        return r
    r["voxel"] = number(r"cubes ([\d.]+)", text)
    r["airM"] = number(r"air ([\d.]+) M", text)
    r["rooms"] = number(r"(\d+) rooms", text, int)
    r["spaces"] = number(r"(\d+) spaces", text, int)
    r["portals"] = number(r"(\d+) portals", text, int)
    m = re.search(r"doors (\d+) of (\d+) linked, (\d+) sealed", text)
    if m:
        r["doorsLinked"], r["doors"], r["sealed"] = map(int, m.groups())
    r["seconds"] = number(r"outdoor share [\d.]+; ([\d.]+) s", text)
    r["outdoor"] = number(r"outdoor share ([\d.]+)", text)
    r["peakMB"] = number(r"peak (\d+) MB", text, int)
    r["loadedMB"] = number(r"loaded (\d+) MB", text, int)
    r["fileKB"] = number(r"file (\d+) KB", text, int)
    r["ducts"] = number(r"(\d+) ducts", text, int)
    r["indoor"] = number(r"(\d+) indoor rooms", text, int)
    m = re.search(r"phases ([\d./]+) s", text)
    r["phases"] = [float(x) for x in m.group(1).split("/")] if m else None
    r["sealedM3"] = [float(x) for x in re.findall(r"cubes, ([\d.]+) m3", text)]
    r["unlinked"] = [l.strip()[:200] for l in text.splitlines() if l.startswith("  unlinked door")][:40]
    r["memory"] = [l.strip()[-120:] for l in text.splitlines() if l.startswith("MEMORY")]
    return r


def main():
    root, scratch, out = sys.argv[1:4]
    levels = sys.argv[4:] or ["fast", "normal"]
    os.makedirs(scratch, exist_ok=True)
    done = set()
    if os.path.exists(out):
        done = {(r["map"], r["level"]) for r in map(json.loads, open(out, encoding="utf-8"))}
    work = []
    for d in sorted(os.listdir(root)):
        folder = os.path.join(root, d)
        path = addon_file(folder) if os.path.isdir(folder) else None
        if not path:
            continue
        try:
            for name, size in header(Stream(path))[3]:
                if name.lower().endswith(".bsp"):
                    work.append((size, name, path, d))
        except Exception:
            continue
    work.sort()   # small ones first: most of the picture early
    print(f"{len(work)} maps", flush=True)
    for size, name, path, ident in work:
        todo = [l for l in levels if (name, l) not in done]
        if not todo:
            continue
        while game_running():
            time.sleep(30)
        bsp = os.path.join(scratch, *name.split("/"))
        try:
            extract(path, scratch, [name])
            for level in todo:
                r = {"map": name, "level": level, "addon": ident, "bspMB": round(size / 1048576, 1), **bake(bsp, level)}
                with open(out, "a", encoding="utf-8", newline="\n") as f:
                    f.write(json.dumps(r) + "\n")
                print(name, level, r.get("seconds"), r.get("error", "")[:120], flush=True)
        except Exception as e:
            print(name, "failed:", e, flush=True)
        finally:
            if os.path.exists(bsp):
                os.remove(bsp)


if __name__ == "__main__":
    main()
