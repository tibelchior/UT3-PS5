# Shared by the steps that run inside the Prospero build container (image gt4ps5-build, volume gt4ps5-build-data).
set -euo pipefail
source /work/tools/pins.env
VOL=${VOL:-/build}
VK=$VOL/PS5_Vulkan
OUT=${OUT:-$VOL/game-ut3}
export LLVM_CONFIG=/usr/bin/llvm-config
export PS5_OUT=$OUT PS5_SDK_DIR=$VK/.deps/native/ps5-payload-sdk
log() { printf '\n== %s\n' "$*"; }
install_crt() {
    [ "$(uname -m)" = x86_64 ] && return 0
    local lib=$VOL/crt-x86/libclang_rt.builtins-x86_64.a d
    [ -f "$lib" ] || { echo "missing $lib: run the toolchain step first" >&2; exit 1; }
    d=$(clang --print-resource-dir)/lib/linux
    mkdir -p "$d" && cp "$lib" "$d/"
}
