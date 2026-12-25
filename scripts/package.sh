#!/usr/bin/env bash
# Assemble the memory stick image folder for PSP Minimal.
# Output: dist/PSPMinimal/  and  dist/PSPMinimal-<version>.zip
# Build the apps and plugin first (scripts/build-docker.sh).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${VERSION:-$(date +%Y.%m.%d)}"
OUT="$ROOT/dist/PSPMinimal"

need() { [ -f "$1" ] || { echo "ERROR: missing $1 - build first (scripts/build-docker.sh)" >&2; exit 1; }; }

rm -rf "$OUT"
mkdir -p "$OUT/PSP/GAME" "$OUT/SEPLUGINS" "$OUT/PSPMINIMAL" "$OUT/RECOVERY"

copy_app() { # $1 = folder under PSP/GAME, $2 = app folder, $3 = elf name
  need "$ROOT/apps/$2/EBOOT.PBP"
  mkdir -p "$OUT/PSP/GAME/$1"
  cp "$ROOT/apps/$2/EBOOT.PBP" "$OUT/PSP/GAME/$1/EBOOT.PBP"
}
copy_app PSPMINLAUNCHER  launcher   pspmin_launcher
copy_app PSPMINSETTINGS  settings   pspmin_settings
copy_app PSPMINDOWNLOADER downloader pspmin_downloader
copy_app PSPMINOVERCLOCK overclock  pspmin_overclock
copy_app PSPMINFILES     files      pspmin_files
copy_app PSPMINMUSIC     media      pspmin_music
copy_app PSPMINSAVES     saves      pspmin_saves
copy_app PSPMINFTP       ftp        pspmin_ftp

need "$ROOT/plugins/pspmenu/pspmin_menu.prx"
cp "$ROOT/plugins/pspmenu/pspmin_menu.prx" "$OUT/SEPLUGINS/pspmin_menu.prx"
need "$ROOT/plugins/telemetry/pspmin_tel.prx"
cp "$ROOT/plugins/telemetry/pspmin_tel.prx" "$OUT/SEPLUGINS/pspmin_tel.prx"

cp -r "$ROOT/profile/SEPLUGINS/."  "$OUT/SEPLUGINS/"
cp -r "$ROOT/profile/PSPMINIMAL/." "$OUT/PSPMINIMAL/"
cp -r "$ROOT/profile/RECOVERY/."   "$OUT/RECOVERY/"
# profile PLUGINS.TXT must not overwrite anything new in SEPLUGINS; the profile one stays.
cp "$ROOT/profile/PSPMINIMAL/catalog.example.json" "$OUT/PSPMINIMAL/catalog.example.json"

if [ -f "$ROOT/dist/core/FasterARK_psp_full.zip" ]; then
  mkdir -p "$OUT/CORE"
  cp "$ROOT/dist/core/FasterARK_psp_full.zip" "$OUT/CORE/"
fi
cp "$ROOT/README.md" "$OUT/README.md"
cp "$ROOT/docs/INSTALL.md" "$OUT/INSTALL.md"
cp "$ROOT/docs/RECOVERY.md" "$OUT/RECOVERY/README.md"

# update manifest: sign the archive if PSPMIN_KEY is set (or use the dev key)
( cd "$ROOT/dist" && rm -f "PSPMinimal-$VERSION.zip" && zip -qr "PSPMinimal-$VERSION.zip" PSPMinimal )
BUN="${FREEBUFF_BUN:-bun}"
if command -v "$BUN" >/dev/null 2>&1 || [ -x "$BUN" ]; then
  "$BUN" "$ROOT/tools/sign-update.mjs" --file "$ROOT/dist/PSPMinimal-$VERSION.zip" --version "$VERSION" --out "$ROOT/dist/update.json"
else
  echo "note: bun not found, update.json was not generated"
fi
echo "package: $ROOT/dist/PSPMinimal"
echo "archive: $ROOT/dist/PSPMinimal-$VERSION.zip"
echo "copy the CONTENTS of dist/PSPMinimal to the root of the memory stick (ms0:/)"
