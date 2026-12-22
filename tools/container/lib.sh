#!/bin/bash
# Cross-compiles the lifted UT3 code, the Win32/D3D9 host layer and MojoShader for Prospero into libut3.a.
source "$(dirname "$0")/common.sh"
install_crt
SDK=$PS5_SDK_DIR
mkdir -p "$OUT/logs"
# headers only: GLES3, EGL, OpenAL from Fedora (the title links our own glesvk / OpenAL Soft), zlib for Prospero from the UT2004 build
if [ ! -f "$OUT/inc/GLES3/gl32.h" ]; then
    command -v dnf >/dev/null && dnf -y -q install mesa-libGLES-devel libglvnd-devel openal-soft-devel >/dev/null 2>&1 || true
    mkdir -p "$OUT/inc"; cp -r /usr/include/GLES2 /usr/include/GLES3 /usr/include/KHR /usr/include/EGL /usr/include/AL "$OUT/inc/"
fi
ZINC=$VOL/game-ut2004/zlib-ps5/include; [ -f "$ZINC/zlib.h" ] || { echo "no Prospero zlib at $ZINC (build UT2004-PS5 engine step once)" >&2; exit 1; }
# DXVK bridge: the typed D3D9 slot tables, generated from the pinned DXVK Native d3d9.h
export DXVK_GEN=$OUT/dxvk-gen
mkdir -p "$DXVK_GEN"
python3 -c "
import sys; sys.path.insert(0, '/src/tools')
from pathlib import Path
import generate_dxvk_bridge as g
g.OUT = Path('$DXVK_GEN'); g.main()"
export PS5_INC="$OUT/inc:$ZINC"
KEEP_GOING=1 PS5=1 PS5_CC="$SDK/bin/prospero-clang" PS5_AR="$SDK/bin/llvm-ar" BUILD_DIR="$OUT/ut3" OPT=${OPT:--O2} JOBS=${JOBS:-$(nproc)} \
    python3 /work/tools/build_host.py 2>&1 | tee "$OUT/logs/lib.log" | grep -E "FAILED|error|failed|compiled 2[0-9]+/" | tail -${TAIL:-60}
ls -la "$OUT/ut3/libut3.a"
