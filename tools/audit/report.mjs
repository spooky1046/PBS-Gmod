// Builds the M0 coverage report from a pbs_audit session folder.
// Usage: node tools/audit/report.mjs reports/raw/<session> [out.md]
//
// Input: JSON-lines logs written by the audit addon (one file per realm and map load),
// plus console.log from -condebug if present. Output: a Markdown report and a JSON
// summary next to it.

import { readFileSync, readdirSync, writeFileSync, existsSync } from "node:fs";
import { join, basename } from "node:path";

const dir = process.argv[2];
if (!dir) {
  console.error("usage: node report.mjs <session dir> [out.md]");
  process.exit(1);
}
const session = basename(dir);
const outPath = process.argv[3] ?? join(dir, "..", "..", `M0_${session}.md`);

// ---------- load ----------
const records = [];
const files = readdirSync(dir).filter((f) => f.endsWith(".txt") && /_(sv|cl)_/.test(f));
for (const f of files) {
  const lines = readFileSync(join(dir, f), "utf8").split("\n");
  for (const line of lines) {
    if (!line.trim()) continue;
    try {
      const rec = JSON.parse(line);
      rec.file = f;
      records.push(rec);
    } catch {
      // A torn last line from a killed process is expected; skip it.
    }
  }
}
records.sort((a, b) => a.t - b.t);
const SV = records.filter((r) => r.r === "SV");
const CL = records.filter((r) => r.r === "CL");

// ---------- helpers ----------
const count = (arr, keyFn) => {
  const m = new Map();
  for (const x of arr) {
    const k = keyFn(x);
    if (k === undefined) continue;
    m.set(k, (m.get(k) ?? 0) + 1);
  }
  return [...m.entries()].sort((a, b) => b[1] - a[1]);
};
const pct = (p, arr) => {
  if (!arr.length) return 0;
  const s = [...arr].sort((a, b) => a - b);
  return s[Math.min(s.length - 1, Math.floor((p / 100) * s.length))];
};
const table = (header, rows) =>
  [`| ${header.join(" | ")} |`, `|${header.map(() => "---").join("|")}|`, ...rows.map((r) => `| ${r.join(" | ")} |`)].join("\n");
const esc = (s) => String(s ?? "").replace(/\|/g, "\\|");

// Scenario windows come from the server's markers.
const windows = [];
{
  let open = null;
  for (const r of SV) {
    if (r.k !== "MK") continue;
    if (r.what === "scenario_start") open = { name: r.name, start: r.t, end: Infinity, file: r.file };
    if (r.what === "scenario_end" && open) {
      open.end = r.t;
      windows.push(open);
      open = null;
    }
  }
  if (open) windows.push(open);
}
const scenarioOf = (r) => windows.find((w) => r.t >= w.start && r.t <= w.end)?.name ?? "(none)";

// Sub-markers inside scenarios (weapons, channel tests...).
const subMarks = SV.filter((r) => r.k === "MK" && !["scenario_start", "scenario_end", "all_done"].includes(r.what));

const EV = records.filter((r) => r.k === "EV");
const WR = records.filter((r) => r.k === "WR");
const RS = new Map(records.filter((r) => r.k === "RS").map((r) => [`${r.r}:${r.file}:${r.id}`, r]));
const resultOf = (ev) => RS.get(`${ev.r}:${ev.file}:${ev.id}`);

// ---------- report ----------
const out = [];
const meta = records.filter((r) => r.k === "MT");
const starts = meta.filter((m) => m.what === "start");
const errors = meta.filter((m) => m.what === "error");
const settings = meta.find((m) => m.what === "audio_settings");

out.push(`# M0 coverage audit: ${session}`);
out.push("");
out.push(`Generated ${new Date().toISOString()} from ${files.length} log files, ${records.length} records.`);
out.push("");
out.push("## Run");
out.push(
  table(
    ["realm", "map", "arch", "os", "branch", "gmod", "addons", "singleplayer"],
    starts.map((s) => [s.r, s.map, s.arch, s.os, s.branch, s.gmod, s.addons, s.sp])
  )
);
if (settings) out.push("\nClient audio settings: `" + JSON.stringify(settings.settings) + "`");
out.push(`\nScenarios run: ${windows.map((w) => w.name).join(", ") || "none"}`);
if (errors.length) {
  out.push("\n**Errors during the run:**");
  for (const e of errors) out.push(`- ${e.r} ${e.scenario ?? ""}: ${esc(e.err)}`);
}

