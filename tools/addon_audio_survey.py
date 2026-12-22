"""How every workshop addon makes its sounds, and which of them PBS catches. Read-only.

  python tools/addon_audio_survey.py <workshop content dir> <out.json> [<addons folder>]

Reads each addon's Lua (nothing is written but <out.json>), strips comments, and counts the calls
of each sound route. "taken" routes reach EntityEmitSound, where PBS takes the sound over; "missed"
ones never do. "touches" are things that can get in PBS's way: other EntityEmitSound hooks, DSP
rooms, volume or sound functions replaced. Prints the totals; tools/addon_audio_survey.py --show
<out.json> <key> lists the addons that use one route, most first.
"""
import collections
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(__file__))
from gma import Stream, header, addon_file  # noqa: E402

ROUTES = {
    # reach EntityEmitSound: PBS takes them
    "taken": {
        "EmitSound": r"[:.]\s*EmitSound\s*\(",
        "EmitSound_global": r"(?<![:.\w])EmitSound\s*\(",
        "sound.Play": r"\bsound\s*\.\s*Play\s*\(",
        "CreateSound": r"(?<![:.\w])CreateSound\s*\(",
        "weapon_sound_fields": r"\.(?:Primary|Secondary)\s*\.\s*Sound\s*=|\bShootSound\w*\s*=",
    },
    # never do
    "missed": {
        "PlayFile": r"\bsound\s*\.\s*PlayFile\s*\(",
        "PlayURL": r"\bsound\s*\.\s*PlayURL\s*\(",
        "surface.PlaySound": r"\bsurface\s*\.\s*PlaySound\s*\(",
        "html_audio": r"<\s*(?:audio|video)\b|new\s+Audio\s*\(|AudioContext\b|youtube\.com/|YT\.Player",
        "ambient_generic": r"ambient_generic",
        "soundscape": r"env_soundscape|soundscape",
        "engine_effect": r"util\s*\.\s*Effect\s*\(\s*[\"'](?:Explosion|HelicopterMegaBomb|cball_explode|WaterSurfaceExplosion|ManhackSparks|StunstickImpact|Sparks)[\"']",
        "env_explosion": r"[\"']env_(?:explosion|physexplosion|ar2explosion)[\"']",
        "playsound_console": r"[\"'](?:play|playvol|playgamesound)\s+[\w/]",
        "sentence": r"EmitSentence\s*\(|:PlayScene\s*\(",
    },
    "touches": {
        "hook_EntityEmitSound": r"hook\s*\.\s*Add\s*\(\s*[\"']EntityEmitSound[\"']",
        "gamemode_EntityEmitSound": r"function\s+(?:GM|GAMEMODE)[:.]EntityEmitSound",
        "SetDSP": r"[:.]\s*SetDSP\s*\(",
        "dsp_convar": r"[\"'](?:dsp_\w+|snd_\w+|room_type|volume|dsp_room)[\"'\s]",
        "replaces_EmitSound": r"(?:meta|ENTITY|Entity|ENT_META|entmeta|PLAYER|_R\.Entity|EntityMeta)\w*\s*[.:\[]\s*[\"']?EmitSound[\"']?\]?\s*(?:=|\()\s*function|function\s+\w*(?:meta|META|Meta)\w*[:.]EmitSound",
        "replaces_sound_lib": r"\bsound\s*\.\s*(?:Play|PlayFile|PlayURL|Add)\s*=|(?<![.\w])CreateSound\s*=",
        "SoundDuration": r"\bSoundDuration\s*\(",
        "StopSound": r"[:.]\s*StopSound\s*\(",
        "HearSound": r"EmitHint|sound\s*\.\s*EmitHint\s*\(",
        "3d_channel": r"[\"'][^\"']*\b3d\b[^\"']*[\"']",
        "footstep_hook": r"[\"']PlayerFootstep[\"']",
        "own_occlusion": r"(?i)occlu(?:de|sion)[^\n]{0,60}(?:sound|audio|volume)|(?:sound|audio|muffl)[^\n]{0,60}occlu|muffled?\b",
        "speed_of_sound": r"(?i)speed\s*_?of\s*_?sound|soundspeed|1125|13503|18005",
        "vehicle_engine": r"(?i)enginesound|engine_sound|EngineSounds|rpm[^\n]{0,40}ChangePitch",
    },
}
COMPILED = {k: {n: re.compile(p) for n, p in v.items()} for k, v in ROUTES.items()}
COMMENT = re.compile(r"--\[(=*)\[.*?\]\1\]|/\*.*?\*/|--[^\n]*|(?<!:)//[^\n]*", re.S)


