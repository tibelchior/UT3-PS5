#!/bin/bash
# Run the host build in Docker: [ARCH=amd64] [UT3_ENV="A=1 B=2"] tools/run-host.sh [--selftest] [-v]
. "$(dirname "$0")/common.sh"
mkdir -p "$HERE/work/userdata"
docker run --rm $PLAT -v "$UT3":/src:ro -v "$HERE":/work -v $VOL:/build -v "$GAME":/game:ro \
  $(for v in $UT3_ENV; do echo -n "-e $v "; done) -e EGL_PLATFORM=surfaceless -e LIBGL_ALWAYS_SOFTWARE=1 $IMG \
  /build/ut3-host --game /game --data /work/work/userdata "$@"