// H-26: is the hook.Call wrapper on the engine's path?
const viaObserver = EV.filter((e) => e.via === "observer");
const viaWrapper = EV.filter((e) => e.rt === "EntityEmitSound" && e.via !== "observer");
const observerSeen = viaWrapper.filter((e) => resultOf(e)?.obs).length;
out.push("\n## H-26: hook.Call wrapper sees engine-dispatched events");
out.push(
  `EntityEmitSound events seen by the wrapper: ${viaWrapper.length} (plain observer hook also ran for ${observerSeen}). ` +
    `Events only the plain observer saw (wrapper bypassed): ${viaObserver.length}. ` +
    `Events where the observer did not run because another hook returned first: ${viaWrapper.length - observerSeen}.`
);

{
  const disp = meta.filter((m) => m.what === "dispatcher");
  const obs = meta.filter((m) => m.what === "observers");
  if (disp.length) out.push("\nHook dispatcher seen by the observer: " + disp.map((d) => `${d.r} ${d.event} from ${d.src}:${d.line} (ULib: ${d.ulib})`).join("; "));
  if (obs.length) out.push("Observer registration: " + obs.map((o) => `${o.r} ulib=${o.ulib}`).join(", "));
}

// Routes per realm.
out.push("\n## Events per route");
const routeRows = [];
for (const [realm, recs] of [["SV", SV], ["CL", CL]]) {
  for (const [rt, n] of count(recs.filter((r) => r.k === "EV"), (r) => r.rt)) routeRows.push([realm, "hook", rt, n]);
  for (const [rt, n] of count(recs.filter((r) => r.k === "WR"), (r) => r.rt)) routeRows.push([realm, "wrapper", rt, n]);
}
out.push(table(["realm", "layer", "route", "count"], routeRows));

// H-06: does the hook fire synchronously inside wrapped calls?
out.push("\n## H-06: hook events inside wrapped Lua calls");
out.push("A wrapped call followed by an `EntityEmitSound` event carrying its context id means the hook fired synchronously inside it, so a wrapper can attach the explicit filter.");
const evByCtx = new Map();
for (const e of EV) if (e.ctx) evByCtx.set(`${e.r}:${e.file}:${e.ctx}`, (evByCtx.get(`${e.r}:${e.file}:${e.ctx}`) ?? 0) + 1);
const h06 = [];
for (const [realm, recs] of [["SV", SV], ["CL", CL]]) {
  const byRoute = new Map();
  for (const w of recs.filter((r) => r.k === "WR")) {
    const s = byRoute.get(w.rt) ?? { calls: 0, withHook: 0, filtered: 0 };
    s.calls++;
    if (evByCtx.has(`${w.r}:${w.file}:${w.id}`)) s.withHook++;
    if (w.flt) s.filtered++;
    byRoute.set(w.rt, s);
  }
  for (const [rt, s] of byRoute) h06.push([realm, rt, s.calls, s.withHook, s.filtered]);
}
out.push(table(["realm", "wrapped route", "calls", "hook fired inside", "explicit filter"], h06));

// Engine-originated events: hook events with no Lua caller on the stack.
out.push("\n## Hook events with no wrapped Lua call (engine-originated or unwrapped path)");
const noCtx = EV.filter((e) => e.rt === "EntityEmitSound" && !e.ctx && e.via !== "observer");
out.push(
  table(
    ["realm", "scenario", "sound (original name)", "entity class", "channel", "count"],
    count(noCtx, (e) => [e.r, scenarioOf(e), e.on ?? e.sn, e.ec, e.ch].join("\u0000"))
      .slice(0, 60)
      .map(([k, n]) => [...k.split("\u0000").map(esc), n])
  )
);

// Per scenario.
out.push("\n## Per scenario");
const scenRows = [];
for (const w of windows) {
  const inW = (r) => r.t >= w.start && r.t <= w.end;
  const sv = EV.filter((e) => e.r === "SV" && inW(e));
  const cl = EV.filter((e) => e.r === "CL" && inW(e));
  const wr = WR.filter(inW);
  scenRows.push([w.name, sv.length, cl.length, wr.length, count(sv.concat(cl), (e) => e.rt).map(([k, n]) => `${k}:${n}`).join(", ")]);
}
out.push(table(["scenario", "SV hook events", "CL hook events", "wrapped calls", "routes"], scenRows));

