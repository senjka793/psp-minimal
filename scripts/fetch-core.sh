#!/usr/bin/env bash
# Download the pinned ARK-5 core package (FasterARK full) and check its SHA-256.
# Result: dist/core/FasterARK_psp_full.zip
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# shellcheck disable=SC1091
. "$ROOT/deps.lock"
mkdir -p "$ROOT/dist/core"
OUT="$ROOT/dist/core/$FASTERARK_ASSET"

if [ -f "$OUT" ]; then
  echo "already present: $OUT"
  exit 0
fi
if ! command -v curl >/dev/null 2>&1; then
  echo "ERROR: curl is required" >&2
  exit 1
fi
URL="${FASTERARK_URL:-https://github.com/PSP-Arkfive/FasterARK/releases/download/${FASTERARK_TAG}/${FASTERARK_ASSET}}"
echo "downloading $URL"
curl -fL --retry 2 -o "$OUT.part" "$URL"
if command -v sha256sum >/dev/null 2>&1; then
  ACTUAL="$(sha256sum "$OUT.part" | awk '{print $1}')"
else
  ACTUAL="$(shasum -a 256 "$OUT.part" | awk '{print $1}')"
fi
if [ "$ACTUAL" != "$FASTERARK_SHA256" ]; then
  echo "ERROR: SHA-256 mismatch for $FASTERARK_ASSET" >&2
  echo "  expected: $FASTERARK_SHA256" >&2
  echo "  got:      $ACTUAL" >&2
  rm -f "$OUT.part"
  exit 1
fi
mv "$OUT.part" "$OUT"
echo "OK: $OUT (SHA-256 checked)"
