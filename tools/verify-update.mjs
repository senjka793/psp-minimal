#!/usr/bin/env bun
// Check an update package the same way the PSP does (tools use the same layout as update.json).
// Usage: bun tools/verify-update.mjs --manifest dist/update.json [--key secret]
import { readFileSync, existsSync } from "node:fs";
import { dirname, join } from "node:path";
import { verifyUpdate } from "./lib.mjs";

function parseArgs(argv) {
  const a = { manifest: "", key: process.env.PSPMIN_KEY || "" };
  for (let i = 0; i < argv.length; i++) {
    const k = argv[i];
    if (k === "--manifest") a.manifest = argv[++i];
    else if (k === "--key") a.key = argv[++i];
    else if (k === "--help" || k === "-h") {
      console.log("usage: verify-update.mjs --manifest update.json [--key KEY]");
      process.exit(0);
    } else throw new Error(`unknown argument: ${k}`);
  }
  if (!a.manifest) throw new Error("--manifest is required");
  return a;
}

if (import.meta.main) {
  try {
    const a = parseArgs(process.argv.slice(2));
    if (!existsSync(a.manifest)) throw new Error(`manifest not found: ${a.manifest}`);
    const manifest = JSON.parse(readFileSync(a.manifest, "utf8"));
    const pkgPath = join(dirname(a.manifest), manifest.file);
    if (!existsSync(pkgPath)) throw new Error(`package not found next to the manifest: ${pkgPath}`);
    const res = a.key ? verifyUpdate(manifest, readFileSync(pkgPath), a.key) : verifyUpdate(manifest, readFileSync(pkgPath));
    if (!res.ok) {
      console.error("REFUSED: " + res.errors.join("; "));
      process.exit(1);
    }
    console.log(`OK: ${manifest.file} ${manifest.version} verified (sha256 + signature)`);
  } catch (e) {
    console.error("error: " + e.message);
    process.exit(1);
  }
}