// Weapons.
const weaponMarks = subMarks.filter((m) => m.what === "local_weapon" || m.what === "bot_weapon");
if (weaponMarks.length) {
  out.push("\n## Weapons");
  out.push("Window = from the weapon's marker to the next marker or the end of the scenario. `CL ftp` = client events marked first-time-predicted. `SV pp` = server events with a prediction player set (that player would be left out of a relay).");
  const rows = [];
  for (let i = 0; i < weaponMarks.length; i++) {
    const m = weaponMarks[i];
    const scen = windows.find((w) => m.t >= w.start && m.t <= w.end);
    const nextMark = subMarks.find((x) => x.t > m.t);
    const end = Math.min(nextMark ? nextMark.t : Infinity, scen ? scen.end : m.t + 4);
    const inW = (r) => r.t >= m.t && r.t < end;
    const sv = EV.filter((e) => e.r === "SV" && e.rt === "EntityEmitSound" && inW(e));
    const cl = EV.filter((e) => e.r === "CL" && e.rt === "EntityEmitSound" && inW(e));
    const names = [...new Set(sv.concat(cl).map((e) => e.on ?? e.sn))].slice(0, 4).join(", ");
    rows.push([
      m.what === "local_weapon" ? "host" : "bot",
      m.base,
      m.class,
      sv.length,
      sv.filter((e) => e.pp > 0).length,
      cl.length,
      cl.filter((e) => e.ftp).length,
      esc(names),
    ]);
  }
  out.push(table(["shooter", "base", "class", "SV events", "SV pp", "CL events", "CL ftp", "sounds"], rows));
}

// Hook ordering: who returned first.
out.push("\n## Hook ordering (shadowed events)");
const rsAll = [...RS.values()];
const returned = rsAll.filter((r) => r.res !== "nil");
out.push(
  `Events where some hook returned a value: ${returned.length} of ${rsAll.length}. Any hook after it (and the gamemode function) did not run. ` +
    "A PBS hook in that position would have missed these events, and a PBS `false` would hide events from the rest."
);
out.push(table(["realm", "returned by", "value", "count"], count(returned, (r) => [r.r, r.by, r.res].join("\u0000")).map(([k, n]) => [...k.split("\u0000").map(esc), n])));
const modified = returned.filter((r) => r.res === "true" && r.mod?.length);
if (modified.length) out.push("\nFields changed by hooks returning true: " + count(modified, (r) => r.mod.join("+")).map(([k, n]) => `${k} (${n})`).join(", "));

// Starts, changes and stops. SND_CHANGE_VOL/PITCH events update a sound that is already
// playing (CSoundPatch envelopes produce one per tick), so they are not new sounds.
const SND_CHANGE = 1 | 2;
const isChange = (e) => ((e.f ?? 0) & SND_CHANGE) !== 0;
const isStop = (e) => ((e.f ?? 0) & (4 | 32)) !== 0;
out.push("\n## Starts, changes and stops");
out.push(
  table(
    ["realm", "starts", "changes (SND_CHANGE_VOL/PITCH)", "stops (SND_STOP/STOP_LOOPING)"],
    ["SV", "CL"].map((realm) => {
      const a = EV.filter((e) => e.r === realm && e.rt === "EntityEmitSound");
      return [realm, a.filter((e) => !isChange(e) && !isStop(e)).length, a.filter(isChange).length, a.filter(isStop).length];
    })
  )
);
{
  // Change events per playing instance (entity + sound), as a rate.
  const groups = new Map();
  for (const e of EV.filter((x) => x.rt === "EntityEmitSound" && isChange(x))) {
    const key = `${e.r}|${e.ei}|${e.on ?? e.sn}`;
    const g = groups.get(key) ?? { n: 0, first: e.t, last: e.t };
    g.n++;
    g.last = e.t;
    groups.set(key, g);
  }
  const rows = [...groups.entries()]
    .sort((a, b) => b[1].n - a[1].n)
    .slice(0, 15)
    .map(([k, g]) => [...k.split("|").map(esc), g.n, (g.n / Math.max(0.05, g.last - g.first)).toFixed(1)]);
  if (rows.length) out.push("\nBusiest change streams (a relay must coalesce these):\n" + table(["realm", "entity", "sound", "change events", "per second"], rows));
}

