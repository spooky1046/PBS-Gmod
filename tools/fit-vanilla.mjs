// Fits the whole distance model (including the far fade) to vanilla readings only.
// Every m2ab run records vanilla's level whatever PBS settings it used, so all runs can be
// pooled. PBS at full gain reads C dB (fitted too), so the prediction is C + gain_dB.
// Usage: node tools/fit-vanilla.mjs <session dir> [<session dir> ...]
import { readFileSync } from "node:fs";
import { join } from "node:path";

const M = 0.0254;
const range = (L) => (L <= 0 ? Infinity : (2000 / (L > 50 ? 20 / (L - 50) : 4)) * M);
function gain(m, L, p) {
  const d0 = p.ref * Math.pow(10, ((L - 75) * p.comp) / 20);
  let g = m <= d0 ? 1 : Math.pow(d0 / m, p.rolloff);
  const R = range(L), end = R * p.fadeEnd;
  if (m >= end) return 0;
  const st = Math.min(R * p.fadeStart, end * 0.999);
  if (m > st) { let t = (m - st) / (end - st); t = t * t * (3 - 2 * t); g *= 1 - t; }
  return g;
}

// Pool readings; average repeats of the same level and distance.
const pooled = new Map();
for (const dir of process.argv.slice(2)) {
  for (const line of readFileSync(join(dir, "m2ab_results.txt"), "utf8").trim().split("\n")) {
    const r = JSON.parse(line);
    if (r.phase !== "case" || !(r.vanilla > -120)) continue;
    const key = `${r.level}|${r.dist}`;
    const e = pooled.get(key) ?? { level: r.level, dist: r.dist, metres: r.metres, values: [] };
    e.values.push(r.vanilla);
    pooled.set(key, e);
  }
}
let pts = [...pooled.values()].map((e) => ({ ...e, vanilla: e.values.sort((a, b) => a - b)[Math.floor(e.values.length / 2)] }));

function evaluate(p, points) {
  const preds = points.map((r) => 20 * Math.log10(Math.max(1e-9, gain(r.metres, r.level, p))));
  const C = points.reduce((a, r, i) => a + (r.vanilla - preds[i]), 0) / points.length;
  const resid = points.map((r, i) => r.vanilla - (C + preds[i]));
  return { C, resid, rms: Math.sqrt(resid.reduce((a, b) => a + b * b, 0) / resid.length) };
}

function search(points) {
  let best = null;
  for (let ref = 3; ref <= 9.001; ref += 0.2)
    for (let comp = 0.5; comp <= 0.9001; comp += 0.02)
      for (let rolloff = 1.0; rolloff <= 1.8001; rolloff += 0.05)
        for (let fadeStart = 0.3; fadeStart <= 1.2001; fadeStart += 0.05)
          for (let fadeEnd = fadeStart + 0.1; fadeEnd <= 3.0001; fadeEnd += 0.1) {
            const p = { ref, comp, rolloff, fadeStart, fadeEnd };
            const e = evaluate(p, points);
            if (!best || e.rms < best.rms) best = { p, ...e };
          }
  return best;
}

let best = search(pts);
const outliers = pts.filter((_, i) => Math.abs(best.resid[i]) > 6);
if (outliers.length) { pts = pts.filter((_, i) => Math.abs(best.resid[i]) <= 6); best = search(pts); }
for (const o of outliers) console.log(`left out: level ${o.level} at ${o.dist} units (vanilla ${o.vanilla.toFixed(1)} dB)`);
const p = best.p;
console.log(`fit over ${pts.length} points: ref ${p.ref.toFixed(2)} m, compression ${p.comp.toFixed(2)}, rolloff ${p.rolloff.toFixed(2)}, fadeStart ${p.fadeStart.toFixed(2)}, fadeEnd ${p.fadeEnd.toFixed(2)}, full-gain level ${best.C.toFixed(2)} dB, RMS ${best.rms.toFixed(2)} dB, worst ${Math.max(...best.resid.map(Math.abs)).toFixed(2)} dB`);
pts.forEach((r, i) => console.log(`L${r.level} ${String(r.dist).padStart(5)}u vanilla ${r.vanilla.toFixed(1)} model ${(r.vanilla - best.resid[i]).toFixed(1)} err ${best.resid[i].toFixed(1)}`));
