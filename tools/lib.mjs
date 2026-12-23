// PSP Minimal - shared host-side helpers (catalog and update manifest).
import { createHash, createHmac, timingSafeEqual } from "node:crypto";

export const DEFAULT_KEY = "pspminimal-dev-key-change-me";
export const TARGETS = ["iso", "zip-iso", "zip-game"];

export function sha256Hex(data) {
  return createHash("sha256").update(data).digest("hex");
}

export function hmacHex(key, message) {
  return createHmac("sha256", key).update(message).digest("hex");
}

// Same signed text as common/src/pm_update.c
export function signText(version, file, size, sha256) {
  return `${version}|${file}|${size}|${sha256}`;
}

export function isHex(s, len) {
  return typeof s === "string" && new RegExp(`^[0-9a-fA-F]{${len}}$`).test(s);
}

export function validateCatalog(cat) {
  const errors = [];
  if (!cat || typeof cat !== "object") return ["catalog is not an object"];
  if (!Array.isArray(cat.items)) return ["catalog.items is not an array"];
  cat.items.forEach((it, i) => {
    const where = `items[${i}]`;
    if (!it || typeof it !== "object") { errors.push(`${where}: not an object`); return; }
    if (!it.name || typeof it.name !== "string") errors.push(`${where}.name is missing`);
    if (!it.file || typeof it.file !== "string") errors.push(`${where}.file is missing`);
    if (!it.url && !it.file) errors.push(`${where}.url is missing`);
    if (!Number.isInteger(it.size) || it.size < 0) errors.push(`${where}.size must be a non-negative integer`);
    if (it.sha256 && !isHex(it.sha256, 64)) errors.push(`${where}.sha256 must be 64 hex characters`);
    if (!it.sha256) errors.push(`${where}.sha256 is missing (checksum is mandatory)`);
    if (!TARGETS.includes(it.target)) errors.push(`${where}.target must be one of ${TARGETS.join(", ")}`);
    if (it.name && it.name.length > 63) errors.push(`${where}.name is longer than 63 bytes`);
    if (it.file && it.file.length > 63) errors.push(`${where}.file is longer than 63 bytes`);
    if (it.file && /[\\/]/.test(it.file)) errors.push(`${where}.file must be a plain file name`);
  });
  return errors;
}

export function validateUpdate(m) {
  const errors = [];
  if (!m || typeof m !== "object") return ["manifest is not an object"];
  for (const k of ["version", "file", "sha256", "sig"]) {
    if (!m[k] || typeof m[k] !== "string") errors.push(`${k} is missing`);
  }
  if (m.sha256 && !isHex(m.sha256, 64)) errors.push("sha256 must be 64 hex characters");
  if (m.sig && !isHex(m.sig, 64)) errors.push("sig must be 64 hex characters");
  if (!Number.isInteger(m.size) || m.size < 0) errors.push("size must be a non-negative integer");
  return errors;
}

export function verifyUpdate(manifest, packageBytes, key = process.env.PSPMIN_KEY || DEFAULT_KEY) {
  const errors = validateUpdate(manifest);
  if (errors.length) return { ok: false, errors };
  const wantSig = hmacHex(key, signText(manifest.version, manifest.file, manifest.size, manifest.sha256));
  const a = Buffer.from(wantSig, "hex");
  const b = Buffer.from(manifest.sig.toLowerCase(), "hex");
  if (a.length !== b.length || !timingSafeEqual(a, b)) {
    return { ok: false, errors: ["wrong signature: install refused"] };
  }
  const got = sha256Hex(packageBytes);
  if (got !== manifest.sha256.toLowerCase()) {
    return { ok: false, errors: ["SHA-256 mismatch: install refused"] };
  }
  if (packageBytes.length !== manifest.size) {
    return { ok: false, errors: ["size mismatch: install refused"] };
  }
  return { ok: true, errors: [] };
}

export function makeUpdateManifest(version, file, packageBytes, key = process.env.PSPMIN_KEY || DEFAULT_KEY) {
  const sha256 = sha256Hex(packageBytes);
  const size = packageBytes.length;
  const sig = hmacHex(key, signText(version, file, size, sha256));
  return { version, file, size, sha256, sig };
}
