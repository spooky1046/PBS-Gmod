"""Animation events of a Source model (.mdl v44-49): which sequences fire sounds, footsteps or
other events, on the client or the server. Sound events in a model play without any Lua.

  python tools/mdl_events.py <model.mdl>
"""
import struct
import sys

# Event numbers (Source SDK eventlist.h / animationlayer): the ones that make sound.
KNOWN = {1004: "SCRIPT_EVENT_SOUND (server)", 1005: "SCRIPT_EVENT_SOUND_VOICE (server)", 5004: "AE_CL_PLAYSOUND (client)",
         5005: "AE_SV_PLAYSOUND? (server)", 6004: "CL_EVENT_FOOTSTEP_LEFT", 6005: "CL_EVENT_FOOTSTEP_RIGHT",
         6006: "CL_EVENT_MFOOTSTEP_LEFT", 6007: "CL_EVENT_MFOOTSTEP_RIGHT", 6008: "CL_EVENT_MFOOTSTEP_LEFT_LOUD",
         6009: "CL_EVENT_MFOOTSTEP_RIGHT_LOUD", 1006: "SCRIPT_EVENT_SENTENCE", 5001: "CL_EVENT_MUZZLEFLASH0"}
NEW_EVENT_STYLE = 1 << 10

data = open(sys.argv[1], "rb").read()
version = struct.unpack_from("<i", data, 4)[0]
numseq, seqindex = struct.unpack_from("<ii", data, 188)
print(f"version {version}, {numseq} sequences")


def cstr(ofs):
    end = data.find(b"\0", ofs)
    return data[ofs:end].decode("latin1")


for i in range(numseq):
    s = seqindex + i * 212
    label = cstr(s + struct.unpack_from("<i", data, s + 4)[0])
    numevents, eventindex = struct.unpack_from("<ii", data, s + 24)
    for k in range(numevents):
        e = s + eventindex + k * 80
        cycle, event, typ = struct.unpack_from("<fii", data, e)
        options = data[e + 12:e + 76].split(b"\0")[0].decode("latin1")
        name = KNOWN.get(event, "")
        if typ & NEW_EVENT_STYLE:
            name = cstr(e + struct.unpack_from("<i", data, e + 76)[0])
        print(f"  {label:<24} cycle {cycle:.2f}  event {event:<5} {name:<34} {options}")
