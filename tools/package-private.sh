#!/bin/bash
# Packs dist/UT3-PS5-v<version>-private.zip: the release zip plus your console's shader and pipeline caches, so that
# another console starts without the long first build. FOR YOUR OWN USE: the caches are made from the game's shaders.
#   tools/package-private.sh 1.0.0
# Run tools/package-release.sh <version> first, and copy the console's data/dxvk-cache (and, if you have it,
# radv-shader-cache) into dist/<TITLE_ID>/.
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd)
source "$HERE/tools/pins.env"
VERSION=${1:?usage: tools/package-private.sh <version>}
SRC=$HERE/dist/$TITLE_ID
BASE=$HERE/dist/UT3-PS5-v$VERSION.zip
OUT=$HERE/dist/UT3-PS5-v$VERSION-private.zip
[ -f "$BASE" ] || { echo "error: no $BASE: run tools/package-release.sh $VERSION first" >&2; exit 1; }
files=()
for f in ut3.dxvk.bin ut3.dxvk.lut ut3.pipeline-cache; do
    [ -s "$SRC/data/dxvk-cache/$f" ] || { echo "error: no $SRC/data/dxvk-cache/$f" >&2; exit 1; }
    files+=("$TITLE_ID/data/dxvk-cache/$f")
done
# The driver's own disk cache is switched off in this build; only its small built-in shaders are still worth carrying.
[ -d "$SRC/radv-shader-cache/radv_builtin_shaders" ] && files+=("$TITLE_ID/radv-shader-cache/radv_builtin_shaders")
cp "$BASE" "$OUT"
(cd "$HERE/dist" && zip -q -r -X "$OUT" "${files[@]}" -x '*.DS_Store')
echo "wrote $OUT"
