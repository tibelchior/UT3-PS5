#!/bin/bash
# Packs the built title into dist/UT3-PS5-v<version>.zip: the title and the licences, with no game files, settings, logs
# or caches.
#   tools/package-release.sh 1.0.0
# Run ./build.sh title first. Needs Docker (the licence texts are copied from the sources the title was built from).
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd)
source "$HERE/tools/pins.env"
VERSION=${1:?usage: tools/package-release.sh <version>}
SRC=$HERE/dist/$TITLE_ID
UP=$HERE/../../$UT3_REPO_REL
OUT=$HERE/dist/UT3-PS5-v$VERSION.zip
[ -f "$SRC/eboot.bin" ] || { echo "error: no title: run ./build.sh title first" >&2; exit 1; }
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
T=$STAGE/$TITLE_ID
mkdir -p "$T/game" "$T/data" "$T/licenses"
cp "$SRC/eboot.bin" "$T/"
cp -R "$SRC/sce_sys" "$SRC/sce_module" "$T/"
cat > "$T/game/PUT_THE_GAME_FILES_HERE.txt" <<'TXT'
Copy the contents of your Steam "Unreal Tournament 3" folder here, so that this folder holds Binaries, Engine and UTGame.
You can leave out VCRedist, directx9c, installscript.vdf and Binaries/PS3.
TXT
echo "The game writes its settings, saves, caches and ut3.log here." > "$T/data/README.txt"
cp "$HERE/LICENSE" "$HERE/NOTICE.md" "$T/licenses/"
cp "$UP/THIRD_PARTY_NOTICES.md" "$T/licenses/pc_decomp_ut3-THIRD_PARTY_NOTICES.md"
cp "$UP/reference/pcrecomp/LICENSE" "$T/licenses/pcrecomp-LICENSE.txt"
cp "$UP/reference/mojoshader/LICENSE.txt" "$T/licenses/MojoShader-LICENSE.txt"
cp "$UP/reference/homm5/LICENSE" "$T/licenses/homm5-LICENSE.txt"
docker run --rm -v "${BUILD_VOLUME:-gt4ps5-build-data}":/build:ro -v "$T/licenses":/out "${BUILD_IMAGE:-gt4ps5-build}" sh -c 'set -e
    D=/build/game-ut2004/engine/_deps
    cp $D/openal-src/COPYING /out/openal-soft-COPYING.txt
    cp $D/openal-src/LICENSE-pffft /out/pffft-LICENSE.txt
    cp $D/openal-src/fmt-11.1.1/LICENSE /out/fmt-LICENSE.txt
    cp $D/sdl3-src/LICENSE.txt /out/SDL3-LICENSE.txt
    cp /build/game-dirt3/ps5-src/dxvk/LICENSE /out/DXVK-LICENSE.txt
    cp /build/glslang-src/LICENSE.txt /out/glslang-LICENSE.txt
    cp /build/PS5_Vulkan/LICENSE /out/PS5_Vulkan-LICENSE.txt
    cp /build/PS5_Vulkan/.deps/work/radv-src/licenses/MIT /out/Mesa-MIT.txt'
rm -f "$OUT"
(cd "$STAGE" && zip -q -r -X "$OUT" "$TITLE_ID" -x '*.DS_Store')
echo "wrote $OUT"