// Duplicates.
out.push("\n## Duplicates (start events only)");
const dupWithin = (arr, ms) => {
  let n = 0;
  const last = new Map();
  for (const e of arr) {
    // World sounds (entity 0) at different places are not duplicates, so include position.
    const where = e.ei === 0 && e.p ? `|${e.p.map((v) => Math.round(v / 16)).join(",")}` : "";
    const key = `${e.ei}|${e.on ?? e.sn}${where}`;
    const prev = last.get(key);
    if (prev !== undefined && (e.t - prev) * 1000 <= ms) n++;
    last.set(key, e.t);
  }
  return n;
};
const svAll = EV.filter((e) => e.r === "SV" && e.rt === "EntityEmitSound");
const svEE = svAll.filter((e) => !isChange(e) && !isStop(e));
const clEE = EV.filter((e) => e.r === "CL" && e.rt === "EntityEmitSound" && !isChange(e) && !isStop(e));
out.push(`Same entity and sound within 50 ms, server: ${dupWithin(svEE, 50)}; client: ${dupWithin(clEE, 50)} (client re-prediction shows up here).`);
out.push(`Client hook events where IsFirstTimePredicted() was false: ${EV.filter((e) => e.r === "CL" && e.rt === "EntityEmitSound" && e.ftp === false).length}.`);
{
  // Cross-realm: a client event and a server event for the same entity and sound within 200 ms.
  // After a relay, the client would hear both unless the server leaves it out.
  let cross = 0;
  let crossExcluded = 0;
  const svByKey = new Map();
  for (const e of svEE) {
    const key = `${e.ei}|${e.on ?? e.sn}`;
    if (!svByKey.has(key)) svByKey.set(key, []);
    svByKey.get(key).push(e);
  }
  for (const c of clEE) {
    const list = svByKey.get(`${c.ei}|${c.on ?? c.sn}`);
    if (!list) continue;
    const match = list.find((s) => Math.abs(s.t - c.t) <= 0.2);
    if (match) {
      cross++;
      if (match.pp > 0) crossExcluded++;
    }
  }
  out.push(`Client and server both saw the same entity and sound within 200 ms: ${cross}. Of those, the server event had a prediction player set (excludable): ${crossExcluded}.`);
}

// Unresolved and prefixes.
out.push("\n## Sound names");
const missing = EV.filter((e) => e.res?.k === "missing");
out.push(`Unresolved (neither soundscript nor file): ${missing.length}`);
if (missing.length) out.push(table(["sound", "count"], count(missing, (e) => e.on ?? e.sn).slice(0, 30).map(([k, n]) => [esc(k), n])));
out.push("\nSound characters seen: " + (count(EV.filter((e) => e.res?.chars), (e) => e.res.chars).map(([k, n]) => `\`${k}\` ${n}`).join(", ") || "none"));
out.push("\nChannels seen (hook events): " + count(EV.filter((e) => e.ch !== undefined), (e) => e.ch).map(([k, n]) => `${k}: ${n}`).join(", "));

// Lifecycle.
out.push("\n## Lifecycle");
const lc = records.filter((r) => r.k === "LC");
out.push(table(["realm", "what", "count"], count(lc, (r) => `${r.r}\u0000${r.what}`).map(([k, n]) => [...k.split("\u0000"), n])));
const flex = lc.filter((r) => r.what === "flex");
if (flex.length) {
  out.push("\nLip sync samples (flex controllers that moved more than 0.05 while speaking):");
  out.push(table(["label", "samples", "moving flexes", "max range"], flex.map((f) => [f.label, f.samples, f.moving, f.range])));
}
{
  // Speech: what NPC voice events look like to the hook.
  const voice = EV.filter((e) => e.rt === "EntityEmitSound" && (e.ch === 2 || e.ch === 7));
  const kind = (e) =>
    e.sn === "invalid.wav" ? "sentence (SoundName invalid.wav, sentence name in OriginalSoundName)" :
    (e.sn ?? "").startsWith("*") ? "streamed voice line (*)" :
    e.res?.k === "script" ? "soundscript" : e.res?.k ?? "?";
  out.push("\nNPC voice events (CHAN_VOICE / CHAN_VOICE2):");
  out.push(table(["realm", "kind", "count"], count(voice, (e) => `${e.r}\u0000${kind(e)}`).map(([k, n]) => [...k.split("\u0000"), n])));
  const captions = lc.filter((r) => r.what === "caption");
  out.push(`\nCaptions emitted on the client: ${captions.length} (only counted when the player's own closecaption setting is on).`);
}
const reuse = lc.find((r) => r.what === "index_reuse");
if (reuse) out.push(`\nEntity index reuse test: removed ${reuse.old}, next spawn got ${reuse.new} (${reuse.old === reuse.new ? "reused" : "not reused"}).`);
const sentence = lc.find((r) => r.what === "playsentence_result");
if (sentence) out.push(`\nNPC:PlaySentence returned ${sentence.idx}.`);

