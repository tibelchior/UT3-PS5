#!/bin/bash
# GLES-on-Vulkan layer (copy of GLES-PS5-GPU) + the EGL shim, as libglesvk.a. glslang comes from the UT2004 build in the volume.
source "$(dirname "$0")/common.sh"
install_crt
SDK=$PS5_SDK_DIR; RADV=$VK/.deps/native/radv-release
GS=${GLSLANG_BUILD:-$VOL/game-ut2004/glslang}; GSRC=$VOL/glslang-src
[ -f "$GS/glslang/libglslang.a" ] || { echo "no glslang build at $GS (run UT2004-PS5 ./build.sh glesvk once)" >&2; exit 1; }
W=$OUT/glesvk; mkdir -p "$W" "$OUT/logs"
command -v dnf >/dev/null && ! [ -f /usr/include/GLES3/gl3.h ] && dnf -y -q install mesa-libGLES-devel libglvnd-devel >/dev/null 2>&1 || true
rm -rf "$W/gles-inc"; mkdir -p "$W/gles-inc"; cp -r /usr/include/GLES2 /usr/include/GLES3 /usr/include/KHR /usr/include/EGL "$W/gles-inc/"
objs=()
for s in glesvk_core glesvk_gl glesvk_gaps glesvk_xlate vk_trampolines ps5_present ps5_pad; do
    "$SDK/bin/prospero-clang++" -std=gnu++20 -O2 -g -DNDEBUG -Wall -Wno-unused-function -DGLESVK_PS5=1 -DUT_PS5=1 \
        -I/work/ps5/glesvk -I"$RADV/include" -I"$W/gles-inc" -I"$GSRC" -c "/work/ps5/glesvk/$s.cpp" -o "$W/$s.o" > "$OUT/logs/$s.log" 2>&1 ||
        { grep -E "error" "$OUT/logs/$s.log" | head -20; exit 1; }
    objs+=("$W/$s.o")
done
"$SDK/bin/prospero-clang++" -std=gnu++20 -O2 -g -DNDEBUG -Wall -I/work/ps5/glesvk -I"$W/gles-inc" -c /work/ps5/egl/egl_glesvk.cpp -o "$W/egl_glesvk.o" ||  exit 1
objs+=("$W/egl_glesvk.o")
rm -f "$W/libglesvk.a"; "$SDK/bin/llvm-ar" rcs "$W/libglesvk.a" "${objs[@]}"
ls -la "$W/libglesvk.a"
