import { test, expect } from "bun:test";
import { mkdtempSync, writeFileSync, readFileSync, rmSync, mkdirSync } from "node:fs";
import { join } from "node:path";
import { tmpdir } from "node:os";
import { buildCatalog } from "../make-catalog.mjs";
import { verifyUpdate, makeUpdateManifest, validateCatalog, sha256Hex, hmacHex, signText } from "../lib.mjs";

function tmp() {
  return mkdtempSync(join(tmpdir(), "pspmin-test-"));
}

test("make-catalog: iso, cso and zip files get size, sha256 and target", () => {
  const dir = tmp();
  try {
    const up = join(dir, "up");
    mkdirSync(up);
    writeFileSync(join(up, "My_Game.iso"), "iso-bytes");
    writeFileSync(join(up, "Demo CSO.cso"), "cso-bytes");
    writeFileSync(join(up, "Homebrew.zip"), "zip-bytes");
    writeFileSync(join(up, "readme.txt"), "ignored");
    const cat = buildCatalog(up, "http://10.0.0.2/pspmin/");
    expect(validateCatalog(cat)).toEqual([]);
    expect(cat.items.length).toBe(3);
    const iso = cat.items.find((i) => i.file === "My_Game.iso");
    expect(iso.target).toBe("iso");
    expect(iso.size).toBe(9);
    expect(iso.sha256).toBe(sha256Hex("iso-bytes"));
    expect(iso.url).toBe("http://10.0.0.2/pspmin/My_Game.iso");
    expect(iso.name).toBe("My Game");
    const zip = cat.items.find((i) => i.file === "Homebrew.zip");
    expect(zip.target).toBe("zip-game");
    const cso = cat.items.find((i) => i.file === "Demo CSO.cso");
    expect(cso.name).toBe("Demo CSO");
    expect(cso.url).toBe("http://10.0.0.2/pspmin/Demo%20CSO.cso");
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test("catalog validation rejects missing checksum and bad target", () => {
  const bad = { version: 1, items: [{ name: "X", file: "x.iso", url: "x.iso", size: 1, target: "exe" }] };
  const errors = validateCatalog(bad);
  expect(errors.length).toBe(2);
  expect(errors.join(" ")).toContain("sha256");
  expect(errors.join(" ")).toContain("target");
});

test("update manifest signs with HMAC-SHA256 and checks SHA-256", () => {
  const data = Buffer.from("firmware package bytes");
  const key = "unit-test-key";
  const m = makeUpdateManifest("0.5.0", "PSPMinimal-0.5.0.zip", data, key);
  expect(m.sig).toBe(hmacHex(key, signText("0.5.0", "PSPMinimal-0.5.0.zip", data.length, sha256Hex(data))));
  expect(verifyUpdate(m, data, key)).toEqual({ ok: true, errors: [] });
});

test("update with wrong signature is refused", () => {
  const data = Buffer.from("package");
  const m = makeUpdateManifest("0.5.0", "pkg.zip", data, "right-key");
  const res = verifyUpdate(m, data, "wrong-key");
  expect(res.ok).toBe(false);
  expect(res.errors.join(" ")).toContain("signature");
});

test("update with tampered package is refused", () => {
  const data = Buffer.from("package");
  const m = makeUpdateManifest("0.5.0", "pkg.zip", data, "k");
  const res = verifyUpdate(m, Buffer.from("package-changed"), "k");
  expect(res.ok).toBe(false);
  expect(res.errors.join(" ")).toContain("SHA-256");
});

test("update with tampered manifest sha256 is refused", () => {
  const data = Buffer.from("package");
  const m = makeUpdateManifest("0.5.0", "pkg.zip", data, "k");
  m.sha256 = "0".repeat(64);
  const res = verifyUpdate(m, data, "k");
  expect(res.ok).toBe(false);
});
