#!/bin/bash
# The DXVK renderer's console side: DXVK itself (static, from DiRT3-PS5's build: D3D9 on RADV), the port's bridge (the repo's
# typed x86 D3D9 boundary, Android window code replaced) and the glue (display surface, SDL window, host window hooks).
source "$(dirname "$0")/common.sh"
install_crt
SDK=$PS5_SDK_DIR
D=$OUT/dxvk
GEN=$OUT/dxvk-gen
DX=$VOL/game-dirt3
mkdir -p "$D" "$OUT/logs"
[ -f "$GEN/bridge_metadata.inc" ] || { echo "run ./build.sh lib first (it generates $GEN)" >&2; exit 2; }
for f in "$DX/ps5-dxvk/all/libdxvk_ps5.a" "$DX/ps5-deps/include/SDL3/SDL.h"; do
    [ -e "$f" ] || { echo "missing $f: build DiRT3-PS5 once (it builds DXVK and SDL3 for the console)" >&2; exit 2; }
done
cp "$DX/ps5-dxvk/all/libdxvk_ps5.a" "$D/libdxvk_ps5.a"
# The shader cache's writer, changed for UT3: it converts a shader (seconds, for a batch) BEFORE it takes the lock that every
# look-up of a cached shader needs, and says how many are left. Linked ahead of the archive, whose own copy is then not used.
log "shader cache"
python3 - "$DX/ps5-src/dxvk/src/dxvk/dxvk_shader_cache.cpp" "$D/dxvk_shader_cache.cpp" <<'PY'
import sys
s = open(sys.argv[1]).read()
def sub(a, b):
    global s
    if s.count(a) != 1: sys.exit("shader cache: no match for " + a)
    s = s.replace(a, b)
sub("        std::unique_lock fileLock(m_fileMutex);\n\n        for (const auto& shader : localQueue) {",
    "        for (const auto& shader : localQueue)\n          shader->getSerializedIr();\n\n        std::unique_lock fileLock(m_fileMutex);\n\n        for (const auto& shader : localQueue) {")
sub("        if (written - logged >= 50u || (idle && written != logged)) {\n          size_t waiting = 0u;\n\n          { std::unique_lock countLock(m_writeMutex);\n            waiting = m_writeQueue.size(); }\n\n",
    "        size_t waiting = 0u;\n\n        { std::unique_lock countLock(m_writeMutex);\n          waiting = m_writeQueue.size(); }\n\n        ut3_ps5_shaders(written, waiting);\n\n        if (written - logged >= 1000u || (idle && written != logged)) {\n")
sub("            next->getSerializedIr();\n", """            timespec w0, w1, c0, c1;
            clock_gettime(CLOCK_MONOTONIC, &w0); clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c0);
            next->getSerializedIr();
            clock_gettime(CLOCK_MONOTONIC, &w1); clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c1);
            static std::atomic<uint64_t> count, wall, cpu;
            auto us = [](const timespec& a, const timespec& b) { return uint64_t((b.tv_sec - a.tv_sec) * 1000000 + (b.tv_nsec - a.tv_nsec) / 1000); };
            wall += us(w0, w1); cpu += us(c0, c1);
            uint64_t n = ++count;
            if (n % 5000u == 0u)
              Logger::info(str::format("DXVK: shader conversion: ", n, " done, ", wall / n, " us each, ", cpu / n, " us of it running"));
""")
sub("namespace dxvk {\n", "#include <atomic>\n#include <ctime>\nextern \"C\" void ut3_ps5_shaders(size_t written, size_t waiting);\nnamespace dxvk {\n")
open(sys.argv[2], "w").write(s)
PY
# Compiles one file of the port with the flags DXVK's own build used for another file ("like"): same standard, defines, includes.
dxvk_cc() {   # like-entry source output
    python3 - "$DX/ps5-dxvk/all/compile_commands.json" "$1" "$2" "$3" "$DX/ps5-src/dxvk/src" > "$D/cc.sh" <<'PY'
import json, shlex, sys
db, like, src, out, root = sys.argv[1:6]
e = next(c for c in json.load(open(db)) if c["file"].endswith(like))
a = shlex.split(e["command"])
old, res, skip = e["file"], [], 0
for x in a:
    if skip: skip -= 1; continue
    if x in ("-MQ", "-MF", "-o"): skip = 1; continue
    if x in ("-MD", "-c", old): continue
    res.append(x)
res += ["-I" + root, "-I" + old.rsplit("/", 1)[0], "-c", src, "-o", out]
print("cd " + shlex.quote(e["directory"]) + " && " + " ".join(map(shlex.quote, res)))
PY
    bash "$D/cc.sh" >> "$OUT/logs/dxvk-cache.log" 2>&1 || { grep -E "error" "$OUT/logs/dxvk-cache.log" | head -30; echo "see $OUT/logs/dxvk-cache.log" >&2; exit 1; }
}
: > "$OUT/logs/dxvk-cache.log"
dxvk_cc /dxvk/dxvk_shader_cache.cpp "$D/dxvk_shader_cache.cpp" "$D/dxvk_shader_cache.o"
log "file layer and cache build"
dxvk_cc /util/util_file.cpp /work/ps5/dxvk/ut3_file.cpp "$D/ut3_file.o"
dxvk_cc /d3d9/d3d9_device.cpp /work/ps5/dxvk/ut3_cache_build.cpp "$D/ut3_cache_build.o"
log "bridge"
python3 /work/tools/make_bridge_ps5.py "$D/bridge_ps5.cpp"
CXX=$SDK/bin/prospero-clang++
INC=(-isystem /src/reference/dxvk/include/native/directx -isystem /src/reference/dxvk/include/native/windows
     -isystem /src/reference/dxvk/include/vulkan/include)
"$CXX" -std=gnu++20 -O2 -g -DNDEBUG -Wno-extern-c-compat -Wno-missing-field-initializers -I/work/ps5/dxvk -I"$GEN" -I/src/android/dxvk -I"$DX/ps5-src/dxvk/src" \
    "${INC[@]}" -c "$D/bridge_ps5.cpp" -o "$D/bridge_ps5.o" > "$OUT/logs/dxvk-bridge.log" 2>&1 ||
    { grep -E "error" "$OUT/logs/dxvk-bridge.log" | head -30; echo "see $OUT/logs/dxvk-bridge.log" >&2; exit 1; }
log "glue"
"$CXX" -std=gnu++20 -O2 -g -DNDEBUG -Wall -I"$DX/ps5-deps/include" -isystem /src/reference/dxvk/include/vulkan/include \
    -c /work/ps5/dxvk/ps5_dxvk_glue.cpp -o "$D/ps5_dxvk_glue.o" > "$OUT/logs/dxvk-glue.log" 2>&1 ||
    { grep -E "error" "$OUT/logs/dxvk-glue.log" | head -30; echo "see $OUT/logs/dxvk-glue.log" >&2; exit 1; }
ls -la "$D"
