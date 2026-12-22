#!/bin/bash
# UT3 for the PS5 (phys-winner/pc_decomp_ut3 static recompilation of your Steam files).
#   ./build.sh host [arm64|amd64]   Linux host build in Docker (tools/build-host.sh)
#   ./build.sh run  [arm64|amd64]   run it headless on Mesa GLES (tools/run-host.sh)
#   ./build.sh lib                  cross-compile the lifted game + host layer for Prospero (libut3.a)
#   ./build.sh glesvk               GLES-on-Vulkan layer + EGL shim (libglesvk.a; needs glslang from UT2004-PS5)
#   ./build.sh dxvk                 DXVK renderer: bridge + glue + DiRT3-PS5's static DXVK (run after lib)
#   ./build.sh title                link the title, writes dist/<TITLE_ID> (needs lib and glesvk)
#   ./build.sh package              copy your Steam files into dist/<TITLE_ID>/game (about 9 GB)
# Options: BUILD_VOLUME (default gt4ps5-build-data: the shared Prospero toolchain volume), BUILD_IMAGE (default gt4ps5-build)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
source "$HERE/tools/pins.env"
STEP=${1:-host}
case $STEP in
    host) shift; ARCH=${1:-arm64} "$HERE/tools/build-host.sh"; exit ;;
    run) shift; ARCH=${1:-arm64}; shift || true; ARCH=$ARCH "$HERE/tools/run-host.sh" "$@"; exit ;;
    package)
        OUT=$HERE/dist/$TITLE_ID; GAME="$HERE/../../$UT3_GAME_REL"
        [ -f "$OUT/eboot.bin" ] || { echo "no title yet: run ./build.sh title first" >&2; exit 1; }
        echo "== game files (about 9 GB) into $OUT/game"
        mkdir -p "$OUT/game" "$OUT/data"; echo "UT3 PS5 writes ut3.log here" > "$OUT/data/README.txt"
        rsync -a --exclude '.DS_Store' --exclude 'VCRedist' --exclude 'directx9c' --exclude 'installscript.vdf' --exclude 'Binaries/PS3' "$GAME/" "$OUT/game/"
        echo "Done: $OUT  ->  copy to /data/homebrew/$TITLE_ID on the console (the game writes to the title folder data/, one log: data/ut3.log)"; exit ;;
    lib|glesvk|dxvk|title) ;;
    *) echo "unknown step '$STEP'" >&2; exit 1 ;;
esac
IMAGE=${BUILD_IMAGE:-gt4ps5-build} VOLUME=${BUILD_VOLUME:-gt4ps5-build-data} NAME=ut3ps5
docker info > /dev/null 2>&1 || { echo "Docker is not running." >&2; exit 1; }
docker rm -f "$NAME" > /dev/null 2>&1 || true
mkdir -p "$HERE/dist"
docker run -d --name "$NAME" -v "$VOLUME":/build -v "$HERE":/work -v "$HERE/../../$UT3_REPO_REL":/src:ro "$IMAGE" sleep infinity > /dev/null
trap 'docker rm -f "$NAME" > /dev/null 2>&1 || true' EXIT
docker exec -e VOL=/build "$NAME" bash "/work/tools/container/$STEP.sh"
