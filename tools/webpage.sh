#!/bin/sh
# The web page (web/) with the FM-1 emulator's wasm, for a local look:
#   tools/webpage.sh [FM1_DIR]   -> build/pages   (cd build/pages && python3 -m http.server 8642)
# FM1_DIR (default ..) must have PR #31's decoder fixes (flags, carry, 64-bit MAC, the
# ALU / post-increment forms): without them the firmware halts. GitHub Pages builds the same
# thing with ../tools/build_site.sh.
set -eu
cd "$(dirname "$0")/.."
FM1="$(cd "${1:-..}" && pwd)"
[ -f web/sidplayer.bin ] || { echo "web/sidplayer.bin: dock/build_solo.sh, then cp build/solo/fm1sid-base.bin web/sidplayer.bin" >&2; exit 1; }
"$FM1/web/build.sh" "$PWD/build/fm1-web" >/dev/null
rm -rf build/pages
mkdir -p build/pages
(cd web && cp -R $(ls | grep -v '^smoke\.mjs$') ../build/pages/)   # (as ../tools/build_site.sh: all of web/)
cp build/fm1-web/fm1_web.wasm build/pages/
cp build/fm1-web/fm1_web.wasm web/fm1_web.wasm && node web/smoke.mjs web; rm -f web/fm1_web.wasm
echo "build/pages: (cd build/pages && python3 -m http.server 8642) -> http://localhost:8642"
