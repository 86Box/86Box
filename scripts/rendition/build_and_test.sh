#!/usr/bin/env sh
# SPDX-License-Identifier: GPL-2.0-or-later
# RDV-EVID-000: independent build and CTest runner.
set -eu
script_dir="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
here="$(CDPATH= cd -- "$script_dir/../../src/video/rendition/v2x00" && pwd)"
cmake -S "$here" -B "$here/build" -DBUILD_TESTING=ON
cmake --build "$here/build" --parallel
ctest --test-dir "$here/build" --output-on-failure
python3 "$script_dir/verify_evidence.py"
