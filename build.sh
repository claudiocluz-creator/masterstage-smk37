#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Erik37: Copyright (C) 2026 M. Geisler (genkigenki/makkuro)
# Build Erik37 for the M-Vave SMK-37 (Pro, Elite, MKE-P37) and the FM-1 with fm1-base (base/, a git submodule), the
# host simulators, and the packages into build/erik37/ with their SHA256SUMS. Linux or WSL.
#   ./build.sh
#   JIELI_TOOLCHAIN  JieLi Linux toolchain (default: ~/.jieli/toolchain)
#   AC79_SDK         JieLi AC79 SDK checkout (default: ~/fw-AC79_AIoT_SDK)
#   PYTHON           a Python 3 with Pillow (and libraqm) and NumPy
set -e
cd "$(dirname "$0")"
export JIELI_TOOLCHAIN="${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}"
export AC79_SDK="${AC79_SDK:-$HOME/fw-AC79_AIoT_SDK}"
PY="${PYTHON:-python3}"
[ -f base/tools/build.py ] || { echo "build.sh: no fm1-base in base/ (git submodule update --init --recursive)"; exit 1; }
for m in pro elite mke; do
    BOARD=smk37 MODEL=$m "$PY" base/tools/build.py app "$@"
done
BOARD=fm1 "$PY" base/tools/build.py app "$@"
BOARD=smk37 "$PY" base/tools/build.py app --host
BOARD=fm1 "$PY" base/tools/build.py app --host
mkdir -p build/masterstage
rm -f build/masterstage/*.fwsc
BUILD_NUM_FILE="build/masterstage/.build_num"
BUILD_NUM=0
[ -f "$BUILD_NUM_FILE" ] && BUILD_NUM="$(cat "$BUILD_NUM_FILE" 2>/dev/null || echo 0)"
BUILD_NUM=$((BUILD_NUM + 1))
printf '%d\n' "$BUILD_NUM" > "$BUILD_NUM_FILE"
BTAG="$(printf 'b%03d-%s' "$BUILD_NUM" "$(date +%Y%m%d-%H%M)")"
H_PRO="$(sha256sum app/build/smk37/masterstage-smk37.fwsc | cut -c1-6)"
H_ELI="$(sha256sum app/build/smk37-elite/masterstage-smk37-elite.fwsc | cut -c1-6)"
H_MKE="$(sha256sum app/build/smk37-mke/masterstage-smk37-mke.fwsc | cut -c1-6)"
H_FM1="$(sha256sum app/build/masterstage.fwsc | cut -c1-6)"
cp app/build/smk37/masterstage-smk37.fwsc             "build/masterstage/masterstage-smk37-${BTAG}-${H_PRO}.fwsc"
cp app/build/smk37-elite/masterstage-smk37-elite.fwsc "build/masterstage/masterstage-smk37-elite-${BTAG}-${H_ELI}.fwsc"
cp app/build/smk37-mke/masterstage-smk37-mke.fwsc     "build/masterstage/masterstage-smk37-mke-${BTAG}-${H_MKE}.fwsc"
cp app/build/masterstage.fwsc                         "build/masterstage/masterstage-fm1-${BTAG}-${H_FM1}.fwsc"
(cd build/masterstage && sha256sum *.fwsc > SHA256SUMS && cat SHA256SUMS)
