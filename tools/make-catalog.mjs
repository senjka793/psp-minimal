#!/usr/bin/env bun
// Build /PSPMINIMAL/catalog.json from a folder of games.
// Usage:
//   bun tools/make-catalog.mjs --dir ./uploads --base http://192.168.1.10/pspmin/ --out catalog.json
//   options: --zip-target zip-game|zip-iso  (default zip-game)
import { readdirSync, readFileSync, writeFileSync, statSync } from "node:fs";
import { join, extname, basename } from "node:path";
import { sha256Hex, validateCatalog } from "./lib.mjs";

function parseArgs(argv) {
  const a = { dir: ".", base: "", out: "catalog.json", zipTarget: "zip-game" };
  for (let i = 0; i < argv.length; i++) {
    const k = argv[i];
    if (k === "--dir") a.dir = argv[++i];
    else if (k === "--base") a.base = argv[++i];
    else if (k === "--out") a.out = argv[++i];
    else if (k === "--zip-target") a.zipTarget = argv[++i];
    else if (k === "--help" || k === "-h") {
      console.log("usage: make-catalog.mjs --dir FOLDER --base URL --out catalog.json [--zip-target zip-game|zip-iso]");
      process.exit(0);
    } else throw new Error(`unknown argument: ${k}`);
  }
  if (!a.base.endsWith("/")) a.base += "/";
  if (a.base === "/") throw new Error("--base is required, for example http://192.168.1.10/pspmin/");
  if (!["zip-game", "zip-iso"].includes(a.zipTarget)) throw new Error("--zip-target must be zip-game or zip-iso");
  return a;
}

export function buildCatalog(dir, base, zipTarget = "zip-game") {
  const items = [];
  for (const entry of readdirSync(dir).sort()) {
    const full = join(dir, entry);
    const st = statSync(full);
    if (!st.isFile()) continue;
    const ext = extname(entry).toLowerCase();
    let target = null;
    if (ext === ".iso" || ext === ".cso") target = "iso";
    else if (ext === ".zip") target = zipTarget;
    if (!target) continue;
    const data = readFileSync(full);
    const name = basename(entry, extname(entry)).replace(/_/g, " ").slice(0, 63);
    items.push({
      name,
      file: entry.slice(0, 63),
      url: base + encodeURIComponent(entry),
      size: data.length,
      sha256: sha256Hex(data),
      target,
    });
  }
  return { version: 1, items };
}

if (import.meta.main) {
  try {
    const a = parseArgs(process.argv.slice(2));
    const cat = buildCatalog(a.dir, a.base, a.zipTarget);
    const errors = validateCatalog(cat);
    if (errors.length) {
      console.error("catalog is not valid:\n  " + errors.join("\n  "));
      process.exit(1);
    }
    writeFileSync(a.out, JSON.stringify(cat, null, 2) + "\n");
    console.log(`wrote ${a.out}: ${cat.items.length} item(s)`);
    for (const it of cat.items) console.log(`  ${it.name}  ${it.size} B  ${it.target}  ${it.sha256.slice(0, 12)}...`);
  } catch (e) {
    console.error("error: " + e.message);
    process.exit(1);
  }
}
