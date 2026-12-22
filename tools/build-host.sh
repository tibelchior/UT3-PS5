#!/bin/bash
# Host build in Docker. Usage: [ARCH=amd64] tools/build-host.sh [ENV=VAL ...]   e.g. OPT=-O0 ONLY=system.c
. "$(dirname "$0")/common.sh"
docker run --rm $PLAT -v "$UT3":/src:ro -v "$HERE":/work -v $VOL:/build \
  $(for v in "$@"; do echo -n "-e $v "; done) $IMG python3 /work/tools/build_host.py