def survey(files):
    counts = collections.Counter()
    where = {}
    lua = 0
    for name, text in files:
        lua += 1
        text = COMMENT.sub(" ", text)
        for group in COMPILED.values():
            for key, rx in group.items():
                n = len(rx.findall(text))
                if n:
                    counts[key] += n
                    where.setdefault(key, []).append([name, n])
    return lua, counts, {k: sorted(v, key=lambda x: -x[1])[:6] for k, v in where.items()}


def workshop(root):
    for d in sorted(os.listdir(root)):
        folder = os.path.join(root, d)
        path = addon_file(folder) if os.path.isdir(folder) else None
        if not path:
            continue
        try:
            s = Stream(path)
            title, _, _, table = header(s)
            texts, sounds, maps = [], 0, 0
            last = max((i for i, (n, _) in enumerate(table) if n.endswith(".lua")), default=-1)
            for i, (name, size) in enumerate(table):
                sounds += name.startswith("sound/")
                maps += name.endswith(".bsp")
                if i > last:
                    continue
                if name.endswith(".lua"):
                    texts.append((name, s.read(size).decode("utf-8", "replace")))
                else:
                    s.skip(size)
            yield d, title, sounds, maps, texts
        except Exception as e:  # a broken download: said, not hidden
            yield d, f"ERROR {e}", 0, 0, []


def folders(root):
    for d in sorted(os.listdir(root)):
        base = os.path.join(root, d)
        if not os.path.isdir(os.path.join(base, "lua")):
            continue
        texts = []
        for at, _, names in os.walk(os.path.join(base, "lua")):
            for n in names:
                if n.endswith(".lua"):
                    p = os.path.join(at, n)
                    texts.append((os.path.relpath(p, base).replace("\\", "/"), open(p, encoding="utf-8", errors="replace").read()))
        yield "folder:" + d, d, 0, 0, texts


def show(path, key):
    rows = [r for r in json.load(open(path, encoding="utf-8")) if r["counts"].get(key)]
    for r in sorted(rows, key=lambda r: -r["counts"][key]):
        print(f'{r["counts"][key]:5} {r["id"]:>12} {r["title"][:60]:<60} ' + ", ".join(f"{n}({c})" for n, c in r["where"][key][:3]))


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if sys.argv[1] == "--show":
        show(sys.argv[2], sys.argv[3])
        sys.exit()
    rows = []
    sources = [workshop(sys.argv[1])] + ([folders(sys.argv[3])] if len(sys.argv) > 3 else [])
    for source in sources:
        for ident, title, sounds, maps, texts in source:
            lua, counts, where = survey(texts)
            rows.append({"id": ident, "title": title, "sounds": sounds, "maps": maps, "lua": lua, "counts": dict(counts), "where": where})
    json.dump(rows, open(sys.argv[2], "w", encoding="utf-8"), ensure_ascii=False)
    print(f'{len(rows)} addons, {sum(1 for r in rows if r["lua"])} with Lua, {sum(1 for r in rows if r["sounds"])} with sound files, {sum(1 for r in rows if r["maps"])} with maps, '
          f'{sum(1 for r in rows if r["title"].startswith("ERROR"))} unreadable')
    for group, routes in ROUTES.items():
        print(group)
        for key in routes:
            users = [r for r in rows if r["counts"].get(key)]
            print(f'  {key:26} {len(users):4} addons {sum(r["counts"][key] for r in users):6} calls')
