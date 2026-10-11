// Fits the PBS distance model (module/src/engine/distance.cpp) and the calibration trim to
// vanilla loudness measured by the m2ab in-game test.
//
// Usage: node tools/fit-distance.mjs reports/raw/<m2ab session> [--used ref,comp,rolloff,calDb]
//
// The PBS readings were taken with some distance settings ("--used", default: the engine
// defaults at the time, 1.5 m / 0.5 / 1 and 0 dB calibration). Changing the settings only
// changes the distance gain, so the PBS level with new settings is predicted as
//   pbs_new = pbs_measured - gain_dB(used) + gain_dB(new)
// and the calibration trim is the mean vanilla - pbs_new. A grid search minimises the RMS
// error; points more than 6 dB off after a first fit are reported and left out.

import { readFileSync } from "node:fs";
import { join } from "node:path";

const dir = process.argv[2];
const usedArg = process.argv.indexOf("--used");
const used = usedArg > 0 ? process.argv[usedArg + 1].split(",").map(Number) : [1.5, 0.5, 1.0, 0.0];

const M_PER_UNIT = 0.0254;

// Same formulas as distance.cpp.
function audibleRange(level, s) {
  if (level <= 0) return Infinity;
  const attn = level > 50 ? 20 / (level - 50) : 4;
  return (2000 / attn) * M_PER_UNIT * s.maxRangeScale * s.distanceScale;
}
function gain(metres, level, s) {
  if (level <= 0) return 1;
  const d = Math.max(0, metres) / Math.max(0.01, s.distanceScale);
  const d0 = s.referenceMetres * Math.pow(10, ((level - 75) * s.levelCompression) / 20);
  let g = d <= d0 ? 1 : Math.pow(d0 / d, s.rolloff);
  const range = audibleRange(level, s);
  const fadeEnd = range * Math.max(0.05, s.fadeEnd ?? 1);
  if (metres >= fadeEnd) return 0;
  const fadeStart = Math.min(range * (s.fadeStart ?? 0.75), fadeEnd * 0.999);
  if (metres > fadeStart) {
    let t = (metres - fadeStart) / (fadeEnd - fadeStart);
    t = t * t * (3 - 2 * t);
    g *= 1 - t;
  }
  return g;
}
const db = (x) => 20 * Math.log10(Math.max(1e-9, x));
const settings = (ref, comp, rolloff) => ({ referenceMetres: ref, levelCompression: comp, rolloff, distanceScale: 1, maxRangeScale: 1 });

const rows = readFileSync(join(dir, "m2ab_results.txt"), "utf8").trim().split("\n").map((l) => JSON.parse(l)).filter((r) => r.phase === "case");
const floor = rows[0]?.floor ?? -200;
const usable = rows.filter((r) => r.vanilla > floor + 15 && r.pbs > floor + 15 && r.vanilla > -120 && r.pbs > -120);
const usedS = settings(used[0], used[1], used[2]);

function evaluate(points, ref, comp, rolloff) {
  const s = settings(ref, comp, rolloff);
  const predicted = points.map((r) => r.pbs - used[3] - db(gain(r.metres, r.level, usedS)) + db(gain(r.metres, r.level, s)));
  const diffs = points.map((r, i) => r.vanilla - predicted[i]);
  const cal = diffs.reduce((a, b) => a + b, 0) / diffs.length;
  const resid = diffs.map((d) => d - cal);
  const rms = Math.sqrt(resid.reduce((a, b) => a + b * b, 0) / resid.length);
  return { cal, resid, rms };
}

function search(points) {
  let best = null;
  for (let ref = 0.5; ref <= 10.001; ref += 0.1)
    for (let comp = 0; comp <= 1.0001; comp += 0.02)
      for (let rolloff = 0.7; rolloff <= 1.6001; rolloff += 0.05) {
        const e = evaluate(points, ref, comp, rolloff);
        if (!best || e.rms < best.rms) best = { ref, comp, rolloff, ...e };
      }
  return best;
}

let points = usable;
let fit = search(points);
const outliers = points.filter((_, i) => Math.abs(fit.resid[i]) > 6);
if (outliers.length) {
  points = points.filter((_, i) => Math.abs(fit.resid[i]) <= 6);
  fit = search(points);
}

console.log(`points: ${rows.length} measured, ${usable.length} above the noise floor, ${points.length} used`);
for (const o of outliers) console.log(`left out (more than 6 dB off): level ${o.level} at ${o.dist} units, vanilla ${o.vanilla.toFixed(1)} dB, PBS ${o.pbs.toFixed(1)} dB`);
console.log(`fit: referenceMetres ${fit.ref.toFixed(2)}, levelCompression ${fit.comp.toFixed(2)}, rolloff ${fit.rolloff.toFixed(2)}, calibration ${fit.cal.toFixed(2)} dB, RMS error ${fit.rms.toFixed(2)} dB`);
console.log("level  units  metres  vanilla  pbs(fitted)  error");
points.forEach((r, i) => {
  const s = settings(fit.ref, fit.comp, fit.rolloff);
  const pbsNew = r.pbs - used[3] - db(gain(r.metres, r.level, usedS)) + db(gain(r.metres, r.level, s)) + fit.cal;
  console.log(`${String(r.level).padStart(5)} ${String(r.dist).padStart(6)} ${r.metres.toFixed(1).padStart(7)} ${r.vanilla.toFixed(1).padStart(8)} ${pbsNew.toFixed(1).padStart(12)} ${fit.resid[i].toFixed(1).padStart(6)}`);
});
console.log(JSON.stringify({ referenceMetres: +fit.ref.toFixed(2), levelCompression: +fit.comp.toFixed(2), rolloff: +fit.rolloff.toFixed(2), calibrationDb: +fit.cal.toFixed(2), rmsErrorDb: +fit.rms.toFixed(2) }));
