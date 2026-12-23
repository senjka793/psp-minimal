#!/usr/bin/env bash
# Build all PSP Minimal apps and the plugin.
# Uses Docker (pspdev/pspdev:latest). If Docker is missing, tries a local psp-gcc.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

if command -v docker >/dev/null 2>&1; then
  HOSTDIR="$(pwd -W 2>/dev/null || pwd)"
  echo "== building in pspdev/pspdev:latest =="
  docker run --rm -v "${HOSTDIR}:/src" -w /src pspdev/pspdev:latest \
    bash -lc 'test -f "$(psp-config --pspdev-path)/psp/include/systemctrl.h" || { echo "ERROR: psp-cfw-sdk missing in image"; exit 1; }; make -j"$(nproc)"'
elif command -v psp-gcc >/dev/null 2>&1; then
  echo "== docker not found: building with local psp-gcc =="
  make -j"$(nproc 2>/dev/null || echo 4)"
else
  echo "ERROR: need Docker or a local pspdev toolchain (psp-gcc). See docs/ARCHITECTURE.md" >&2
  exit 1
fi
