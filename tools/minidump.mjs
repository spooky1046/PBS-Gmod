// Minimal minidump reader: prints the exception code, the faulting address and which loaded
// module it falls in, plus the modules on the faulting thread's raw stack (a rough
// "who was involved" list). Usage: node tools/minidump.mjs <file.dmp>
//
// Format reference: MINIDUMP_HEADER / MINIDUMP_DIRECTORY / MINIDUMP_EXCEPTION_STREAM /
// MINIDUMP_MODULE_LIST / MINIDUMP_THREAD_LIST / MINIDUMP_MEMORY_LIST (minidumpapiset.h).

import { readFileSync } from "node:fs";

const buf = readFileSync(process.argv[2]);
if (buf.toString("latin1", 0, 4) !== "MDMP") throw new Error("not a minidump");

const u32 = (o) => buf.readUInt32LE(o);
const u64 = (o) => buf.readBigUInt64LE(o);
const streamCount = u32(8);
const dirRva = u32(12);
const streams = new Map();
for (let i = 0; i < streamCount; i++) {
  const o = dirRva + i * 12;
  streams.set(u32(o), { size: u32(o + 4), rva: u32(o + 8) });
}

const str = (rva) => {
  if (!rva) return "";
  const len = u32(rva);
  return buf.toString("utf16le", rva + 4, rva + 4 + len);
};

// Modules (stream 4).
const modules = [];
const ml = streams.get(4);
if (ml) {
  const n = u32(ml.rva);
  for (let i = 0; i < n; i++) {
    const o = ml.rva + 4 + i * 108;
    const base = u64(o);
    const size = BigInt(u32(o + 8));
    const name = str(u32(o + 20));
    modules.push({ base, end: base + size, name: name.split("\\").pop(), path: name });
  }
}
const moduleOf = (addr) => {
  const m = modules.find((m) => addr >= m.base && addr < m.end);
  return m ? `${m.name}+0x${(addr - m.base).toString(16)}` : `0x${addr.toString(16)} (no module)`;
};

// Exception (stream 6).
const ex = streams.get(6);
let faultThread = null;
if (ex) {
  faultThread = u32(ex.rva);
  const rec = ex.rva + 8;
  const code = u32(rec);
  const addr = u64(rec + 16);
  const nParams = u32(rec + 24);
  const params = [];
  for (let i = 0; i < Math.min(nParams, 15); i++) params.push(u64(rec + 32 + i * 8));
  console.log(`exception 0x${code.toString(16)} at ${moduleOf(addr)} (thread ${faultThread})`);
  if (code === 0xc0000005 && params.length >= 2) {
    const kind = ["read", "write", "", "", "", "", "", "", "execute"][Number(params[0])] ?? params[0];
    console.log(`  access violation: ${kind} of 0x${params[1].toString(16)}`);
  }
} else {
  console.log("no exception stream");
}

// Raw stack of the faulting thread (threads: stream 3), scanned for return addresses.
const tl = streams.get(3);
if (tl && faultThread !== null) {
  const n = u32(tl.rva);
  for (let i = 0; i < n; i++) {
    const o = tl.rva + 4 + i * 48;
    if (u32(o) !== faultThread) continue;
    const stackStart = u64(o + 24);
    const stackSize = u32(o + 32);
    const stackRva = u32(o + 36);
    const seen = [];
    for (let p = 0; p + 8 <= stackSize; p += 8) {
      const v = buf.readBigUInt64LE(stackRva + p);
      const m = modules.find((m) => v >= m.base && v < m.end);
      if (m && !m.name.match(/^(ntdll|KERNELBASE|kernel32)\.dll$/i)) seen.push(`${m.name}+0x${(v - m.base).toString(16)}`);
    }
    console.log(`stack scan (${stackStart.toString(16)}, ${stackSize} bytes), first 25 code addresses:`);
    for (const s of seen.slice(0, 25)) console.log("  " + s);
  }
}

const interesting = modules.filter((m) => /pbs|phonon|gwater|vrmod|lua_shared|client|server|engine/i.test(m.name));
console.log("modules of interest:", interesting.map((m) => m.name).join(", "));
