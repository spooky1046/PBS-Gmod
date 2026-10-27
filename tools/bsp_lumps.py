"""Sizes of the BSP lumps PBS reads (cl_map.lua LUMPS), per map: what a map costs PBS to read.

  python tools/bsp_lumps.py <map.bsp> [...]
"""
import struct
import sys

PBS_LUMPS = [0, 1, 2, 3, 5, 6, 7, 10, 12, 13, 14, 17, 18, 19, 26, 33, 35, 43, 44]
NAMES = {0: "entities", 1: "planes", 2: "texdata", 3: "vertexes", 5: "nodes", 6: "texinfo", 7: "faces", 10: "leafs",
         12: "edges", 13: "surfedges", 14: "models", 17: "leafbrushes", 18: "brushes", 19: "brushsides",
         26: "dispinfo", 33: "disp_verts", 35: "game lump", 43: "texdata strings", 44: "texdata table", 40: "pakfile"}

for path in sys.argv[1:]:
    with open(path, "rb") as f:
        head = f.read(8 + 64 * 16)
    ident, version = struct.unpack("<4si", head[:8])
    lumps = [struct.unpack("<iiii", head[8 + i * 16: 24 + i * 16]) for i in range(64)]
    total = sum(lumps[i][1] for i in PBS_LUMPS)
    print(f"{path.split(chr(92))[-1]}: version {version}, PBS reads {total / 1048576:.1f} MB; pakfile {lumps[40][1] / 1048576:.0f} MB")
    for i in sorted(PBS_LUMPS, key=lambda i: -lumps[i][1])[:6]:
        ofs, length, ver, fourcc = lumps[i]
        print(f"    {NAMES.get(i, i):<16} {length / 1048576:8.1f} MB" + ("  (LZMA)" if fourcc else ""))
