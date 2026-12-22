# Shared by build-host.sh / run-host.sh. ARCH=arm64 (default, native on Apple silicon) or ARCH=amd64 (x86-64, the PS5's CPU).
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
UT3="${UT3_REPO:-$HERE/../../pc-source/UT3/pc_decomp_ut3}"
GAME="${UT3_GAME:-$HERE/../../pc-source/UT3/Unreal Tournament 3 - Steam}"
ARCH="${ARCH:-arm64}"
if [ "$ARCH" = amd64 ]; then IMG=ut3-host-build-amd64; VOL=ut3-host-build-data-amd64; PLAT="--platform linux/amd64"
else IMG=ut3-host-build; VOL=ut3-host-build-data; PLAT=""; fi
docker volume inspect $VOL >/dev/null 2>&1 || docker volume create $VOL >/dev/null