// Network estimate.
out.push("\n## Network estimate (nothing was sent)");
const NT = SV.filter((r) => r.k === "NT");
const perClient = new Map();
for (const n of NT) {
  for (const [idx, c] of Object.entries(n.c ?? {})) {
    if (!perClient.has(idx)) perClient.set(idx, { bytes: [], events: [], reg: 0, stressBytes: [], stressEvents: [] });
    const p = perClient.get(idx);
    p.bytes.push(c.b);
    p.events.push(c.e);
    p.reg += c.reg;
    if (scenarioOf(n) === "stress") {
      p.stressBytes.push(c.b);
      p.stressEvents.push(c.e);
    }
  }
}
out.push("Budget from the plan: 1,000 bytes and 48 events per tick per client. Only ticks with at least one event are counted.");
out.push(
  table(
    ["client", "ticks with events", "bytes p50", "p99", "max", "events p99", "max", "stress bytes p99", "stress max", "stress events max", "registration bytes"],
    [...perClient.entries()].map(([idx, p]) => [
      idx,
      p.bytes.length,
      pct(50, p.bytes),
      pct(99, p.bytes),
      Math.max(0, ...p.bytes),
      pct(99, p.events),
      Math.max(0, ...p.events),
      pct(99, p.stressBytes),
      Math.max(0, ...p.stressBytes),
      Math.max(0, ...p.stressEvents),
      p.reg,
    ])
  )
);
const relayReasons = count(svEE, (e) => e.relay ?? "n/a");
out.push("\nServer events by relay decision: " + relayReasons.map(([k, n]) => `${k}: ${n}`).join(", "));

// Callers.
out.push("\n## Callers of wrapped functions");
out.push(table(["realm", "route", "caller file", "count"], count(WR, (w) => [w.r, w.rt, (w.src ?? "").replace(/:\d+$/, "")].join("\u0000")).slice(0, 50).map(([k, n]) => [...k.split("\u0000").map(esc), n])));

// Aggregated control calls.
{
  const AG = records.filter((r) => r.k === "AG");
  if (AG.length) {
    const sums = new Map();
    for (const a of AG) {
      const key = [a.r, a.rt, a.src].join("\u0000");
      sums.set(key, (sums.get(key) ?? 0) + a.n);
    }
    out.push("\n## High-frequency control calls (counted after the first 50 per caller)");
    out.push(table(["realm", "route", "caller file", "extra calls"], [...sums.entries()].sort((a, b) => b[1] - a[1]).slice(0, 25).map(([k, n]) => [...k.split("\u0000").map(esc), n])));
  }
}

// Console cross-check.
const consolePath = join(dir, "console.log");
out.push("\n## Console cross-check (heuristic)");
if (existsSync(consolePath)) {
  const text = readFileSync(consolePath, "latin1");
  const names = new Set([...text.matchAll(/([\w\/\-\.\)\^#@<>\*!]+\.(?:wav|mp3|ogg))/gi)].map((m) => m[1].toLowerCase().replace(/^[\*\?!#><\^@\)}]+/, "")));
  const seen = new Set();
  for (const e of records) {
    for (const s of [e.sn, e.on, e.res?.first]) if (typeof s === "string") seen.add(s.toLowerCase().replace(/\\/g, "/").replace(/^[\*\?!#><\^@\)}]+/, ""));
  }
  const notSeen = [...names].filter((n) => !seen.has(n) && !seen.has(n.replace(/^sound\//, "")));
  out.push(`Sound files named in console.log: ${names.size}. Not seen by any audit route: ${notSeen.length}. These are candidates for "possibly missed", not proof.`);
  if (notSeen.length) out.push(notSeen.slice(0, 60).map((n) => `- ${n}`).join("\n"));
} else {
  out.push("No console.log in this session folder.");
}

writeFileSync(outPath, out.join("\n") + "\n");
writeFileSync(
  outPath.replace(/\.md$/, ".json"),
  JSON.stringify({ session, files, records: records.length, windows, errors, perClient: Object.fromEntries(perClient) }, null, 1)
);
console.log(`Wrote ${outPath}`);
