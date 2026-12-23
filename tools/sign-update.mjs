#!/usr/bin/env bun
// Sign an update package: writes update.json next to the package.
// Usage: PSPMIN_KEY=secret bun tools/sign-update.mjs --file dist/PSPMinimal-0.5.0.zip --version 0.5.0
// The key must match PM_UPDATE_KEY used to build the firmware (see docs/ARCHITECTURE.md).
import { readFileSync, writeFileSync, existsSync } from "node:fs";
import { basename, dirname, join } from "node:path";
import { makeUpdateManifest, validateUpdate, DEFAULT_KEY } from "./lib.mjs";

function parseArgs(argv) {
  const a = { file: "", version: "", out: "" };
  for (let i = 0; i < argv.length; i++) {
    const k = argv[i];
    if (k === "--file") a.file = argv[++i];
    else if (k === "--version") a.version = argv[++i];
    else if (k === "--out") a.out = argv[++i];
    else if (k === "--help" || k === "-h") {
      console.log("usage: sign-update.mjs --file PACKAGE.zip --version X.Y.Z [--out update.json]");
      process.exit(0);
    } else throw new Error(`unknown argument: ${k}`);
  }
  if (!a.file || !a.version) throw new Error("--file and --version are required");
  if (!existsSync(a.file)) throw new Error(`package not found: ${a.file}`);
  if (!/^[0-9A-Za-z._-]+$/.test(a.version)) throw new Error("version may contain only letters, digits, . _ -");
  if (!a.out) a.out = join(dirname(a.file), "update.json");
  return a;
}

if (import.meta.main) {
  try {
    const a = parseArgs(process.argv.slice(2));
    const key = process.env.PSPMIN_KEY || DEFAULT_KEY;
    if (key === DEFAULT_KEY) console.error("warning: using the development key; set PSPMIN_KEY for a real release");
    const data = readFileSync(a.file);
    const m = makeUpdateManifest(a.version, basename(a.file), data, key);
    const errors = validateUpdate(m);
    if (errors.length) throw new Error("manifest is not valid: " + errors.join("; "));
    writeFileSync(a.out, JSON.stringify(m, null, 2) + "\n");
    console.log(`wrote ${a.out} for ${m.file} (${m.size} B, sha256 ${m.sha256.slice(0, 16)}...)`);
  } catch (e) {
    console.error("error: " + e.message);
    process.exit(1);
  }
}
