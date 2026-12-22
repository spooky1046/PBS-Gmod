// Syntax and global names check of the addon's Lua (GMod's dialect) with a standard Lua parser, so a
// typo is found before the game loads the file (the names it may use: globals.txt). GMod's extra operators (!=, !, &&, ||, //, /* */,
// continue) become standard ones first, outside strings and comments.
// Usage: node tools/luacheck/check.mjs [dir]   (once: npm install, in tools/luacheck)
import { readFileSync, readdirSync, statSync } from "node:fs";
import { join, dirname } from "node:path";
import { fileURLToPath } from "node:url";
import luaparse from "luaparse";

const here = dirname(fileURLToPath(import.meta.url));
const root = process.argv[2] || join(here, "..", "..", "addon", "physically_based_sound", "lua");

function files(dir) {
  return readdirSync(dir).flatMap((n) => {
    const p = join(dir, n);
    return statSync(p).isDirectory() ? files(p) : p.endsWith(".lua") ? [p] : [];
  });
}

function toStandard(src) {
  let out = "", i = 0;
  const skipTo = (j) => { out += src.slice(i, j); i = j; };
  while (i < src.length) {
    const c = src[i], n = src[i + 1];
    if (c === "-" && n === "-") {
      const m = src.slice(i).match(/^--\[(=*)\[/);
      if (m) { const end = src.indexOf("]" + m[1] + "]", i); skipTo(end < 0 ? src.length : end + m[1].length + 2); continue; }
      const j = src.indexOf("\n", i); skipTo(j < 0 ? src.length : j); continue;
    }
    if (c === "/" && n === "/") { const j = src.indexOf("\n", i); const k = j < 0 ? src.length : j; out += "--" + src.slice(i + 2, k); i = k; continue; }
    if (c === "/" && n === "*") { const j = src.indexOf("*/", i); const k = j < 0 ? src.length : j + 2; out += "--[==[" + src.slice(i + 2, k - 2) + "]==]"; i = k; continue; }
    if (c === '"' || c === "'") {
      let j = i + 1;
      while (j < src.length && src[j] !== c && src[j] !== "\n") { if (src[j] === "\\") j++; j++; }
      skipTo(j + 1); continue;
    }
    if (c === "[") {
      const m = src.slice(i).match(/^\[(=*)\[/);
      if (m) { const end = src.indexOf("]" + m[1] + "]", i); skipTo(end < 0 ? src.length : end + m[1].length + 2); continue; }
    }
    if (c === "!" && n === "=") { out += "~="; i += 2; continue; }
    if (c === "!") { out += " not "; i += 1; continue; }
    if (c === "&" && n === "&") { out += " and "; i += 2; continue; }
    if (c === "|" && n === "|") { out += " or "; i += 2; continue; }
    if (/[A-Za-z_]/.test(c) && !/[A-Za-z0-9_]/.test(src[i - 1] || "")) {
      const w = src.slice(i).match(/^[A-Za-z_][A-Za-z0-9_]*/)[0];
      out += w === "continue" ? "do end" : w; i += w.length; continue;   // a statement either way
    }
    out += c; i++;
  }
  return out;
}

const known = new Set(readFileSync(join(here, "globals.txt"), "utf8").replace(/^#.*$/gm, "").split(/\s+/));
let bad = 0;
const all = files(root), uses = [], assigned = new Set();
for (const f of all) {
  let ast;
  try { ast = luaparse.parse(toStandard(readFileSync(f, "utf8")), { luaVersion: "5.1", scope: true, locations: true }); }
  catch (e) { bad++; console.log(`${f}: ${e.message}`); continue; }
  (function walk(n) {
    if (!n || typeof n !== "object") return;
    if (Array.isArray(n)) return n.forEach(walk);
    if (n.type === "AssignmentStatement") for (const v of n.variables) if (v.type === "Identifier" && v.isLocal === false) assigned.add(v.name);
    if (n.type === "FunctionDeclaration" && !n.isLocal && n.identifier?.type === "Identifier") assigned.add(n.identifier.name);
    if (n.type === "Identifier" && n.isLocal === false) uses.push([n.name, `${f}:${n.loc.start.line}`]);
    for (const k in n) if (k !== "loc" && k !== "globals") walk(n[k]);
  })(ast);
}
const unknown = uses.filter(([name]) => !known.has(name) && !assigned.has(name));
for (const [name, where] of unknown) console.log(`${where}: unknown global ${name}`);
console.log(`${all.length} files, ${bad} with syntax errors, ${unknown.length} unknown global names`);
process.exitCode = bad || unknown.length ? 1 : 0;
